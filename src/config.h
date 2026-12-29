#pragma once
// User configuration at $XDG_CONFIG_HOME/catmascot/config.ini and the
// per-user autostart entry. Small, dependency-free, tolerant parser.

#include <string>

namespace cm {

struct Config {
    float xFrac = 0.5f;      // window centre as a fraction of screen width
    float zoom = 1.0f;       // 0.75 .. 1.40
    bool typingEnabled = true;
    bool musicEnabled = true;
    bool alwaysOnTop = true;
    bool clickable = true;
    std::string modelPath;   // empty = auto-detect

    // The mother and daughter at the left edge of the screen.
    bool familyEnabled = true;
    std::string motherPath;   // empty = auto-detect
    std::string daughterPath; // empty = auto-detect
    float motherX = 0.07f;    // centre as a fraction of screen width
    float motherLift = 0.0f;  // height above the bottom edge, same for height
    float motherZoom = 0.0f;  // 0.5 .. 2, 0 = as big as the cat
    float daughterZoom = 0.0f;

    // Chat through the gateway. Off means no network traffic at all.
    bool chatEnabled = true;
    bool chatterEnabled = false; // may start talking herself; every reply costs credits
    std::string gatewayUrl = "https://gateway.dream-team.works";

    // Missing file is not an error (defaults are used).
    bool load(std::string* error);
    bool save(std::string* error) const;

    bool autostartEnabled() const;
    bool setAutostart(bool enabled, std::string* error) const;

    static std::string configDir();
    static std::string configPath();
    static std::string autostartPath();
    static std::string gatewayKeyPath();
    // $CATMASCOT_GATEWAY_KEY, else the first line of gatewayKeyPath().
    static std::string gatewayKey();
    static std::string exePath();
    static std::string exeDir();

    // Resolution order: explicit modelPath, $CATMASCOT_MODEL, installed
    // ../share/cat.glb, ./assets/cat.glb, repo assets. Empty if none exist.
    std::string resolveModelPath() const;
    // The same places for family/mother.glb and family/daughter.glb.
    std::string resolveMotherPath() const;
    std::string resolveDaughterPath() const;
};

} // namespace cm
