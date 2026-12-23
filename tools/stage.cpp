// Headless stage: plays a scripted scene through the real animator, renderer
// and bubble overlay, saves frames as PNG and measures motion quality.
//
//   stage --model cat.glb --script "act wave; shot a.png; wait 1; shot b.png"
//
// Script commands, separated by ';':
//   act NAME | emotion NAME | look WHERE | attention none|listening|thinking|talking
//   say TEXT | speak SECONDS TEXT | music BPM LEVEL BASS | nomusic | typing 0|1
//   pet 0|1 | hold 0|1 | walk DIR | mouse X Y | nomouse | wait SECONDS | shot FILE
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <sstream>
#include <string>
#include <vector>

#include <epoxy/egl.h>
#include <epoxy/gl.h>

#include "anim.h"
#include "overlay.h"
#include "view.h"

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

namespace {

bool createContext(int width, int height) {
    EGLDisplay display = eglGetPlatformDisplayEXT(EGL_PLATFORM_SURFACELESS_MESA,
                                                  EGL_DEFAULT_DISPLAY, nullptr);
    if (!eglInitialize(display, nullptr, nullptr) || !eglBindAPI(EGL_OPENGL_API)) return false;
    const EGLint configAttribs[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE,
                                    EGL_OPENGL_BIT, EGL_NONE};
    EGLConfig config = nullptr;
    EGLint count = 0;
    if (!eglChooseConfig(display, configAttribs, &config, 1, &count) || count < 1) return false;
    const EGLint contextAttribs[] = {EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 3,
                                     EGL_CONTEXT_OPENGL_PROFILE_MASK,
                                     EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT, EGL_NONE};
    EGLContext context = eglCreateContext(display, config, EGL_NO_CONTEXT, contextAttribs);
    if (!eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context)) return false;

    GLuint framebuffer = 0;
    GLuint colour = 0;
    GLuint depth = 0;
    glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glGenRenderbuffers(1, &colour);
    glBindRenderbuffer(GL_RENDERBUFFER, colour);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, width, height);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, colour);
    glGenRenderbuffers(1, &depth);
    glBindRenderbuffer(GL_RENDERBUFFER, depth);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, width, height);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, depth);
    return glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
}

// Fast joint rotation between two frames is what the eye reads as a glitch.
float biggestTurn(const std::vector<glm::mat4>& a, const std::vector<glm::mat4>& b, int* joint) {
    float worst = 0.0f;
    for (std::size_t i = 0; i < a.size() && i < b.size(); ++i) {
        const glm::mat3 delta = glm::transpose(glm::mat3(a[i])) * glm::mat3(b[i]);
        const float cosine = (delta[0][0] + delta[1][1] + delta[2][2] - 1.0f) * 0.5f;
        const float angle = glm::degrees(std::acos(glm::clamp(cosine, -1.0f, 1.0f)));
        if (angle > worst) {
            worst = angle;
            *joint = static_cast<int>(i);
        }
    }
    return worst;
}

} // namespace

int main(int argc, char** argv) {
    std::string modelPath = "assets/cat.glb";
    std::string script;
    float zoom = 1.25f;
    bool dark = false;
    for (int i = 1; i + 1 < argc; i += 2) {
        const std::string option = argv[i];
        if (option == "--model") modelPath = argv[i + 1];
        else if (option == "--script") script = argv[i + 1];
        else if (option == "--zoom") zoom = std::strtof(argv[i + 1], nullptr);
        else if (option == "--dark") dark = std::string(argv[i + 1]) == "1";
    }

    const int width = cm::kWindowWidth;
    const int height = cm::kWindowHeight;
    cm::Model model;
    cm::Renderer renderer;
    cm::Animator animator;
    cm::Overlay overlay;
    std::string error;
    if (!createContext(width, height)) {
        std::fprintf(stderr, "stage: no headless OpenGL\n");
        return 1;
    }
    if (!model.load(modelPath, &error) || !renderer.init(&error) ||
        !renderer.uploadModel(model, &error) || !animator.init(model, &error) ||
        !overlay.init(&error)) {
        std::fprintf(stderr, "stage: %s\n", error.c_str());
        return 1;
    }

    const float dt = 1.0f / 60.0f;
    double now = 100.0;
    cm::AnimInputs in;
    double beatClock = 0.0;
    std::vector<glm::mat4> previous;
    float worst = 0.0f;
    std::string worstWhere;
    std::string lastCommand;
    double cost = 0.0;
    int steps = 0;

    const auto step = [&](double seconds) {
        for (double end = now + seconds; now < end - 1e-6;) {
            now += dt;
            in.now = now;
            in.dt = dt;
            if (in.music) {
                beatClock += dt * in.bpm / 60.0;
                in.beatPulse = static_cast<float>(std::exp(-6.0 * (beatClock - std::floor(beatClock))));
            }
            const auto start = std::chrono::steady_clock::now();
            animator.update(in);
            renderer.setMorphWeights(animator.faceWeights());
            cost += std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
            ++steps;
            overlay.update(now);
            int joint = 0;
            const float turn = biggestTurn(previous, animator.skinMatrices(), &joint);
            if (turn > worst) {
                worst = turn;
                worstWhere = model.node(model.skinJoints()[static_cast<std::size_t>(joint)]).name +
                             " after '" + lastCommand + "'";
            }
            previous = animator.skinMatrices();
        }
    };
    const auto shot = [&](const std::string& path) {
        const cm::CameraSettings camera = cm::makeCamera(zoom);
        renderer.setViewport(width, height);
        renderer.beginFrame(!dark);
        if (!dark) {
            glClearColor(0.62f, 0.68f, 0.76f, 1.0f);
            glClear(GL_COLOR_BUFFER_BIT);
        }
        renderer.drawShadow(glm::vec3(0.0f, 0.001f, 0.0f), 0.28f, 0.20f, camera, 0.35f);
        renderer.drawCat(animator.skinMatrices(), animator.modelMatrix(), camera);
        overlay.draw(width, height, 2.0f,
                     cm::projectToPixels(animator.headWorld(), camera, width, height));
        std::vector<unsigned char> pixels;
        renderer.readPixelsRGBA(pixels, width, height);
        for (std::size_t i = 3; i < pixels.size(); i += 4) pixels[i] = 255;
        stbi_write_png(path.c_str(), width, height, 4, pixels.data(), width * 4);
        std::printf("%-28s %s\n", path.substr(path.find_last_of('/') + 1).c_str(),
                    animator.debugState().c_str());
    };

    std::stringstream commands(script);
    for (std::string line; std::getline(commands, line, ';');) {
        std::istringstream words(line);
        std::string command;
        std::string rest;
        if (!(words >> command)) continue;
        std::getline(words >> std::ws, rest);
        std::istringstream args(rest);
        bool ok = true;
        if (command != "wait" && command != "shot") lastCommand = command + " " + rest;
        if (command == "act") ok = animator.act(rest, now);
        else if (command == "emotion") ok = animator.setEmotion(rest, now, 6.0);
        else if (command == "look") animator.look(rest, now, 6.0);
        else if (command == "attention") {
            animator.setAttention(rest == "listening"  ? cm::Attention::Listening
                                  : rest == "thinking" ? cm::Attention::Thinking
                                  : rest == "talking"  ? cm::Attention::Talking
                                                       : cm::Attention::None);
        } else if (command == "say") overlay.say(rest, now, 6.0f);
        else if (command == "speak") {
            double seconds = 2.0;
            args >> seconds;
            std::getline(args >> std::ws, rest);
            animator.speak(rest, now, seconds);
        } else if (command == "music") {
            in.music = true;
            args >> in.bpm >> in.level >> in.bass;
        } else if (command == "nomusic") in.music = false;
        else if (command == "typing") in.typing = rest == "1";
        else if (command == "pet") animator.setPetted(rest == "1");
        else if (command == "hold") animator.setHeld(rest == "1");
        else if (command == "walk") animator.walk(std::strtof(rest.c_str(), nullptr), false, now, 3.0);
        else if (command == "mouse") {
            in.pointerValid = true;
            args >> in.pointerNdc.x >> in.pointerNdc.y;
        } else if (command == "nomouse") in.pointerValid = false;
        else if (command == "wait") step(std::strtod(rest.c_str(), nullptr));
        else if (command == "shot") shot(rest);
        else ok = false;
        if (!ok) {
            std::fprintf(stderr, "stage: bad command '%s'\n", line.c_str());
            return 1;
        }
    }
    std::printf("biggest turn in one frame: %.1f deg, %s\n", static_cast<double>(worst),
                worstWhere.c_str());
    std::printf("cpu per frame: %.2f ms\n", 1000.0 * cost / std::max(steps, 1));
    return 0;
}
