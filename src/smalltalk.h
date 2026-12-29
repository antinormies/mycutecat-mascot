#pragma once
// The lines the mother and daughter say to each other. All local, no network.

#include <vector>

#include "human.h"

namespace cm {

enum Speaker { kMother = 0, kDaughter = 1 };

struct TalkLine {
    Speaker who = kDaughter;
    const char* text = "";
    Gesture gesture = Gesture::None;
    Mood mood = Mood::Calm;
};

using Talk = std::vector<TalkLine>;

// Conversations for two, and single remarks for the daughter on her own.
const std::vector<Talk>& conversations();
const std::vector<TalkLine>& daughterAlone();

} // namespace cm
