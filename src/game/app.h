// The game: window, ship controls, travel between the galaxy, stellar systems and planet surfaces.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace wx {

struct Options {
    uint64_t seed = 42;
    int width = 1600, height = 900;
    bool fullscreen = false;
    bool mute = false;            // no sound
    bool cockpit = false;         // start in the cockpit view instead of the chase view
    double lookYaw = 0, lookPitch = 0;   // for scripted checks: the view turned this far from the bow, degrees to the left and up
    bool hidden = false;          // no visible window (for screenshots)
    bool noHud = false;           // for scripted checks: draw no HUD, so that a place is seen clean
    bool precompile = false;      // make the textures and shaders of the cache on disk, then quit
    std::string scene;            // optional starting point: far, disk, system, star, orbit, surface, tour, city, gate, gatetour, nebula, blackhole, stellarhole, activehole, capture, intergalactic, model
    bool hasGateView = false;     // stand at a chosen point of a gate site: metres east and north of the gate, then the
    double gateViewEast = 0, gateViewNorth = -27, gateViewYaw = 0, gateViewPitch = 0;   // direction looked at, in degrees
    double shipViewEast = 26.0, shipViewNorth = 24.0;   // where the "ship" scene stands, in metres from the ship
    bool load = false;            // start from the saved position (and its seed)
    bool lostEarth = false;       // start the "Find Earth" quest stranded on the Milky Way outer arm
    std::string saveFile;         // file positions are saved in and loaded from; empty: the user's data directory
    double saveAt = -1;           // for scripted checks: save the position after this many seconds
    double walkMS = 0;            // for scripted checks: on foot, walk straight ahead at this speed, in metres per second
    std::string menu;             // open this menu at the start: main, audio, keys or galaxy (for scripted checks)
    int lesson = 0;               // play this lesson of the tutorial, from 1 (0: none)
    std::string panels;           // for scripted checks: panels shown at the start, a list of help, details, directory, discoverers, naming, chat and console
    std::string settingsFile;     // file the sound levels and the keys are kept in; empty: the user's configuration directory
    std::string bookmarksFile;    // file the bookmarked places are kept in; empty: beside the saved position
    std::string knownFile;        // file what the probes found is kept in; empty: beside the saved position
    int probeScans = 0;           // for scripted checks: launch the probes and scan this many times, following the best signature down the radius steps
    int probeStep = 0;            // the radius step the first of those scans uses
    std::string progressFile;     // file what the pilot gathered is kept in; empty: beside the saved position
    bool playRules = false;       // a scripted scene plays by the rules: dormant gates, fuel, materials
    struct KeyPress {
        double at = 0;            // seconds into the run
        std::string action;       // as the settings file names it
        double seconds = 0;       // how long it stays down
    };
    std::vector<KeyPress> presses;   // for scripted checks: keys pressed by themselves
    bool fog = false;             // for scripted checks: a scene knows no more than a pilot would (no city found in advance)
    int portraitWho = -1;         // the `portrait` scene: which of the four figures to stand in front of (-1: all of them)
    double portraitDistance = 1.2;   // and how far from them, in metres
    int portraitFirst = 0;        // and which figure of the cast is the first of the row
    std::string era;              // on the world of the gate, this era instead of its own: prehistoric, medieval, industrial or scifi
    std::string people;           // every world with a civilization built by this people: human, oomri, vessik or taluun
    std::string state;            // and this state: wild, ruins, outpost or metropolis
    std::string gateStyle;        // optional portal style override: "arch" or "relay" (empty: automatic from site)
    std::string outpostStyle = "orbital";   // outpost architectural style: orbital, frontier or monolith
    std::string settlement = "village";   // the `settlement` scene: the kind of settlement it starts at
    double settlementViewM = 0, settlementViewHeightM = 0;   // and from how far and how high (0: framed)
    std::string modelFile;        // the `model` scene: this model file, loaded besides those of the assets
    std::string prefab;           // the `model` scene: this prefab (or model) of the library instead
    std::string modelCamera;      // the `model` scene: "x,y,z,yaw,pitch,fov" of the camera (metres of the site, degrees); empty: framed
    uint64_t modelSeed = 0;       // the `model` scene: draws the variant, the optional parts and the tint that are shown
    int modelTextureSize = 2048;  // larger pictures of the models are halved until they fit
    bool noModels = false;        // leave the models of the assets out: everything in its built-in shapes
    std::string assetsDir;        // where the game's files are; empty: $WORMHOLE_ASSETS, or `assets` near the program
    double flyMS = 0;             // for scripted checks: fly straight ahead at this speed, in metres per second
    double starRadii = 10.0;      // the `star` scene: distance to the centre of the star, in radii of that star
    std::string starName;         // the `star` scene: this real star of the Milky Way instead of the Sun (e.g. Betelgeuse)
    double bhSpin = -1.0;         // for checks: the spin of every black hole, 0 to 0.998 (negative: its own)
    double bhRadii = 0.0;         // the `blackhole`, `stellarhole` and `activehole` scenes: distance to the hole, in Schwarzschild radii (0: where a jump ends)
    std::string planetType;       // planet wanted by the system, orbit, surface and tour scenes (e.g. "lava")
    bool hasOrbitView = false;    // the orbit scene: look at the planet from this direction (degrees from the
    double orbitViewAzimuth = 0, orbitViewElevation = 20, orbitViewDistance = 4;   // sun round its axis, above its equator) and distance (radii)
    std::string record;           // save every frame of the run into this directory (30 per simulated second)
    double recordSeconds = 40;    // length of a recording
    std::string frameLog;         // write the time of every frame, and of its slowest parts, to this file
    bool hasPosition = false;     // start at these galactic coordinates (light-years)
    double posX = 0, posY = 0, posZ = 0;
    bool hasGalaxy = false;       // start in the galaxy of this universe cell instead of the home galaxy
    long long galaxyX = 0, galaxyY = 0, galaxyZ = 0;
    bool hasJumpGalaxy = false;   // start with a hyperspace jump to the galaxy of this universe cell
    long long jumpGalaxyX = 0, jumpGalaxyY = 0, jumpGalaxyZ = 0;
    bool hasJump = false;         // start with a hyperspace jump to these galactic coordinates
    double jumpX = 0, jumpY = 0, jumpZ = 0;
    double clock = -1;            // the world's clock at the start, in game seconds (negative: zero)
    double timeScale = -1;        // game seconds per second (negative: 60, or 0 for a screenshot taken once loaded)
    double timeOfDay = -1;        // hour by the sun at the scene's place when it starts, 0 to 24 (negative: the scene's own)
    double fromHeightKm = 0;      // the lake, river and sea scenes: start in the ship, this high over the water (0: on foot on the bank)
    double slopeDeg = 0;          // the surface scene: land on ground that slopes about this many degrees under the ship (0: the landing place)
    double roughM = 0;            // and so rough that one of its legs stretches or shortens by at least this much
    bool tracePlace = false;      // for scripted checks: print every second where the pilot and the ship stand on the turning ground
    double screenshotAt = 0;      // take the screenshot after this many seconds instead of when loaded
    std::string screenshot;       // write a PPM image once everything is loaded, then quit
    double mouseX = -1, mouseY = -1;   // pretend the cursor is here (screenshots of the info bubble)
    std::string serverHost;            // multiplayer server host (empty: offline solo)
    uint16_t serverPort = 7777;        // multiplayer server port
    std::string playerName = "Pilot";  // display name sent on handshake
    bool offline = false;              // force offline mode even if --server is passed
    bool noShadows = false, noAmbientOcclusion = false, noBloom = false;   // lighting effects turned off whatever the settings say
    bool noTemporalAA = false;         // no temporal antialiasing, whatever the settings say
    int antialiasing = 0;              // samples per pixel (1, 2, 4 or 8); 0: as the settings say
    std::string ship;                  // the ship's design for this run, "modern" or "classic"; empty: as the settings say
};

// Runs the game until the window is closed. Returns a process exit code.
int runGame(const Options& options);

}  // namespace wx
