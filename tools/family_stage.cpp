// Headless check of the family window: plays a conversation and writes frames.
//   family_stage --mother a.glb --daughter b.glb --play tag --shots 0.5,2,4 --out /tmp/f
//   family_stage --mother a.glb --daughter b.glb --soak 3     hours of play, fast forward
//   family_stage --daughter b.glb --faces 1 --out /tmp/f     every face shape, close up
//   family_stage --daughter b.glb --measure 1                joint speed and foot sliding
// --play draws a small desktop; a grey pill stands in for the cat. --measure
// plays every gesture and mood on one body, then checks the running feet.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include <epoxy/egl.h>
#include <epoxy/gl.h>

#include "family.h"
#include "human.h"
#include "render.h"

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

namespace {

bool createContext(int width, int height) {
    EGLDisplay display =
        eglGetPlatformDisplayEXT(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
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
    GLuint names[3] = {0, 0, 0};
    glGenFramebuffers(1, &names[0]);
    glBindFramebuffer(GL_FRAMEBUFFER, names[0]);
    glGenRenderbuffers(2, &names[1]);
    glBindRenderbuffer(GL_RENDERBUFFER, names[1]);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, width, height);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, names[1]);
    glBindRenderbuffer(GL_RENDERBUFFER, names[2]);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, width, height);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, names[2]);
    return glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
}

// Every gesture and mood in turn on one body: joint speed and foot sliding.
int measure(const std::string& path, bool child) {
    cm::Model model;
    cm::Human human;
    std::string error;
    cm::HumanStyle style;
    style.child = child;
    if (!model.load(path, &error) || !human.init(model, style, &error)) {
        std::fprintf(stderr, "family_stage: %s\n", error.c_str());
        return 1;
    }
    const auto& joints = model.skinJoints();
    std::vector<glm::mat4> before;
    float worst = 0.0f;
    std::string where;
    float slide = 0.0f;
    glm::vec3 planted[2]{};
    double now = 50.0;
    bool finite = true;
    for (int g = 0; g <= static_cast<int>(cm::Gesture::Reach); ++g) {
        for (int m = 0; m <= static_cast<int>(cm::Mood::Laughing); ++m) {
            human.gesture(static_cast<cm::Gesture>(g), now, 1.2);
            human.mood(static_cast<cm::Mood>(m), now, 1.2);
            human.speak("Testing, one two three, everything moves!", now, 1.2);
            human.lookAt({(m % 2 ? 1.5f : -1.5f), 1.4f, 2.0f});
            for (int f = 0; f < 96; ++f) {
                now += 1.0 / 60.0;
                human.update(now, 1.0f / 60.0f);
                const auto& skin = human.skinMatrices();
                for (std::size_t j = 0; j < skin.size(); ++j) {
                    finite = finite && std::isfinite(skin[j][3][1]) && std::isfinite(skin[j][0][0]);
                    if (before.empty()) continue;
                    const glm::mat3 d = glm::transpose(glm::mat3(before[j])) * glm::mat3(skin[j]);
                    const float c = glm::clamp((d[0][0] + d[1][1] + d[2][2] - 1.0f) * 0.5f, -1.0f, 1.0f);
                    const float angle = glm::degrees(std::acos(c));
                    if (angle > worst) {
                        worst = angle;
                        where = model.node(joints[j]).name + " gesture " + std::to_string(g) + " mood " +
                                std::to_string(m);
                    }
                }
                for (std::size_t j = 0; j < joints.size(); ++j) {
                    const std::string& name = model.node(joints[j]).name;
                    const bool seated = model.findNode("FootL") < 0; // then the hands rest
                    if (name != (seated ? "HandL" : "FootL") && name != (seated ? "HandR" : "FootR")) continue;
                    const int side = name.back() == 'L' ? 0 : 1;
                    const glm::vec3 ankle =
                        glm::vec3(skin[j] * glm::inverse(model.node(joints[j]).inverseBind)[3]);
                    if (before.empty()) planted[side] = ankle;
                    slide = std::max(slide, glm::distance(planted[side], ankle));
                }
                before = skin;
            }
        }
    }
    std::printf("finite=%d  biggest turn in one frame: %.1f deg (%s)  slide of planted feet/hands: %.1f mm\n",
                finite ? 1 : 0, static_cast<double>(worst), where.c_str(),
                static_cast<double>(slide) * 1000.0);
    if (!child) return finite ? 0 : 1;

    // Moving: a foot on the floor must travel back as fast as she goes forward.
    const auto ankle = [&](const char* foot) {
        for (std::size_t j = 0; j < joints.size(); ++j) {
            if (model.node(joints[j]).name != foot) continue;
            return glm::vec3(human.skinMatrices()[j] * glm::inverse(model.node(joints[j]).inverseBind)[3]);
        }
        return glm::vec3(0.0f);
    };
    human.lookAt({0.0f, 1.0f, 3.0f});
    for (const float speed : {0.32f, 0.55f, 1.2f, 1.75f, 2.4f}) {
        human.setSpeed(speed);
        for (int f = 0; f < 90; ++f) human.update(now += 1.0 / 60.0, 1.0f / 60.0f);
        float low[2] = {9.0f, 9.0f}, high[2] = {0.0f, 0.0f};
        glm::vec3 last[2] = {ankle("FootL"), ankle("FootR")};
        double slip = 0.0, contact = 0.0;
        float turned = 0.0f;
        before = human.skinMatrices();
        const float ground = 0.004f + std::min(last[0].y, last[1].y);
        float floor = ground;
        for (int pass = 0; pass < 2; ++pass) {
            for (int f = 0; f < 240; ++f) {
                human.update(now += 1.0 / 60.0, 1.0f / 60.0f);
                const auto& skin = human.skinMatrices();
                for (std::size_t j = 0; j < skin.size(); ++j) {
                    const glm::mat3 d = glm::transpose(glm::mat3(before[j])) * glm::mat3(skin[j]);
                    turned = std::max(turned, glm::degrees(std::acos(glm::clamp((d[0][0] + d[1][1] + d[2][2] - 1.0f) * 0.5f, -1.0f, 1.0f))));
                }
                before = skin;
                const glm::vec3 at[2] = {ankle("FootL"), ankle("FootR")};
                for (int i = 0; i < 2; ++i) {
                    low[i] = std::min(low[i], at[i].y);
                    high[i] = std::max(high[i], at[i].y);
                    if (pass == 0) floor = std::min(floor, at[i].y);
                    if (pass == 1 && at[i].y < floor + 0.002f && last[i].y < floor + 0.002f) {
                        slip += std::abs(static_cast<double>((at[i].z - last[i].z) * 60.0f + speed));
                        contact += 1.0;
                    }
                    last[i] = at[i];
                }
            }
        }
        std::printf("speed %.2f m/s: foot slip %.3f m/s over %d contact frames, foot lift %.0f mm, biggest turn %.1f deg\n",
                    static_cast<double>(speed), slip / std::max(contact, 1.0), static_cast<int>(contact),
                    static_cast<double>(std::max(high[0] - low[0], high[1] - low[1])) * 1000.0,
                    static_cast<double>(turned));
    }
    return finite ? 0 : 1;
}

bool save(const std::string& file, int width, int height) {
    std::vector<unsigned char> pixels(static_cast<std::size_t>(width * height * 4));
    glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
    for (std::size_t p = 0; p < pixels.size(); p += 4) { // premultiplied over blue-grey
        const int rest = 255 - pixels[p + 3];
        pixels[p] = static_cast<unsigned char>(std::min(255, pixels[p] + 158 * rest / 255));
        pixels[p + 1] = static_cast<unsigned char>(std::min(255, pixels[p + 1] + 173 * rest / 255));
        pixels[p + 2] = static_cast<unsigned char>(std::min(255, pixels[p + 2] + 194 * rest / 255));
        pixels[p + 3] = 255;
    }
    stbi_flip_vertically_on_write(1);
    return stbi_write_png(file.c_str(), width, height, 4, pixels.data(), width * 4) != 0;
}

// The neutral face, then each face shape at full strength.
int faces(const std::string& path, const std::string& out) {
    cm::Model model;
    cm::Renderer renderer;
    std::string error;
    if (!createContext(700, 600) || !model.load(path, &error) || !renderer.init(&error) ||
        !renderer.uploadModel(model, &error)) {
        std::fprintf(stderr, "family_stage: %s\n", error.c_str());
        return 1;
    }
    std::vector<cm::LocalTRS> locals;
    std::vector<glm::mat4> globals, skin;
    model.restPose(locals);
    model.computeGlobals(locals, globals);
    model.computeSkinMatrices(globals, skin);
    const float height = model.boundsMax().y;
    const glm::vec3 head = globals[static_cast<std::size_t>(model.findNode("Head"))][3];
    cm::CameraSettings camera;
    camera.target = {head.x, head.y + (height - head.y) * 0.32f, 0.0f};
    camera.eye = camera.target + glm::vec3(0.0f, 0.0f, 3.0f);
    camera.fovYDegrees = glm::degrees(2.0f * std::atan((height - head.y) * 0.42f / 3.0f));
    const auto& shapes = model.morphTargets();
    for (std::size_t i = 0; i <= shapes.size(); ++i) {
        std::vector<float> weights(shapes.size(), 0.0f);
        if (i > 0) weights[i - 1] = 1.0f;
        renderer.setViewport(700, 600);
        renderer.beginFrame(true);
        renderer.setMorphWeights(weights);
        renderer.drawCat(skin, glm::mat4(1.0f), camera);
        save(out + "-" + std::to_string(i) + ".png", 700, 600);
        std::printf("%zu %s\n", i, i ? shapes[i - 1].name.c_str() : "neutral");
    }
    return 0;
}

constexpr int kDeskWidth = 1500;
constexpr int kDeskHeight = 640;

// A cat that does as she is told, so that the games can run without the app.
struct FakeCat {
    cm::CatView view;
    float target = 1150.0f;
    double dancingUntil = 0.0;
    void obey(const cm::CatRequest& wish, double now) {
        if (wish.cue == cm::CatCue::Flee) target = view.x - wish.side * 480.0f;
        if (wish.cue == cm::CatCue::Dance) dancingUntil = now + wish.seconds;
    }
    void update(double now, float dt) {
        const float step = 1.0f * view.metre * dt;
        view.x += std::clamp(target - view.x, -step, step);
        view.dancing = now < dancingUntil;
    }
};

// Hours of play without drawing. Everything that must never happen is counted.
int soak(cm::Family& family, double hours) {
    constexpr int width = 3000;
    family.setDesktop(width, 2000.0f);
    FakeCat cat;
    cat.target = 2400.0f;
    cat.view = {true, 2400.0f, 400.0f, 258.0f, false, false, false};
    std::map<std::string, int> games;
    std::string game;
    double now = 100.0, since = now, longest = 0.0;
    float before = family.x(cm::kDaughter), fastest = 0.0f, low = 1.0e9f, high = 0.0f;
    double moving = 0.0, total = 0.0;
    int bad = 0;
    std::string slowest;
    for (long f = 0; f < static_cast<long>(hours * 3600.0 * 60.0); ++f) {
        now += 1.0 / 60.0;
        const double minute = std::fmod(now, 600.0);
        cat.view.asleep = minute > 480.0;                    // a nap every ten minutes
        cat.view.busy = !cat.view.asleep && std::fmod(now, 97.0) < 12.0; // the person types
        cat.update(now, 1.0f / 60.0f);
        if (!cat.view.busy && minute > 200.0 && minute < 260.0) cat.view.dancing = true; // music
        family.setCat(cat.view);
        family.update(now, 1.0 / 60.0);
        for (const cm::CatRequest& wish : family.takeCatRequests()) {
            if (cat.view.busy || cat.view.asleep) ++bad;
            cat.obey(wish, now);
        }
        const float x = family.x(cm::kDaughter);
        const float pace = std::abs(x - before) * 60.0f / (258.0f * family.zoom(cm::kDaughter));
        fastest = std::max(fastest, pace);
        moving += pace > 0.05f ? 1.0 : 0.0;
        total += 1.0;
        before = x;
        low = std::min(low, x);
        high = std::max(high, x);
        if (!std::isfinite(x) || x < 0.0f || x > width) ++bad;
        const std::string state = family.debugState(now);
        const std::string is = state.substr(state.find("game=") + 5, state.find(" x=") - state.find("game=") - 5);
        if (is != game) {
            if (now - since > longest) longest = now - since, slowest = game;
            since = now;
            game = is;
            if (is != "none") ++games[is];
        }
    }
    std::printf("%.1f h: x %.0f..%.0f of %d, fastest %.2f m/s, on the move %.0f%%, longest game %.0f s (%s), violations %d\n",
                hours, static_cast<double>(low), static_cast<double>(high), width, static_cast<double>(fastest),
                100.0 * moving / total, longest, slowest.c_str(), bad);
    int missing = 0;
    for (const std::string& name : cm::Play::activities()) {
        std::printf("  %-12s %d\n", name.c_str(), games[name]);
        if (games[name] == 0) ++missing;
    }
    return bad == 0 && missing == 0 ? 0 : 1;
}

// Draws every member in her own window and puts the windows on one picture.
void snapshot(cm::Family& family, const FakeCat& cat, const std::string& file) {
    std::vector<unsigned char> desk(static_cast<std::size_t>(kDeskWidth * kDeskHeight * 4), 255);
    for (int y = 0; y < kDeskHeight; ++y) {
        for (int x = 0; x < kDeskWidth; ++x) {
            unsigned char* p = &desk[static_cast<std::size_t>((y * kDeskWidth + x) * 4)];
            const float up = static_cast<float>(kDeskHeight - y);
            const bool pill = std::abs(static_cast<float>(x) - cat.view.x) < 70.0f && up < cat.view.headY;
            p[0] = pill ? 120 : 158, p[1] = pill ? 122 : 173, p[2] = pill ? 130 : 194;
        }
    }
    for (int who : {cm::kMother, cm::kDaughter}) {
        if (!family.present(who)) continue;
        const cm::FamilyRect r = family.window(who);
        family.draw(who, r.width, r.height, 2.0f);
        std::vector<unsigned char> pixels(static_cast<std::size_t>(r.width * r.height * 4));
        glReadPixels(0, 0, r.width, r.height, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
        for (int y = 0; y < r.height; ++y) {
            for (int x = 0; x < r.width; ++x) {
                const int dx = r.x + x, dy = r.y + r.height - 1 - y;
                if (dx < 0 || dy < 0 || dx >= kDeskWidth || dy >= kDeskHeight) continue;
                const unsigned char* from = &pixels[static_cast<std::size_t>((y * r.width + x) * 4)];
                unsigned char* to = &desk[static_cast<std::size_t>((dy * kDeskWidth + dx) * 4)];
                for (int c = 0; c < 3; ++c) to[c] = static_cast<unsigned char>(std::min(255, from[c] + to[c] * (255 - from[3]) / 255));
            }
        }
    }
    stbi_flip_vertically_on_write(0);
    stbi_write_png(file.c_str(), kDeskWidth, kDeskHeight, 4, desk.data(), kDeskWidth * 4);
}

} // namespace

int main(int argc, char** argv) {
    std::string mother, daughter, shots = "1", out = "family", play;
    float zoom = 1.0f, lift = 0.0f;
    double hours = 0.0;
    bool check = false;
    bool face = false;
    for (int i = 1; i + 1 < argc; i += 2) {
        const std::string option = argv[i];
        if (option == "--mother") mother = argv[i + 1];
        else if (option == "--daughter") daughter = argv[i + 1];
        else if (option == "--shots") shots = argv[i + 1];
        else if (option == "--out") out = argv[i + 1];
        else if (option == "--play") play = argv[i + 1];
        else if (option == "--zoom") zoom = std::strtof(argv[i + 1], nullptr);
        else if (option == "--lift") lift = std::strtof(argv[i + 1], nullptr);
        else if (option == "--soak") hours = std::strtod(argv[i + 1], nullptr);
        else if (option == "--faces") face = std::string(argv[i + 1]) == "1";
        else if (option == "--measure") check = std::string(argv[i + 1]) == "1";
    }
    if (face) return faces(daughter.empty() ? mother : daughter, out);
    if (check) return measure(daughter.empty() ? mother : daughter, !daughter.empty());

    cm::Family family;
    std::string error;
    if (!family.load(mother, daughter, &error)) {
        std::fprintf(stderr, "family_stage: %s\n", error.c_str());
        return 1;
    }
    family.setDesktop(kDeskWidth, kDeskHeight);
    for (int who : {cm::kMother, cm::kDaughter}) family.setZoom(who, zoom);
    family.place(cm::kMother, 170.0f, lift);
    family.place(cm::kDaughter, 420.0f, 0.0f);
    if (hours > 0.0) return soak(family, hours);

    if (!createContext(1400, 1400)) {
        std::fprintf(stderr, "family_stage: no headless OpenGL\n");
        return 1;
    }
    for (int who : {cm::kMother, cm::kDaughter}) {
        if (family.present(who) && !family.initGl(who, &error)) {
            std::fprintf(stderr, "family_stage: %s\n", error.c_str());
            return 1;
        }
    }
    FakeCat cat;
    cat.view = {true, 1150.0f, 400.0f, 258.0f, false, false, false};
    double now = 100.0;
    const auto step = [&] {
        now += 1.0 / 60.0;
        cat.update(now, 1.0f / 60.0f);
        family.setCat(cat.view);
        family.update(now, 1.0 / 60.0);
        for (const cm::CatRequest& wish : family.takeCatRequests()) cat.obey(wish, now);
    };
    step();
    if (!play.empty() && !family.play(play)) {
        std::fprintf(stderr, "family_stage: no game called %s\n", play.c_str());
        return 1;
    }
    const double start = now;
    std::stringstream list(shots);
    int index = 0;
    for (std::string item; std::getline(list, item, ',');) {
        while (now < start + std::strtod(item.c_str(), nullptr)) step();
        const std::string file = out + "-" + std::to_string(index++) + ".png";
        snapshot(family, cat, file);
        std::printf("%s t=%s %s\n", file.c_str(), item.c_str(), family.debugState(now).c_str());
    }
    for (int who : {cm::kMother, cm::kDaughter}) family.shutdownGl(who);
    return 0;
}
