// The game itself, shared by the files of src/game that define its parts (app.cpp, game_*.cpp).
// Private to src/game: the rest of the program goes through app.h.
#pragma once

#include "game/app.h"
#include <epoxy/gl.h>
#include <GLFW/glfw3.h>
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <fstream>
#include <future>
#include <optional>
#include <random>
#include <stdexcept>
#include <thread>
#include <unordered_map>
#include <vector>
#include "audio/output.h"
#include "audio/synth.h"
#include "build/parcel.h"
#include "build/placement.h"
#include "build/prefabs.h"
#include "core/disk_cache.h"
#include "core/hash.h"
#include "core/frame_trace.h"
#include "core/jobs.h"
#include "core/paths.h"
#include "galaxy/galaxy.h"
#include "galaxy/path_stars.h"
#include "galaxy/real_stars.h"
#include "galaxy/spin.h"
#include "galaxy/system.h"
#include "galaxy/universe.h"
#include "render/black_hole.h"
#include "render/build_renderer.h"
#include "render/far_galaxies.h"
#include "render/figure_assets.h"
#include "render/gl_util.h"
#include "render/ground_textures.h"
#include "render/nebula_renderer.h"
#include "render/planet_renderer.h"
#include "render/environment.h"
#include "render/post_effects.h"
#include "render/shadow_map.h"
#include "game/savegame.h"
#include "game/bookmarks.h"
#include "game/frame_pacer.h"
#include "game/input_focus.h"
#include "game/settings.h"
#include "net/client.h"
#include "net/protocol.h"
#include "planet/civilization.h"
#include "planet/collision.h"
#include "planet/site.h"
#include "render/ship_renderer.h"
#include "render/cockpit_renderer.h"
#include "render/effects_renderer.h"
#include "render/scan_renderer.h"
#include "render/site_renderer.h"
#include "render/starfield.h"
#include "render/text.h"
#include "scan/probes.h"
#include "ui/hud_style.h"
#include "world/address.h"
#include "world/types.h"

namespace wx {

inline constexpr double kFovY = 60.0 * kPi / 180.0;
// On foot the view is narrower: people stand close, and a wide angle stretches whoever is near the
// edge of the picture.
inline constexpr double kFootFovY = 48.0 * kPi / 180.0;
inline constexpr double kNearKm = 0.0005;
inline constexpr double kEnterSystemLy = 0.5;        // a system becomes "current" inside this distance
inline constexpr double kLeaveSystemLy = 0.6;
inline constexpr double kEyeHeightKm = 0.0018;
inline constexpr double kLightSpeedKmS = 299792.458;
inline constexpr double kHoverPixels = 14.0;
inline constexpr double kLightSpeedLyS = kLightSpeedKmS / kLyKm;
inline constexpr double kChargeSeconds = 1.5;
// Entering and leaving hyperspace: how long the window takes to sweep over the view, and its radius
// (in screen heights) when the drive is charged.
inline constexpr double kEnterSeconds = 0.9, kExitSeconds = 1.1, kWindowOpen = 0.13;
// Black holes, in Schwarzschild radii: gravity pulls inside the danger radius of the hole (twice its
// innermost stable orbit, or further out where its tides would tear the ship: see BlackHoleModel), and
// inside the innermost stable orbit neither the engines nor the hyperdrive can pull the ship out.
inline constexpr double kCaptureRadius = kIscoRs;
inline constexpr double kFallSeconds = 5.0;
// A screenshot taken once loaded while the ship falls (the capture scene) waits this far into the fall:
// a quarter of the way down, the shadow fills the view inside the ring of the disc, long before the
// white of the wormhole.
inline constexpr double kFallShotSeconds = 0.25 * kFallSeconds;
inline constexpr double kRecordFps = 30.0;
// Chase camera: behind and above the ship, in km.
inline constexpr double kChaseBackKm = 0.058, kChaseUpKm = 0.018;
// How near and how far Ctrl + wheel brings the chase camera, as multiples of its usual distance.
inline constexpr double kChaseNearFactor = 0.45, kChaseFarFactor = 2.6;
inline constexpr double kLeaveSeconds = 4.0;                           // the walk away from the hull after leaving the ship
inline constexpr double kHatchRightM = 10.0, kLeaveOutM = 15.0;        // where that walk starts (just clear of the hull) and ends, to the right of the ship's axis
inline constexpr double kArriveSeconds = 8.0;                          // the flight of a ship that was called
// Where the engines end, in the ship's frame (x right, y up, bow towards -z): the exhaust starts there.
inline const dvec3 kNozzlesM[3] = {{-kMainNozzleX, kMainNozzleY, kMainNozzleZ}, {kMainNozzleX, kMainNozzleY, kMainNozzleZ}, {0.0, kMainNozzleY, kMainNozzleZ}};
inline constexpr double kDescentSeconds = 24.0;
// On foot.
inline constexpr double kEyeM = 1.7, kWalkMS = 5.0, kRunMS = 11.0;
inline constexpr double kBoardRangeM = 16.0, kConsoleRangeM = 4.5;
// Gate: seconds between two lock lamps, and how long an opened gate stays open.
inline constexpr double kGateOpenSeconds = 38.0;
// A lock: the band turns for 1.1 to 2.0 s according to the way to go, then the jaws take 0.8 s to
// close.
inline constexpr double kClampSeconds = 0.8;
// Crossing a gate takes from 3 s in its tunnel, to a neighbouring cell, to 13 s across the galaxy;
// the far side is reached half-way. The light of the surface fades in the first seconds, and the
// window on the far world opens in the last ones.
inline constexpr double kTransitMinSeconds = 3.0, kTransitSpanSeconds = 10.0, kTransitMaxSeconds = 15.0;
inline constexpr double kTransitEnterSeconds = 0.55, kTransitExitSeconds = 1.1;
// How long "You have arrived" stays at the bottom once out of the gate.
inline constexpr double kArrivedNoticeSeconds = 4.0;

inline std::string fmt(const char* format, ...) {
    char buf[512];
    va_list args;
    va_start(args, format);
    std::vsnprintf(buf, sizeof buf, format, args);
    va_end(args);
    return buf;
}

inline std::string formatDistanceKm(double km) {
    if (km < 1.0) return fmt("%.1f m", km * 1000.0);
    if (km < 1.0e6) return fmt("%.0f km", km);
    if (km < 0.01 * kLyKm) return fmt("%.3f AU", km / kAuKm);
    return fmt("%.2f ly", km / kLyKm);
}
inline std::string formatSpeedKmS(double kmS) {
    if (kmS < 1.0) return fmt("%.1f m/s", kmS * 1000.0);
    if (kmS < kLightSpeedKmS) return fmt("%.0f km/s", kmS);
    if (kmS < 0.01 * kLyKm) return fmt("%.1f c", kmS / kLightSpeedKmS);
    return fmt("%.2f ly/s", kmS / kLyKm);
}

inline std::string planetShortLabel(const std::string& sysName, const Planet& p) {
    const std::string prefix = sysName + " ";
    if (p.name.size() > prefix.size() && p.name.compare(0, prefix.size(), prefix) == 0) {
        return p.name.substr(prefix.size());
    }
    return p.name;
}

inline const char* builtMaterialName(uint8_t m) {
    static const char* const kNames[kBuiltMaterialCount] = {
        "Hull Plate", "Concrete", "Brick", "Cut Stone", "Asphalt", "Paving", "Cladding", "Roof Gravel", "Lawn"
    };
    return kNames[m % kBuiltMaterialCount];
}

struct Target {
    enum class Kind { Star, Planet, Galaxy, Nebula };
    Kind kind = Kind::Star;
    StarHit star;            // Kind::Star
    int planetIndex = 0;     // Kind::Planet, of the current system
    GalaxyDesc galaxy;       // Kind::Galaxy
    size_t nebula = 0;       // Kind::Nebula, index in the current galaxy's catalogue
    std::string name;
};

class Game {
public:
    explicit Game(const Options& options);
    ~Game();
    int run();

private:
    void createTargets(int w, int h);
    void placeScene(const std::string& scene);
    bool findDemoSystem(StarHit& hit, int& planetIndex) const;
    bool findStellarHole(StarHit& hit, bool activeOnly = false) const;
    static int gateWorldAppeal(const Planet& p);
    bool tourDestination(GateAddress& out) const;
    dvec3 landingDirection(int planetIndex) const;
    Quat groundView(int planetIndex, const dvec3& dir) const;
    Quat landingView(int planetIndex, const dvec3& dir) const;

    // In the demonstration, on foot: turns the eyes towards the middle of the ring. True once they are on it.
    bool tourLookAtGate(double dt) {
        const SiteFrame f = siteFrame();
        const dvec3 here = toSiteM(sysKm_);
        const double away = std::max(std::hypot(here.x, here.z), 1.0);
        const dvec3 wish = normalize(f.east * -here.x + f.north * -here.z);
        footHeading_ = normalize(footHeading_ + (wish - footHeading_) * std::min(1.0, 3.0 * dt) + wish * 1e-6);
        // A little under the centre, so that the console stays in the picture.
        const double pitch = std::atan2(kGateCentreHeightM - 1.2 - here.y, away);
        footPitch_ += (pitch - footPitch_) * std::min(1.0, 2.0 * dt);
        return dot(footHeading_, wish) > 0.998;
    }
    void updateTour(double dt);
    void updateShipLook(double dt);
    void collideShip(const dvec3& beforeKm);
    void targetGalacticCentre();
    void targetBody(int number);
    double crowdDimming() const;
    double starLight() const;
    double eyeTarget() const;
    double starExposure() const;
    double glowGain() const;
    void saveGame();
    void addBookmark();                    // the system or planet the ship is at, or the world the probes have locked
    void addBookmarkOf(const Bookmark& b);
    void targetPlace(const Bookmark& b);   // so that the jump key goes there (see goToBookmark)
    // Whether the player knows where the city of a gate world is: a probe found it, or he went there.
    bool citySiteKnown(int planetIndex) const { return planetIndex >= 0 && planetKnown(planetIndex); }
    // What the pilot knows (game/savegame.h): until a probe locks a system or a world at 100 %, or he
    // goes there or bookmarks it, the tooltips show only what a telescope tells, and its gate, its
    // civilization and its city stay hidden. Sol and its planets are known from the start.
    bool placeKnown(const GalaxyCell& galaxy, const StarId& star, int planet) const;
    bool systemKnown(const StarId& star) const { return placeKnown(frame_.cell, star, -1); }
    bool planetKnown(int planetIndex) const { return inSystem_ && placeKnown(frame_.cell, system_.id, planetIndex); }
    // Learns a place (a world brings its system); true when it was new. Kept on disk at once.
    bool markKnown(const GalaxyCell& galaxy, const StarId& star, int planet);
    void noteVisits();                     // the system the ship is in, and the world it flies close to
    KnownPlaces known_;
    std::string knownPath_;                // where they are kept; empty: nowhere (scripted runs)
    bool sceneKnowsSites_ = false;         // a scripted scene knows the gate world of every system it enters
    // The scanner (scan/probes.h). Between the stars it works at the galactic scale, in light-years
    // round the ship; inside a system at the system scale, in AU from its star.
    ScanScale scanScale() const { return inSystem_ ? ScanScale::System : ScanScale::Galactic; }
    dvec3 scanShipPos() const { return inSystem_ ? sysKm_ / kAuKm : gal_; }
    // The signatures of the gate systems round a point of the galaxy. The cells are worked out a few
    // a frame and kept, so that opening the scanner never stalls the picture: `missing` counts those
    // still to do.
    std::vector<Signature> galacticSignaturesNear(const dvec3& centreLy, double rangeLy, int& missing);
    std::vector<Signature> systemSignaturesHere() const;   // the worlds of this system, with the civilization shown on them
    std::vector<Signature> scanSignatures(const dvec3& centre, double range, int& missing);   // at the current scale
    // What is known of a signature: its best lock (100 once its world is known) and where it was placed.
    ScanResult scanView(const Signature& sig) const;
    std::string scanDistance(const dvec3& from, const dvec3& to) const;
    void updateScanner();
    float drawScanPanel(float x, float y);    // returns the bottom of what it drew
    bool dscanOpen_ = false;
    std::vector<Signature> dscan_;         // what the directional scanner sees, nearest first
    int dscanMissing_ = 0;                 // cells it has still to look at
    double dscanAt_ = -1e9;                // when the list was last made
    std::unordered_map<CellKey, std::optional<Signature>, CellKeyHash> sigCells_;
    GalaxyCell sigCellsGalaxy_;
    uint64_t sigCellsSeed_ = 0;
    ProbeScanner galacticScanner_, systemScanner_;
    // The probes: a formation launched from the ship, which stays at the scale (and, inside a system,
    // in the system) it was launched in. A scan takes the formation's cooldown; its results come at the end.
    struct Probes {
        bool out = false;
        ScanScale scale = ScanScale::Galactic;
        ProbeFormation f;
        Formation kind = Formation::Tetra4;     // the one the next launch takes
        StarId system;                          // the system scale: the system they were launched in
        double scanLeft = 0;                    // seconds until the scan under way ends (0: none)
        double scanLength = 1;
        bool waiting = false;                   // the scan has ended, the signatures are still being worked out
        std::vector<ScanResult> results;        // of the last scan, best lock first
        int selected = -1;                      // the result the formation was last centred on
    } probes_;
    int scriptedScans_ = 0;                     // scans started by --probes
    Bookmark scanPlace(const ScanResult& r) const;   // the world a result stands for, as a bookmark
    std::vector<uint32_t> publishRequests_;     // discoveries sent to the server's directory, waiting for its answer
    ProbeScanner& probeScanner() { return probes_.scale == ScanScale::Galactic ? galacticScanner_ : systemScanner_; }
    void launchProbes();
    void recallProbes(const std::string& why);
    void startProbeScan();
    void finishProbeScan();
    void updateProbes(double dt);
    void centreOnNextResult();
    void changeProbeRadius(int delta);
    void toggleFormation();
    dvec3 scanToCameraKm(const dvec3& p, ScanScale scale, const dvec3& cameraOffsetKm) const;   // a point of a scale, from the camera
    float drawProbePanel(float x, float y);
    void drawScanSpheres(const Mat4& viewProj, const Basis& basis, const dvec3& cameraOffsetKm);
    void drawScanMarkers();
    // The centre of the current system's city (its gate) in system km, when there is one and it is known.
    std::optional<dvec3> citySiteKm() const;
    // A planet jump to a gate world ends looking at its city: the planet whose city to face, or -1.
    int arriveFacingCity_ = -1;
    void goToBookmark(size_t index);       // targets it, or the galaxy it is in
    void storeBookmarks();
    std::string bookmarkWhere(const Bookmark& b) const;
    std::optional<Bookmark> placeHere() const;   // what the bookmark key would take, if anything
    // The bookmarks on the HUD: a tab in the top right corner, and the list it opens under it. The
    // list does not pause the game; the mouse and the arrow keys work in it.
    enum class HudHit { Panel, Tab, Close, Go, Remove, Add };
    struct HudButton {
        float x, y, w, h;
        HudHit hit;
        int row;          // Go and Remove: the bookmark, in the order of shownBookmarks()
    };
    bool bookmarkPanel_ = false;            // the list is open
    // Neither the tab nor the list is shown at the gate's console or in the demonstration.
    bool bookmarkHudShown() const { return !dialUi_ && tour_ == Tour::Off; }
    bool bookmarkListOpen() const { return bookmarkPanel_ && bookmarkHudShown(); }
    // Who the keys go to now (see game/input_focus.h).
    KeyFocus keyFocus() const {
        return wx::keyFocus({chatInput_, menu_ != Menu::Closed, dialUi_, buildMode_ && onFoot_, bookmarkListOpen()});
    }
    int bookmarkItem_ = 0;                  // the row the keyboard is on; the last one adds this place
    int bookmarkScroll_ = 0;                // the first bookmark shown when they do not all fit
    int bookmarkVisible_ = 1;               // how many bookmarks the list had room for last frame
    std::vector<HudButton> bookmarkButtons_;   // where the tab and the list were drawn last frame
    void removeBookmark(size_t index);
    void setBookmarkPanel(bool open);
    bool bookmarkPanelKey(int key);         // true when the open list took the key
    bool bookmarkHudClick(double x, double y);   // true when the click was on the tab or the list
    bool overBookmarkHud(double x, double y) const;
    void pointerPosition(double& x, double& y) const;   // the cursor, in framebuffer pixels
    void drawBookmarkHud(float topRight, float topBottom, float bottomLimit);
    void loadGame();
    bool applySave(const SaveGame& s, std::string& error);
    void newUniverse(uint64_t seed);
    // Keys.
    double fovY() const { return onFoot_ ? kFootFovY : kFovY; }
    bool held(Action action) const;
    void press(Action action);
    // The menu opened with Esc.
    enum class Menu { Closed, Main, Audio, Keys, NewGalaxy, Multiplayer, Tutorial, Bookmarks };
    enum class RowKind { Button, Slider, Key, Text };
    struct MenuRow {
        std::string label, value;
        RowKind kind;
        double fraction;      // of a slider
    };
    struct MenuBox {
        float x, y, w, h;
    };
    void openMenu(Menu menu);
    void startWorld();                      // builds the galaxy and puts the player in it (from the title menu)
    void showLoading(const std::string& what);   // a frame with only a loading line, while startWorld() works
    // Joins the server named in the menu or on the command line. A hidden scripted run joins only a
    // server named on its own command line, never the one kept in the settings.
    void connectToServer(bool fromCommandLine = false);
    void disconnectFromServer();
    std::string serverStatus() const;
    bool inWorld_ = false;                  // false while the title menu is shown and nothing is loaded
    std::string serverText_, nameText_;     // the Multiplayer page's fields while they are typed
    void closeMenu();
    void storeSettings();
    std::vector<MenuRow> menuRows() const;
    // The other actions on the same key as `action`, by their labels ("" when it has its key alone).
    std::string sharedWith(int action) const;
    struct TutorialPage {
        std::string heading;
        std::vector<std::string> lines;
    };
    std::vector<TutorialPage> tutorialPages() const;
    MenuBox menuBox(int row, int count) const;
    // The long lists (the keys, many bookmarks) are drawn in two columns.
    bool twoColumns(int count) const { return menu_ == Menu::Keys || (menu_ == Menu::Bookmarks && count > 10); }
    float tutorialBodyHeight() const;   // the room the tutorial's text takes above its rows
    int menuRowAt(double x, double y) const;
    void setVolume(int row, double value);
    void menuActivate(int row);
    void menuKey(int key);
    void menuClick();
    void menuPointer();
    void drawMenu();
    void notify(const std::string& text);
    std::string savePath() const;
    void enterSystem(const StarHit& hit);
    void leaveSystem();
    void startInSolarSystem();
    PlanetKey currentPlanetKey() const;
    PlanetKey hubPlanetKey() const;
    CivilizationProfile planetCivilization(int planetIndex) const;
    std::string planetDisplayName(const Planet& p) const;
    uint64_t localOwnerId() const;
    void syncCurrentPlanetState();
    void clearParcelState();
    void rebuildParcelCache();
    void claimParcelHere(const std::string& title);
    void updateBuildPreview();
    void placeBuiltStructure();
    void removeAimedStructure();
    void updateNetwork(double dt);
    void handleChatKey(int key);
    void submitChat();
    void addChatLine(const std::string& sender, const std::string& text, bool global);
    void drawMultiplayerOverlay();
    void drawControls();
    void handleInput(double dt);
    void updateShip(double dt);
    void moveBy(const dvec3& ly);
    void startJump();
    void startJumpBy(const dvec3& vectorLy, const std::string& label, bool forced = false);
    void beginLoad(const GalaxyDesc& desc);
    bool loadReady() const;
    void switchGalaxy();
    dvec3 startPosition() const;
    dvec3 galaxyCenter(const GalaxyDesc& other) const;
    dvec3 targetOffsetLy(const Target& t) const;
    double blackHoleRadiusKm() const;
    dvec3 blackHoleDiskNormal() const;
    BlackHoleModel holeModel(const StarId& id, double mass) const;
    BlackHoleModel blackHole() const { return holeModel(system_.id, system_.star.mass); }
    double fallSpeed() const;
    void updateBlackHole(double dt);
    void ejectThroughWormhole();
    std::vector<std::string> galaxyLines(const GalaxyHit& hit);
    std::vector<std::string> nebulaLines(const Nebula& n) const;
    double referenceDistanceLy(int* nearestPlanet, double* altitudeKm) const;
    dvec3 cursorRay() const;
    Quat viewRotation() const;
    Basis viewBasis() const { return basisFromQuat(viewRotation()); }
    bool canCaptureMouse() const;
    void setMouseLook(bool on);
    void updateShipArrival(double dt);
    void updateHover();
    void render();
    void drawHud();
    CockpitInstruments cockpitInstruments() const;
    dvec3 cockpitHeadM() const;
    bool project(const dvec3& rel, float& x, float& y) const;
    std::vector<std::string> starLines(const StarHit& hit) const;
    std::vector<std::string> planetLines(const Planet& p, double distKm) const;
    void saveScreenshot(const std::string& path) const;

    static void onScroll(GLFWwindow* w, double, double dy);
    static void onMouseButton(GLFWwindow* w, int button, int action, int);
    static void onKey(GLFWwindow* w, int key, int, int action, int);
    static void onCursorPos(GLFWwindow* w, double x, double y);
    static void onWindowSize(GLFWwindow* w, int width, int height);
    static void onFramebufferSize(GLFWwindow* w, int width, int height);
    static void onWindowPos(GLFWwindow* w, int, int);
    static void onIconify(GLFWwindow* w, int iconified);
    void readCursor(GLFWwindow* w, double& x, double& y);

    Options opt_;
    GLFWwindow* window_ = nullptr;
    int fbW_ = 0, fbH_ = 0;
    // What the window system last said of the window, kept from its events: asking it every frame
    // (glfwGetFramebufferSize, glfwGetCursorPos...) waits for the X server, which now and then takes
    // tens of milliseconds to answer.
    int newFbW_ = 0, newFbH_ = 0, winW_ = 1, winH_ = 1;
    double winCursorX_ = 0, winCursorY_ = 0;
    bool windowMoved_ = false;        // perhaps onto a display with another refresh rate
    bool iconified_ = false;          // the window is minimised
    bool paused_ = false;             // ...and the game stands still for it, silent
    GLuint hdrFbo_ = 0, hdrColor_ = 0, hdrDepth_ = 0, lensFbo_ = 0, lensColor_ = 0, ldrFbo_ = 0, ldrColor_ = 0;
    // With antialiasing the scene and the finished picture are drawn into multisampled targets
    // (hdrFbo_ and ldrFbo_), then resolved into the plain textures the post passes read (resolveFbo_
    // holds hdrColor_ and hdrDepth_) and into the picture that is shown (outFbo_ holds ldrColor_).
    GLuint msColor_ = 0, msDepth_ = 0, msLdrColor_ = 0, resolveFbo_ = 0, outFbo_ = 0;
    int samples_ = 1;
    bool hdrResolved_ = false, depthResolved_ = false;
    // The last finished picture before the traveller steps into an open gate: the surface that fills
    // the view, which the first instants of the tunnel start from (made when first needed).
    GLuint heldFbo_ = 0, heldColor_ = 0;
    void keepGateView();
    void resolveHdr(bool depth);
    int wantedSamples() const;
    // Behind an open menu the world stands still: once nothing has been loading for a few frames, the
    // picture under the menu is kept (with its samples), and the next frames only draw the menu over
    // it, until the cursor moves or a key or button is pressed. Not online, where the other players
    // still move.
    GLuint backdropFbo_ = 0, backdropColor_ = 0;
    bool backdropKept_ = false;
    int settledFrames_ = 0;
    double backdropCursorX_ = 0, backdropCursorY_ = 0;
    uint64_t inputEvents_ = 0, backdropInputs_ = 0;
    bool worldSettled() const;
    bool canKeepBackdrop() const;
    void keepBackdrop();
    void releaseBackdrop();
    void drawMenuOverBackdrop();
    void showPicture();
    GLuint tonemapProgram_ = 0, copyProgram_ = 0, emptyVao_ = 0, noise_ = 0;

    Universe universe_;
    GalaxyDesc frame_;                          // the galaxy the ship is in; gal_ is in its frame
    std::shared_ptr<const Galaxy> galaxy_;
    std::unique_ptr<JobSystem> jobs_;
    std::unique_ptr<Starfield> stars_;
    std::unique_ptr<PlanetRenderer> planets_;
    std::unique_ptr<FarGalaxies> far_;
    std::unique_ptr<NebulaRenderer> nebulaRenderer_;
    std::unique_ptr<BlackHoleRenderer> blackHole_;
    std::unique_ptr<ShipRenderer> ship_;
    std::unique_ptr<CockpitRenderer> cockpit_;
    std::unique_ptr<EffectsRenderer> effects_;
    std::unique_ptr<ScanRenderer> scanRenderer_;
    std::unique_ptr<Synth> synth_;
    std::unique_ptr<AudioOutput> audio_;        // absent when muted, hidden or without a sound library
    void updateAudio();
    void saveRecordedSound() const;
    std::vector<int16_t> recordedSound_;        // soundtrack of a recording
    bool wasLanded_ = false;
    double warningTime_ = 0;
    std::unique_ptr<TextRenderer> text_;
    std::unique_ptr<ui::Canvas> ui_;   // the styled widgets of the HUD and the menus, drawn through text_
    double uiClock_ = 0;               // the time their animations follow

    // A galaxy being generated on worker threads, usually the destination of the jump in progress.
    struct Loading {
        GalaxyDesc desc;
        std::future<std::shared_ptr<const GalaxyData>> future;
    };
    std::optional<Loading> loading_;
    std::vector<std::future<std::shared_ptr<const GalaxyData>>> abandoned_;
    // The home galaxy, generated in the background while the title menu is shown (see startWorld()).
    struct HomeGalaxy {
        uint64_t seed = 0;
        GalaxyCell cell;
        std::future<std::shared_ptr<const GalaxyData>> future;
    };
    std::optional<HomeGalaxy> homeGalaxy_;
    std::optional<GalaxyDesc> hyperGalaxy_;     // destination galaxy of the jump, until the frame is switched
    std::unordered_map<GalaxyCell, double, GalaxyCellHash> starCounts_;

    // Ship
    dvec3 gal_{26000.0, 20.0, 300.0};   // galactic position, light-years
    Quat rot_;
    double throttle_ = 1.0;
    double exposureGain_ = 1.0;
    bool inSystem_ = false;
    StarSystem system_;
    dvec3 sysKm_;                       // position relative to the current star, km (authoritative in a system)
    int nearPlanet_ = -1;
    double altitudeKm_ = 1e30;
    bool landed_ = false, giantFloor_ = false;
    double speedKmS_ = 0;
    std::optional<StarHit> nearestStar_;
    std::optional<Target> target_;
    // Hyperdrive. Normal engines never exceed the speed of light; a jump moves the ship along a
    // fixed vector, slowly at both ends and enormously fast in the middle.
    enum class Drive { Normal, Charging, Hyper };
    Drive drive_ = Drive::Normal;
    double driveTime_ = 0, hyperDuration_ = 0, hyperDone_ = 0;
    Drive lastDrive_ = Drive::Normal;   // drive state at the last frame drawn
    double hyperExitTime_ = -1e9;       // when the ship last dropped out of hyperspace
    dvec3 hyperVector_;                 // light-years, from the ship's position when the jump was armed
    std::string hyperLabel_;
    double freeJumpLy_ = 100.0;
    bool hyperForced_ = false;          // a wormhole: cannot be aborted

    // Demonstration flight (scene "tour"): jump to a star, jump to one of its planets, go down and land.
    enum class Tour { Off, Start, ToStar, AtStar, ToPlanet, AtPlanet, Descent, Landed, Done, FootStart, FootToConsole, FootDial, FootWait, FootThrough, FootArrived };
    Tour tour_ = Tour::Off;
    StarHit tourStar_;
    int tourPlanet_ = 0;
    double tourTime_ = 0, tourStartAltKm_ = 0;
    dvec3 tourStartDir_, tourEndDir_;

    // The gate site of the current system, if one of its planets has a gate.
    struct SiteFrame {
        dvec3 originKm;            // the ground at the gate, relative to the star
        dvec3 east, up, north;
    };
    std::unique_ptr<SiteRenderer> siteRenderer_;
    int sitePlanet_ = -1;
    Site site_;
    SiteFrame siteFrame() const;
    SiteFrame siteFrame(const Quat& spin) const;      // as the site stands when its planet has turned that far
    dvec3 toSiteM(const dvec3& posKm) const;
    dvec3 fromSiteM(const dvec3& metres) const;
    double groundRadiusKm(int planet, const dvec3& posKm) const;

    // On foot. The ship stays parked where the pilot left it.
    struct Parked {
        bool valid = false;
        GalaxyCell galaxy;
        StarId system;
        int planet = 0;
        dvec3 posKm;
        Quat rot;
    };
    bool onFoot_ = false;
    Parked parked_;

    // The turning of the worlds (galaxy/spin.h). clock_ is the world's clock, in game seconds: it
    // says how far every planet has turned. Positions are kept in the frame of the system, which
    // does not turn, so whatever a planet carries (the pilot on its ground, the ship parked on it,
    // a ship in its low air) is turned with it each time the clock moves: see carryWithPlanets().
    double clock_ = 0;
    double clockRate_ = kGameSecondsPerSecond;   // game seconds per second when the clock is the game's own
    double carried_ = -1;                // share of the nearest planet's turn the ship takes (0..1); negative: not known yet
    // The parked ship from the centre of its planet, in the planet's own frame, and parked_ as it was
    // last set from it: a parked_ that differs has been given a new place by the game.
    dvec3 parkedBodyKm_, parkedSeenKm_;
    Quat parkedBodyRot_, parkedSeenRot_;
    bool sharedClock() const { return netClient_ && netClient_->state() == net::ConnectionState::Connected; }
    Quat spin(int planet) const { return planets_->spin(planet); }
    std::vector<Quat> spins() const;                 // of every planet of the current system
    void setClock(double clock);                     // moves the clock, and with it what the planets carry
    void advanceClock(double dt);
    void carryWithPlanets(const std::vector<Quat>& before);
    void settleParked(const std::vector<Quat>* before);
    void turnParcelFrames();
    void setSceneHour();                             // --time-of-day, and the hour some scenes ask for
    void tracePlace();                               // --trace-place
    double traceTime_ = -1e9;
    // The hour by the sun at a place of a planet of the current system, as "14:05".
    std::string hourText(int planet, const dvec3& posKm) const;
    dvec3 footHeading_{1, 0, 0};       // which way the walker faces, along the ground
    double footPitch_ = 0, stepDistance_ = 0;
    bool shipIsHere() const;
    void leaveShip();
    void boardShip();
    void callShip();
    void interact();
    void updateOnFoot(double dt);
    std::string footPrompt() const;

    // The gate and its dialling console.
    enum class GateState { Idle, Dialling, Open };
    GateState gate_ = GateState::Idle;
    bool dialUi_ = false;
    std::vector<uint8_t> dialled_;      // symbols entered so far
    std::vector<uint8_t> shownAddress_; // address whose signs are lit on the ring
    double lockFlash_ = 0;              // 1 when a lamp has just locked, fading to 0
    int locks_ = 0;
    double gateTimer_ = 0, gateOpen_ = 0, gateHold_ = 0;      // gateOpen_: 0 closed .. 1 settled, can be crossed
    double bandTurn_ = 0, bandFrom_ = 0, bandTravel_ = 0;     // the band of signs, in turns
    double turnSeconds_ = 1, bandSpeed_ = 0;
    bool clamping_ = false;             // dialling: the band has stopped and the lock is closing on its sign
    std::array<float, kGateLength> lockMove_{};   // each lock: 0 released .. 1 clamped
    double gateAge_ = 1e9;              // seconds since the surface formed
    bool gateClosing_ = false;          // the surface is tearing up
    double gateTransit_ = 0;            // seconds left in the tunnel between two gates
    double gateExitTime_ = -1e9;        // when the traveller last stepped out of a gate
    double gateTransitSeconds_ = kTransitMinSeconds;   // how long that tunnel takes, by the distance crossed
    double rippleAge_ = 1e9;            // seconds since something crossed the surface
    float rippleAt_[2] = {0, 0};
    GateWorld gateDest_;
    // The real stars met on the way to the dialled world: searched a little every frame from the
    // moment the address is known, so that the search never stalls one, and kept for the tunnel.
    std::shared_ptr<const Galaxy> pathGalaxy_;    // the search reads it
    PathStarSearch pathSearch_;
    bool pathSearching_ = false;
    std::vector<PathStar> pathStars_;
    dvec3 pathFrom_, pathTo_;                     // the two ends of the way, galactic light-years
    dvec3 pathRight_{1, 0, 0}, pathUp_{0, 1, 0}, pathFwd_{0, 0, -1};   // the traveller's view on stepping in
    void startPathStars();
    double transitSecondsTo(const GateWorld& dest) const;
    void setTunnelStars(double inside);   // the stars of the way as seen at that time in the tunnel
    void stepPathStars();
    // The world being dialled, known from the moment the seven signs are in, so that its gate can be
    // told of each lock on a server; empty when the address leads nowhere.
    std::optional<PlanetKey> dialTarget_;
    void sendGateEvent(net::GateEventKind kind);      // to the dialled gate, through the server
    void receiveGateEvent(const net::GateEventMsg& event);
    bool gateValid_ = false;
    bool gateIncoming_ = false;         // the open gate is the one just arrived through: it cannot be entered
    std::string gateMessage_;
    double gateMessageTime_ = -100;
    struct KnownGate {
        GateAddress address;
        std::string name;
        bool city;
        Planet world;              // its planet and where the gate stands on it (in the planet's own
        dvec3 siteDir;             // frame), to tell whether it is day there at this moment
    };
    GateAddress tourAddress_;           // address the demonstration dials
    std::vector<KnownGate> addressBook_;
    void dialSymbol(int symbol);
    void startBandTurn();
    void updateGate(double dt);
    void travelThroughGate();
    void arriveThroughGate();
    void buildAddressBook();
    void warmUpSite();
    bool siteWarm_ = false;           // the sites' programs have met the driver in every state they are drawn in
    void drawGlyph(int symbol, float x, float y, float size, Rgba color);
    void drawDialUi();
    bool dialUiClick();
    static void onChar(GLFWwindow* w, unsigned int codepoint);

    // Black hole capture.
    bool falling_ = false, danger_ = false;
    double fallTime_ = 0, fallStartRs_ = 0, flash_ = 0, time_ = 0;
    bool holeSkyReady_ = false;         // the cube map of the sky round a black hole has all its faces
    double holeSkyTime_ = 0;            // when a face of it was last drawn

    // Input
    bool looking_ = false, showHelp_ = false, showDetails_ = false;
    bool chaseView_ = true;             // false: cockpit view
    double thrust_ = 0;                 // 0..1, smoothed, for the engine glow
    // The engines build up speed and let it die down instead of starting and stopping at once:
    // the velocity in the ship's own axes (x right, y up, z forward), as a fraction of the reference
    // distance per second, and how much of the ten-times boost is engaged (0..1, eased in log scale).
    dvec3 flyVel_;
    double boostLevel_ = 0;
    dvec3 turnRate_;                    // radians per second turned with the keys in flight: yaw, pitch, roll
    double mouseYaw_ = 0, mousePitch_ = 0;     // mouse turn not applied yet, spread over a frame or two
    double orbitYaw_ = 0, orbitPitch_ = 0;     // the same for the camera dragged round the ship
    double leanRoll_ = 0, leanPitch_ = 0;   // radians: how far the hull leans into the current turn
    Quat lastRot_;                      // attitude one frame ago, to measure the turn
    double shipHeat_ = 0;               // 0..1, glow of the hull rubbing against the air
    dvec3 shipVelDir_{0, 0, -1};
    double rampDown_ = 0;               // 0..1, boarding ramp of the parked ship
    SiteCollision solid_;               // what is solid on the gate site of the current system
    SiteView shadowSite_;               // the site drawn this frame, and its map of roof heights (0: none)
    GLuint shadowTex_ = 0;
    std::unique_ptr<SunShadowMaps> sunShadows_;   // the sun's shadows near the camera
    bool shadowsWanted() const { return settings_.shadows && !opt_.noShadows; }
    std::unique_ptr<AmbientOcclusion> occlusion_;
    std::unique_ptr<Bloom> bloom_;
    std::unique_ptr<Environment> environment_;   // the photographed sky the city mirrors
    SitePortrait portrait_;             // the figures of the `portrait` scene
    double eye_ = 1.0;                  // 0..1, how much of the faint sky the eye lets through (1 in the dark)
    double eyeTime_ = -1e9;             // when it was last updated
    double tourClearKm_ = 0;            // height the demonstration's glide keeps, to pass over the roofs
    double fallMS_ = 0;                 // speed at which the walker is falling, metres per second
    bool shipTouching_ = false;         // the ship is against a building, the platform or the ring
    Settings settings_;                 // sound levels and keys
    std::string settingsPath_;          // where they are kept; empty: nowhere (scripted runs)
    std::vector<Bookmark> bookmarks_;   // places the player bookmarked, in every universe, in the order taken
    // The ones of the universe being played, the only ones shown: indices into bookmarks_.
    std::vector<size_t> shownBookmarks() const { return bookmarksOfUniverse(bookmarks_, universe_.seed()); }
    std::string bookmarksPath_;         // where they are kept; empty: nowhere (scripted runs)
    // A bookmarked planet whose star was targeted from elsewhere: on arrival in that system, the
    // planet becomes the target.
    std::optional<Bookmark> pendingBookmark_;
    Menu menu_ = Menu::Closed;
    int menuItem_ = 0;                  // the row the keyboard is on
    int tutorialPage_ = 0;              // the page of the tutorial last read
    int rebind_ = -1;                   // the action whose new key is awaited, in the key bindings
    std::string seedText_;              // the seed being typed for a new galaxy
    std::string notice_;                // a short message shown for a few seconds (position saved, loaded)
    double noticeTime_ = -1e9;
    // Camera. The view can be turned away from the ship's attitude: the ship flies along rot_, the
    // picture is drawn, and things are picked, along viewRotation().
    double camYaw_ = 0, camPitch_ = 0;  // radians, by dragging with the left button
    double camBackKm_ = kChaseBackKm;   // distance of the chase camera (Ctrl + wheel)
    bool camRecentre_ = false;          // the view is easing back behind the ship
    dvec3 camSwayM_, camSwayVel_;       // lag of the chase camera behind the ship's moves, metres in the ship's axes
    bool mouseLook_ = false;            // the mouse is captured: it steers the ship, or the head on foot, with no button held
    bool leftDown_ = false, orbiting_ = false;
    double leftDragPx_ = 0;
    double footTurnRate_ = 0;           // radians per second, turning with the arrow keys on foot
    // Landing: the hull raises its nose as it sinks, and rocks on its gear when it touches.
    double leanTurnPitch_ = 0, settle_ = 0, settleVel_ = 0, sinkMS_ = 0, lastAltitudeKm_ = 1e30;
    bool wasLandedLook_ = false;
    // On foot.
    double footBob_ = 0, footBobAmount_ = 0;    // the steps: where in the cycle, and 0 standing .. 1 walking
    // Leaving the ship: the pilot walks from the hull to a few metres out. While leavingShip_ > 0 the
    // walker's place is not the player's to decide, and the ship must not stop the walker.
    double leavingShip_ = 0;            // seconds left
    dvec3 leaveFromKm_, leaveToKm_, leaveHeadFrom_, leaveHeadTo_;
    // A ship that was called flies to its spot. While shipArriving_ > 0 it is in the air: it cannot be
    // boarded and must not stop the walker.
    double shipArriving_ = 0;           // seconds left
    dvec3 arriveFromKm_, arriveToKm_;
    Quat arriveRot_;
    bool arriveFromGround_ = false;
    double lastX_ = 0, lastY_ = 0, cursorX_ = 0, cursorY_ = 0;
    bool clickPending_ = false;
    std::optional<StarHit> hoverStar_;
    std::optional<GalaxyHit> hoverGalaxy_;
    std::optional<NebulaHit> hoverNebula_;
    int hoverPlanet_ = -1;
    uint64_t frameCount_ = 0;

    // Parcel building
    std::unique_ptr<build::BuildRenderer> buildRenderer_;
    struct ActiveParcel {
        ParcelRecord record;
        build::ParcelFrame bodyFrame;    // in the planet's own frame, which turns
        build::ParcelFrame frame;        // the same as it stands now, with the axes of the system
        std::vector<StructureRecord> structures;
        build::ParcelCollision collision;
    };
    int parcelPlanet_ = -1;
    std::optional<DiscoveryRecord> planetDiscovery_;
    std::vector<ParcelRecord> planetParcels_;
    std::vector<StructureRecord> planetStructures_;
    std::vector<ActiveParcel> activeParcels_;
    uint64_t parcelVersion_ = 0, renderedParcelVersion_ = 0;
    ParcelId renderedParcelId_ = 0;
    bool buildMode_ = false;
    uint16_t buildPrefab_ = 0;
    uint8_t buildMaterial_ = 0;
    float buildYaw_ = 0.0f;
    int activeBuildParcel_ = -1;
    std::optional<build::PlacementPreview> buildPreview_;
    ParcelId nextLocalParcelId_ = 100000;
    StructureId nextLocalStructId_ = 100000;

    // Multiplayer
    std::unique_ptr<net::NetClient> netClient_;
    net::ConnectionState lastNetState_ = net::ConnectionState::Disconnected;
    double netSendAccum_ = 0.0;
    bool netSubscribed_ = false;
    PlanetKey subscribedPlanet_;
    std::vector<ChatMessage> chatLog_;
    bool chatInput_ = false;
    bool swallowNextChar_ = false;
    std::string chatDraft_;
    bool showDirectory_ = false;
    std::vector<BeaconRecord> directoryEntries_;
};

}  // namespace wx
