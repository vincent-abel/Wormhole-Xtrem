// What the player sets once and keeps: the sound levels, the keys, the lighting effects and the
// design of the ship. It is saved as a small text file in the user's configuration directory.
#pragma once
#include <string>

#include "render/ship_design.h"

namespace wx {

// What a key can be bound to. Keys are GLFW key codes; they are plain numbers here so that the
// settings can be read, written and tested without a window.
enum class Action {
    Forward, Back, Left, Right, Up, Down, RollLeft, RollRight, Fast,
    Jump, Abort, JumpFurther, JumpNearer, TargetCentre, LevelHorizon,
    View, CameraBack, MouseLook, Interact, CallShip,
    Darker, Brighter, Help, Details, Save, Load, Bookmark, BookmarksList,
    Chat, Directory, ClaimParcel, BuildMode,
    DScan, Probes, ProbeScan, ProbeWider, ProbeTighter, ProbeNext, ProbeFormation,
    NameWorld,
    Contracts,
    TutorialNext,
    Count
};
constexpr int kActionCount = int(Action::Count);

struct ActionInfo {
    const char* id;       // name in the settings file
    const char* label;    // name shown in the menu
    int defaultKey;
};
const ActionInfo& actionInfo(Action action);

struct Settings {
    float master = 1.0f, music = 1.0f, effects = 1.0f;   // sound levels, 0..1
    int key[kActionCount];
    // Lighting effects, each of which can be turned off on a slow card: the sun's shadow maps, the
    // darkening of corners (ambient occlusion) and the glow round bright lights (bloom).
    bool shadows = true, ambientOcclusion = true, bloom = true;
    // Temporal antialiasing near the ground: each frame drawn a fraction of a pixel aside and blended
    // with the frames before, so that far houses and thin edges do not shimmer as the view moves.
    bool temporalAA = true;
    // The multiplayer server last joined from the menu ("host" or "host:port") and the name shown to
    // the other players. Empty server: none yet.
    std::string server;
    std::string playerName = "Pilot";
    int antialiasing = 4;     // samples per pixel on edges: 1 (off), 2, 4 or 8
    ShipDesign ship = ShipDesign::Modern;     // which of its designs the player's ship has
    Settings();
};

// Name of a key as shown in the menu: "W", "Left Shift", "Page Up"...
std::string keyName(int key);

// Where the settings are kept unless told otherwise: wormhole-xtrem/settings.txt in the user's
// configuration directory ($XDG_CONFIG_HOME, or .config in the home directory; %APPDATA% on Windows).
std::string defaultSettingsPath();

bool writeSettings(const std::string& path, const Settings& settings, std::string& error);
// Reads what the file holds; anything it does not mention keeps the value `settings` came with, and
// lines it does not understand are skipped. Returns false when the file cannot be opened.
bool readSettings(const std::string& path, Settings& settings, std::string& error);

}  // namespace wx
