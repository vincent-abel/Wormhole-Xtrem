#include "game/settings.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "core/paths.h"

namespace wx {

namespace {

// GLFW key codes used here (GLFW/glfw3.h): letters and digits are their ASCII codes.
constexpr int kSpace = 32, kLeftBracket = 91, kRightBracket = 93, kTab = 258, kPageUp = 266, kPageDown = 267, kF1 = 290, kLeftShift = 340;

const ActionInfo kActions[kActionCount] = {
    {"forward", "Forward", 'W'},
    {"back", "Back", 'S'},
    {"left", "Left", 'A'},
    {"right", "Right", 'D'},
    {"up", "Up", 'R'},
    {"down", "Down", 'F'},
    {"roll_left", "Roll left", 'Q'},
    {"roll_right", "Roll right", 'E'},
    {"fast", "Ten times faster / run", kLeftShift},
    {"jump", "Hyperspace jump", 'J'},
    {"abort", "Abort jump / clear target", 'X'},
    {"jump_further", "Free jump: further", kPageUp},
    {"jump_nearer", "Free jump: nearer", kPageDown},
    {"target_centre", "Target the galaxy's centre", 'G'},
    {"level", "Level with the horizon", 'H'},
    {"view", "Chase / cockpit view", 'V'},
    {"camera_back", "Camera behind the ship", 'B'},
    {"mouse_look", "Capture the mouse", kTab},
    {"interact", "Leave / board / use", 'E'},
    {"call_ship", "Call the ship", 'C'},
    {"darker", "Darker stars", kLeftBracket},
    {"brighter", "Brighter stars", kRightBracket},
    {"help", "Show the controls", kF1},
    {"details", "Flight details", kF1 + 1},
    {"save", "Save the position", kF1 + 4},
    {"load", "Load the position", kF1 + 8},
    {"bookmark", "Bookmark this place", 'N'},
    {"bookmarks_list", "Bookmarks list", 'O'},
    {"chat", "Open the chat", 'T'},
    {"directory", "Public beacons list", 'L'},
    {"claim_parcel", "Claim a parcel (on foot)", 'P'},
    {"build_mode", "Build mode (on foot)", 'K'},
    {"dscan", "Directional scanner", 'Y'},
    {"probes", "Launch / recall the probes", 'U'},
    {"probe_scan", "Scan with the probes", 'I'},
    {"probe_wider", "Probes: wider radius", ','},
    {"probe_tighter", "Probes: tighter radius", '.'},
    {"probe_next", "Probes: centre on the next signature", '/'},
    {"probe_formation", "Probes: Tetra 4 / Pinpoint 8", 'Z'},
    {"name_world", "Name this world", kF1 + 2},
    {"contracts", "Contracts & market", 'M'},
    {"tutorial_next", "Tutorial: next step or lesson", kF1 + 3},
};

}  // namespace

const ActionInfo& actionInfo(Action action) { return kActions[int(action)]; }

Settings::Settings() {
    for (int i = 0; i < kActionCount; ++i) key[i] = kActions[i].defaultKey;
}

std::string keyName(int key) {
    if ((key >= 'A' && key <= 'Z') || (key >= '0' && key <= '9')) return std::string(1, char(key));
    if (key >= kF1 && key < kF1 + 25) return "F" + std::to_string(key - kF1 + 1);
    if (key >= 320 && key <= 329) return "Keypad " + std::to_string(key - 320);
    switch (key) {
        case kSpace: return "Space";
        case 39: return "'";
        case 44: return ",";
        case 45: return "-";
        case 46: return ".";
        case 47: return "/";
        case 59: return ";";
        case 61: return "=";
        case kLeftBracket: return "[";
        case 92: return "\\";
        case kRightBracket: return "]";
        case 96: return "`";
        case 257: return "Enter";
        case kTab: return "Tab";
        case 259: return "Backspace";
        case 260: return "Insert";
        case 261: return "Delete";
        case 262: return "Right";
        case 263: return "Left";
        case 264: return "Down";
        case 265: return "Up";
        case kPageUp: return "Page Up";
        case kPageDown: return "Page Down";
        case 268: return "Home";
        case 269: return "End";
        case 280: return "Caps Lock";
        case 330: return "Keypad .";
        case 331: return "Keypad /";
        case 332: return "Keypad *";
        case 333: return "Keypad -";
        case 334: return "Keypad +";
        case 335: return "Keypad Enter";
        case kLeftShift: return "Left Shift";
        case 341: return "Left Ctrl";
        case 342: return "Left Alt";
        case 344: return "Right Shift";
        case 345: return "Right Ctrl";
        case 346: return "Right Alt";
        default: return "Key " + std::to_string(key);
    }
}

std::string defaultSettingsPath() {
    std::string base;
#ifdef _WIN32
    if (const std::string appData = environment("APPDATA"); !appData.empty()) return appData + "/wormhole-xtrem/settings.txt";
#endif
    if (const std::string config = environment("XDG_CONFIG_HOME"); !config.empty()) base = config;
    else if (const std::string home = environment("HOME"); !home.empty()) base = home + "/.config";
    else base = ".";
    return base + "/wormhole-xtrem/settings.txt";
}

bool writeSettings(const std::string& path, const Settings& s, std::string& error) {
    std::error_code ec;
    const std::filesystem::path file = fsPath(path);
    if (file.has_parent_path()) std::filesystem::create_directories(file.parent_path(), ec);
    std::ofstream out(fsPath(path), std::ios::trunc);
    if (!out) {
        error = "cannot write " + path;
        return false;
    }
    out << "wormhole-xtrem settings 1\n";
    out << "volume_master " << s.master << "\n";
    out << "volume_music " << s.music << "\n";
    out << "volume_effects " << s.effects << "\n";
    for (int i = 0; i < kActionCount; ++i) out << "key_" << kActions[i].id << " " << s.key[i] << "\n";
    out << "graphics_shadows " << (s.shadows ? 1 : 0) << "\n";
    out << "graphics_ambient_occlusion " << (s.ambientOcclusion ? 1 : 0) << "\n";
    out << "graphics_bloom " << (s.bloom ? 1 : 0) << "\n";
    out << "graphics_temporal_aa " << (s.temporalAA ? 1 : 0) << "\n";
    out << "graphics_antialiasing " << s.antialiasing << "\n";
    out << "ship_design " << shipDesignId(s.ship) << "\n";
    if (!s.server.empty()) out << "multiplayer_server " << s.server << "\n";
    if (!s.playerName.empty()) out << "multiplayer_name " << s.playerName << "\n";
    out.flush();
    if (!out) {
        error = "cannot write " + path;
        return false;
    }
    return true;
}

bool readSettings(const std::string& path, Settings& s, std::string& error) {
    std::ifstream in(fsPath(path));
    if (!in) {
        error = "no settings at " + path;
        return false;
    }
    auto level = [](double v) { return float(v < 0 ? 0 : (v > 1 ? 1 : v)); };
    std::string line;
    while (std::getline(in, line)) {
        std::istringstream words(line);
        std::string name;
        if (!(words >> name)) continue;
        if (name == "ship_design") {
            std::string id;
            words >> id;
            parseShipDesign(id, s.ship);      // an unknown design keeps the one there was
            continue;
        }
        if (name == "multiplayer_server" || name == "multiplayer_name") {
            std::string text;
            words >> text;      // one word: neither an address nor a name holds spaces
            (name == "multiplayer_server" ? s.server : s.playerName) = text;
            continue;
        }
        double value = 0;
        if (!(words >> value)) continue;
        if (name == "volume_master") s.master = level(value);
        else if (name == "volume_music") s.music = level(value);
        else if (name == "volume_effects") s.effects = level(value);
        else if (name == "graphics_shadows") s.shadows = value != 0;
        else if (name == "graphics_ambient_occlusion") s.ambientOcclusion = value != 0;
        else if (name == "graphics_bloom") s.bloom = value != 0;
        else if (name == "graphics_temporal_aa") s.temporalAA = value != 0;
        else if (name == "graphics_antialiasing") s.antialiasing = value >= 8 ? 8 : (value >= 4 ? 4 : (value >= 2 ? 2 : 1));
        else if (name.rfind("key_", 0) == 0 && value >= 32 && value <= 348) {
            for (int i = 0; i < kActionCount; ++i)
                if (name.substr(4) == kActions[i].id) s.key[i] = int(value);
        }
    }
    return true;
}

}  // namespace wx
