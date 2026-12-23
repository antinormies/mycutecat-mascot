// 2D overlay: speech bubbles + floating glyph particles over the 3D cat.
//
// Everything here is drawn with one textured-quad shader in physical pixels.
// Pango/Cairo render text into ARGB32 surfaces, which Cairo keeps premultiplied;
// those pixels are uploaded as-is (GL_BGRA + GL_UNSIGNED_INT_8_8_8_8_REV) and
// blended with GL_ONE, GL_ONE_MINUS_SRC_ALPHA, so the whole overlay is
// premultiplied alpha from texture to framebuffer.
//
// GL textures are only created in init() and draw(); update() never touches GL
// (dead textures go to a graveyard that draw() flushes), because update() runs
// from the plain main-thread tick where no context may be current.

#include "overlay.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include <cairo/cairo.h>
#include <epoxy/gl.h>
#include <pango/pangocairo.h>

namespace cm {
namespace {

constexpr int kGlyphCount = 6;
enum GlyphIndex {
    kNoteCyan = 0,
    kNoteGold = 1,
    kHeart = 2,
    kBang = 3,
    kZee = 4,
    kZeeSmall = 5,
};

constexpr std::size_t kMaxParticles = 32;
constexpr std::size_t kMaxQueued = 2;
constexpr int kMaxLines = 5;
constexpr float kFadeIn = 0.15f;
constexpr float kFadeOut = 0.25f;
constexpr float kMinHold = 0.35f;

const char* const kVertexShader = R"(#version 330 core
layout(location = 0) in vec2 aPos;
layout(location = 1) in vec2 aUV;
uniform vec4 uRect; // x, y, w, h in physical pixels, top-left origin
uniform vec2 uFb;   // framebuffer size in physical pixels
out vec2 vUV;
void main() {
    vUV = aUV;
    vec2 px = uRect.xy + aPos * uRect.zw;
    gl_Position = vec4(px.x / uFb.x * 2.0 - 1.0, 1.0 - px.y / uFb.y * 2.0, 0.0, 1.0);
}
)";

const char* const kFragmentShader = R"(#version 330 core
in vec2 vUV;
uniform sampler2D uTex;
uniform vec4 uUV;   // sub-rect of the texture
uniform vec4 uTint; // rgb multiplier, a scales the premultiplied alpha
out vec4 fragColor;
void main() {
    vec4 t = texture(uTex, uUV.xy + vUV * uUV.zw);
    fragColor = t * uTint;
}
)";

// Unit quad: two triangles, xy in [0,1], uv matching.
const float kQuadVertices[] = {
    0.0f, 0.0f, 0.0f, 0.0f, //
    1.0f, 0.0f, 1.0f, 0.0f, //
    1.0f, 1.0f, 1.0f, 1.0f, //
    0.0f, 0.0f, 0.0f, 0.0f, //
    1.0f, 1.0f, 1.0f, 1.0f, //
    0.0f, 1.0f, 0.0f, 1.0f, //
};

struct GlyphTex {
    GLuint tex = 0;
    int w = 0;
    int h = 0;
};

struct Particle {
    int glyph = 0;
    double t0 = 0.0;
    float ox = 0.0f; // spawn offset from the head anchor
    float oy = 0.0f;
    float vx = 0.0f; // px / s
    float vy = 0.0f;
    float swayAmp = 0.0f;
    float swayFreq = 0.0f;
    float swayPhase = 0.0f;
    float life = 1.8f;
    float size = 40.0f; // physical px, longest side
    bool placed = false;
    float px = 0.0f; // resolved spawn position (physical px)
    float py = 0.0f;
};

struct Bubble {
    std::string text;
    double t0 = 0.0;
    float hold = 2.5f;
    GLuint tex = 0;
    int tw = 0;
    int th = 0;
    float builtScale = 0.0f;
};

float smoothstep01(float x) {
    x = std::clamp(x, 0.0f, 1.0f);
    return x * x * (3.0f - 2.0f * x);
}

// Uploads a premultiplied ARGB32 Cairo surface as an RGBA8 texture.
GLuint uploadSurface(cairo_surface_t* surface, int* outW, int* outH) {
    cairo_surface_flush(surface);
    const int w = cairo_image_surface_get_width(surface);
    const int h = cairo_image_surface_get_height(surface);
    unsigned char* data = cairo_image_surface_get_data(surface);
    const int stride = cairo_image_surface_get_stride(surface);
    if (w <= 0 || h <= 0 || data == nullptr) {
        return 0;
    }

    GLuint tex = 0;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, stride / 4);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_BGRA, GL_UNSIGNED_INT_8_8_8_8_REV,
                 data);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    *outW = w;
    *outH = h;
    return tex;
}

PangoFontDescription* makeFont(float pixelSize, bool semiBold) {
    // A family list lets fontconfig fall back for symbols such as the note and
    // heart, which Noto Sans itself does not carry.
    PangoFontDescription* desc =
        pango_font_description_from_string(semiBold ? "Noto Sans Semi-Bold, DejaVu Sans, Sans"
                                                    : "Noto Sans, DejaVu Sans, Sans");
    pango_font_description_set_absolute_size(desc, pixelSize * PANGO_SCALE);
    return desc;
}

// Subpixel (LCD) antialiasing would put coloured fringes into the premultiplied
// texture, so force greyscale antialiasing with full hinting and metrics.
void applyFontOptions(cairo_t* cr) {
    cairo_font_options_t* options = cairo_font_options_create();
    cairo_font_options_set_antialias(options, CAIRO_ANTIALIAS_GRAY);
    cairo_font_options_set_hint_style(options, CAIRO_HINT_STYLE_FULL);
    cairo_font_options_set_hint_metrics(options, CAIRO_HINT_METRICS_ON);
    cairo_set_font_options(cr, options);
    cairo_font_options_destroy(options);
}

void roundedRect(cairo_t* cr, double x, double y, double w, double h, double r) {
    r = std::min(r, std::min(w, h) * 0.5);
    const double pi = 3.14159265358979323846;
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -pi * 0.5, 0.0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0.0, pi * 0.5);
    cairo_arc(cr, x + r, y + h - r, r, pi * 0.5, pi);
    cairo_arc(cr, x + r, y + r, r, pi, pi * 1.5);
    cairo_close_path(cr);
}

} // namespace

// Nested type of Overlay: must live in namespace cm, not the anonymous one.
struct Overlay::Impl {
    bool ready = false;
    GLuint program = 0;
    GLuint vao = 0;
    GLuint vbo = 0;
    GLint uRect = -1;
    GLint uFb = -1;
    GLint uUV = -1;
    GLint uTint = -1;
    GLint uTex = -1;
    GlyphTex glyphs[kGlyphCount];

    std::vector<Particle> particles;
    std::vector<GLuint> graveyard; // textures to delete on the next draw()

    bool hasCurrent = false;
    Bubble current;
    std::vector<Bubble> queue;

    double now = 0.0;
    glm::vec2 head{0.0f, 0.0f};
    bool haveHead = false;

    GLuint tailTex = 0;
    int tailW = 0;
    int tailH = 0;
    float tailScale = 0.0f;

    std::mt19937 rng{20261129u};

    float randf(float lo, float hi) {
        std::uniform_real_distribution<float> dist(lo, hi);
        return dist(rng);
    }

    GLuint compileShader(GLenum type, const char* source, std::string* error) {
        const GLuint shader = glCreateShader(type);
        glShaderSource(shader, 1, &source, nullptr);
        glCompileShader(shader);
        GLint ok = GL_FALSE;
        glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
        if (ok != GL_TRUE) {
            GLint length = 0;
            glGetShaderiv(shader, GL_INFO_LOG_LENGTH, &length);
            std::string log(static_cast<std::size_t>(std::max(1, length)), '\0');
            glGetShaderInfoLog(shader, length, nullptr, log.data());
            if (error) {
                *error = "shader compile failed: " + log;
            }
            glDeleteShader(shader);
            return 0;
        }
        return shader;
    }

    bool initGpu(std::string* error) {
        const GLuint vs = compileShader(GL_VERTEX_SHADER, kVertexShader, error);
        if (vs == 0) {
            return false;
        }
        const GLuint fs = compileShader(GL_FRAGMENT_SHADER, kFragmentShader, error);
        if (fs == 0) {
            glDeleteShader(vs);
            return false;
        }
        program = glCreateProgram();
        glAttachShader(program, vs);
        glAttachShader(program, fs);
        glLinkProgram(program);
        glDeleteShader(vs);
        glDeleteShader(fs);
        GLint linked = GL_FALSE;
        glGetProgramiv(program, GL_LINK_STATUS, &linked);
        if (linked != GL_TRUE) {
            GLint length = 0;
            glGetProgramiv(program, GL_INFO_LOG_LENGTH, &length);
            std::string log(static_cast<std::size_t>(std::max(1, length)), '\0');
            glGetProgramInfoLog(program, length, nullptr, log.data());
            if (error) {
                *error = "overlay shader link failed: " + log;
            }
            glDeleteProgram(program);
            program = 0;
            return false;
        }

        uRect = glGetUniformLocation(program, "uRect");
        uFb = glGetUniformLocation(program, "uFb");
        uUV = glGetUniformLocation(program, "uUV");
        uTint = glGetUniformLocation(program, "uTint");
        uTex = glGetUniformLocation(program, "uTex");

        glGenVertexArrays(1, &vao);
        glGenBuffers(1, &vbo);
        glBindVertexArray(vao);
        glBindBuffer(GL_ARRAY_BUFFER, vbo);
        glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(sizeof(kQuadVertices)),
                     kQuadVertices, GL_STATIC_DRAW);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), nullptr);
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float),
                              reinterpret_cast<const void*>(2 * sizeof(float)));
        glBindVertexArray(0);
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        return true;
    }

    // Single coloured glyph, premultiplied, rendered large and downscaled at draw
    // time so it stays crisp at any particle size.
    bool buildGlyph(const char* utf8, double r, double g, double b, GlyphTex* out,
                    std::string* error) {
        constexpr double kRenderPx = 96.0;
        cairo_surface_t* scratch = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 8, 8);
        cairo_t* cr = cairo_create(scratch);
        applyFontOptions(cr);
        PangoLayout* layout = pango_cairo_create_layout(cr);
        PangoFontDescription* desc = makeFont(static_cast<float>(kRenderPx), true);
        pango_layout_set_font_description(layout, desc);
        pango_layout_set_text(layout, utf8, -1);
        PangoRectangle ink{};
        PangoRectangle logical{};
        pango_layout_get_pixel_extents(layout, &ink, &logical);
        cairo_destroy(cr);
        cairo_surface_destroy(scratch);
        pango_font_description_free(desc);
        if (ink.width <= 0 || ink.height <= 0) {
            g_object_unref(layout);
            if (error) {
                *error = std::string("no glyph for '") + utf8 + "'";
            }
            return false;
        }

        const int pad = 2;
        const int w = ink.width + pad * 2;
        const int h = ink.height + pad * 2;
        cairo_surface_t* surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
        cairo_t* cr2 = cairo_create(surface);
        applyFontOptions(cr2);
        cairo_set_source_rgba(cr2, r, g, b, 1.0);
        pango_cairo_update_layout(cr2, layout);
        cairo_move_to(cr2, pad - ink.x, pad - ink.y);
        pango_cairo_show_layout(cr2, layout);
        cairo_destroy(cr2);
        g_object_unref(layout);

        int tw = 0;
        int th = 0;
        out->tex = uploadSurface(surface, &tw, &th);
        cairo_surface_destroy(surface);
        out->w = tw;
        out->h = th;
        if (out->tex == 0) {
            if (error) {
                *error = std::string("texture upload failed for glyph '") + utf8 + "'";
            }
            return false;
        }
        return true;
    }

    bool buildGlyphs(std::string* error) {
        struct Def {
            const char* text;
            double r, g, b;
        };
        const Def defs[kGlyphCount] = {
            {"\u266a", 0x9F / 255.0, 0xE8 / 255.0, 0xFF / 255.0}, // Note, #9FE8FF
            {"\u266a", 0xFF / 255.0, 0xD1 / 255.0, 0x66 / 255.0}, // Note, #FFD166
            {"\u2665", 0xFF / 255.0, 0x7A / 255.0, 0xA8 / 255.0}, // Heart, #FF7AA8
            {"!", 0xFF / 255.0, 0xD1 / 255.0, 0x66 / 255.0},      // Bang, #FFD166
            {"Z", 0xB8 / 255.0, 0xC7 / 255.0, 0xFF / 255.0},      // Zzz, #B8C7FF
            {"z", 0xB8 / 255.0, 0xC7 / 255.0, 0xFF / 255.0},      // Zzz, #B8C7FF
        };
        for (int i = 0; i < kGlyphCount; ++i) {
            if (!buildGlyph(defs[i].text, defs[i].r, defs[i].g, defs[i].b, &glyphs[i],
                            error)) {
                return false;
            }
        }
        return true;
    }

    // Downward tail with the bubble fill and a hairline border on the slanted
    // sides. Rebuilt only when deviceScale changes.
    bool buildTail(float scale, std::string* error) {
        const float unit = std::max(0.5f, scale * 0.5f);
        const int w = std::max(8, static_cast<int>(std::lround(24.0f * unit)));
        const int h = std::max(6, static_cast<int>(std::lround(14.0f * unit)));
        const double shoulder = 2.0 * unit;
        const double tipInset = 3.0 * unit;

        cairo_surface_t* surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
        cairo_t* cr = cairo_create(surface);
        cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
        cairo_paint(cr);
        cairo_set_operator(cr, CAIRO_OPERATOR_OVER);

        cairo_new_path(cr);
        cairo_move_to(cr, shoulder, 0.0);
        cairo_line_to(cr, w - shoulder, 0.0);
        cairo_line_to(cr, w * 0.5 + tipInset * 0.4, h);
        cairo_close_path(cr);
        cairo_set_source_rgba(cr, 28.0 / 255.0, 24.0 / 255.0, 34.0 / 255.0, 235.0 / 255.0);
        cairo_fill(cr);

        // Hairline on the two slanted edges only; the top edge joins the body.
        cairo_new_path(cr);
        cairo_move_to(cr, shoulder, 0.0);
        cairo_line_to(cr, w * 0.5 + tipInset * 0.4, h);
        cairo_line_to(cr, w - shoulder, 0.0);
        cairo_set_line_width(cr, std::max(1.0f, unit));
        cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 28.0 / 255.0);
        cairo_stroke(cr);
        cairo_destroy(cr);

        if (tailTex != 0) {
            glDeleteTextures(1, &tailTex);
            tailTex = 0;
        }
        tailTex = uploadSurface(surface, &tailW, &tailH);
        cairo_surface_destroy(surface);
        tailScale = scale;
        if (tailTex == 0) {
            if (error) {
                *error = "tail texture upload failed";
            }
            return false;
        }
        if (tailW != w || tailH != h) {
            tailW = w;
            tailH = h;
        }
        return true;
    }

    void releaseBubble(Bubble& bubble) {
        if (bubble.tex != 0) {
            graveyard.push_back(bubble.tex);
            bubble.tex = 0;
        }
        bubble.tw = 0;
        bubble.th = 0;
        bubble.builtScale = 0.0f;
    }

    // Renders shadow + rounded body + hairline + centred wrapped text.
    bool buildBubbleTexture(Bubble& bubble, float scale, std::string* error) {
        if (bubble.text.empty()) {
            return false;
        }
        const float unit = std::max(0.5f, scale * 0.5f);
        const float fontPx = 12.0f * scale;
        const float padX = 16.0f * unit;
        const float padY = 12.0f * unit;
        const float radius = 16.0f * unit;
        const float shadowPad = 10.0f * unit;
        const float maxTextW = 380.0f * unit;

        PangoFontDescription* desc = makeFont(fontPx, true);

        // Pass 1: measure with wrapping, a line cap and an ellipsis.
        cairo_surface_t* scratch = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 8, 8);
        cairo_t* cr = cairo_create(scratch);
        applyFontOptions(cr);
        PangoLayout* layout = pango_cairo_create_layout(cr);
        pango_layout_set_font_description(layout, desc);
        pango_layout_set_wrap(layout, PANGO_WRAP_WORD_CHAR);
        pango_layout_set_width(layout, static_cast<int>(maxTextW * PANGO_SCALE));
        pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_END);
        pango_layout_set_height(layout, -kMaxLines);
        pango_layout_set_alignment(layout, PANGO_ALIGN_CENTER);
        pango_layout_set_text(layout, bubble.text.c_str(), -1);

        PangoFontMetrics* metrics =
            pango_context_get_metrics(pango_layout_get_context(layout), desc,
                                      pango_language_get_default());
        const int lineHeight = pango_font_metrics_get_ascent(metrics) +
                               pango_font_metrics_get_descent(metrics);
        pango_font_metrics_unref(metrics);
        pango_layout_set_spacing(layout, static_cast<int>(std::lround(0.15 * lineHeight)));

        PangoRectangle ink{};
        PangoRectangle logical{};
        pango_layout_get_pixel_extents(layout, &ink, &logical);
        cairo_destroy(cr);
        cairo_surface_destroy(scratch);

        if (ink.width <= 0 || ink.height <= 0) {
            g_object_unref(layout);
            pango_font_description_free(desc);
            return false;
        }

        const int textW = ink.width;
        const int textH = ink.height;
        const int bubbleW = textW + static_cast<int>(std::lround(padX * 2.0f));
        const int bubbleH = textH + static_cast<int>(std::lround(padY * 2.0f));
        const int margin = static_cast<int>(std::lround(shadowPad));
        const int surfaceW = bubbleW + margin * 2 + 2;
        const int surfaceH = bubbleH + margin * 2 + 2;

        cairo_surface_t* surface =
            cairo_image_surface_create(CAIRO_FORMAT_ARGB32, surfaceW, surfaceH);
        cairo_t* cr2 = cairo_create(surface);
        applyFontOptions(cr2);
        cairo_set_operator(cr2, CAIRO_OPERATOR_CLEAR);
        cairo_paint(cr2);
        cairo_set_operator(cr2, CAIRO_OPERATOR_OVER);

        const double bx = margin;
        const double by = margin;

        // Soft drop shadow: stacked inflated rounded rects with low alpha.
        for (int i = 6; i >= 1; --i) {
            const double grow = i * 1.3 * unit;
            cairo_set_source_rgba(cr2, 0.0, 0.0, 0.0, 0.045);
            roundedRect(cr2, bx - grow, by - grow + 2.0 * unit, bubbleW + grow * 2.0,
                        bubbleH + grow * 2.0, radius + grow);
            cairo_fill(cr2);
        }

        cairo_set_source_rgba(cr2, 28.0 / 255.0, 24.0 / 255.0, 34.0 / 255.0, 235.0 / 255.0);
        roundedRect(cr2, bx, by, bubbleW, bubbleH, radius);
        cairo_fill(cr2);

        cairo_set_line_width(cr2, std::max(1.0f, unit));
        cairo_set_source_rgba(cr2, 1.0, 1.0, 1.0, 28.0 / 255.0);
        roundedRect(cr2, bx + 0.5 * unit, by + 0.5 * unit, bubbleW - unit, bubbleH - unit,
                    radius - 0.5 * unit);
        cairo_stroke(cr2);

        cairo_set_source_rgba(cr2, 245.0 / 255.0, 242.0 / 255.0, 250.0 / 255.0, 1.0);
        pango_cairo_update_layout(cr2, layout);
        cairo_move_to(cr2, bx + padX - ink.x, by + padY - ink.y);
        pango_cairo_show_layout(cr2, layout);

        cairo_destroy(cr2);
        g_object_unref(layout);
        pango_font_description_free(desc);

        int tw = 0;
        int th = 0;
        const GLuint tex = uploadSurface(surface, &tw, &th);
        cairo_surface_destroy(surface);
        if (tex == 0) {
            if (error) {
                *error = "bubble texture upload failed";
            }
            return false;
        }
        releaseBubble(bubble);
        bubble.tex = tex;
        bubble.tw = tw;
        bubble.th = th;
        bubble.builtScale = scale;
        return true;
    }

    void drawQuad(float x, float y, float w, float h, float u0, float v0, float uw, float vh,
                  float alpha, int fbW, int fbH) {
        glUniform4f(uRect, x, y, w, h);
        glUniform2f(uFb, static_cast<float>(fbW), static_cast<float>(fbH));
        glUniform4f(uUV, u0, v0, uw, vh);
        glUniform4f(uTint, 1.0f, 1.0f, 1.0f, alpha);
        glDrawArrays(GL_TRIANGLES, 0, 6);
    }

    void drawParticles(int fbW, int fbH, float unit) {
        for (const Particle& p : particles) {
            if (!p.placed) {
                continue;
            }
            const double age = now - p.t0;
            if (age < 0.0 || age > p.life) {
                continue;
            }
            const float t = static_cast<float>(age);
            float alpha = 1.0f;
            if (t < 0.18f) {
                alpha = t / 0.18f;
            } else if (static_cast<float>(age) > p.life - 0.5f) {
                alpha = std::max(0.0f, (p.life - t) / 0.5f);
            }
            if (alpha <= 0.0f) {
                continue;
            }
            const GlyphTex& g = glyphs[static_cast<std::size_t>(p.glyph)];
            if (g.tex == 0) {
                continue;
            }
            const float sway = p.swayAmp * std::sin(p.swayFreq * t + p.swayPhase);
            const float x = p.px + p.vx * t + sway;
            // Screen y grows downwards; gravity (8 px/s^2) pulls the glyph down.
            const float y = p.py + p.vy * t + 4.0f * unit * t * t;
            const float pulse = 1.0f + 0.06f * std::sin(3.1f * t + p.swayPhase);
            const float longest = static_cast<float>(std::max(g.w, g.h));
            const float w = p.size * pulse * static_cast<float>(g.w) / longest;
            const float h = p.size * pulse * static_cast<float>(g.h) / longest;
            if (x + w < 0.0f || x - w > static_cast<float>(fbW) || y + h < 0.0f ||
                y - h > static_cast<float>(fbH)) {
                continue;
            }
            glBindTexture(GL_TEXTURE_2D, g.tex);
            drawQuad(x - w * 0.5f, y - h * 0.5f, w, h, 0.0f, 0.0f, 1.0f, 1.0f, alpha, fbW,
                     fbH);
        }
    }

    void drawBubble(int fbW, int fbH, float scale, float unit, const glm::vec2& headPx) {
        if (!hasCurrent || current.tex == 0) {
            return;
        }
        const double age = now - current.t0;
        const double hold = std::max<double>(current.hold, kMinHold);
        if (age < 0.0 || age > hold) {
            return;
        }
        const float ageF = static_cast<float>(age);
        float alpha = 1.0f;
        if (ageF < kFadeIn) {
            alpha = smoothstep01(ageF / kFadeIn);
        } else if (static_cast<float>(hold - age) < kFadeOut) {
            alpha = static_cast<float>(hold - age) / kFadeOut;
        }
        alpha = std::clamp(alpha, 0.0f, 1.0f);
        if (alpha <= 0.0f) {
            return;
        }

        const float inT = std::clamp(ageF / kFadeIn, 0.0f, 1.0f);
        const float drift = 6.0f * unit * (1.0f - smoothstep01(inT)); // starts 6px lower
        const float s = 0.96f + 0.04f * smoothstep01(inT);

        const float bubbleW = static_cast<float>(current.tw) * s;
        const float bubbleH = static_cast<float>(current.th) * s;
        const float margin = 8.0f * unit;

        // Bubble bottom ~20px above the head anchor (the tail fills the gap).
        float bottom = headPx.y - 20.0f * unit + drift;
        float top = bottom - bubbleH;
        if (top < margin) { // clamped at the top: keep the tail pointing down
            top = margin;
            bottom = top + bubbleH;
        }
        if (bottom > static_cast<float>(fbH) - margin) {
            bottom = static_cast<float>(fbH) - margin;
            top = bottom - bubbleH;
        }

        float cx = headPx.x;
        float left = cx - bubbleW * 0.5f;
        const float maxLeft = static_cast<float>(fbW) - margin - bubbleW;
        if (bubbleW + margin * 2.0f >= static_cast<float>(fbW)) {
            left = margin;
        } else {
            left = std::clamp(left, margin, maxLeft);
        }
        cx = left + bubbleW * 0.5f;

        glBindTexture(GL_TEXTURE_2D, current.tex);
        drawQuad(left, top, bubbleW, bubbleH, 0.0f, 0.0f, 1.0f, 1.0f, alpha, fbW, fbH);

        if (tailTex != 0) {
            const float tailWf = static_cast<float>(tailW) * s;
            const float tailHf = static_cast<float>(tailH) * s;
            const float radius = 16.0f * unit;
            float tailX = headPx.x - tailWf * 0.5f;
            tailX = std::clamp(tailX, left + radius * 0.5f - tailWf * 0.5f,
                               left + bubbleW - radius * 0.5f - tailWf * 0.5f);
            glBindTexture(GL_TEXTURE_2D, tailTex);
            // The texture ends in 10px of shadow; overlap the body edge by ~2px so the fill reads as one shape.
            drawQuad(tailX, bottom - (10.0f * s + 2.0f) * unit, tailWf, tailHf, 0.0f, 0.0f, 1.0f, 1.0f,
                     alpha, fbW, fbH);
        }
        (void)scale;
    }

    void draw(int fbW, int fbH, float scale, const glm::vec2& headPx) {
        if (!ready || fbW <= 0 || fbH <= 0) {
            return;
        }
        head = headPx;
        haveHead = true;
        const float unit = std::max(0.5f, scale * 0.5f);

        // Resolve particles that were emitted before any draw() (no head anchor
        // was known yet) against the anchor we have now.
        for (Particle& p : particles) {
            if (!p.placed) {
                p.px = headPx.x + p.ox;
                p.py = headPx.y + p.oy;
                p.placed = true;
            }
        }

        // Save the GL state we touch.
        GLint prevProgram = 0;
        GLint prevVao = 0;
        GLint prevActiveTex = 0;
        GLint prevTex = 0;
        GLint prevSrcRGB = GL_ONE;
        GLint prevDstRGB = GL_ZERO;
        GLint prevSrcA = GL_ONE;
        GLint prevDstA = GL_ZERO;
        GLint prevEqRGB = GL_FUNC_ADD;
        GLint prevEqA = GL_FUNC_ADD;
        GLboolean prevBlend = GL_FALSE;
        GLboolean prevDepth = GL_TRUE;
        GLboolean prevScissor = GL_FALSE;
        GLboolean prevCull = GL_FALSE;
        glGetIntegerv(GL_CURRENT_PROGRAM, &prevProgram);
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &prevVao);
        glGetIntegerv(GL_ACTIVE_TEXTURE, &prevActiveTex);
        glActiveTexture(GL_TEXTURE0);
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &prevTex);
        glGetBooleanv(GL_BLEND, &prevBlend);
        glGetBooleanv(GL_DEPTH_TEST, &prevDepth);
        glGetBooleanv(GL_SCISSOR_TEST, &prevScissor);
        glGetBooleanv(GL_CULL_FACE, &prevCull);
        glGetIntegerv(GL_BLEND_SRC_RGB, &prevSrcRGB);
        glGetIntegerv(GL_BLEND_DST_RGB, &prevDstRGB);
        glGetIntegerv(GL_BLEND_SRC_ALPHA, &prevSrcA);
        glGetIntegerv(GL_BLEND_DST_ALPHA, &prevDstA);
        glGetIntegerv(GL_BLEND_EQUATION_RGB, &prevEqRGB);
        glGetIntegerv(GL_BLEND_EQUATION_ALPHA, &prevEqA);

        if (!graveyard.empty()) {
            glDeleteTextures(static_cast<GLsizei>(graveyard.size()), graveyard.data());
            graveyard.clear();
        }
        if (tailTex == 0 || std::fabs(tailScale - scale) > 0.01f) {
            std::string ignored;
            buildTail(scale, &ignored);
        }
        if (hasCurrent && !current.text.empty() &&
            (current.tex == 0 || std::fabs(current.builtScale - scale) > 0.01f)) {
            std::string ignored;
            buildBubbleTexture(current, scale, &ignored);
        }

        glDisable(GL_DEPTH_TEST);
        glDisable(GL_CULL_FACE);
        glEnable(GL_BLEND);
        glBlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
        glBlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        glEnable(GL_SCISSOR_TEST);
        glScissor(0, 0, fbW, fbH);

        glUseProgram(program);
        glUniform1i(uTex, 0);
        glBindVertexArray(vao);

        // Particles first: the bubble body then covers anything behind it.
        drawParticles(fbW, fbH, unit);
        drawBubble(fbW, fbH, scale, unit, headPx);

        glBindVertexArray(prevVao);
        glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(prevTex));
        glActiveTexture(static_cast<GLenum>(prevActiveTex));
        glUseProgram(static_cast<GLuint>(prevProgram));
        glBlendEquationSeparate(static_cast<GLenum>(prevEqRGB), static_cast<GLenum>(prevEqA));
        glBlendFuncSeparate(static_cast<GLenum>(prevSrcRGB), static_cast<GLenum>(prevDstRGB),
                            static_cast<GLenum>(prevSrcA), static_cast<GLenum>(prevDstA));
        if (prevBlend == GL_TRUE) {
            glEnable(GL_BLEND);
        } else {
            glDisable(GL_BLEND);
        }
        if (prevDepth == GL_TRUE) {
            glEnable(GL_DEPTH_TEST);
        } else {
            glDisable(GL_DEPTH_TEST);
        }
        if (prevScissor == GL_TRUE) {
            glEnable(GL_SCISSOR_TEST);
        } else {
            glDisable(GL_SCISSOR_TEST);
        }
        if (prevCull == GL_TRUE) {
            glEnable(GL_CULL_FACE);
        } else {
            glDisable(GL_CULL_FACE);
        }
    }
};

Overlay::Overlay() : impl_(std::make_unique<Impl>()) {}

Overlay::~Overlay() { shutdown(); }

bool Overlay::init(std::string* error) {
    Impl& d = *impl_;
    if (d.ready) {
        return true;
    }
    if (!d.initGpu(error)) {
        return false;
    }
    std::string glyphError;
    if (!d.buildGlyphs(&glyphError)) {
        // Symbols may be missing on a minimal font setup: keep going, the
        // remaining glyphs still draw. Report it to the caller.
        if (error) {
            *error = glyphError;
        }
    }
    d.ready = true;
    return true;
}

void Overlay::shutdown() {
    Impl& d = *impl_;
    if (!d.ready) {
        // init() never succeeded, so nothing was created: never touch GL without
        // a context (e.g. when the object is destroyed after a failed init).
        d.particles.clear();
        d.queue.clear();
        d.hasCurrent = false;
        d.current = Bubble{};
        return;
    }
    for (GlyphTex& g : d.glyphs) {
        if (g.tex != 0) {
            glDeleteTextures(1, &g.tex);
            g.tex = 0;
        }
        g.w = 0;
        g.h = 0;
    }
    if (d.tailTex != 0) {
        glDeleteTextures(1, &d.tailTex);
        d.tailTex = 0;
    }
    d.tailScale = 0.0f;
    d.releaseBubble(d.current);
    for (Bubble& b : d.queue) {
        d.releaseBubble(b);
    }
    if (!d.graveyard.empty()) {
        glDeleteTextures(static_cast<GLsizei>(d.graveyard.size()), d.graveyard.data());
        d.graveyard.clear();
    }
    d.queue.clear();
    d.hasCurrent = false;
    d.particles.clear();
    if (d.vbo != 0) {
        glDeleteBuffers(1, &d.vbo);
        d.vbo = 0;
    }
    if (d.vao != 0) {
        glDeleteVertexArrays(1, &d.vao);
        d.vao = 0;
    }
    if (d.program != 0) {
        glDeleteProgram(d.program);
        d.program = 0;
    }
    d.ready = false;
}

void Overlay::say(const std::string& utf8, double nowSeconds, float holdSeconds) {
    Impl& d = *impl_;
    if (utf8.empty()) {
        return;
    }
    Bubble bubble;
    bubble.text = utf8;
    bubble.t0 = nowSeconds;
    bubble.hold = std::max(holdSeconds, 0.6f);

    if (!d.hasCurrent) {
        d.hasCurrent = true;
        d.current = std::move(bubble);
        return;
    }
    if (d.queue.size() < kMaxQueued) {
        d.queue.push_back(std::move(bubble));
        return;
    }
    // Queue full: the oldest waiting line gives way to the newest text. The
    // visible bubble always keeps at least its minimum hold.
    d.releaseBubble(d.queue.front());
    bubble.t0 = std::max(nowSeconds, d.current.t0 + static_cast<double>(kMinHold));
    d.queue.front() = std::move(bubble);
}

void Overlay::emit(OverlayGlyph glyph, double nowSeconds, int count) {
    Impl& d = *impl_;
    count = std::clamp(count, 1, 8);
    if (d.particles.size() >= kMaxParticles) {
        return;
    }
    const std::size_t room = kMaxParticles - d.particles.size();
    count = std::min<int>(count, static_cast<int>(room));

    for (int i = 0; i < count; ++i) {
        Particle p;
        p.t0 = nowSeconds;
        switch (glyph) {
        case OverlayGlyph::Note:
            p.glyph = (d.randf(0.0f, 1.0f) < 0.5f) ? kNoteCyan : kNoteGold;
            break;
        case OverlayGlyph::Heart:
            p.glyph = kHeart;
            break;
        case OverlayGlyph::Bang:
            p.glyph = kBang;
            break;
        case OverlayGlyph::Zzz:
            p.glyph = (d.randf(0.0f, 1.0f) < 0.6f) ? kZee : kZeeSmall;
            break;
        }
        p.ox = d.randf(-45.0f, 45.0f);
        p.oy = d.randf(-10.0f, 15.0f);
        p.vx = d.randf(-25.0f, 25.0f);
        p.vy = d.randf(-80.0f, -40.0f);
        p.swayAmp = d.randf(5.0f, 13.0f);
        p.swayFreq = d.randf(1.6f, 3.0f);
        p.swayPhase = d.randf(0.0f, 6.2831853f);
        p.life = d.randf(1.6f, 2.4f);
        p.size = d.randf(32.0f, 44.0f);
        p.placed = false;
        d.particles.push_back(p);
    }
}

void Overlay::show(const std::string& utf8, double nowSeconds, float holdSeconds) {
    clearBubbles();
    say(utf8, nowSeconds, holdSeconds);
}

void Overlay::clear() {
    clearBubbles();
    impl_->particles.clear();
}

void Overlay::clearBubbles() {
    Impl& d = *impl_;
    d.releaseBubble(d.current);
    for (Bubble& b : d.queue) {
        d.releaseBubble(b);
    }
    d.queue.clear();
    d.hasCurrent = false;
}

void Overlay::update(double nowSeconds) {
    Impl& d = *impl_;
    d.now = nowSeconds;

    if (d.hasCurrent) {
        const double hold = std::max<double>(d.current.hold, kMinHold);
        if (nowSeconds - d.current.t0 >= hold) {
            d.releaseBubble(d.current);
            d.hasCurrent = false;
            if (!d.queue.empty()) {
                d.current = std::move(d.queue.front());
                d.queue.erase(d.queue.begin());
                d.current.t0 = nowSeconds;
                d.hasCurrent = true;
            }
        }
    }

    d.particles.erase(
        std::remove_if(d.particles.begin(), d.particles.end(),
                       [nowSeconds](const Particle& p) {
                           return nowSeconds - p.t0 > static_cast<double>(p.life) + 0.35;
                       }),
        d.particles.end());
}

void Overlay::draw(int fbWidth, int fbHeight, float deviceScale, const glm::vec2& headPx) {
    Impl& d = *impl_;
    if (!d.ready) {
        return;
    }
    d.draw(fbWidth, fbHeight, deviceScale, headPx);
}

bool Overlay::bubbleActive() const {
    const Impl& d = *impl_;
    return d.hasCurrent || !d.queue.empty();
}

} // namespace cm
