// Visual harness for the model/renderer: shows a clip in a GTK window or writes
// a deterministic PNG of the cat rendered into an offscreen framebuffer.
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

#include "model.h"
#include "render.h"

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

namespace {

struct PreviewApp {
    std::string modelPath = "assets/cat.glb";
    std::string clipSpec = "0";
    std::string shotPath;
    int width = 600;
    int height = 800;
    float fixedTime = 0.0f;
    bool hasFixedTime = false;
    float yawDegrees = 0.0f;
    bool alpha = false;
    int fps = 60;
    bool shotMode = false;

    GtkWidget* window = nullptr;
    GtkWidget* area = nullptr;

    cm::Model model;
    cm::Renderer renderer;
    bool glReady = false;
    bool shotDone = false;
    bool paused = false;
    double animTime = 0.0;
    double lastTick = 0.0;
    int clipIndex = 0;

    GLuint fbo = 0;
    GLuint colorTex = 0;
    GLuint depthRb = 0;
};

void printUsage() {
    std::fprintf(stderr,
                 "usage: preview [options]\n"
                 "  --model <path>    glTF/GLB file (default assets/cat.glb)\n"
                 "  --size <WxH>      render size (default 600x800)\n"
                 "  --clip <index|name>  starting clip (default 0)\n"
                 "  --time <seconds>  freeze the pose at this clip time\n"
                 "  --yaw <degrees>   rotate the model around Y\n"
                 "  --alpha           transparent background\n"
                 "  --shot <path>     render one frame to PNG and exit\n"
                 "  --fps <n>         animation frame rate in window mode (default 60)\n"
                 "  keys: 1-4 clip, space pause, q/Esc quit\n");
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

// Pose the model at a clip time, then draw shadow + cat.
void drawScene(PreviewApp& app, bool transparent) {
    const cm::CameraSettings camera; // contract defaults
    const glm::mat4 modelMatrix =
        glm::rotate(glm::mat4(1.0f), glm::radians(app.yawDegrees), glm::vec3(0.0f, 1.0f, 0.0f));

    std::vector<cm::LocalTRS> locals;
    app.model.restPose(locals);
    float time = static_cast<float>(app.animTime);
    if (app.hasFixedTime) {
        time = app.fixedTime;
    }
    if (app.clipIndex >= 0 && app.clipIndex < app.model.clipCount()) {
        app.model.sampleClip(app.clipIndex, time, locals);
    }

    // App-side root motion policy: Hips translation X/Z belongs to the app, not
    // the clip (keeps the cat centered; jump height on Y is kept).
    const int hips = app.model.findNode("mixamorig:Hips");
    if (hips >= 0 && static_cast<std::size_t>(hips) < locals.size()) {
        const cm::LocalTRS& rest = app.model.node(hips).rest;
        locals[static_cast<std::size_t>(hips)].translation.x = rest.translation.x;
        locals[static_cast<std::size_t>(hips)].translation.z = rest.translation.z;
    }

    std::vector<glm::mat4> globals;
    app.model.computeGlobals(locals, globals);
    std::vector<glm::mat4> skin;
    app.model.computeSkinMatrices(globals, skin);

    app.renderer.beginFrame(transparent);
    app.renderer.drawShadow(glm::vec3(0.0f, 0.002f, 0.02f), 0.46f, 0.34f, camera, 0.55f);
    app.renderer.drawCat(skin, modelMatrix, camera);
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

bool ensureOffscreenTarget(PreviewApp& app, std::string* error) {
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

bool renderShot(PreviewApp& app) {
    std::string error;
    if (!ensureOffscreenTarget(app, &error)) {
        std::fprintf(stderr, "preview: %s\n", error.c_str());
        return false;
    }

    glBindFramebuffer(GL_FRAMEBUFFER, app.fbo);
    glReadBuffer(GL_COLOR_ATTACHMENT0);
    app.renderer.setViewport(app.width, app.height);
    drawScene(app, app.alpha);
    glFinish();

    std::vector<unsigned char> pixels;
    if (!app.renderer.readPixelsRGBA(pixels, app.width, app.height)) {
        std::fprintf(stderr, "preview: %s\n", app.renderer.lastError().c_str());
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        return false;
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);

    if (!writePng(app.shotPath, pixels, app.width, app.height, &error)) {
        std::fprintf(stderr, "preview: %s\n", error.c_str());
        return false;
    }

    GStatBuf fileInfo{};
    const long long fileBytes =
        (g_stat(app.shotPath.c_str(), &fileInfo) == 0)
            ? static_cast<long long>(fileInfo.st_size)
            : 0;
    std::printf("OK %s %dx%d %lld bytes\n", app.shotPath.c_str(), app.width, app.height,
                fileBytes);
    std::fflush(stdout);
    return true;
}

gboolean onWatchdog(gpointer data) {
    auto* app = static_cast<PreviewApp*>(data);
    std::fprintf(stderr, "preview: timed out before the first frame was rendered\n");
    if (app->window) {
        gtk_widget_destroy(app->window);
    }
    std::exit(3);
    return G_SOURCE_REMOVE;
}

gboolean onRender(GtkGLArea*, GdkGLContext*, gpointer data) {
    auto* app = static_cast<PreviewApp*>(data);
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
    auto* app = static_cast<PreviewApp*>(data);
    if (gtk_gl_area_get_error(area)) {
        std::fprintf(stderr, "preview: GL area realize error: %s\n",
                     gtk_gl_area_get_error(area)->message);
        std::exit(2);
    }
    gtk_gl_area_make_current(area);
    if (gtk_gl_area_get_error(area)) {
        std::fprintf(stderr, "preview: failed to make GL context current\n");
        std::exit(2);
    }

    std::string error;
    if (!app->renderer.init(&error)) {
        std::fprintf(stderr, "preview: renderer init failed: %s\n", error.c_str());
        std::exit(2);
    }
    std::fprintf(stderr, "%s\n", app->renderer.glInfo().c_str());
    if (!app->renderer.uploadModel(app->model, &error)) {
        std::fprintf(stderr, "preview: uploadModel failed: %s\n", error.c_str());
        std::exit(2);
    }
    app->model.releaseTextureData();
    std::fprintf(stderr, "%s\n", app->model.stats().c_str());

    app->glReady = true;
    if (app->shotMode) {
        // Rendering happens in the render signal, where GTK guarantees the context.
        gtk_widget_queue_draw(app->area);
    }
}

gboolean onKeyPress(GtkWidget*, GdkEventKey* event, gpointer data) {
    auto* app = static_cast<PreviewApp*>(data);
    const guint key = event->keyval;

    if (key == GDK_KEY_q || key == GDK_KEY_Escape) {
        gtk_main_quit();
        return TRUE;
    }
    if (key == GDK_KEY_space) {
        app->paused = !app->paused;
        return TRUE;
    }
    if (key >= GDK_KEY_1 && key <= GDK_KEY_4) {
        const int index = static_cast<int>(key - GDK_KEY_1);
        if (index < app->model.clipCount()) {
            app->clipIndex = index;
            app->animTime = 0.0;
            gtk_window_set_title(GTK_WINDOW(app->window),
                                 ("CatMascot preview - " +
                                  app->model.clip(index).name).c_str());
            gtk_widget_queue_draw(app->area);
        }
        return TRUE;
    }
    return FALSE;
}

gboolean onTick(gpointer data) {
    auto* app = static_cast<PreviewApp*>(data);
    const double now = g_get_monotonic_time() / 1.0e6;
    const double delta = std::clamp(now - app->lastTick, 0.0, 0.1);
    app->lastTick = now;
    if (!app->paused && !app->hasFixedTime) {
        app->animTime += delta;
    }
    if (app->area) {
        gtk_widget_queue_draw(app->area);
    }
    return G_SOURCE_CONTINUE;
}

gboolean onDelete(GtkWidget*, GdkEvent*, gpointer) {
    gtk_main_quit();
    return TRUE;
}

} // namespace

int main(int argc, char** argv) {
    PreviewApp app;

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        auto next = [&](const char* name) -> const char* {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "preview: %s needs a value\n", name);
                std::exit(2);
            }
            return argv[++i];
        };

        if (arg == "--model") {
            app.modelPath = next("--model");
        } else if (arg == "--size") {
            if (!parseSize(next("--size"), &app.width, &app.height)) {
                std::fprintf(stderr, "preview: --size expects WxH\n");
                return 2;
            }
        } else if (arg == "--clip") {
            app.clipSpec = next("--clip");
        } else if (arg == "--time") {
            if (!parseFloatArg(next("--time"), &app.fixedTime)) {
                std::fprintf(stderr, "preview: --time expects seconds\n");
                return 2;
            }
            app.hasFixedTime = true;
            app.animTime = app.fixedTime;
        } else if (arg == "--yaw") {
            if (!parseFloatArg(next("--yaw"), &app.yawDegrees)) {
                std::fprintf(stderr, "preview: --yaw expects degrees\n");
                return 2;
            }
        } else if (arg == "--alpha") {
            app.alpha = true;
        } else if (arg == "--shot") {
            app.shotPath = next("--shot");
            app.shotMode = true;
        } else if (arg == "--fps") {
            if (!parseIntArg(next("--fps"), &app.fps) || app.fps < 1 || app.fps > 240) {
                std::fprintf(stderr, "preview: --fps expects 1..240\n");
                return 2;
            }
        } else if (arg == "--help" || arg == "-h") {
            printUsage();
            return 0;
        } else {
            std::fprintf(stderr, "preview: unknown option '%s'\n", arg.c_str());
            printUsage();
            return 2;
        }
    }

    std::string error;
    if (!app.model.load(app.modelPath, &error)) {
        std::fprintf(stderr, "preview: failed to load model: %s\n", error.c_str());
        return 2;
    }

    int clipIndex = -1;
    if (!parseIntArg(app.clipSpec.c_str(), &clipIndex)) {
        clipIndex = app.model.findClip(app.clipSpec);
    }
    if (clipIndex < 0 || clipIndex >= app.model.clipCount()) {
        std::fprintf(stderr, "preview: unknown clip '%s'. Available:\n", app.clipSpec.c_str());
        for (int i = 0; i < app.model.clipCount(); ++i) {
            std::fprintf(stderr, "  %d: %s\n", i, app.model.clip(i).name.c_str());
        }
        return 2;
    }
    app.clipIndex = clipIndex;

    if (app.shotMode) {
        std::fprintf(stderr, "preview: shooting %s clip '%s' at t=%.3f, %dx%d%s\n",
                     app.shotPath.c_str(), app.model.clip(app.clipIndex).name.c_str(),
                     static_cast<double>(app.hasFixedTime ? app.fixedTime : 0.0),
                     app.width, app.height, app.alpha ? " (alpha)" : "");
    }

    gtk_init(&argc, &argv);

    app.window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(
        GTK_WINDOW(app.window),
        ("CatMascot preview - " + app.model.clip(app.clipIndex).name).c_str());
    gtk_window_set_default_size(GTK_WINDOW(app.window), app.width, app.height);

    app.area = gtk_gl_area_new();
    gtk_gl_area_set_required_version(GTK_GL_AREA(app.area), 3, 3);
    gtk_gl_area_set_has_alpha(GTK_GL_AREA(app.area), app.alpha);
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
        g_timeout_add(10000, onWatchdog, &app);
    } else {
        app.lastTick = g_get_monotonic_time() / 1.0e6;
        g_timeout_add(static_cast<guint>(1000 / std::max(1, app.fps)), onTick, &app);
    }

    gtk_main();

    if (app.shotMode && !app.shotDone) {
        std::fprintf(stderr, "preview: shot was not rendered\n");
        return 3;
    }
    return 0;
}
