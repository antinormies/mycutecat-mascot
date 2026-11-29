// Visual harness for the 2D overlay: renders speech bubbles and glyph particles
// into an offscreen RGBA framebuffer and writes a PNG (transparent background,
// nothing else drawn) so the bubble can be inspected on its own.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include <epoxy/gl.h>
#include <glib/gstdio.h>
#include <gtk/gtk.h>

#include "overlay.h"

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

namespace {

struct OverlayApp {
    int width = 360;
    int height = 620;
    float deviceScale = 2.0f;
    std::string text = "mrrp! hiya";
    bool glyphs = false;
    double time = 1.2;
    bool hasTime = false;
    bool alpha = false;
    std::string shotPath;
    bool shotMode = false;

    GtkWidget* window = nullptr;
    GtkWidget* area = nullptr;

    cm::Overlay overlay;
    bool glReady = false;
    bool shotDone = false;

    GLuint fbo = 0;
    GLuint colorTex = 0;
};

void printUsage() {
    std::fprintf(stderr,
                 "usage: overlay_test [options]\n"
                 "  --size <WxH>       framebuffer size in physical px (default 360x620)\n"
                 "  --text <string>    bubble text (default \"mrrp! hiya\")\n"
                 "  --glyphs           also emit 4 notes + 2 hearts at t0+0.2\n"
                 "  --time <seconds>   simulated time of the shot (default 1.2)\n"
                 "  --alpha            transparent background (default; kept for parity)\n"
                 "  --shot <path>      render one frame to PNG and exit\n");
}

bool parseSize(const char* text, int* width, int* height) {
    int w = 0;
    int h = 0;
    if (std::sscanf(text, "%dx%d", &w, &h) != 2 || w <= 0 || h <= 0) {
        return false;
    }
    *width = w;
    *height = h;
    return true;
}

bool parseDouble(const char* text, double* out) {
    char* end = nullptr;
    const double value = std::strtod(text, &end);
    if (!end || end == text || *end != '\0' || !std::isfinite(value)) {
        return false;
    }
    *out = value;
    return true;
}

std::string dirName(const std::string& path) {
    const std::size_t slash = path.find_last_of('/');
    if (slash == std::string::npos) {
        return std::string();
    }
    return path.substr(0, slash);
}

bool ensureTarget(OverlayApp& app, std::string* error) {
    if (app.fbo != 0) {
        return true;
    }
    glGenFramebuffers(1, &app.fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, app.fbo);
    glGenTextures(1, &app.colorTex);
    glBindTexture(GL_TEXTURE_2D, app.colorTex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, app.width, app.height, 0, GL_RGBA,
                 GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                           app.colorTex, 0);
    const GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    if (status != GL_FRAMEBUFFER_COMPLETE) {
        if (error) {
            *error = "offscreen framebuffer incomplete: 0x" + std::to_string(status);
        }
        return false;
    }
    return true;
}

// The overlay writes premultiplied alpha; PNG consumers expect straight alpha.
void unpremultiply(std::vector<unsigned char>& pixels) {
    for (std::size_t i = 0; i + 3 < pixels.size(); i += 4) {
        const unsigned a = pixels[i + 3];
        if (a == 0) {
            pixels[i] = 0;
            pixels[i + 1] = 0;
            pixels[i + 2] = 0;
        } else if (a != 255) {
            for (int c = 0; c < 3; ++c) {
                const unsigned v = (pixels[i + c] * 255u + a / 2u) / a;
                pixels[i + c] = static_cast<unsigned char>(std::min(255u, v));
            }
        }
    }
}

bool writePng(const std::string& path, const std::vector<unsigned char>& pixels, int width,
              int height, std::string* error) {
    const std::string dir = dirName(path);
    if (!dir.empty()) {
        g_mkdir_with_parents(dir.c_str(), 0755);
    }
    const int stride = width * 4;
    if (!stbi_write_png(path.c_str(), width, height, 4, pixels.data(), stride)) {
        if (error) {
            *error = "stbi_write_png failed for " + path;
        }
        return false;
    }
    return true;
}

bool renderShot(OverlayApp& app) {
    std::string error;
    if (!ensureTarget(app, &error)) {
        std::fprintf(stderr, "overlay_test: %s\n", error.c_str());
        return false;
    }

    const glm::vec2 head(app.width * 0.5f, app.height * 0.76f);

    glBindFramebuffer(GL_FRAMEBUFFER, app.fbo);
    glReadBuffer(GL_COLOR_ATTACHMENT0);
    glViewport(0, 0, app.width, app.height);
    glDisable(GL_SCISSOR_TEST);
    glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    glClear(GL_COLOR_BUFFER_BIT);

    // Scripted content, deterministic in simulated time.
    app.overlay.clear();
    app.overlay.say(app.text, 0.0, 4.0);
    if (app.glyphs) {
        app.overlay.emit(cm::OverlayGlyph::Note, 0.2, 4);
        app.overlay.emit(cm::OverlayGlyph::Heart, 0.2, 2);
    }
    app.overlay.update(app.time);

    // Draw cost: clear-only baseline, then overlay-only (no clear in the loop so
    // the number is the overlay's own cost), averaged after a warm-up frame.
    constexpr int kIterations = 200;
    glClear(GL_COLOR_BUFFER_BIT);
    app.overlay.draw(app.width, app.height, app.deviceScale, head);
    glFinish();

    gint64 start = g_get_monotonic_time();
    for (int i = 0; i < kIterations; ++i) {
        glClear(GL_COLOR_BUFFER_BIT);
    }
    glFinish();
    const double clearMs =
        static_cast<double>(g_get_monotonic_time() - start) / 1000.0 / kIterations;

    start = g_get_monotonic_time();
    for (int i = 0; i < kIterations; ++i) {
        app.overlay.draw(app.width, app.height, app.deviceScale, head);
    }
    glFinish();
    const double perFrameMs =
        static_cast<double>(g_get_monotonic_time() - start) / 1000.0 / kIterations;

    glClear(GL_COLOR_BUFFER_BIT);
    app.overlay.draw(app.width, app.height, app.deviceScale, head);
    glFinish();

    std::vector<unsigned char> pixels(static_cast<std::size_t>(app.width) *
                                      static_cast<std::size_t>(app.height) * 4u);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, app.width, app.height, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
    glBindFramebuffer(GL_FRAMEBUFFER, 0);

    const GLenum glError = glGetError();
    if (glError != GL_NO_ERROR) {
        std::fprintf(stderr, "overlay_test: GL error 0x%04x\n", glError);
    }

    // GL rows are bottom-up; PNG is top-down.
    std::vector<unsigned char> flipped(pixels.size());
    const std::size_t rowBytes = static_cast<std::size_t>(app.width) * 4u;
    for (int y = 0; y < app.height; ++y) {
        const std::size_t src = static_cast<std::size_t>(app.height - 1 - y) * rowBytes;
        const std::size_t dst = static_cast<std::size_t>(y) * rowBytes;
        std::copy(pixels.begin() + static_cast<std::ptrdiff_t>(src),
                  pixels.begin() + static_cast<std::ptrdiff_t>(src + rowBytes),
                  flipped.begin() + static_cast<std::ptrdiff_t>(dst));
    }
    unpremultiply(flipped);

    if (!writePng(app.shotPath, flipped, app.width, app.height, &error)) {
        std::fprintf(stderr, "overlay_test: %s\n", error.c_str());
        return false;
    }

    GStatBuf info{};
    const long long bytes = (g_stat(app.shotPath.c_str(), &info) == 0)
                                ? static_cast<long long>(info.st_size)
                                : 0;
    std::printf("OK %s %dx%d %lld bytes\n", app.shotPath.c_str(), app.width, app.height,
                bytes);
    std::printf("draw: %.3f ms/frame (avg of %d, scale %.2f, head %.0f,%.0f), clear %.3f ms\n",
                perFrameMs, kIterations, static_cast<double>(app.deviceScale),
                static_cast<double>(head.x), static_cast<double>(head.y), clearMs);
    std::fflush(stdout);
    return true;
}

gboolean onWatchdog(gpointer data) {
    auto* app = static_cast<OverlayApp*>(data);
    std::fprintf(stderr, "overlay_test: timed out before the first frame was rendered\n");
    if (app->window) {
        gtk_widget_destroy(app->window);
    }
    std::exit(3);
    return G_SOURCE_REMOVE;
}

gboolean onRender(GtkGLArea*, GdkGLContext*, gpointer data) {
    auto* app = static_cast<OverlayApp*>(data);
    if (!app->glReady) {
        return TRUE;
    }
    if (app->shotMode) {
        if (!app->shotDone) {
            const bool ok = renderShot(*app);
            app->shotDone = true;
            if (!ok) {
                std::exit(2);
            }
            // Tear down with the context current, then quit.
            gtk_gl_area_make_current(GTK_GL_AREA(app->area));
            app->overlay.shutdown();
            app->overlay.shutdown(); // must be safe when already shut down
            gtk_main_quit();
        }
        return TRUE;
    }

    const int width = gtk_widget_get_allocated_width(app->area);
    const int height = gtk_widget_get_allocated_height(app->area);
    if (width > 0 && height > 0) {
        glViewport(0, 0, width, height);
        glClearColor(0.16f, 0.17f, 0.20f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        app->overlay.draw(width, height, app->deviceScale,
                          glm::vec2(width * 0.5f, height * 0.76f));
    }
    return TRUE;
}

void onRealize(GtkGLArea* area, gpointer data) {
    auto* app = static_cast<OverlayApp*>(data);
    if (gtk_gl_area_get_error(area)) {
        std::fprintf(stderr, "overlay_test: GL area realize error: %s\n",
                     gtk_gl_area_get_error(area)->message);
        std::exit(2);
    }
    gtk_gl_area_make_current(area);
    if (gtk_gl_area_get_error(area)) {
        std::fprintf(stderr, "overlay_test: failed to make GL context current\n");
        std::exit(2);
    }
    std::fprintf(stderr, "GL %s | %s\n",
                 reinterpret_cast<const char*>(glGetString(GL_VERSION)),
                 reinterpret_cast<const char*>(glGetString(GL_RENDERER)));

    std::string error;
    if (!app->overlay.init(&error)) {
        std::fprintf(stderr, "overlay_test: overlay init failed: %s\n", error.c_str());
        std::exit(2);
    }
    if (!error.empty()) {
        std::fprintf(stderr, "overlay_test: overlay init warning: %s\n", error.c_str());
    }
    app->glReady = true;
    if (app->shotMode) {
        gtk_widget_queue_draw(app->area);
    }
}

gboolean onDelete(GtkWidget*, GdkEvent*, gpointer) {
    gtk_main_quit();
    return TRUE;
}

} // namespace

int main(int argc, char** argv) {
    OverlayApp app;

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        auto next = [&](const char* name) -> const char* {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "overlay_test: %s needs a value\n", name);
                std::exit(2);
            }
            return argv[++i];
        };
        if (arg == "--size") {
            if (!parseSize(next("--size"), &app.width, &app.height)) {
                std::fprintf(stderr, "overlay_test: --size expects WxH\n");
                return 2;
            }
        } else if (arg == "--text") {
            app.text = next("--text");
        } else if (arg == "--glyphs") {
            app.glyphs = true;
        } else if (arg == "--time") {
            if (!parseDouble(next("--time"), &app.time) || app.time < 0.0) {
                std::fprintf(stderr, "overlay_test: --time expects seconds\n");
                return 2;
            }
            app.hasTime = true;
        } else if (arg == "--alpha") {
            app.alpha = true;
        } else if (arg == "--shot") {
            app.shotPath = next("--shot");
            app.shotMode = true;
        } else if (arg == "--help" || arg == "-h") {
            printUsage();
            return 0;
        } else {
            std::fprintf(stderr, "overlay_test: unknown option '%s'\n", arg.c_str());
            printUsage();
            return 2;
        }
    }

    if (!app.hasTime) {
        app.time = app.glyphs ? 0.8 : 1.2;
    }

    gtk_init(&argc, &argv);

    app.window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(app.window), "CatMascot overlay test");
    gtk_window_set_default_size(GTK_WINDOW(app.window), app.width, app.height);
    gtk_window_set_resizable(GTK_WINDOW(app.window), FALSE);

    app.area = gtk_gl_area_new();
    gtk_gl_area_set_required_version(GTK_GL_AREA(app.area), 3, 3);
    gtk_gl_area_set_has_alpha(GTK_GL_AREA(app.area), TRUE);
    gtk_gl_area_set_has_depth_buffer(GTK_GL_AREA(app.area), FALSE);
    gtk_gl_area_set_auto_render(GTK_GL_AREA(app.area), FALSE);
    gtk_widget_set_size_request(app.area, app.width, app.height);
    gtk_container_add(GTK_CONTAINER(app.window), app.area);

    g_signal_connect(app.area, "realize", G_CALLBACK(onRealize), &app);
    g_signal_connect(app.area, "render", G_CALLBACK(onRender), &app);
    g_signal_connect(app.window, "delete-event", G_CALLBACK(onDelete), &app);
    g_signal_connect(app.window, "destroy", G_CALLBACK(gtk_main_quit), nullptr);

    gtk_widget_show_all(app.window);

    if (app.shotMode) {
        std::fprintf(stderr, "overlay_test: shooting %s text=\"%s\" t=%.3f %dx%d%s\n",
                     app.shotPath.c_str(), app.text.c_str(), app.time, app.width,
                     app.height, app.glyphs ? " +glyphs" : "");
        g_timeout_add(10000, onWatchdog, &app);
    }

    gtk_main();
    return (app.shotMode && !app.shotDone) ? 3 : 0;
}
