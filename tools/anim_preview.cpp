// Animation harness: drives cm::Animator headlessly for a simulated number of
// seconds, then renders the resulting pose with the app camera into an
// offscreen RGBA8 framebuffer and writes a PNG (or shows a live window).
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include <epoxy/gl.h>
#include <gtk/gtk.h>
#include <glib/gstdio.h>

#include <glm/gtc/matrix_transform.hpp>

#include "anim.h"
#include "model.h"
#include "render.h"

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

namespace {

struct Harness {
    std::string modelPath = "assets/cat.glb";
    std::string mode = "sit";
    std::string shotPath;
    int width = 360;
    int height = 620;
    double duration = 3.0;
    float typingSpeed = 8.0f;
    bool alpha = false;
    int fps = 60;
    bool shotMode = false;

    cm::Model model;
    cm::Renderer renderer;
    cm::Animator animator;

    GtkWidget* window = nullptr;
    GtkWidget* area = nullptr;
    bool glReady = false;
    bool shotDone = false;

    GLuint fbo = 0;
    GLuint colorTex = 0;
    GLuint depthRb = 0;

    // live mode
    double lastTick = 0.0;
    double liveTime = 0.0;
    double nextCommand = 0.0;
    bool commandIssued = false;
};

void printUsage() {
    std::fprintf(stderr,
                 "usage: anim_preview [options]\n"
                 "  --model <path>     glTF/GLB file (default assets/cat.glb)\n"
                 "  --size <WxH>       render size (default 360x620)\n"
                 "  --mode <name>      sit|typing|dance|sing|sleep|walk|run|jump|wave "
                 "(default sit)\n"
                 "  --time <seconds>   simulated seconds before the shot (default 3)\n"
                 "  --speed <keys/s>   typing speed for --mode typing (default 8)\n"
                 "  --alpha            transparent background\n"
                 "  --shot <path>      render one frame to PNG and exit\n"
                 "  --fps <n>          live window frame rate (default 60)\n");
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

bool parseFloatArg(const char* text, float* out) {
    char* end = nullptr;
    const float value = std::strtof(text, &end);
    if (!end || end == text || *end != '\0' || !std::isfinite(value)) {
        return false;
    }
    *out = value;
    return true;
}

bool parseDoubleArg(const char* text, double* out) {
    char* end = nullptr;
    const double value = std::strtod(text, &end);
    if (!end || end == text || *end != '\0' || !std::isfinite(value)) {
        return false;
    }
    *out = value;
    return true;
}

bool parseIntArg(const char* text, int* out) {
    char* end = nullptr;
    const long value = std::strtol(text, &end, 10);
    if (!end || end == text || *end != '\0') {
        return false;
    }
    *out = static_cast<int>(value);
    return true;
}

std::string dirName(const std::string& path) {
    const std::size_t slash = path.find_last_of('/');
    if (slash == std::string::npos) {
        return std::string();
    }
    return path.substr(0, slash);
}

bool isValidMode(const std::string& mode) {
    return mode == "sit" || mode == "typing" || mode == "dance" || mode == "sing" ||
           mode == "sleep" || mode == "walk" || mode == "run" || mode == "jump" ||
           mode == "wave";
}

// Inputs derived from the selected mode, as the brief describes.
cm::AnimInputs makeInputs(const std::string& mode, double now, double dt, float typingSpeed) {
    cm::AnimInputs in;
    in.now = now;
    in.dt = static_cast<float>(dt);
    in.typing = mode == "typing";
    in.typingSpeed = in.typing ? std::max(4.0f, typingSpeed) : 0.0f;
    in.music = mode == "dance" || mode == "sing";
    in.level = 0.6f;
    in.bpm = 120.0f;
    const double beatPhase = std::fmod(now, 0.5);
    in.beatPulse = static_cast<float>(std::exp(-8.0 * beatPhase));
    in.pointerValid = true;
    in.pointerNdc = glm::vec2(0.0f, 0.0f);
    in.worldHalfWidth = 0.70f;
    return in;
}

void issueModeCommand(cm::Animator& animator, const std::string& mode, double now) {
    using cm::AnimCommand;
    if (mode == "dance") {
        animator.command(AnimCommand::Dance, now);
    } else if (mode == "sing") {
        animator.command(AnimCommand::Sing, now);
    } else if (mode == "sleep") {
        animator.command(AnimCommand::Sleep, now);
    } else if (mode == "walk") {
        animator.command(AnimCommand::Walk, now);
    } else if (mode == "run") {
        animator.command(AnimCommand::Run, now);
    } else if (mode == "jump") {
        animator.command(AnimCommand::Jump, now);
    } else if (mode == "wave") {
        animator.command(AnimCommand::Wave, now);
    }
}

// Steps the animator at 60 Hz from 0 to `seconds`. Walk/run/wave re-arm so the
// captured frame always shows the performance rather than the recovery.
void simulate(cm::Animator& animator, const std::string& mode, double seconds,
              float typingSpeed) {
    const double dt = 1.0 / 60.0;
    const int steps = static_cast<int>(seconds / dt + 0.5);
    double lastArm = -10.0;
    for (int i = 0; i <= steps; ++i) {
        const double t = static_cast<double>(i) * dt;
        if (i == 0) {
            issueModeCommand(animator, mode, t);
        } else if (mode == "walk" && t > 0.3 && animator.mode() != cm::MascotMode::Walk) {
            animator.command(cm::AnimCommand::Walk, t);
        } else if (mode == "run" && t > 0.3 && animator.mode() != cm::MascotMode::Run) {
            animator.command(cm::AnimCommand::Run, t);
        } else if (mode == "wave" && t - lastArm > 1.9) {
            animator.command(cm::AnimCommand::Wave, t);
            lastArm = t;
        }
        animator.update(makeInputs(mode, t, dt, typingSpeed));
    }
}

bool allFinite(const std::vector<glm::mat4>& matrices) {
    if (matrices.empty()) {
        return false;
    }
    for (const glm::mat4& m : matrices) {
        for (int c = 0; c < 4; ++c) {
            for (int r = 0; r < 4; ++r) {
                if (!std::isfinite(m[c][r])) {
                    return false;
                }
            }
        }
    }
    return true;
}

bool writePng(const std::string& path, const std::vector<unsigned char>& pixels, int width,
              int height, std::string* error) {
    const std::string dir = dirName(path);
    if (!dir.empty()) {
        g_mkdir_with_parents(dir.c_str(), 0755);
    }
    if (!stbi_write_png(path.c_str(), width, height, 4, pixels.data(), width * 4)) {
        if (error) {
            *error = "stbi_write_png failed for " + path;
        }
        return false;
    }
    return true;
}

// App camera: the cat is bottom-anchored with bubble headroom above the head.
cm::CameraSettings appCamera() {
    cm::CameraSettings camera;
    camera.eye = glm::vec3(0.0f, 1.27f, 4.2f);
    camera.target = glm::vec3(0.0f, 1.12f, 0.0f);
    camera.fovYDegrees = 32.0f;
    return camera;
}

void drawScene(Harness& app, bool transparent) {
    const cm::CameraSettings camera = appCamera();
    const float modelX = app.animator.modelX();
    app.renderer.beginFrame(transparent);
    app.renderer.drawShadow(glm::vec3(modelX, 0.002f, 0.02f), 0.46f, 0.34f, camera, 0.35f);
    app.renderer.drawCat(app.animator.skinMatrices(), app.animator.modelMatrix(), camera);
}

bool ensureOffscreenTarget(Harness& app, std::string* error) {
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
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                           app.colorTex, 0);

    glGenRenderbuffers(1, &app.depthRb);
    glBindRenderbuffer(GL_RENDERBUFFER, app.depthRb);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, app.width, app.height);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER,
                              app.depthRb);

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

bool renderShot(Harness& app, bool skinFinite) {
    std::string error;
    if (!ensureOffscreenTarget(app, &error)) {
        std::fprintf(stderr, "anim_preview: %s\n", error.c_str());
        return false;
    }
    glBindFramebuffer(GL_FRAMEBUFFER, app.fbo);
    glReadBuffer(GL_COLOR_ATTACHMENT0);
    app.renderer.setViewport(app.width, app.height);
    drawScene(app, app.alpha);
    glFinish();

    std::vector<unsigned char> pixels;
    if (!app.renderer.readPixelsRGBA(pixels, app.width, app.height)) {
        std::fprintf(stderr, "anim_preview: %s\n", app.renderer.lastError().c_str());
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        return false;
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);

    if (!writePng(app.shotPath, pixels, app.width, app.height, &error)) {
        std::fprintf(stderr, "anim_preview: %s\n", error.c_str());
        return false;
    }

    GStatBuf fileInfo{};
    const long long fileBytes = (g_stat(app.shotPath.c_str(), &fileInfo) == 0)
                                    ? static_cast<long long>(fileInfo.st_size)
                                    : 0;
    std::printf("OK %s %dx%d %lld bytes mode=%s skin_finite=%s\n", app.shotPath.c_str(),
                app.width, app.height, fileBytes, app.mode.c_str(),
                skinFinite ? "yes" : "no");
    std::fflush(stdout);
    return true;
}

gboolean onWatchdog(gpointer data) {
    auto* app = static_cast<Harness*>(data);
    std::fprintf(stderr, "anim_preview: timed out before the frame was rendered\n");
    if (app->window) {
        gtk_widget_destroy(app->window);
    }
    std::exit(3);
    return G_SOURCE_REMOVE;
}

gboolean onRender(GtkGLArea*, GdkGLContext*, gpointer data) {
    auto* app = static_cast<Harness*>(data);
    if (!app->glReady) {
        return TRUE;
    }
    if (app->shotMode) {
        if (!app->shotDone) {
            const bool ok = renderShot(*app, allFinite(app->animator.skinMatrices()));
            app->shotDone = true;
            if (!ok) {
                std::exit(2);
            }
            gtk_main_quit();
        }
        return TRUE;
    }
    const int width = gtk_widget_get_allocated_width(app->area);
    const int height = gtk_widget_get_allocated_height(app->area);
    if (width <= 0 || height <= 0) {
        return TRUE;
    }
    app->renderer.setViewport(width, height);
    drawScene(*app, app->alpha);
    return TRUE;
}

void onRealize(GtkGLArea* area, gpointer data) {
    auto* app = static_cast<Harness*>(data);
    if (gtk_gl_area_get_error(area)) {
        std::fprintf(stderr, "anim_preview: GL area realize error: %s\n",
                     gtk_gl_area_get_error(area)->message);
        std::exit(2);
    }
    gtk_gl_area_make_current(area);
    if (gtk_gl_area_get_error(area)) {
        std::fprintf(stderr, "anim_preview: failed to make GL context current\n");
        std::exit(2);
    }
    std::string error;
    if (!app->renderer.init(&error)) {
        std::fprintf(stderr, "anim_preview: renderer init failed: %s\n", error.c_str());
        std::exit(2);
    }
    std::printf("gl: %s\n", app->renderer.glInfo().c_str());
    if (!app->renderer.uploadModel(app->model, &error)) {
        std::fprintf(stderr, "anim_preview: uploadModel failed: %s\n", error.c_str());
        std::exit(2);
    }
    app->model.releaseTextureData();
    app->glReady = true;
    if (app->shotMode) {
        gtk_widget_queue_draw(app->area);
    }
}

gboolean onTick(gpointer data) {
    auto* app = static_cast<Harness*>(data);
    const double now = g_get_monotonic_time() / 1.0e6;
    double delta = now - app->lastTick;
    app->lastTick = now;
    if (delta > 0.1) {
        delta = 0.1;
    }
    if (!app->commandIssued) {
        app->commandIssued = true;
        issueModeCommand(app->animator, app->mode, 0.0);
    }
    app->liveTime += delta;
    app->animator.update(makeInputs(app->mode, app->liveTime, delta, app->typingSpeed));
    if (app->area) {
        gtk_widget_queue_draw(app->area);
    }
    return G_SOURCE_CONTINUE;
}

gboolean onKeyPress(GtkWidget*, GdkEventKey* event, gpointer) {
    if (event->keyval == GDK_KEY_q || event->keyval == GDK_KEY_Escape) {
        gtk_main_quit();
        return TRUE;
    }
    return FALSE;
}

gboolean onDelete(GtkWidget*, GdkEvent*, gpointer) {
    gtk_main_quit();
    return TRUE;
}

} // namespace

int main(int argc, char** argv) {
    Harness app;

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        auto next = [&](const char* name) -> const char* {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "anim_preview: %s needs a value\n", name);
                std::exit(2);
            }
            return argv[++i];
        };
        if (arg == "--model") {
            app.modelPath = next("--model");
        } else if (arg == "--mode") {
            app.mode = next("--mode");
        } else if (arg == "--size") {
            if (!parseSize(next("--size"), &app.width, &app.height)) {
                std::fprintf(stderr, "anim_preview: --size expects WxH\n");
                return 2;
            }
        } else if (arg == "--time") {
            if (!parseDoubleArg(next("--time"), &app.duration)) {
                std::fprintf(stderr, "anim_preview: --time expects seconds\n");
                return 2;
            }
        } else if (arg == "--speed") {
            if (!parseFloatArg(next("--speed"), &app.typingSpeed)) {
                std::fprintf(stderr, "anim_preview: --speed expects keys/s\n");
                return 2;
            }
        } else if (arg == "--alpha") {
            app.alpha = true;
        } else if (arg == "--shot") {
            app.shotPath = next("--shot");
            app.shotMode = true;
        } else if (arg == "--fps") {
            if (!parseIntArg(next("--fps"), &app.fps) || app.fps < 1 || app.fps > 240) {
                std::fprintf(stderr, "anim_preview: --fps expects 1..240\n");
                return 2;
            }
        } else if (arg == "--help" || arg == "-h") {
            printUsage();
            return 0;
        } else {
            std::fprintf(stderr, "anim_preview: unknown option '%s'\n", arg.c_str());
            printUsage();
            return 2;
        }
    }

    if (!isValidMode(app.mode)) {
        std::fprintf(stderr, "anim_preview: unknown mode '%s'\n", app.mode.c_str());
        printUsage();
        return 2;
    }

    std::string error;
    if (!app.model.load(app.modelPath, &error)) {
        std::fprintf(stderr, "anim_preview: model load failed: %s\n", error.c_str());
        return 2;
    }
    if (!app.animator.init(app.model, &error)) {
        std::fprintf(stderr, "anim_preview: animator init failed: %s\n", error.c_str());
        return 2;
    }

    simulate(app.animator, app.mode, app.duration, app.typingSpeed);
    const bool skinFinite = allFinite(app.animator.skinMatrices());
    std::printf("state: %s\n", app.animator.debugState().c_str());
    std::printf("head: (%.3f %.3f %.3f) modelX=%.3f\n", app.animator.headWorld().x,
                app.animator.headWorld().y, app.animator.headWorld().z,
                static_cast<double>(app.animator.modelX()));

    gtk_init(&argc, &argv);

    app.window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(app.window),
                         ("CatMascot anim - " + app.mode).c_str());
    gtk_window_set_default_size(GTK_WINDOW(app.window), app.width, app.height);

    app.area = gtk_gl_area_new();
    gtk_gl_area_set_required_version(GTK_GL_AREA(app.area), 3, 3);
    gtk_gl_area_set_has_alpha(GTK_GL_AREA(app.area), app.alpha ? TRUE : FALSE);
    gtk_gl_area_set_has_depth_buffer(GTK_GL_AREA(app.area), TRUE);
    gtk_gl_area_set_auto_render(GTK_GL_AREA(app.area), FALSE);
    gtk_widget_set_size_request(app.area, app.width, app.height);
    gtk_widget_set_can_focus(app.area, TRUE);
    gtk_container_add(GTK_CONTAINER(app.window), app.area);

    g_signal_connect(app.area, "realize", G_CALLBACK(onRealize), &app);
    g_signal_connect(app.area, "render", G_CALLBACK(onRender), &app);
    g_signal_connect(app.window, "key-press-event", G_CALLBACK(onKeyPress), &app);
    g_signal_connect(app.window, "delete-event", G_CALLBACK(onDelete), &app);
    g_signal_connect(app.window, "destroy", G_CALLBACK(gtk_main_quit), nullptr);

    gtk_widget_show_all(app.window);
    gtk_widget_grab_focus(app.area);

    if (app.shotMode) {
        g_timeout_add(15000, onWatchdog, &app);
    } else {
        app.lastTick = g_get_monotonic_time() / 1.0e6;
        g_timeout_add(static_cast<guint>(1000 / std::max(1, app.fps)), onTick, &app);
    }

    gtk_main();

    if (app.shotMode && !app.shotDone) {
        std::fprintf(stderr, "anim_preview: shot was not rendered\n");
        return 3;
    }

    // Cost + finiteness of one update (measured after the shot is safe).
    const int benchSteps = 200;
    const double benchStart = g_get_monotonic_time() / 1.0e6;
    const double base = app.shotMode ? app.duration : app.liveTime;
    for (int i = 0; i < benchSteps; ++i) {
        app.animator.update(makeInputs(app.mode, base + (i + 1) / 60.0, 1.0 / 60.0,
                                       app.typingSpeed));
    }
    const double benchMs = (g_get_monotonic_time() / 1.0e6 - benchStart) * 1000.0 /
                           static_cast<double>(benchSteps);
    const bool benchFinite = allFinite(app.animator.skinMatrices());
    std::printf("checks: skin_finite=%s update_avg_ms=%.3f (limit 2.0) bench_finite=%s\n",
                skinFinite ? "yes" : "no", benchMs, benchFinite ? "yes" : "no");
    std::fflush(stdout);
    return (skinFinite && benchFinite && benchMs < 2.0) ? 0 : 1;
}
