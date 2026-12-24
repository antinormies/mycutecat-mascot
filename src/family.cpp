#include "family.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <random>
#include <utility>

#include <epoxy/gl.h>
#include <glm/gtc/matrix_transform.hpp>

#include "human.h"
#include "model.h"
#include "overlay.h"
#include "render.h"
#include "smalltalk.h"
#include "view.h"

namespace cm {
namespace {

constexpr float kBubbleRoom = 290.0f; // physical pixels above the head
constexpr float kFloorGap = 0.03f;    // metres below the feet, for the shadow

struct Member {
    Model model;
    Renderer renderer;
    Human human;
    Overlay overlay;
    HumanStyle style;
    bool present = false;
    bool glReady = false;
    float zoom = 1.0f;
    float x = 0.0f;
    float lift = 0.0f;
    float fall = 0.0f; // speed, pixels per second
    bool held = false;
    double movedAt = -1.0; // last time she changed place

    float metre() const { return kPixelsPerMetre * zoom; }
    float height() const { return model.boundsMax().y; }
};

double secondsFor(const std::string& text) {
    return 0.7 + 0.058 * static_cast<double>(text.size());
}

std::size_t at(int who) { return who == kMother ? kMother : kDaughter; }

} // namespace

struct Family::Impl {
    std::array<Member, 2> members;
    std::mt19937 rng{std::random_device{}()};
    Play play{std::random_device{}()};
    float width = 1500.0f;
    float height = 1000.0f;
    CatView cat;
    std::vector<CatRequest> requests;
    double now = 0.0;

    const Talk* talkNow = nullptr;
    Talk remark;
    std::size_t line = 0;
    double nextLineAt = 0.0; // the other one answers
    double nextTalkAt = -1.0;
    double nextReaction = 0.0;
    int lastTalk = -1;
    int speaker = -1;

    // What each looks at while nothing holds her attention.
    enum class Interest { Other, Cat, Desktop };
    std::array<Interest, 2> interest{Interest::Other, Interest::Other};
    std::array<glm::vec3, 2> spot{};
    std::array<double, 2> interestUntil{0.0, 0.0};

    Member& mother() { return members[kMother]; }
    Member& daughter() { return members[kDaughter]; }
    float random(float a, float b) { return std::uniform_real_distribution<float>(a, b)(rng); }
    bool both() const { return members[0].present && members[1].present; }

    float margin(const Member& m) const {
        return std::min((m.style.child ? 0.30f : 0.42f) * m.metre(), width * 0.5f);
    }

    void keepInside(Member& m) const {
        m.x = std::clamp(m.x, margin(m), width - margin(m));
        m.lift = std::clamp(m.lift, 0.0f, std::max(0.0f, height - m.height() * m.metre()));
    }

    // The mother turns her open side to the larger part of the screen.
    float motherSide() const { return members[kMother].x < width * 0.5f ? 1.0f : -1.0f; }

    void say(int who, const TalkLine& what, double now, double seconds, double hold) {
        Member& m = members[at(who)];
        if (!m.present) return;
        m.human.speak(what.text, now, seconds);
        m.human.mood(what.mood, now, seconds + 1.2);
        m.overlay.show(what.text, now, static_cast<float>(hold));
    }

    void sayLine(double now) {
        const TalkLine& what = (*talkNow)[line];
        const double seconds = secondsFor(what.text);
        speaker = what.who;
        nextLineAt = now + seconds + static_cast<double>(random(0.7f, 1.2f));
        // Gone just before the answer, so two bubbles never overlap.
        say(what.who, what, now, seconds, nextLineAt - now);
        Member& who = members[at(what.who)];
        if (who.present && what.gesture != Gesture::None) {
            who.human.gesture(what.gesture, now + 0.05, seconds + 0.25);
        }
        nextReaction = now + seconds * static_cast<double>(random(0.45f, 0.8f));
    }

    void react(double now) {
        nextReaction = 1.0e18;
        Member& listener = members[at(1 - speaker)];
        if (!listener.present) return;
        const Mood mood = (*talkNow)[line].mood;
        if (mood == Mood::Laughing || mood == Mood::Happy) {
            listener.human.mood(Mood::Happy, now, 1.6);
        } else if (mood == Mood::Worried || mood == Mood::Curious) {
            listener.human.mood(Mood::Curious, now, 1.4);
        }
        if (random(0.0f, 1.0f) < 0.7f) listener.human.nod(now, random(0.0f, 1.0f) < 0.5f ? 1 : 2);
    }

    void converse(const Talk* talk, double now) {
        if (!talk) {
            const auto& all = conversations();
            const int count = static_cast<int>(all.size());
            int pick = static_cast<int>(random(0.0f, static_cast<float>(count) - 1.001f));
            if (pick >= lastTalk) ++pick; // never the same one twice in a row
            lastTalk = std::min(pick, count - 1);
            talk = &all[static_cast<std::size_t>(lastTalk)];
        }
        talkNow = talk;
        line = 0;
        sayLine(now);
    }

    void talkAlone(double now) {
        const auto& all = daughterAlone();
        const auto pick = static_cast<std::size_t>(random(0.0f, static_cast<float>(all.size()) - 0.001f));
        remark = {all[pick]};
        if (!daughter().present) {
            remark[0] = {kMother, "She'll be back any minute.", Gesture::Clasp, Mood::Calm};
        }
        converse(&remark, now);
    }

    void stopTalk() {
        if (!talkNow) return;
        talkNow = nullptr;
        speaker = -1;
        for (Member& m : members) {
            if (m.present) m.overlay.clearBubbles();
        }
    }

    void updateTalk(double now) {
        if (nextTalkAt < 0.0) nextTalkAt = now + 6.0;
        if (talkNow) {
            if (now >= nextReaction) react(now);
            if (now < nextLineAt) return;
            if (++line < talkNow->size()) {
                sayLine(now);
            } else {
                talkNow = nullptr;
                speaker = -1;
                nextTalkAt = now + static_cast<double>(random(35.0f, 90.0f));
            }
        } else if (!daughter().present && now >= nextTalkAt) {
            talkAlone(now); // with the daughter around, her games decide when
        }
    }

    void updateDaughter(double now, float dt) {
        Member& m = daughter();
        if (!m.present) return;
        if (m.held) { // carried through the air: an aeroplane
            m.human.setSpeed(1.2f);
            m.human.setWings(true);
            m.human.setHeading(play.facing() * 0.8f);
            return;
        }
        if (m.lift > 0.0f) {
            m.fall += 5.5f * m.metre() * dt;
            m.lift = std::max(0.0f, m.lift - m.fall * dt);
            if (m.lift > 0.0f) return;
            m.fall = 0.0f;
            m.human.hop(now, 1);
        }
        PlayWorld world;
        world.now = now;
        world.dt = dt;
        world.left = margin(m);
        world.right = width - margin(m);
        world.metre = m.metre();
        world.cat = cat;
        world.motherPresent = mother().present;
        world.motherX = mother().x;
        world.motherMetre = mother().metre();
        world.motherSide = motherSide();
        world.chatting = talkNow != nullptr;
        Play::Wish wish;
        play.update(world, m.human, &m.x, &wish);
        if (wish.say) say(kDaughter, *wish.say, now, std::min(wish.seconds, secondsFor(wish.say->text)), std::max(wish.seconds, 1.4));
        if ((wish.chat || wish.anyChat) && both()) converse(wish.chat, now);
        requests.insert(requests.end(), wish.cat.begin(), wish.cat.end());
    }

    // A point on the desktop as `me` sees it from her own place, in her metres.
    glm::vec3 seen(const Member& me, float x, float above, float ahead) const {
        return {(x - me.x) / me.metre(), (above - me.lift) / me.metre(), ahead};
    }

    glm::vec3 eyesOf(const Member& other) const {
        return {other.x, other.lift + other.human.eyes().y * other.metre(), 0.0f};
    }

    void aimGaze(double now) {
        for (int i = 0; i < 2; ++i) {
            const auto k = static_cast<std::size_t>(i);
            Member& me = members[k];
            if (!me.present) continue;
            const Member& other = members[1 - k];
            // Actors cheat towards the audience: they look a little in front of
            // each other, so both faces stay visible.
            const float cheat = i == kMother ? 0.95f : 0.65f;
            const glm::vec3 eyes = other.present ? eyesOf(other) : glm::vec3(0.0f);
            const glm::vec3 atOther = seen(me, eyes.x, eyes.y, cheat);
            const glm::vec3 atCat = seen(me, cat.x, cat.headY * 0.85f, cheat);
            const glm::vec3 ahead(play.facing() * 1.6f, me.human.eyes().y - 0.05f, 1.3f);
            if (talkNow && other.present) {
                me.human.lookAt(atOther);
                continue;
            }
            if (i == kDaughter) {
                const Play::Focus focus = play.focus();
                if (focus == Play::Focus::Cat && cat.present) me.human.lookAt(atCat);
                else if (focus == Play::Focus::Mother && other.present) me.human.lookAt(atOther);
                else me.human.lookAt(ahead);
                continue;
            }
            // The mother mostly keeps an eye on the daughter.
            if (now >= interestUntil[k]) {
                const float pick = random(0.0f, 1.0f);
                interest[k] = pick < 0.65f ? Interest::Other : pick < 0.80f ? Interest::Cat : Interest::Desktop;
                spot[k] = {motherSide() * random(0.5f, 4.0f), random(0.6f, 1.8f), random(2.0f, 3.5f)};
                interestUntil[k] = now + static_cast<double>(random(2.5f, 7.0f));
            }
            if (interest[k] == Interest::Other && other.present) me.human.lookAt(atOther);
            else if (interest[k] == Interest::Cat && cat.present) me.human.lookAt(atCat);
            else me.human.lookAt(spot[k]);
        }
    }
};

Family::Family() : impl_(std::make_unique<Impl>()) {}
Family::~Family() = default;

bool Family::load(const std::string& motherPath, const std::string& daughterPath,
                  std::string* error) {
    Impl& s = *impl_;
    if (error) error->clear();
    const std::array<const std::string*, 2> paths{&motherPath, &daughterPath};
    for (std::size_t i = 0; i < 2; ++i) {
        Member& m = s.members[i];
        std::string problem;
        m.style.child = i == kDaughter;
        m.style.yaw = m.style.child ? 0.45f : 0.52f;
        m.style.seed = static_cast<unsigned>(s.rng());
        m.present = !paths[i]->empty() && m.model.load(*paths[i], &problem) &&
                    m.human.init(m.model, m.style, &problem);
        if (!m.present && error && !paths[i]->empty()) {
            *error += (error->empty() ? "" : "; ") + *paths[i] + ": " + problem;
        }
    }
    return members() > 0;
}

bool Family::present(int who) const { return impl_->members[at(who)].present; }

int Family::members() const { return (present(kMother) ? 1 : 0) + (present(kDaughter) ? 1 : 0); }

bool Family::initGl(int who, std::string* error) {
    Member& m = impl_->members[at(who)];
    if (!m.renderer.init(error) || !m.renderer.uploadModel(m.model, error) || !m.overlay.init(error)) {
        return false;
    }
    m.model.releaseTextureData();
    m.glReady = true;
    return true;
}

void Family::shutdownGl(int who) {
    Member& m = impl_->members[at(who)];
    if (!m.glReady) return;
    m.overlay.shutdown();
    m.renderer.shutdown();
    m.glReady = false;
}

void Family::setDesktop(float width, float height) {
    impl_->width = width;
    impl_->height = height;
    for (Member& m : impl_->members) {
        if (m.present) impl_->keepInside(m);
    }
}

void Family::setCat(const CatView& cat) { impl_->cat = cat; }

void Family::setZoom(int who, float zoom) {
    Member& m = impl_->members[at(who)];
    m.zoom = std::clamp(zoom, kMinFamilyZoom, kMaxFamilyZoom);
    if (m.present) impl_->keepInside(m);
}

float Family::zoom(int who) const { return impl_->members[at(who)].zoom; }
float Family::x(int who) const { return impl_->members[at(who)].x; }
float Family::lift(int who) const { return impl_->members[at(who)].lift; }

void Family::place(int who, float x, float lift) {
    Member& m = impl_->members[at(who)];
    m.x = x;
    m.lift = lift;
    if (!m.present) return;
    impl_->keepInside(m);
    if (who == kMother) m.human.setHeading(impl_->motherSide() * m.style.yaw);
}

void Family::setHeld(int who, bool held) {
    Member& m = impl_->members[at(who)];
    if (m.held == held) return;
    m.held = held;
    m.fall = 0.0f;
    if (who != kDaughter || !m.present) return;
    impl_->play.interrupt();
    impl_->stopTalk();
    m.human.setWings(held);
    m.human.setSpeed(0.0f);
}

FamilyRect Family::window(int who) const {
    const Member& m = impl_->members[at(who)];
    FamilyRect r;
    // Even sizes, so that they divide by the usual device scale.
    r.width = 2 * static_cast<int>(std::ceil(std::max(560.0f, 1.2f * m.metre()) * 0.5f));
    r.height = 2 * static_cast<int>(std::ceil((m.height() * m.metre() + kBubbleRoom) * 0.5f));
    // A window never leaves the desktop; near an edge she moves inside it.
    r.x = std::clamp(static_cast<int>(std::lround(m.x)) - r.width / 2, 0,
                     std::max(0, static_cast<int>(impl_->width) - r.width));
    r.y = std::max(0, static_cast<int>(std::lround(impl_->height - m.lift)) - r.height);
    return r;
}

FamilyRect Family::body(int who) const {
    const Member& m = impl_->members[at(who)];
    const FamilyRect w = window(who);
    const float wide = (m.style.child ? 0.56f : 0.72f) * m.metre();
    const float tall = (m.height() + kFloorGap) * m.metre();
    const float bottom = impl_->height - m.lift - static_cast<float>(w.y);
    FamilyRect r;
    r.x = static_cast<int>(m.x - static_cast<float>(w.x) - wide * 0.5f);
    r.y = static_cast<int>(std::max(0.0f, bottom - tall));
    r.width = static_cast<int>(wide);
    r.height = static_cast<int>(bottom) - r.y;
    return r;
}

std::vector<CatRequest> Family::takeCatRequests() { return std::exchange(impl_->requests, {}); }

void Family::talk(double now) {
    Impl& s = *impl_;
    if (members() == 0 || s.talkNow) return;
    if (s.both()) s.play.goChat();
    else s.talkAlone(now);
}

bool Family::play(const std::string& activity) {
    Impl& s = *impl_;
    const auto names = Play::activities();
    if (!s.daughter().present || std::find(names.begin(), names.end(), activity) == names.end()) return false;
    s.stopTalk();
    s.play.interrupt();
    PlayWorld world;
    world.motherPresent = s.mother().present;
    return s.play.start(activity, world);
}

bool Family::talking() const { return impl_->talkNow != nullptr; }

bool Family::lively(int who) const {
    const Member& m = impl_->members[at(who)];
    return m.held || impl_->now - m.movedAt < 0.5 || m.overlay.bubbleActive();
}

void Family::update(double now, double dt) {
    Impl& s = *impl_;
    s.now = now;
    s.updateTalk(now);
    const float before = s.daughter().x + s.daughter().lift;
    s.updateDaughter(now, static_cast<float>(dt));
    if (s.daughter().x + s.daughter().lift != before) s.daughter().movedAt = now;
    s.aimGaze(now);
    for (Member& m : s.members) {
        if (!m.present) continue;
        m.human.update(now, static_cast<float>(dt));
        m.overlay.update(now);
    }
}

void Family::draw(int who, int fbWidth, int fbHeight, float deviceScale) {
    Member& m = impl_->members[at(who)];
    if (!m.glReady || m.human.skinMatrices().empty()) return;
    // The same scale as the cat at the same zoom.
    const FamilyRect w = window(who);
    const float half = 0.5f * static_cast<float>(fbHeight) / m.metre();
    const float right = (m.x - static_cast<float>(w.x) - 0.5f * static_cast<float>(w.width)) / m.metre();
    const float up = (static_cast<float>(w.y + w.height) - (impl_->height - m.lift)) / m.metre();
    CameraSettings camera;
    const float distance = 6.0f;
    camera.target = glm::vec3(-right, half - kFloorGap - up, 0.0f);
    camera.eye = camera.target + glm::normalize(glm::vec3(0.0f, 0.12f, 1.0f)) * distance;
    camera.fovYDegrees = glm::degrees(2.0f * std::atan(half / distance));

    m.renderer.setViewport(fbWidth, fbHeight);
    m.renderer.beginFrame(true);
    if (m.lift <= 0.0f || !m.style.child) {
        m.renderer.drawShadow(glm::vec3(0.0f, 0.001f, 0.02f), m.style.child ? 0.27f : 0.30f, 0.20f, camera, 0.35f);
    }
    m.renderer.setMorphWeights(m.human.faceWeights());
    m.renderer.drawCat(m.human.skinMatrices(), m.human.modelMatrix(), camera);
    m.overlay.draw(fbWidth, fbHeight, deviceScale,
                   projectToPixels(m.human.headTop(), camera, fbWidth, fbHeight));
}

std::string Family::debugState(double now) const {
    const Impl& s = *impl_;
    std::string out = "members=" + std::to_string(members());
    if (s.members[kDaughter].present) {
        out += " game=" + (s.play.activity().empty() ? std::string("none") : s.play.activity());
        out += " x=" + std::to_string(static_cast<int>(s.members[kDaughter].x));
    }
    if (s.talkNow) {
        out += " line " + std::to_string(s.line + 1) + "/" + std::to_string(s.talkNow->size()) +
               (s.speaker == kMother ? " mother" : " daughter");
        out += s.members[at(s.speaker)].human.speaking(now) ? " speaking" : " pausing";
    }
    return out;
}

} // namespace cm
