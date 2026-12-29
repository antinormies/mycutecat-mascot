#pragma once
// The two overlay windows of the family. Each hugs one character: left-drag
// moves her, the wheel or a right-drag up and down resizes her, and everywhere
// outside her body clicks pass through. GTK main thread only.

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "play.h"

namespace cm {

// Where they are and how big; what the config file remembers.
struct FamilyLayout {
    float motherX = 0.07f;    // centre as a fraction of the work area
    float motherLift = 0.0f;  // height above the floor, as a fraction of it
    float motherZoom = 1.0f;
    float daughterZoom = 1.0f;
};

class FamilyWindow {
public:
    FamilyWindow();
    ~FamilyWindow();
    FamilyWindow(const FamilyWindow&) = delete;
    FamilyWindow& operator=(const FamilyWindow&) = delete;

    // Loads the models and shows the windows. True when at least one is shown;
    // *error may still describe a model that could not be used.
    bool open(const std::string& motherPath, const std::string& daughterPath, std::string* error);
    void close(); // frees the models and all GL resources
    bool isOpen() const;

    void setLayout(const FamilyLayout& layout);
    FamilyLayout layout() const;
    // Called when the person has moved or resized one of them.
    void onLayoutChanged(std::function<void()> callback);

    void setClickable(bool clickable);
    void setOnTop(bool onTop);
    void setPaused(bool paused);

    // The daughter plays with the cat: tell her about it, carry out her wishes.
    void setCat(const CatView& cat);
    std::vector<CatRequest> takeCatRequests();

    bool talk(); // start a conversation now; false when closed
    bool play(const std::string& activity);
    std::string status() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace cm
