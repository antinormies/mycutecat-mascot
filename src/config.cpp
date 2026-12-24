#include "config.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <system_error>
#include <unistd.h>
#include <vector>

namespace fs = std::filesystem;

namespace cm {
namespace {

std::string envOr(const char* name, const std::string& fallback) {
    const char* value = std::getenv(name);
    return (value && *value) ? std::string(value) : fallback;
}

std::string trim(std::string text) {
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front()))) {
        text.erase(text.begin());
    }
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back()))) {
        text.pop_back();
    }
    return text;
}

bool parseBool(const std::string& value, bool fallback) {
    std::string v;
    v.reserve(value.size());
    for (char c : value) {
        v.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    if (v == "1" || v == "true" || v == "yes" || v == "on") {
        return true;
    }
    if (v == "0" || v == "false" || v == "no" || v == "off") {
        return false;
    }
    return fallback;
}

float parseFloat(const std::string& value, float fallback) {
    try {
        return std::stof(value);
    } catch (...) {
        return fallback;
    }
}

// First existing file of: the override, then `name` next to the installed
// binary, in the repo, and in the working directory.
std::string findAsset(const std::vector<std::string>& overrides, const std::string& name) {
    std::vector<std::string> candidates;
    for (const std::string& path : overrides) {
        if (!path.empty()) {
            candidates.push_back(path);
        }
    }
    const std::string dir = Config::exeDir();
    if (!dir.empty()) {
        for (const char* place : {"/../share/", "/assets/", "/../assets/", "/../../assets/"}) {
            candidates.push_back(dir + place + name);
        }
    }
    candidates.push_back("assets/" + name);
    candidates.push_back(name);

    std::error_code ec;
    for (const std::string& candidate : candidates) {
        if (fs::is_regular_file(candidate, ec)) {
            return fs::weakly_canonical(candidate, ec).string();
        }
    }
    return {};
}

} // namespace

std::string Config::configDir() {
    return envOr("XDG_CONFIG_HOME", envOr("HOME", "/tmp") + "/.config") + "/catmascot";
}

std::string Config::configPath() {
    return configDir() + "/config.ini";
}

std::string Config::autostartPath() {
    return envOr("XDG_CONFIG_HOME", envOr("HOME", "/tmp") + "/.config") +
           "/autostart/catmascot.desktop";
}

std::string Config::gatewayKeyPath() {
    return configDir() + "/gateway.key";
}

std::string Config::gatewayKey() {
    std::string key = envOr("CATMASCOT_GATEWAY_KEY", "");
    if (key.empty()) {
        std::ifstream in(gatewayKeyPath());
        std::getline(in, key);
    }
    return trim(key);
}

std::string Config::exePath() {
    std::error_code ec;
    fs::path p = fs::read_symlink("/proc/self/exe", ec);
    if (ec || p.empty()) {
        return {};
    }
    return p.string();
}

std::string Config::exeDir() {
    const std::string exe = exePath();
    if (exe.empty()) {
        return {};
    }
    return fs::path(exe).parent_path().string();
}

bool Config::load(std::string* error) {
    if (error) {
        error->clear();
    }
    std::ifstream in(configPath());
    if (!in) {
        return true; // defaults
    }

    std::string line;
    while (std::getline(in, line)) {
        line = trim(line);
        if (line.empty() || line[0] == '#' || line[0] == ';' || line[0] == '[') {
            continue;
        }
        const std::size_t eq = line.find('=');
        if (eq == std::string::npos) {
            continue;
        }
        const std::string key = trim(line.substr(0, eq));
        const std::string value = trim(line.substr(eq + 1));
        if (key == "x_frac") {
            xFrac = parseFloat(value, xFrac);
        } else if (key == "zoom") {
            zoom = parseFloat(value, zoom);
        } else if (key == "typing") {
            typingEnabled = parseBool(value, typingEnabled);
        } else if (key == "music") {
            musicEnabled = parseBool(value, musicEnabled);
        } else if (key == "always_on_top") {
            alwaysOnTop = parseBool(value, alwaysOnTop);
        } else if (key == "clickable") {
            clickable = parseBool(value, clickable);
        } else if (key == "chat") {
            chatEnabled = parseBool(value, chatEnabled);
        } else if (key == "chatter") {
            chatterEnabled = parseBool(value, chatterEnabled);
        } else if (key == "gateway_url" && !value.empty()) {
            gatewayUrl = value;
        } else if (key == "model") {
            modelPath = value;
        } else if (key == "family") {
            familyEnabled = parseBool(value, familyEnabled);
        } else if (key == "mother_model") {
            motherPath = value;
        } else if (key == "daughter_model") {
            daughterPath = value;
        } else if (key == "mother_x") {
            motherX = parseFloat(value, motherX);
        } else if (key == "mother_lift") {
            motherLift = parseFloat(value, motherLift);
        } else if (key == "mother_zoom") {
            motherZoom = parseFloat(value, motherZoom);
        } else if (key == "daughter_zoom") {
            daughterZoom = parseFloat(value, daughterZoom);
        }
    }

    if (!std::isfinite(xFrac)) xFrac = 0.5f;
    if (!std::isfinite(zoom)) zoom = 1.0f;
    xFrac = std::clamp(xFrac, 0.08f, 0.92f);
    zoom = std::clamp(zoom, 0.75f, 1.25f);
    if (!std::isfinite(motherX)) motherX = 0.07f;
    if (!std::isfinite(motherLift)) motherLift = 0.0f;
    motherX = std::clamp(motherX, 0.0f, 1.0f);
    motherLift = std::clamp(motherLift, 0.0f, 1.0f);
    for (float* size : {&motherZoom, &daughterZoom}) {
        *size = std::isfinite(*size) && *size > 0.0f ? std::clamp(*size, 0.5f, 2.0f) : 0.0f;
    }
    return true;
}

bool Config::save(std::string* error) const {
    if (error) {
        error->clear();
    }
    std::error_code ec;
    fs::create_directories(configDir(), ec);
    if (ec) {
        if (error) {
            *error = "cannot create " + configDir() + ": " + ec.message();
        }
        return false;
    }

    const std::string path = configPath();
    const std::string tmp = path + ".tmp";
    {
        std::ofstream out(tmp, std::ios::trunc);
        if (!out) {
            if (error) {
                *error = "cannot write " + tmp;
            }
            return false;
        }
        out << "# CatMascot configuration\n"
            << "x_frac=" << xFrac << "\n"
            << "zoom=" << zoom << "\n"
            << "typing=" << (typingEnabled ? 1 : 0) << "\n"
            << "music=" << (musicEnabled ? 1 : 0) << "\n"
            << "always_on_top=" << (alwaysOnTop ? 1 : 0) << "\n"
            << "clickable=" << (clickable ? 1 : 0) << "\n"
            << "chat=" << (chatEnabled ? 1 : 0) << "\n"
            << "chatter=" << (chatterEnabled ? 1 : 0) << "\n"
            << "gateway_url=" << gatewayUrl << "\n"
            << "family=" << (familyEnabled ? 1 : 0) << "\n"
            << "mother_x=" << motherX << "\n"
            << "mother_lift=" << motherLift << "\n"
            << "mother_zoom=" << motherZoom << "\n"
            << "daughter_zoom=" << daughterZoom << "\n";
        if (!modelPath.empty()) {
            out << "model=" << modelPath << "\n";
        }
        if (!motherPath.empty()) {
            out << "mother_model=" << motherPath << "\n";
        }
        if (!daughterPath.empty()) {
            out << "daughter_model=" << daughterPath << "\n";
        }
        if (!out) {
            if (error) {
                *error = "write failed for " + tmp;
            }
            return false;
        }
    }
    fs::rename(tmp, path, ec);
    if (ec) {
        if (error) {
            *error = "cannot replace " + path + ": " + ec.message();
        }
        return false;
    }
    return true;
}

bool Config::autostartEnabled() const {
    std::error_code ec;
    return fs::exists(autostartPath(), ec);
}

bool Config::setAutostart(bool enabled, std::string* error) const {
    if (error) {
        error->clear();
    }
    std::error_code ec;
    const std::string path = autostartPath();
    if (!enabled) {
        fs::remove(path, ec);
        return !ec;
    }
    fs::create_directories(fs::path(path).parent_path(), ec);
    if (ec) {
        if (error) {
            *error = ec.message();
        }
        return false;
    }
    std::string exe = exePath();
    if (exe.empty()) {
        exe = "catmascot";
    }
    std::ofstream out(path, std::ios::trunc);
    if (!out) {
        if (error) {
            *error = "cannot write " + path;
        }
        return false;
    }
    out << "[Desktop Entry]\n"
        << "Type=Application\n"
        << "Name=CatMascot\n"
        << "Comment=A tiny 3D cat that reacts to your typing and music\n"
        << "Exec=\"" << exe << "\" --background\n"
        << "Icon=catmascot\n"
        << "Terminal=false\n"
        << "X-KDE-autostart-after=panel\n"
        << "X-KDE-autostart-phase=2\n";
    return static_cast<bool>(out);
}

std::string Config::resolveModelPath() const {
    return findAsset({modelPath, envOr("CATMASCOT_MODEL", "")}, "cat.glb");
}

std::string Config::resolveMotherPath() const {
    return findAsset({motherPath}, "family/mother.glb");
}

std::string Config::resolveDaughterPath() const {
    return findAsset({daughterPath}, "family/daughter.glb");
}

} // namespace cm
