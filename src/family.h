#pragma once
// The mother, who sits where she was put, and the daughter, who runs around the
// bottom of the desktop playing with her and the cat. Owns their models, motion,
// bubbles and conversations; the windows around them live in family_window.
// Everything is in physical pixels from the bottom-left of the work area.

#include <memory>
#include <string>
#include <vector>

#include "play.h"

namespace cm {

constexpr float kMinFamilyZoom = 0.5f;
constexpr float kMaxFamilyZoom = 2.0f;

struct FamilyRect {
    int x = 0; // from the left of the work area (or of the window)
    int y = 0; // from its top
    int width = 0;
    int height = 0;
    bool operator==(const FamilyRect&) const = default;
};

class Family {
public:
    Family();
    ~Family();
    Family(const Family&) = delete;
    Family& operator=(const Family&) = delete;

    // Either path may be empty or unusable: whoever loads is shown. False when
    // nobody could be loaded. `error` collects every problem either way.
    bool load(const std::string& motherPath, const std::string& daughterPath, std::string* error);
    bool present(int who) const; // kMother or kDaughter
    int members() const;

    // GL: each member is drawn in a context of her own, current for the call.
    bool initGl(int who, std::string* error);
    void shutdownGl(int who);
    void draw(int who, int fbWidth, int fbHeight, float deviceScale);

    void setDesktop(float width, float height);
    void setCat(const CatView& cat);
    void update(double now, double dt);

    void setZoom(int who, float zoom);
    float zoom(int who) const;
    void place(int who, float x, float lift); // lift: height above the floor
    float x(int who) const;
    float lift(int who) const;
    void setHeld(int who, bool held);         // carried by the mouse
    FamilyRect window(int who) const;         // where her window belongs
    FamilyRect body(int who) const;           // the part of it that she fills

    // What the daughter's games ask of the cat since the last call.
    std::vector<CatRequest> takeCatRequests();

    // Starts a conversation: the daughter runs to her mother first.
    void talk(double now);
    bool play(const std::string& activity);   // start a game by name
    bool talking() const;
    bool lively(int who) const;               // needs the full frame rate
    std::string debugState(double now) const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace cm
