// The game itself, shared by the files of src/game that define its parts (app.cpp, game_*.cpp).
// Private to src/game: the rest of the program goes through app.h.
#pragma once

#include "game/app.h"
#include <epoxy/gl.h>
#include <GLFW/glfw3.h>
#include <algorithm>
#include <atomic>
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
#include <unordered_set>
#include <vector>
#include "audio/output.h"
#include "audio/synth.h"
#include "build/parcel.h"
#include "build/placement.h"
#include "build/prefabs.h"
#include "core/disk_cache.h"
#include "core/format.h"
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
#include "render/model_gpu.h"
#include "render/ground_textures.h"
#include "render/nebula_renderer.h"
#include "render/planet_renderer.h"
#include "render/resource_renderer.h"
#include "render/environment.h"
#include "render/post_effects.h"
#include "render/shadow_map.h"
#include "game/save_state.h"
#include "game/black_hole_fall.h"
#include "game/bookmarks.h"
#include "game/bookmarks_view.h"
#include "game/builder.h"
#include "game/frame_pacer.h"
#include "game/hyperdrive.h"
#include "game/input_focus.h"
#include "game/gate_ring.h"
#include "game/gathering.h"
#include "planet/sward.h"
#include "planet/wild_cover.h"
#include "planet/fauna.h"
#include "render/wild_life_renderer.h"
#include "game/gate_tunnel.h"
#include "game/menu.h"
#include "game/menu_view.h"
#include "game/model_preview.h"
#include "game/planet_carry.h"
#include "game/net_session.h"
#include "game/net_session_view.h"
#include "game/progress.h"
#include "game/scanner.h"
#include "game/scanner_view.h"
#include "game/training.h"
#include "game/training_view.h"
#include "game/ship_rest.h"
#include "game/called_flight.h"
#include "game/wading.h"
#include "game/settings.h"
#include "game/world_clock.h"
#include "game/world_naming.h"
#include "net/client.h"
#include "net/protocol.h"
#include "planet/civilization.h"
#include "planet/collision.h"
#include "planet/site.h"
#include "render/ship_renderer.h"
#include "render/cockpit_renderer.h"
#include "render/effects_renderer.h"
#include "render/ripple_renderer.h"
#include "render/scan_renderer.h"
#include "render/site_renderer.h"
#include "render/bridge_renderer.h"
#include "render/settlement_renderer.h"
#include "render/starfield.h"
#include "render/text.h"
#include "scan/probes.h"
#include "ui/hud_style.h"
#include "world/address.h"
#include "world/gameplay.h"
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
// The radius (in screen heights) of the window on the tunnel when the drive is charged.
inline constexpr double kWindowOpen = 0.13;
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
inline constexpr double kHatchRightM = 10.0, kLeaveOutM = 15.0;        // where that walk starts (just clear of the hull, by the door) and ends, to the right of the ship's axis
inline constexpr double kArriveSeconds = 8.0;                          // the flight of a ship that was called
inline constexpr double kDescentSeconds = 24.0;
// On foot.
inline constexpr double kEyeM = 1.7, kWalkMS = 5.0, kRunMS = 11.0;
inline constexpr double kBoardRangeM = 14.0, kConsoleRangeM = 4.5;
// How long "You have arrived" stays at the bottom once out of the gate.
inline constexpr double kArrivedNoticeSeconds = 4.0;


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
    enum class Kind { Star, Planet, Galaxy, Nebula, Wormhole };
    Kind kind = Kind::Star;
    StarHit star;            // Kind::Star
    int planetIndex = 0;     // Kind::Planet, of the current system
    GalaxyDesc galaxy;       // Kind::Galaxy
    size_t nebula = 0;       // Kind::Nebula, index in the current galaxy's catalogue
    std::string name;
};

// A gate that has just been lit: its seven lamps come on one by one, stay a moment and go out.
inline constexpr double kWakeSeconds = 6.0, kWakeStep = 0.5;
inline int wakeLocks(double age) { return age >= kWakeSeconds ? 0 : std::min(7, int(age / kWakeStep)); }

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

    // The window system and the window with its OpenGL context. The first member, so the last one
    // destroyed: every renderer, whether ~Game resets it or it goes with the members, frees what it
    // holds on the graphics card while the context is still current. A GL function first called with
    // no context (one only a destructor uses) aborts in the loader that finds it.
    struct WindowSystem {
        bool started = false;
        GLFWwindow* window = nullptr;
        WindowSystem() = default;
        WindowSystem(const WindowSystem&) = delete;
        WindowSystem& operator=(const WindowSystem&) = delete;
        ~WindowSystem() {
            if (window) glfwDestroyWindow(window);
            if (started) glfwTerminate();
        }
    };
    WindowSystem windowSystem_;
    KnownPlaces known_;
    std::string knownPath_;                // where they are kept; empty: nowhere (scripted runs)
    bool sceneKnowsSites_ = false;         // a scripted scene knows the gate world of every system it enters
    // The loop of the game (game_progress.cpp): what the pilot holds, which gates are lit and what was
    // taken, kept in his own file when he plays alone, by the server otherwise.
    Progress progress_;
    WorldLedger serverLedger_;             // what the server said of its universe
    double progressSavedAt_ = -1e9;
    uint64_t unixNow() const;
    bool rulesHold() const;                // false in a scripted view, where everything is lit and free
    void followProgress();                 // the universe has changed
    WorldLedger& ledger();
    const WorldLedger& ledger() const;
    Hold& hold() { return progress_.here().hold; }
    const Hold& hold() const { return progress_.here().hold; }
    bool gateLit(const PlanetKey& gate) const;
    void saveProgress(bool now);
    void keepProgress();                   // something changed that must not be lost: written at once
    // The jump the jump key would make now: where to, what it costs, and whether it takes the
    // emergency coil, which is free and slow, when the tank reaches no star at all.
    struct JumpPlan {
        std::optional<Target> to;          // nothing: straight ahead
        double fuel = 0;
        bool coil = false;
        bool possible = true;
    };
    JumpPlan planJump() const;
    std::string planText(const JumpPlan& plan) const;   // "fuel 5.3"
    enum class Refuel { None, Scoop, Ice, City };
    Refuel refuel_ = Refuel::None;         // what fills the tank at this moment
    Refuel refuelSource() const;
    void updateFuel(double dt);
    float drawHold(float x, float y);      // the gauges of the hold; returns the bottom of the panel
    // The scanner (game/scanner.h) and what it asks of the game (game_scan.cpp).
    class ScanLink final : public ScanHost {
    public:
        explicit ScanLink(Game& game) : game_(game) {}
        bool knows(const PlanetKey& place) const override;
        bool learn(const PlanetKey& place) override;
        void discovered(const PlanetKey& place) override;
        void discoveredPinpoint(const PlanetKey& place, int probeHits) override;
        const std::vector<ScanLock>& locks(ScanScale scale) const override;
        void keepLocks(ScanScale scale, std::vector<ScanLock> locks) override;
        void lockedFirst(const ScanResult& result) override;
        CivilizationProfile civilization(int planetIndex) const override;
        std::string keyName(Action action) const override;
        void notify(const std::string& text) override;
        void sound(Sound sound) override;

    private:
        Game& game_;
    };
    ScanLink scanLink_{*this};
    Scanner scanner_{scanLink_};
    ScanSituation scanSituation() const;     // where the ship is, for the scanner
    std::vector<int> systemOutpostPlanets() const;   // planets in current system with player outposts
    // What lies on the ground to be taken (game/gathering.h) and what it asks of the game (game_gather.cpp).
    class GatherLink final : public GatherHost {
    public:
        explicit GatherLink(Game& game) : game_(game) {}
        bool taken(const PlanetKey& planet, uint32_t id, uint64_t now) const override;
        void take(const PlanetKey& planet, uint32_t id) override;
        bool probed(const PlanetKey& planet, bool cores) const override;
        GroundSpot stand(const ResourceNode& node, double radiusM) const override;
        NodeNotes& notes() override;
        Hold& hold() override;
        void holdChanged() override;
        std::string keyName(Action action) const override;
        void notify(const std::string& text) override;
        void sound(Sound sound) override;

    private:
        Game& game_;
    };
    GatherLink gatherLink_{*this};
    Gathering gathering_{gatherLink_};
    GatherSituation gatherSituation() const;
    void takeResource(const PlanetKey& planet, uint32_t id);   // everything taken from the ground goes through here
    std::unique_ptr<ResourceRenderer> resourceRenderer_;
    std::optional<SiteView> resourceView(const dvec3& camKm, const Mat4& viewProj, const std::optional<SiteView>& site, std::vector<ResourceItem>& items) const;
    SiteView wildView(int planet, const dvec3& groundKm, const dvec3& camKm, const Mat4& viewProj) const;
    void drawResourceMarkers();
    void placeWaterScene(const std::string& scene);      // the `lake`, `river` and `sea` scenes
    void placeResourceScene(ResourceKind kind, int atLeast = 1);   // the `resource` scenes; `atLeast`: so many on that world
    dvec3 cameraOffsetKm_;                           // of the last picture: the camera from the ship or the eyes
    Bookmark scanPlace(const ScanResult& r) const;   // the world a result stands for, as a bookmark
    // The centre of the current system's city (its gate) in system km, when there is one and it is known.
    std::optional<dvec3> citySiteKm() const;
    // The hyperdrive (game/hyperdrive.h) and what it asks of the game (game_drive.cpp).
    class DriveLink final : public DriveHost {
    public:
        explicit DriveLink(Game& game) : game_(game) {}
        void loadGalaxy(const GalaxyDesc& desc) override;
        void forgetGalaxy() override;
        bool enterGalaxy() override;
        void move(const dvec3& ly) override;
        void burn(double fuel) override;
        void turn(const Quat& rot) override;
        void arrived(int facingCity) override;
        void sound(Sound sound) override;

    private:
        Game& game_;
    };
    DriveLink driveLink_{*this};
    Hyperdrive hyperdrive_{driveLink_};
    DriveSituation driveSituation(bool steering) const;     // the ship, for the hyperdrive
    JumpAim jumpAim(const Target& t) const;                  // where a jump to the target goes
    // The bookmarks (game/bookmarks.h) and what they ask of the game (game_bookmarks.cpp).
    class BookmarkLink final : public BookmarkHost {
    public:
        explicit BookmarkLink(Game& game) : game_(game) {}
        void targetGalaxy(const GalaxyDesc& galaxy, const std::string& name) override;
        void targetStar(const StarId& id, const Star& star, const dvec3& posLy, double distanceLy, const std::string& name) override;
        void targetPlanet(int planetIndex, const std::string& name) override;
        void closeMenu() override;
        void listOpened() override;
        std::string keyName(Action action) const override;
        void notify(const std::string& text) override;
        void sound(Sound sound) override;

    private:
        Game& game_;
    };
    BookmarkLink bookmarkLink_{*this};
    Bookmarks bookmarks_{bookmarkLink_};
    BookmarkSituation bookmarkSituation() const;   // where the ship is, for the bookmarks
    std::optional<Bookmark> placeHere() const;   // what the bookmark key would take, if anything
    // The ones of the universe being played, the only ones shown: indices into bookmarks_.all().
    std::vector<size_t> shownBookmarks() const { return bookmarks_.shown(universe_.seed()); }
    void goToBookmark(size_t index);       // targets it, or the galaxy it is in
    std::string bookmarkWhere(const Bookmark& b) const;
    // Neither the tab nor the list is shown at the gate's console or in the demonstration.
    bool bookmarkHudShown() const { return !dialUi_ && tour_ == Tour::Off; }
    bool bookmarkListOpen() const { return bookmarks_.isOpen() && bookmarkHudShown(); }
    // Who the keys go to now (see game/input_focus.h).
    KeyFocus keyFocus() const {
        return wx::keyFocus({net_.chatOpen(), menu_.isOpen(), dialUi_, builder_.building() && onFoot_, bookmarkListOpen(), naming_.typing()});
    }
    void removeBookmark(size_t index);
    void setBookmarkPanel(bool open);
    bool bookmarkPanelKey(int key);         // true when the open list took the key
    bool bookmarkHudClick(double x, double y);   // true when the click was on the tab or the list
    bool overBookmarkHud(double x, double y) const { return bookmarks_.covers(x, y); }
    void pointerPosition(double& x, double& y) const;   // the cursor, in framebuffer pixels
    void drawBookmarkHud(float topRight, float topBottom, float bottomLimit);
    void loadGame();
    SaveGame currentSave();
    bool applySave(const SaveGame& s, std::string& error);
    void newUniverse(uint64_t seed);
    // Keys.
    double fovY() const { return onFoot_ ? (previewFovY_ > 0 ? previewFovY_ : kFootFovY) : kFovY; }
    bool held(Action action) const;
    void pressScripted(double before);
    void press(Action action);
    // The tutorial (game/training.h), played in a universe apart: the pilot's own game is set aside
    // when it starts, and taken up again where it was when it ends (game_training.cpp).
    struct OwnGame {
        SaveGame save;
        Progress progress;
        KnownPlaces known;
        std::string knownPath, planetType;
        bool playRules = false;
    };
    Training training_;
    std::optional<OwnGame> ownGame_;          // while the tutorial is played
    void startLesson(Lesson lesson);
    void placeLesson(Lesson lesson);
    void endTutorial();
    void nextInTutorial();                    // its key: leaves a step, or goes on to the next lesson
    void updateTraining(double dt);
    void tellTraining(TrainingEvent event);
    TrainingSituation trainingSituation() const;
    void drawTutorial();
    // The menu opened with Esc (game/menu.h), which edits settings_ and keeps them in their file.
    Menu menu_{settings_};
    void openMenu(MenuPage page);
    void startWorld();                      // builds the galaxy and puts the player in it (from the title menu)
    void showLoading(const std::string& what);   // a frame with only a loading line, while startWorld() works
    // Joins the server named in the menu or on the command line. A hidden scripted run joins only a
    // server named on its own command line, never the one kept in the settings.
    void connectToServer(bool fromCommandLine = false);
    void disconnectFromServer();
    bool inWorld_ = false;                  // false while the title menu is shown and nothing is loaded
    void closeMenu();
    MenuSituation menuSituation() const;    // what the menu needs to know of the game
    void carryOut(const MenuResult& result);   // what the menu asks the game to do
    void menuKey(int key);
    void menuClick();
    void menuPointer();
    void drawMenu();
    void notify(const std::string& text);
    void enterSystem(const StarHit& hit);
    void leaveSystem();
    void startInSolarSystem();
    void startLostEarthMode();
    PlanetKey currentPlanetKey() const;
    PlanetKey hubPlanetKey() const;
    CivilizationProfile planetCivilization(int planetIndex) const;
    std::string planetDisplayName(const Planet& p) const;
    uint64_t localOwnerId() const;
    void syncCurrentPlanetState();
    void handleChatKey(int key);
    void drawMultiplayerOverlay();
    // Another player in the system the ship is in, as he stands now in the frame of that system.
    struct OtherPlayer {
        RemotePlayerState state;
        dvec3 posKm;                   // the ship, or the eyes of one on foot
        Quat rot;
        bool hasShip = true;           // a ship to draw: the one he flies, or the one he left near by
        dvec3 shipKm;
        Quat shipRot;
    };
    std::vector<OtherPlayer> otherPlayers() const;
    // How far each other player on foot went since the last frame (system frame, km), for the temporal
    // antialiasing: noted once a frame from where he stands on his planet.
    struct PilotTrack {
        int planet = -1;
        dvec3 bodyKm;          // planet frame
        double time = 0;
        dvec3 movedKm;
    };
    std::unordered_map<PlayerId, PilotTrack> pilotTracks_;
    void trackPilots();
    dvec3 pilotMovedKm(PlayerId id) const;
    std::vector<PilotFigure> pilotsOnSite(const SiteView& site) const;   // those on foot near the gate
    void drawPilotsInTheWild(const dvec3& camKm, const Mat4& viewProj, const std::optional<SiteView>& site);
    void drawControls();
    void handleInput(double dt);
    void updateShip(double dt);
    void moveBy(const dvec3& ly);
    void startJump();
    void startJumpBy(const dvec3& vectorLy, const std::string& label, bool forced = false, const std::optional<GalaxyDesc>& galaxy = {});
    void beginLoad(const GalaxyDesc& desc);
    void abandonLoad();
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
    // The black hole near the ship (game/black_hole_fall.h): where the ship is for it, and what it does.
    HoleSituation holeSituation() const;
    void updateBlackHole(double dt);
    std::vector<std::string> galaxyLines(const GalaxyHit& hit);
    std::vector<std::string> nebulaLines(const Nebula& n) const;
    double referenceDistanceLy(int* nearestPlanet, double* altitudeKm) const;
    dvec3 cursorRay() const;
    Quat viewRotation() const;
    Basis viewBasis() const { return basisFromQuat(viewRotation()); }
    bool canCaptureMouse() const;
    void setMouseLook(bool on);
    void updateShipArrival(double dt);
    // How the ship rests on the ground or the water under a place (game/ship_rest.h), and its height
    // above the place where it would rest there, kEyeHeightKm when it does.
    ShipRest shipRestAt(int planet, const dvec3& posKm, const Basis& ship) const;
    double shipAltitudeKm(int planet, const dvec3& posKm) const;
    dvec3 findBerth(int planet, const dvec3& nearKm, const dvec3& ahead, double mostM, bool dry, double* unevenM = nullptr) const;
    void updateShipAfloat(double dt);
    void markWater(const dvec3& posKm, double strength, bool splash);
    dvec3 shipBobKm(const dvec3& up) const { return up * (afloat_ * bobHeaveM_ / 1000.0); }
    // An attitude of the ship leant along the slope it stands on (restPitch_, restRoll_).
    Quat restLean(const Quat& rot) const;
    void updateHover();
    void render();
    // While a coarse chunk stands over the eyes of the walker on foot, the picture waits (the last one
    // shown, the loading line at a scene's start) for the line of chunks under the eye to come in: a
    // held frame is better than a lift of kilometres over where the walker stands. False when the
    // ground under the eye is fine, or the wait has run out; the chunks keep coming in either way.
    bool holdForGround();
    std::optional<std::chrono::steady_clock::time_point> holdSince_;
    bool holdGaveUp_ = false;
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
    // How far the walking people moved on the screen since the last frame (two channels), drawn against
    // the resolved depth (hdrDepth_), for the temporal antialiasing to follow them back.
    GLuint motionFbo_ = 0, motionColor_ = 0;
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
    // The rocks and plants of the open ground round the camera, on the planet it is near.
    std::unique_ptr<WildCover> wild_;
    std::unique_ptr<WildCover> wildFar_;   // the far forest
    std::unique_ptr<Sward> sward_;
    const Terrain* wildTerrain_ = nullptr;
    // Its animals, and what draws them and the plants built from code.
    std::unique_ptr<Fauna> fauna_;
    std::unique_ptr<WildLifeRenderer> wildLife_;
    const Terrain* wildLook_ = nullptr;     // the world whose colours wildLife_ has
    double wildClock_ = -1;
    // The `wild-KIND` scenes, on foot in the open country: forest, mountain, meadow, desert, coast, alien,
    // or by a herd, under a flock, over a school of fish.
    void placeWildScene(const std::string& kind);
    void updateWild();
    // What of the wild is drawn this frame, gathered once for the shadow maps and the picture.
    struct WildFrame {
        bool ready = false;
        SiteView view;
        std::vector<WildProp> things;
        std::vector<WildPlant> plants;
        std::vector<WildAnimal> animals;
        // The sward, kept on the GPU in the frame of a point of the ground near the walker (planet
        // frame), handed over again when it changes or he has gone some way from that point.
        bool sward = false;
        SiteView swardView;
        dvec3 swardAnchorKm;
        uint64_t swardRevision = ~0ull;
        // The far forest, kept on the GPU in the same way, handed over again when it changes (at most
        // every few frames) or the eye has gone some way from that point.
        bool far = false;
        SiteView farView;
        WildFarReach farReach;
        dvec3 farAnchorKm;
        uint64_t farRevision = ~0ull;
        int farAge = 0;                     // frames since it was handed over
        const void* farRenderers = nullptr; // the renderers it was handed to
        size_t farParcelCount = 0;          // active parcels when far forest was gathered
    };
    WildFrame wildFrame_;
    bool insideClaimedParcel(const dvec3& bodyPosKm, double bufferM = 14.0) const;
    void prepareWild(const dvec3& camKm, const Mat4& viewProj);
    void keepFarForest(const dvec3& groundKm, const dvec3& camKm, const Mat4& viewProj);
    bool wildCastsShadows() const;
    void drawWildShadows(const Mat4& caster);
    void drawWild();
    std::unique_ptr<FarGalaxies> far_;
    std::unique_ptr<NebulaRenderer> nebulaRenderer_;
    std::unique_ptr<BlackHoleRenderer> blackHole_;
    std::unique_ptr<ShipRenderer> ship_;
    std::unique_ptr<CockpitRenderer> cockpit_;
    std::unique_ptr<EffectsRenderer> effects_;
    std::unique_ptr<RippleRenderer> ripplesRenderer_;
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
    bool onStructure_ = false;          // landed on something built, not on the ground
    double speedKmS_ = 0;
    std::optional<StarHit> nearestStar_;
    std::optional<Target> target_;
    // Normal engines never exceed the speed of light; the hyperdrive (hyperdrive_) jumps.
    Drive lastDrive_ = Drive::Normal;   // drive state at the last frame drawn
    double hyperExitTime_ = -1e9;       // when the ship last dropped out of hyperspace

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
    std::future<model::ModelCatalog> modelsLoading_;   // read on other threads from the start, until the world opens
    model::ModelCatalog models_;             // the models and prefabs of the assets; often empty
    std::shared_ptr<ModelGpu> modelGpu_;     // what they put on the card; absent without models
    void loadModels();
    bool modelsReady() const { return !modelGpu_ || modelGpu_->ready(); }
    model::SiteDressing dressing_;           // the buildings of site_ drawn from models
    void useSite(Site site, model::SiteDressing dressing, bool trees);   // makes it the gate site of the current system
    void placeModelScene();                  // the `model` scene, once the pilot stands on the plaza
    double previewFovY_ = 0;                 // field of view of the `model` scene's camera; 0: the usual one
    bool eyeHeld_ = false;                   // the eye stays where that camera is until the pilot walks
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
    WorldClock clock_;
    PlanetCarrier carrier_;             // how much of its planet's turn the ship takes, and the parked ship on its planet
    CarrySituation carrySituation() const;
    bool sharedClock() const { return net_.online(); }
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
    double walkedM_ = 0;               // in all, so that the others see the steps
    dvec3 footVelKmS_;
    bool shipIsHere() const;
    double shipAwayM() const;          // the walker from the parked ship, along the whole length of its hull
    void leaveShip();
    void boardShip();
    void callShip();
    void interact();
    void updateOnFoot(double dt);
    std::string footPrompt() const;

    // The gate of the current system (game/gate_ring.h), the tunnel between two gates
    // (game/gate_tunnel.h), and what the ring tells the game (game_gate.cpp).
    class GateLink final : public GateHost {
    public:
        explicit GateLink(Game& game) : game_(game) {}
        void sound(Sound sound) override;
        void sendEvent(const PlanetKey& to, net::GateEventKind kind, int locks) override;
        void message(const std::string& text) override;
        void opened(const GateWorld& dest) override;
        void arrive(const GateWorld& dest) override;

    private:
        Game& game_;
    };
    GateLink gateLink_{*this};
    GateRing gate_{gateLink_};
    GateTunnel tunnel_;
    GateSituation gateSituation() const;
    bool dialUi_ = false;               // the console is open
    void setTunnelStars(double inside);   // the stars of the way as seen at that time in the tunnel
    void receiveGateEvent(const net::GateEventMsg& event);
    std::string gateMessage_;
    double gateMessageTime_ = -100;
    struct KnownGate {
        GateAddress address;
        std::string name;
        bool city;
        bool lit;                  // a dormant one can be reached, not dialled from
        Planet world;              // its planet and where the gate stands on it (in the planet's own
        dvec3 siteDir;             // frame), to tell whether it is day there at this moment
    };
    GateAddress tourAddress_;           // address the demonstration dials
    std::vector<KnownGate> addressBook_;
    void dialSymbol(int symbol);
    // A dormant gate and its console: the cores set in it one by one, and the few seconds it takes to
    // wake once it holds them all.
    PlanetKey siteKey() const { return {frame_.cell, system_.id, sitePlanet_}; }
    bool siteLit() const { return sitePlanet_ < 0 || gateLit(siteKey()); }
    double wakeAge_ = 1e9;              // seconds since it was lit
    void installCore();
    bool scriptInstall_ = false;        // --panels install
    bool coreAsked_ = false;            // on a server: a core has left the hold, and its answer is awaited
    double serverJoinedAt_ = -1e9;      // what it tells in the first moments is history, not news
    void coreInstalled(const GateRecord& gate, bool mine);   // what the ledger now says of a gate that took one
    void wakeGate(double dt);
    void drawDormantUi();
    ui::Rect installButton() const;
    void openConsole();
    void updateGate(double dt);
    void travelThroughGate();
    void arriveThroughGate(GateWorld dest);   // a copy: the ring it comes from is reset on the way
    void buildAddressBook();
    void warmUpSite();
    bool siteWarm_ = false;           // the sites' programs have met the driver in every state they are drawn in
    void drawGlyph(int symbol, float x, float y, float size, Rgba color);
    void drawDialUi();
    bool dialUiClick();
    static void onChar(GLFWwindow* w, unsigned int codepoint);

    // Black hole capture and orbital wormholes.
    BlackHoleFall hole_;
    double time_ = 0;
    bool holeSkyReady_ = false;         // the cube map of the sky round a black hole has all its faces
    double holeSkyTime_ = 0;            // when a face of it was last drawn
    double wormholeCooldown_ = 0.0;
    dvec3 wormholePosKm() const;
    void updateWormhole(double dt);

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
    ShipRest rest_;                     // of the ship, flown or parked, near the ground
    double afloat_ = 0;                 // 0..1, how much of the ship the water carries, eased
    double wetGear_ = 0;                // 0..1, how far the legs are folded for the water under them
    double bobHeaveM_ = 0, bobRoll_ = 0, bobPitch_ = 0;     // how it rides the waves
    double restPitch_ = 0, restRoll_ = 0;   // how it leans along the slope it stands on, eased (ShipRest)
    double restLegs_[kMostFeet] = {};       // how much longer than at rest each leg is, to reach the ground, eased (ShipRest::legM)
    double nextHullRing_ = 0;           // when the waves next break against it
    bool wasAfloat_ = false;
    double shipGear() const;            // 0 folded .. 1 down
    double rampDown_ = 0;               // 0..1, boarding ramp of the parked ship
    SiteCollision solid_;               // what is solid on the gate site of the current system
    // The settlements of the planet the ship is near, besides its gate city (game_settlements.cpp):
    // the few nearest the ship made in full on another thread, each drawn in full while the camera
    // is near it and as blocks further off; the one nearest the ship is also solid and peopled. The
    // others are drawn as blocks with their fields, and all of them as lights at night.
    struct SettlementLoad {
        Site site;
        model::SiteDressing dressing;
        SiteCollision solid;
        std::shared_ptr<SiteMesh> mesh;
    };
    struct Town {
        int planet = -1, index = -1;   // index into Terrain::settlements()
        Site site;
        model::SiteDressing dressing;
        SiteCollision solid;
        std::unique_ptr<SiteRenderer> renderer;
        bool full = false;             // the camera is near enough to draw it in full, else as blocks
        double madeAt = 0;             // game time when it was made
        double shown = 0;              // how much of it is drawn in full, as it dissolves between the two
    };
    static constexpr int kTownPool = 5;   // settlements made in full at once
    std::vector<std::unique_ptr<SiteRenderer>> townPool_;   // renderers not in use
    std::vector<Town> towns_;
    std::unique_ptr<CrowdRenderer> townCrowd_;               // the people of the one nearest the camera
    int crowdPlanet_ = -1, crowdIndex_ = -1;
    std::unique_ptr<SettlementRenderer> farSettlements_;
    // The bridges of the roads near the ship (game_bridges.cpp).
    struct NearBridge {
        uint64_t key;                  // of the planet, as SettlementRenderer::planetKey()
        int index;                     // into SettlementMap::bridges()
        Bridge shape;
        Bridge::Frame frame;
        SiteCollision solid;
    };
    std::vector<NearBridge> bridges_;
    std::unique_ptr<BridgeRenderer> bridgeRenderer_;
    ShoreLights shoreLights_;      // the lamps of the places by the water, mirrored in it at night
    WaterLightTerrainShade waterLightShade_;   // and how much of each the ground hides from the water
    void updateBridges(const SettlementMap& map, const CivilizationProfile& civ, uint64_t key, const dvec3& camKm, const dvec3& shipKm);
    double bridgeRadiusKm(const dvec3& posKm) const;
    dvec3 bridgeWalkerOut(const dvec3& posKm) const;
    bool collideBridges(const dvec3& beforeKm, const std::vector<std::pair<dvec3, double>>& hull);
    // The bridges of a planet within `withinKm` of a place, as what a called ship flies over, in the
    // frame of the system as the planet stands now; and how near the nearest edge of one is (metres).
    std::vector<FlightObstacle> bridgeObstacles(int planet, const dvec3& nearKm, double withinKm) const;
    double nearestBridgeM(int planet, const dvec3& posKm) const;
    void placeBridgeScene(bool onFoot, bool call = false);
    // Where the bridge-call scene stands round a bridge: by the ramp at one end (0 at `a`, 1 at `b`),
    // the walker on one side of it (+1 along the bridge's z, -1 against) and the ship on the other.
    struct BridgeCall {
        const Bridge* bridge = nullptr;
        int end = 0;
        double side = 1.0;
        double alongM() const;     // metres from `a`
        double walkerM() const;    // metres across from the middle of the road
        double shipM() const;
    };
    BridgeCall bridgeCallPlace() const;
    int settlementPlanet_ = -1, settlementIndex_ = -1;   // the town nearest the ship: index into Terrain::settlements()
    std::future<SettlementLoad> settlementLoading_;
    int loadingPlanet_ = -1, loadingIndex_ = -1;
    bool settlementsPending_ = false;   // some near settlement is still to be made, in full or as blocks
    double dissolveTime_ = -1e9;
    // The settlements drawn as blocks and the roads between them, worked out on another thread.
    struct PlacesLoad {
        uint64_t key = 0;              // of the planet, as SettlementRenderer::planetKey()
        std::vector<std::pair<int, SettlementPlace>> places;
        std::vector<std::pair<int, RoadRibbon>> roads;
    };
    std::future<PlacesLoad> placesLoading_;
    // The lights of every settlement of another people's planet (alienLights), worked out on another
    // thread once the planet is near, so that from afar each is seen by its own lights.
    struct FarLightsLoad {
        uint64_t key = 0;
        bool complete = false;         // false when it was cancelled part of the way
        std::vector<std::pair<int, std::vector<SettlementPlace::Light>>> lights;
    };
    std::future<FarLightsLoad> farLightsLoading_;
    std::shared_ptr<std::atomic<bool>> farLightsCancel_;
    uint64_t farLightsKey_ = 0;        // the planet they were last worked out for, or are being
    void updateFarLights(uint64_t key, const CivilizationProfile& civ);
    int placesPlanet_ = -1;
    std::vector<int> placesNear_;       // those nearest the camera, in order when last looked up
    double placesTime_ = -1e9, patchesTime_ = -1e9;
    double patchesKm_ = 0;              // from where all of them are drawn as patches of ground
    static constexpr double kSiteWithinKm = 80.0;   // the gate city is drawn by its own renderer up to here
    void updatePlaces(const Terrain& terrain, const CivilizationProfile& civ);
    void addFarWalkers(SettlementView& v, const FrameView& view) const;
    bool castsShadows(const Town& town, const SiteView& view) const;
    void updateSettlements();
    std::optional<SettlementView> settlementView(const FrameView& view) const;
    void drawSettlements(const SettlementView& view);
    // The towns drawn in full this frame and their views, the one nearest the ship first.
    std::vector<std::pair<Town*, SiteView>> settlementViews(const FrameView& view);
    SiteView townView(const Town& town, const FrameView& view) const;
    bool settlementHere() const { return settlementIndex_ >= 0 && settlementPlanet_ == nearPlanet_ && inSystem_ && primaryTown(); }
    const Town* primaryTown() const;
    const Site& settlementSite() const { return primaryTown()->site; }
    const SiteCollision& settlementSolid() const { return primaryTown()->solid; }
    const Settlement& settlementData() const;
    SiteFrame townFrame(int planet, int index) const;
    SiteFrame settlementFrame() const { return townFrame(settlementPlanet_, settlementIndex_); }
    dvec3 toSettlementM(const dvec3& posKm) const;
    dvec3 fromSettlementM(const dvec3& metres) const;
    bool settlementsIdle() const { return !settlementLoading_.valid() && !placesLoading_.valid() && !farLightsLoading_.valid() && !settlementsPending_; }
    // The era and state of one settlement of a planet, from the planet's civilization.
    CivilizationProfile settlementCivilization(int planet, const Settlement& s) const;
    SiteShape settlementShape(int planet, const Settlement& s, bool people) const;
    void placeSettlementScene();          // the `settlement` scene
    void placeShoreScene();               // and its settlement by the water
    SiteView shadowSite_;               // the site drawn this frame, and its map of roof heights (0: none)
    GLuint shadowTex_ = 0;
    std::unique_ptr<SunShadowMaps> sunShadows_;   // the sun's shadows near the camera
    bool shadowsWanted() const { return settings_.shadows && !opt_.noShadows; }
    std::unique_ptr<AmbientOcclusion> occlusion_;
    std::unique_ptr<Bloom> bloom_;
    // Temporal antialiasing near the ground of a world (temporalWanted), and what the last picture it
    // was used in needs to follow its pixels: the planet, its turn and the camera in its own frame, the
    // view. A picture drawn again before the world moves on (while something loads) is one more sample.
    std::unique_ptr<TemporalAntialiasing> temporal_;
    bool temporalWanted() const { return settings_.temporalAA && !opt_.noTemporalAA; }
    struct TemporalPast {
        bool valid = false;
        int planet = -1;
        Quat spin;
        dvec3 cameraBodyKm;
        Mat4 viewProj;
    } temporalPast_;
    uint64_t temporalDraws_ = 0;        // pictures drawn with it, which step through its jitter
    std::unique_ptr<Environment> environment_;   // the photographed sky the city mirrors
    SitePortrait portrait_;             // the figures of the `portrait` scene
    double eye_ = 1.0;                  // 0..1, how much of the faint sky the eye lets through (1 in the dark)
    double eyeTime_ = -1e9;             // when it was last updated
    double tourClearKm_ = 0;            // height the demonstration's glide keeps, to pass over the roofs
    // Walkers in the water (game/wading.h, game_water.cpp): the pilot, the other players near him, and
    // the marks they leave on the surface, each at a place of its planet (in its own frame).
    Wader wader_;
    Footing wadingShown_ = Footing::Dry;        // what the HUD said last, while it fades
    struct WaterMark {
        int planet = -1;
        dvec3 bodyKm;
        double at = 0;
        float strength = 1, seed = 0;
        bool splash = false;
    };
    std::vector<WaterMark> waterMarks_;
    struct OtherWader {
        Wader wader;
        double walkedM = 0, seenAt = 0;
    };
    std::unordered_map<PlayerId, OtherWader> otherWaders_;
    double waterDepthM(int planet, const dvec3& posKm, double standKm) const;
    void stirWater(int planet, const dvec3& eyesKm, const dvec3& heading, const std::vector<WaterBeat>& beats, double speedMS, double loudness);
    void updateWaders(double dt);
    void putInWater(PilotFigure& f, PlayerId id) const;
    void drawRipples(const dvec3& camKm, const Basis& camera, const Mat4& viewProj);
    void drawWading(float cx, float bottom);
    void drawUnderwater();
    double nearPlaneKm() const;
    double fallMS_ = 0;                 // speed at which the walker is falling, metres per second
    bool shipTouching_ = false;         // the ship is against a building, the platform or the ring
    Settings settings_;                 // sound levels and keys, edited and stored by the menu
    // The design the player's ship is drawn and measured with: the settings', unless the command line
    // asks for another for this run; changed at once when the player changes it in the menu.
    ShipDesign shipDesign_ = ShipDesign::Modern;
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
    double leanTurnPitch_ = 0, leanTurnRoll_ = 0, settle_ = 0, settleVel_ = 0, sinkMS_ = 0, lastAltitudeKm_ = 1e30;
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
    std::vector<std::array<double, 3>> arriveLifts_;   // where its flight rises over a bridge (CalledFlight::lifts)
    double lastX_ = 0, lastY_ = 0, cursorX_ = 0, cursorY_ = 0;
    bool clickPending_ = false;
    std::optional<StarHit> hoverStar_;
    std::optional<GalaxyHit> hoverGalaxy_;
    std::optional<NebulaHit> hoverNebula_;
    int hoverPlanet_ = -1;
    uint64_t frameCount_ = 0;

    // Parcel building: the builder (game/builder.h) and what it asks of the game (game_build.cpp).
    class BuildLink final : public BuildHost {
    public:
        explicit BuildLink(Game& game) : game_(game) {}
        bool online() const override;
        void requestParcel(const ParcelRecord& candidate) override;
        void requestParcelStyle(const PlanetKey& planet, ParcelId parcelId, uint8_t style) override;
        void requestPlacement(const PlanetKey& planet, const StructureRecord& structure) override;
        void requestRemoval(const PlanetKey& planet, StructureId structure) override;
        std::string keyName(Action action) const override;
        void notify(const std::string& text) override;
        void sound(Sound sound) override;
        double materials() const override;
        void useMaterials(double units) override;
        void changed() override;

    private:
        Game& game_;
    };
    BuildLink buildLink_{*this};
    Builder builder_{buildLink_};
    BuildSituation buildSituation() const;   // where the player is, for the builder
    std::unique_ptr<build::BuildRenderer> buildRenderer_;
    build::OutpostStyle outpostStyle_ = build::OutpostStyle::Orbital;
    uint64_t renderedParcelVersion_ = 0;     // what the build renderer was last given
    ParcelId renderedParcelId_ = 0;

    // Multiplayer: the session on a server, its chat and the directory (game/net_session.h), and the
    // adapter through which it reports to the game.
    class NetLink final : public NetHost {
    public:
        explicit NetLink(Game& game) : game_(game) {}
        void notify(const std::string& text) override;
        void learn(const PlanetKey& place) override;
        void gateEvent(const net::GateEventMsg& event) override;
        void planetSnapshot(const net::PlanetSnapshotMsg& snapshot) override;
        void planetDeltas(const std::vector<net::DeltaBroadcastMsg>& deltas) override;
        void worldBegins() override;
        void gateChanged(const GateRecord& gate) override;
        void resourceTaken(const TakenRecord& taken) override;
        void coreAnswered(const PlanetKey& gate, bool accepted, const std::string& why) override;
        void takeRefused(const PlanetKey& planet, uint32_t resource, const std::string& why) override;
        void namePlanet(const DiscoveryRecord& discovery) override;
        void claimParcel(const std::string& title) override;
        void marketSnapshot(const net::MarketSnapshotMsg& snapshot) override;
        void marketUpdate(const net::MarketUpdateMsg& update) override;
        void marketTradeAnswered(const PlanetKey& planet, Commodity commodity, int quantity, bool isBuy,
                                 bool accepted, int64_t unitPrice, const std::string& why) override;

    private:
        Game& game_;
    };
    NetLink netLink_{*this};
    NetSession net_{netLink_};
    NetSituation netSituation() const;       // where the player is, for the session
    DirectoryView directoryView() const;     // what the directory shows: the server's, or the pilot's own

    // The names of the worlds (game/world_naming.h, game_naming.cpp).
    class NamingLink final : public NamingHost {
    public:
        explicit NamingLink(Game& game) : game_(game) {}
        NameState nameState(const PlanetKey& world) const override;
        void giveName(const PlanetKey& world, const std::string& name) override;
        void notify(const std::string& text) override;

    private:
        Game& game_;
    };
    NamingLink namingLink_{*this};
    WorldNaming naming_{namingLink_};
    const DiscoveryRecord* worldName(const PlanetKey& world) const;    // and who gave it; null: none
    NameState nameState(const PlanetKey& world) const;
    void openNaming();
    void handleNamingKey(int key);
    void drawNaming();
    // A line of text is being typed: the keys move nothing.
    bool typing() const { return net_.chatOpen() || naming_.typing(); }
    bool swallowNextChar_ = false;

    // Courier contracts, credits economy, and settlement market (game_contracts.cpp).
    bool contractUi_ = false;
    std::vector<Contract> availableContracts_;
    PlanetKey contractsOrigin_;
    int64_t credits() const { return progress_.here().credits; }
    const ShipUpgrades& upgrades() const { return progress_.here().upgrades; }
    const std::optional<Contract>& activeContract() const { return progress_.here().activeContract; }
    bool atLivingSettlement() const;
    void refreshContracts();
    void checkContractDelivery();
    void toggleContractUi();
    void drawContractUi();
    bool contractUiKey(int key);
    void acceptContract(int index);
    void buyMaterials();
    void buyCore();
    void buyUpgrade(int which);
    void targetActiveContract();

    // Inter-outpost trade & era-based dynamic economy (game_trade.cpp).
    bool tradeTab_ = false;
    int tradeSelected_ = 0;
    TradeState& trade() { return progress_.here().trade; }
    const TradeState& trade() const { return progress_.here().trade; }
    bool atPlayerOutpost(int* moduleCount = nullptr, std::string* outpostName = nullptr) const;
    bool atTradeMarket() const;
    MarketState* currentMarket();
    void requestOnlineMarket();
    void applyOnlineMarketSnapshot(const net::MarketSnapshotMsg& snapshot);
    void applyOnlineMarketUpdate(const net::MarketUpdateMsg& update);
    void onOnlineTradeAnswered(const PlanetKey& planet, Commodity commodity, int quantity, bool isBuy,
                               bool accepted, int64_t unitPrice, const std::string& why);
    void tradeBuy(int qty);
    void tradeSell(int qty);
    bool tradeUiKey(int key);
    void drawTradeUi();
    float drawTradeBadge(float x, float y);

    // "Find Earth" long-term quest mode (world/quest.h).
    double questCompleteBannerTime_ = -1e9;
    FindEarthQuest& findEarth() { return progress_.here().findEarth; }
    const FindEarthQuest& findEarth() const { return progress_.here().findEarth; }
    void recordEarthClue(const PlanetKey& source, const dvec3& starPos, const std::string& sourceName,
                         double precisionScale = 1.0);
    void checkFindEarthCompletion();
    float drawQuestTracker(float x, float y);
    void drawQuestCompletionBanner();
};

}  // namespace wx
