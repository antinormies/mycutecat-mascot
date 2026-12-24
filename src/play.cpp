#include "play.h"

#include <algorithm>
#include <cmath>

namespace cm {
namespace {

constexpr float kStroll = 0.55f;
constexpr float kTiptoe = 0.32f;
constexpr float kRun = 1.75f;
constexpr float kSprint = 2.4f;

enum Need { kNobody = 0, kCatAwake = 1, kCatAsleep = 2, kCatDancing = 4, kMother_ = 8, kCatBusy = 16 };

struct ActivityInfo {
    const char* name;
    int needs;
    float weight;
};

// Order matters: Play::plan() switches on the index.
const ActivityInfo kActivities[] = {
    {"greet", kCatAwake, 1.2f},      {"pet", kCatAwake, 1.6f},
    {"tag", kCatAwake, 2.6f},        {"boo", kCatAwake, 1.3f},
    {"dance", kCatAwake, 0.9f},      {"join-dance", kCatDancing, 5.0f},
    {"circle-cat", kCatAwake, 2.0f}, {"jump-show", kCatAwake, 1.0f},
    {"hush", kCatAsleep, 2.0f},      {"watch-cat", kCatBusy, 0.5f},
    {"chat", kMother_, 1.5f},        {"show-speed", kMother_, 1.2f},
    {"hop-mother", kMother_, 0.9f},  {"zoomies", kNobody, 2.4f},
    {"plane", kNobody, 2.0f},        {"twirl", kNobody, 0.5f},
    {"breather", kNobody, 0.15f},
};
constexpr int kActivityCount = static_cast<int>(std::size(kActivities));

bool allowed(int needs, const PlayWorld& w) {
    const bool cat = w.cat.present;
    if ((needs & kCatAwake) && (!cat || w.cat.busy || w.cat.asleep || w.cat.dancing)) return false;
    if ((needs & kCatAsleep) && (!cat || !w.cat.asleep)) return false;
    if ((needs & kCatDancing) && (!cat || !w.cat.dancing || w.cat.busy)) return false;
    if ((needs & kCatBusy) && (!cat || !w.cat.busy)) return false;
    return !(needs & kMother_) || w.motherPresent;
}

// What she reports to her mother after playing.
const Talk kPetReport = {{kDaughter, "Mama, the kitty let me pet her!", Gesture::Cheer, Mood::Happy},
                         {kMother, "Were you gentle?", Gesture::Explain, Mood::Curious},
                         {kDaughter, "As gentle as a pillow.", Gesture::Clasp, Mood::Proud}};
const Talk kTagReport = {{kDaughter, "I almost caught the cat!", Gesture::Open, Mood::Happy},
                         {kMother, "Almost? She has twice as many naps in her.", Gesture::Shrug, Mood::Laughing},
                         {kDaughter, "Then I need a nap. Later!", Gesture::HandsOnHips, Mood::Proud}};
const Talk kBooReport = {{kDaughter, "I said boo and she jumped THIS high!", Gesture::Cheer, Mood::Laughing},
                         {kMother, "Did you say sorry afterwards?", Gesture::Think, Mood::Curious},
                         {kDaughter, "I said boo again, but softer.", Gesture::Shrug, Mood::Shy}};
const Talk kHushReport = {{kDaughter, "Shh, Mama. The cat is asleep.", Gesture::Clasp, Mood::Shy},
                          {kMother, "Then we'll whisper.", Gesture::Clasp, Mood::Happy}};
const Talk kSpeedReport = {{kDaughter, "Did you see how fast I was?", Gesture::Cheer, Mood::Happy},
                           {kMother, "I saw a blur. Was that you?", Gesture::Open, Mood::Curious},
                           {kDaughter, "That was me! I was the blur!", Gesture::HandsOnHips, Mood::Proud}};

} // namespace

Play::Play(unsigned seed) : rng_(seed) {}

std::vector<std::string> Play::activities() {
    std::vector<std::string> names;
    for (const ActivityInfo& info : kActivities) names.emplace_back(info.name);
    return names;
}

Play::Step Play::go(Step::To to, float speed, Focus focus, bool wings) {
    Step s;
    s.kind = Step::Kind::Go;
    s.to = to;
    s.speed = speed;
    s.focus = focus;
    s.wings = wings;
    s.needsCat = to == Step::To::Cat;
    return s;
}

Play::Step Play::act(Gesture gesture, Mood mood, double seconds, const char* text, Focus focus,
                     int hops) {
    Step s;
    s.line = {kDaughter, text, gesture, mood};
    s.seconds = seconds;
    s.focus = focus;
    s.hops = hops;
    s.needsCat = focus == Focus::Cat;
    return s;
}

Play::Step Play::cue(CatCue cue, double seconds, const char* say) {
    Step s;
    s.kind = Step::Kind::Cue;
    s.cat.cue = cue;
    s.cat.seconds = seconds;
    s.cat.say = say;
    s.focus = Focus::Cat;
    s.needsCat = true;
    return s;
}

Play::Step Play::chat(const Talk* talk) {
    Step s;
    s.kind = Step::Kind::Chat;
    s.talk = talk;
    s.focus = Focus::Mother;
    return s;
}

void Play::plan(int index, const PlayWorld& w) {
    using To = Step::To;
    using G = Gesture;
    using M = Mood;
    using C = CatCue;
    activity_ = kActivities[index].name;
    begun_ = false;
    std::vector<Step> s;
    const bool tell = w.motherPresent && random(0.0f, 1.0f) < 0.35f;
    const auto report = [&](const Talk* talk) {
        if (!tell) return;
        s.push_back(go(To::Mother, kRun));
        s.push_back(chat(talk));
    };
    switch (index) {
    case 0: // greet
        s = {go(To::Cat, kRun), cue(C::Look, 5.0), act(G::Wave, M::Happy, 1.8, "Hi, kitty!", Focus::Cat),
             cue(C::Cheer, 2.0, "mrrp!"), act(G::Clasp, M::Laughing, 1.6, "She said hi back!", Focus::Cat, 1)};
        break;
    case 1: // pet
        s = {go(To::Cat, kStroll, Focus::Cat), cue(C::Look, 2.0),
             act(G::None, M::Curious, 1.4, "May I?", Focus::Cat), cue(C::Petted, 4.2),
             act(G::Reach, M::Happy, 4.2, "So soft...", Focus::Cat),
             cue(C::Laugh, 2.0, "purrr~"), act(G::Clasp, M::Laughing, 1.5, "", Focus::Cat, 1)};
        report(&kPetReport);
        break;
    case 2: { // tag
        Step chase;
        chase.kind = Step::Kind::Chase;
        chase.speed = kSprint;
        chase.seconds = 4.0;
        chase.focus = Focus::Cat;
        chase.needsCat = true;
        s = {go(To::Cat, kRun), act(G::Point, M::Happy, 1.3, "Tag! You're it!", Focus::Cat),
             cue(C::Laugh, 1.0, "nya?!"), go(To::AwayFromCat, kSprint),
             act(G::Wave, M::Laughing, 1.2, "Over here!", Focus::Cat, 1),
             go(To::Cat, kSprint, Focus::Cat), cue(C::Flee, 3.4), chase,
             act(G::Cheer, M::Laughing, 1.8, "Got you!", Focus::Cat, 2), cue(C::Laugh, 2.0, "hehe")};
        report(&kTagReport);
        break;
    }
    case 3: // boo
        s = {go(To::AwayFromCat, kRun), act(G::Think, M::Shy, 1.0, "Hee hee...", Focus::Cat),
             go(To::Cat, kTiptoe, Focus::Cat), act(G::None, M::Shy, 0.5, "", Focus::Cat),
             cue(C::Startled, 1.6, "nyaa!"), act(G::Cheer, M::Laughing, 1.3, "BOO!", Focus::Cat, 1),
             act(G::Clasp, M::Laughing, 1.6, "Your ears went up!", Focus::Cat), cue(C::Laugh, 1.6)};
        report(&kBooReport);
        break;
    case 4: // dance
        s = {go(To::Cat, kRun), act(G::Open, M::Happy, 1.4, "Dance with me!", Focus::Cat),
             cue(C::Dance, 7.0), act(G::Twirl, M::Happy, 3.0, "", Focus::Cat),
             act(G::Cheer, M::Laughing, 2.0, "La la la!", Focus::Cat, 3),
             act(G::Twirl, M::Happy, 2.0, "", Focus::Cat),
             act(G::Clasp, M::Proud, 1.4, "We're very good.", Focus::Cat)};
        break;
    case 5: // join-dance: the cat already dances to music
        s = {go(To::Cat, kRun), act(G::Cheer, M::Happy, 2.5, "Music! Wait for me!", Focus::Cat, 4),
             act(G::Twirl, M::Happy, 4.0, "", Focus::Cat), act(G::Cheer, M::Laughing, 2.5, "", Focus::Cat, 4),
             act(G::Twirl, M::Happy, 4.0, "", Focus::Cat)};
        for (Step& step : s) step.needsCat = false;
        break;
    case 6: // circle-cat: run past on one side and back again
        s = {go(To::Cat, kRun), cue(C::Look, 1.5), go(To::AwayFromCat, kSprint, Focus::Ahead, true),
             go(To::Cat, kSprint), cue(C::Look, 1.5), go(To::AwayFromCat, kSprint),
             act(G::HandsOnHips, M::Proud, 1.5, "Dizzy yet, kitty?", Focus::Cat)};
        break;
    case 7: // jump-show
        s = {go(To::Cat, kRun), cue(C::Look, 4.0), act(G::None, M::Happy, 2.3, "Watch how high I jump!", Focus::Cat, 3),
             cue(C::Cheer, 2.4, "ooh!"), act(G::None, M::Laughing, 1.9, "Now together!", Focus::Cat, 3)};
        break;
    case 8: // hush
        s = {go(To::Cat, kTiptoe, Focus::Cat), act(G::Clasp, M::Shy, 2.6, "Shh... she's asleep.", Focus::Cat),
             act(G::None, M::Sleepy, 2.0, "", Focus::Cat), go(To::Anywhere, kTiptoe)};
        for (Step& step : s) step.needsCat = false;
        report(&kHushReport);
        break;
    case 9: // watch-cat: from a distance, she is busy
        s = {go(To::AwayFromCat, kRun), act(G::Think, M::Curious, 2.4, "The kitty is busy. Later, then!", Focus::Cat),
             act(G::None, M::Calm, 0.8, "", Focus::Cat)};
        for (Step& step : s) step.needsCat = false;
        break;
    case 10: // chat
        s = {go(To::Mother, kRun), chat(nullptr)};
        break;
    case 11: // show-speed
        s = {act(G::Point, M::Proud, 1.4, "Mama, watch me run!", Focus::Mother), go(To::Right, kSprint),
             go(To::Mother, kSprint, Focus::Ahead, true), chat(&kSpeedReport)};
        break;
    case 12: // hop-mother
        s = {go(To::Mother, kRun), act(G::None, M::Happy, 2.6, "One, two, three, four!", Focus::Mother, 4),
             act(G::Cheer, M::Laughing, 1.4, "Four whole jumps!", Focus::Mother)};
        break;
    case 13: // zoomies
        s = {go(To::Right, kSprint), act(G::None, M::Happy, 0.3, "", Focus::Ahead), go(To::Left, kSprint),
             act(G::None, M::Laughing, 1.3, "Again!", Focus::Ahead, 2), go(To::Right, kSprint),
             go(To::Left, kSprint, Focus::Ahead, true)};
        break;
    case 14: // plane
        s = {act(G::Open, M::Happy, 0.9, "Whoosh!", Focus::Ahead), go(To::Anywhere, kSprint, Focus::Ahead, true),
             go(To::Anywhere, kRun, Focus::Ahead, true), act(G::HandsOnHips, M::Proud, 1.2, "Landed!", Focus::Ahead, 1)};
        break;
    case 15: // twirl
        s = {go(To::Anywhere, kStroll), act(G::Twirl, M::Happy, 3.0, "La la la...", Focus::Ahead)};
        break;
    default: // breather
        s = {act(G::None, M::Sleepy, 2.2, "Phew... little break.", Focus::Ahead),
             act(G::None, M::Calm, 1.2, "", w.motherPresent ? Focus::Mother : Focus::Ahead)};
        break;
    }
    steps_.assign(s.begin(), s.end());
}

void Play::choose(const PlayWorld& w) {
    if (wantChat_ && w.motherPresent) {
        wantChat_ = false;
        plan(10, w);
        return;
    }
    float total = 0.0f;
    float weights[kActivityCount];
    for (int i = 0; i < kActivityCount; ++i) {
        const bool again = std::find(recent_.begin(), recent_.end(), i) != recent_.end();
        weights[i] = allowed(kActivities[i].needs, w) ? kActivities[i].weight * (again ? 0.08f : 1.0f) : 0.0f;
        total += weights[i];
    }
    float pick = random(0.0f, total);
    int index = kActivityCount - 1;
    for (int i = 0; i < kActivityCount; ++i) {
        if (weights[i] > 0.0f && (pick -= weights[i]) <= 0.0f) {
            index = i;
            break;
        }
    }
    recent_.push_back(index);
    if (recent_.size() > 4) recent_.erase(recent_.begin());
    plan(index, w);
}

bool Play::start(const std::string& activity, const PlayWorld& world) {
    for (int i = 0; i < kActivityCount; ++i) {
        if (activity == kActivities[i].name) {
            plan(i, world);
            return true;
        }
    }
    return false;
}

void Play::interrupt() {
    steps_.clear();
    begun_ = false;
    activity_.clear();
    velocity_ = 0.0f;
    nextPlan_ = 0.0;
}

void Play::goChat() {
    interrupt();
    wantChat_ = true;
}

// Beside somebody, on the side she comes from unless there is no room.
float Play::spotNear(float x, float other, float gap, const PlayWorld& w) const {
    const float side = x >= other ? 1.0f : -1.0f;
    const float spot = other + side * gap;
    if (spot >= w.left && spot <= w.right) return spot;
    return std::clamp(other - side * gap, w.left, w.right);
}

void Play::travel(const PlayWorld& w, Human& body, float* x, float target, float speed) {
    const float distance = target - *x;
    // Brake in time, so that she arrives instead of stopping dead.
    const float brake = std::sqrt(2.0f * 5.0f * w.metre * std::abs(distance));
    const float want = std::copysign(std::min(speed * w.metre, brake), distance);
    const float change = 6.5f * w.metre * w.dt;
    velocity_ += std::clamp(want - velocity_, -change, change);
    float moved = velocity_ * w.dt;
    if (std::abs(moved) > std::abs(distance) && moved * distance > 0.0f) moved = distance;
    *x = std::clamp(*x + moved, w.left, w.right);
    if (std::abs(distance) > 2.0f) facing_ = distance > 0.0f ? 1.0f : -1.0f;
    const float pace = std::abs(velocity_) / w.metre;
    // Not a full profile: her face stays visible while she runs.
    body.setHeading(facing_ * (pace > 1.0f ? 1.22f : 1.0f));
    body.setSpeed(pace);
}

void Play::rest(Human& body, float heading) {
    velocity_ = 0.0f;
    body.setSpeed(0.0f);
    body.setWings(false);
    body.setHeading(heading);
}

void Play::begin(const PlayWorld& w, Human& body, float x, Wish* wish) {
    using Kind = Step::Kind;
    using To = Step::To;
    const Step& s = steps_.front();
    begun_ = true;
    focus_ = s.focus;
    stepEnds_ = w.now + s.seconds;
    switch (s.kind) {
    case Kind::Go: {
        const float width = w.right - w.left;
        if (s.to == To::Left) target_ = w.left + width * random(0.0f, 0.12f);
        if (s.to == To::Right) target_ = w.right - width * random(0.0f, 0.12f);
        if (s.to == To::Anywhere) {
            // Somewhere that is worth the run.
            target_ = w.left + width * random(0.0f, 1.0f);
            if (std::abs(target_ - x) < width * 0.25f) target_ = x + (x < w.left + width * 0.5f ? 0.4f : -0.4f) * width;
        }
        if (s.to == To::AwayFromCat) {
            const float room = random(1.6f, 2.6f) * w.metre;
            // Through to the other side when there is space, else back out.
            const float side = x < w.cat.x ? 1.0f : -1.0f;
            target_ = w.cat.x + side * room;
            if (target_ < w.left || target_ > w.right) target_ = w.cat.x - side * room;
        }
        target_ = std::clamp(target_, w.left, w.right);
        body.setWings(s.wings);
        stepEnds_ = w.now + 20.0; // never get stuck behind something
        break;
    }
    case Kind::Do:
        if (s.line.gesture != Gesture::None) body.gesture(s.line.gesture, w.now, s.seconds);
        body.mood(s.line.mood, w.now, s.seconds + 0.6);
        if (s.hops > 0) body.hop(w.now + 0.1, s.hops);
        if (*s.line.text) {
            wish->say = &s.line;
            wish->seconds = s.seconds;
        }
        break;
    case Kind::Cue: {
        CatRequest request = s.cat;
        request.side = x < w.cat.x ? -1.0f : 1.0f;
        if (request.cue == CatCue::Flee) {
            // Away from her, unless that leads straight into the screen edge.
            const float room = request.side > 0.0f ? w.cat.x - w.left : w.right - w.cat.x;
            if (room < 2.0f * w.metre) request.side = -request.side;
        }
        wish->cat.push_back(request);
        stepEnds_ = w.now + 0.25; // she sees it happen, then goes on
        break;
    }
    case Kind::Chat:
        wish->chat = s.talk;
        wish->anyChat = s.talk == nullptr;
        stepEnds_ = w.now + 0.5;
        break;
    case Kind::Chase: break;
    }
}

void Play::update(const PlayWorld& w, Human& body, float* x, Wish* wish) {
    using Kind = Step::Kind;
    using To = Step::To;
    if (steps_.empty()) {
        if (nextPlan_ == 0.0) nextPlan_ = w.now + 0.4;
        if (w.now < nextPlan_) {
            rest(body, facing_ * 0.45f);
            return;
        }
        choose(w);
    }
    // The cat turned to the person, fell asleep or left: that game is over.
    if (steps_.front().needsCat && (!w.cat.present || w.cat.busy || w.cat.asleep)) {
        interrupt();
        return;
    }
    if (!begun_) begin(w, body, *x, wish);

    const Step& s = steps_.front();
    const auto headingTo = [&](float other) {
        const float d = other - *x;
        return std::copysign(std::min(0.75f, 0.35f + std::abs(d) / (4.0f * w.metre)), d);
    };
    bool done = false;
    if (s.kind == Kind::Go) {
        float target = target_;
        if (s.to == To::Cat) target = spotNear(*x, w.cat.x, 0.30f * w.cat.metre + 0.34f * w.metre, w);
        if (s.to == To::Mother) {
            target = spotNear(w.motherX + w.motherSide, w.motherX, 0.42f * w.motherMetre + 0.40f * w.metre, w);
        }
        travel(w, body, x, target, s.speed);
        done = std::abs(target - *x) < 3.0f || w.now > stepEnds_;
    } else if (s.kind == Kind::Chase) {
        const float gap = 0.30f * w.cat.metre + 0.34f * w.metre;
        travel(w, body, x, spotNear(*x, w.cat.x, gap, w), s.speed);
        done = w.now > stepEnds_;
    } else {
        float heading = facing_ * 0.45f;
        if (s.focus == Focus::Cat && w.cat.present) heading = headingTo(w.cat.x);
        if (s.focus == Focus::Mother && w.motherPresent) heading = headingTo(w.motherX);
        rest(body, heading);
        done = w.now >= stepEnds_ && !(s.kind == Kind::Chat && w.chatting);
    }
    if (done) {
        steps_.pop_front();
        begun_ = false;
        if (steps_.empty()) {
            activity_.clear();
            nextPlan_ = w.now + static_cast<double>(random(0.05f, 0.5f));
        }
    }
}

} // namespace cm
