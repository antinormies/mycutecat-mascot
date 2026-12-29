#include "smalltalk.h"

namespace cm {

const std::vector<Talk>& conversations() {
    using G = Gesture;
    using M = Mood;
    static const std::vector<Talk> all = {
        {{kDaughter, "Mama, why is the screen so bright?", G::Point, M::Curious},
         {kMother, "Someone is working hard behind it.", G::Explain, M::Calm},
         {kDaughter, "Should we be quiet, then?", G::None, M::Shy},
         {kMother, "Just a little. Small voices.", G::Clasp, M::Happy},
         {kDaughter, "Okay! ...I mean, okay.", G::Cheer, M::Laughing}},
        {{kDaughter, "I drew us today!", G::Cheer, M::Happy},
         {kMother, "Did you? Which one is me?", G::Open, M::Curious},
         {kDaughter, "The tall one with the big smile.", G::Point, M::Proud},
         {kMother, "Then I had better keep smiling.", G::Clasp, M::Happy},
         {kDaughter, "I ran out of paper for your feet, though.", G::Shrug, M::Shy},
         {kMother, "That's all right. I can hover.", G::Open, M::Laughing}},
        {{kMother, "Did you brush your teeth?", G::HandsOnHips, M::Curious},
         {kDaughter, "Mostly.", G::Clasp, M::Shy},
         {kMother, "Mostly?", G::Think, M::Curious},
         {kDaughter, "The front ones. The rest are resting.", G::Explain, M::Proud},
         {kMother, "Let's go and wake them up together later.", G::Explain, M::Laughing}},
        {{kDaughter, "What's for dinner?", G::Twirl, M::Curious},
         {kMother, "Soup. I found a new recipe.", G::Open, M::Proud},
         {kDaughter, "Is it a brave soup?", G::Think, M::Worried},
         {kMother, "It has... character.", G::Shrug, M::Shy},
         {kDaughter, "I'll be brave too, then!", G::HandsOnHips, M::Proud},
         {kMother, "That's my girl.", G::Clasp, M::Happy}},
        {{kDaughter, "Look, there's a cat over there!", G::Point, M::Happy},
         {kMother, "So there is. She has good balance.", G::Think, M::Curious},
         {kDaughter, "Can we keep her?", G::Clasp, M::Shy},
         {kMother, "I think she already lives here.", G::Explain, M::Calm},
         {kDaughter, "Then WE are the guests!", G::Cheer, M::Laughing}},
        {{kMother, "You're standing very straight today.", G::Explain, M::Curious},
         {kDaughter, "I'm practising being tall.", G::HandsOnHips, M::Proud},
         {kMother, "And how is it going?", G::Think, M::Curious},
         {kDaughter, "Slowly.", G::Shrug, M::Calm},
         {kMother, "That's how everyone does it.", G::Clasp, M::Happy}},
        {{kDaughter, "Mama, are you tired?", G::None, M::Worried},
         {kMother, "A little. It was a long day.", G::Clasp, M::Sleepy},
         {kDaughter, "You can borrow some of my energy.", G::Open, M::Happy},
         {kMother, "How much do you have?", G::Think, M::Curious},
         {kDaughter, "Too much!", G::Cheer, M::Laughing}},
        {{kDaughter, "I counted all the windows up there.", G::Point, M::Proud},
         {kMother, "How many did you get?", G::Open, M::Curious},
         {kDaughter, "Seven. Then one closed, so I started over.", G::Shrug, M::Worried},
         {kMother, "Counting things that move is advanced work.", G::Explain, M::Calm},
         {kDaughter, "I'm very advanced.", G::HandsOnHips, M::Proud}},
        {{kMother, "What did you learn at school?", G::Explain, M::Curious},
         {kDaughter, "That worms have five hearts.", G::Open, M::Happy},
         {kMother, "Five! That's a lot of love.", G::Clasp, M::Happy},
         {kDaughter, "Teacher said it's plumbing.", G::Shrug, M::Calm},
         {kMother, "I prefer mine.", G::None, M::Laughing}},
        {{kDaughter, "Can we go to the park tomorrow?", G::Clasp, M::Shy},
         {kMother, "If it doesn't rain.", G::Explain, M::Calm},
         {kDaughter, "And if it does?", G::Think, M::Curious},
         {kMother, "Then we'll wear boots and go anyway.", G::Open, M::Happy},
         {kDaughter, "Puddles! Best plan ever!", G::Cheer, M::Happy}},
        {{kMother, "Hold still, your collar is crooked.", G::Explain, M::Calm},
         {kDaughter, "It likes being crooked.", G::Twirl, M::Laughing},
         {kMother, "Does it, now?", G::HandsOnHips, M::Curious},
         {kDaughter, "We talked about it.", G::Explain, M::Proud},
         {kMother, "Well, if you've both agreed...", G::Shrug, M::Laughing}},
        {{kDaughter, "Is your log comfy, Mama?", G::Think, M::Curious},
         {kMother, "Very. It has a lovely view of you.", G::Clasp, M::Happy},
         {kDaughter, "Can I sit there too?", G::Clasp, M::Shy},
         {kMother, "When your feet get tired, we'll swap.", G::Explain, M::Happy},
         {kDaughter, "My feet never get tired!", G::Cheer, M::Proud}},
        {{kDaughter, "Mama? What's your favourite sound?", G::None, M::Curious},
         {kMother, "Hmm. The front door, when you come home.", G::Think, M::Happy},
         {kDaughter, "Mine is the biscuit tin.", G::Explain, M::Happy},
         {kMother, "I've noticed. You hear it from two rooms away.", G::Open, M::Laughing}},
    };
    return all;
}

const std::vector<TalkLine>& daughterAlone() {
    using G = Gesture;
    using M = Mood;
    static const std::vector<TalkLine> all = {
        {kDaughter, "Mama will be here soon.", G::Clasp, M::Calm},
        {kDaughter, "La la la...", G::Twirl, M::Happy},
        {kDaughter, "I can stand on this line forever.", G::HandsOnHips, M::Proud},
        {kDaughter, "Hmm. What does that button do?", G::Think, M::Curious},
        {kDaughter, "One, two, three... I lost count.", G::Shrug, M::Laughing},
        {kDaughter, "The floor is very flat here.", G::Explain, M::Curious},
        {kDaughter, "Is it snack time yet?", G::Open, M::Curious},
    };
    return all;
}

} // namespace cm
