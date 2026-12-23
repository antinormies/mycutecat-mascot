#pragma once
// Speech bubbles + floating glyph particles drawn in 2D over the 3D cat.
// Text is rendered with Pango/Cairo into GL textures. Main thread + current GL
// context only. Contract: do not change signatures unilaterally.

#include <memory>
#include <string>

#include <glm/glm.hpp>

namespace cm {

enum class OverlayGlyph { Note, Heart, Bang, Zzz };

class Overlay {
public:
    Overlay();
    ~Overlay();
    Overlay(const Overlay&) = delete;
    Overlay& operator=(const Overlay&) = delete;

    bool init(std::string* error);
    void shutdown();

    // Shows a bubble above the head. holdSeconds includes fade in/out.
    // Longer texts wrap at a readable width; keep copy short.
    void say(const std::string& utf8, double nowSeconds, float holdSeconds);

    // Like say(), but replaces the visible and queued bubbles at once.
    void show(const std::string& utf8, double nowSeconds, float holdSeconds);

    // Spawns 1..8 floating glyphs near the head.
    void emit(OverlayGlyph glyph, double nowSeconds, int count = 1);
    void clear();
    void clearBubbles(); // keeps floating glyphs

    void update(double nowSeconds);

    // fbWidth/fbHeight are physical pixels. deviceScale is physical pixels per
    // logical pixel (normally 2). headPx is the top-of-head anchor in physical
    // pixels, origin top-left.
    void draw(int fbWidth, int fbHeight, float deviceScale, const glm::vec2& headPx);

    bool bubbleActive() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace cm
