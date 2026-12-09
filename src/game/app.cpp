#include "game/app.h"

#include <epoxy/gl.h>
#include <GLFW/glfw3.h>

#include <algorithm>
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
#include "core/hash.h"
#include "core/jobs.h"
#include "galaxy/galaxy.h"
#include "galaxy/system.h"
#include "galaxy/universe.h"
#include "render/black_hole.h"
#include "render/far_galaxies.h"
#include "render/figure_assets.h"
#include "render/gl_util.h"
#include "render/nebula_renderer.h"
#include "render/planet_renderer.h"
#include "game/savegame.h"
#include "game/settings.h"
#include "planet/collision.h"
#include "planet/site.h"
#include "render/ship_renderer.h"
#include "render/effects_renderer.h"
#include "render/site_renderer.h"
#include "render/starfield.h"
#include "render/text.h"

namespace wx {

namespace {

constexpr double kFovY = 60.0 * kPi / 180.0;
// On foot the view is narrower: people stand close, and a wide angle stretches whoever is near the
// edge of the picture.
constexpr double kFootFovY = 48.0 * kPi / 180.0;
constexpr double kNearKm = 0.0005;
constexpr double kEnterSystemLy = 0.5;        // a system becomes "current" inside this distance
constexpr double kLeaveSystemLy = 0.6;
constexpr double kEyeHeightKm = 0.0018;
constexpr double kLightSpeedKmS = 299792.458;
constexpr double kHoverPixels = 14.0;
constexpr double kLightSpeedLyS = kLightSpeedKmS / kLyKm;
constexpr double kChargeSeconds = 1.5;
// Entering and leaving hyperspace: how long the window takes to sweep over the view, and its radius
// (in screen heights) when the drive is charged.
constexpr double kEnterSeconds = 0.9, kExitSeconds = 1.1, kWindowOpen = 0.13;
// Black holes, in Schwarzschild radii: gravity is felt inside kPullRadius, and inside kCaptureRadius
// neither the engines nor the hyperdrive can pull the ship out.
constexpr double kPullRadius = 15.0;
constexpr double kCaptureRadius = 3.0;
constexpr double kHoleArrival = 22.0;      // a jump to a black hole ends this many radii from it
constexpr double kFallSeconds = 5.0;
constexpr double kRecordFps = 30.0;
// Chase camera: behind and above the ship, in km.
constexpr double kChaseBackKm = 0.058, kChaseUpKm = 0.018;
// How near and how far Ctrl + wheel brings the chase camera, as multiples of its usual distance.
constexpr double kChaseNearFactor = 0.45, kChaseFarFactor = 2.6;
constexpr double kLeaveSeconds = 4.0;                           // the walk away from the hull after leaving the ship
constexpr double kHatchRightM = 10.0, kLeaveOutM = 15.0;        // where that walk starts (just clear of the hull) and ends, to the right of the ship's axis
constexpr double kArriveSeconds = 8.0;                          // the flight of a ship that was called
// Where the engines end, in the ship's frame (x right, y up, bow towards -z): the exhaust starts there.
const dvec3 kNozzlesM[3] = {{-2.35, 0.80, 19.4}, {2.35, 0.80, 19.4}, {0.0, 0.65, 19.4}};
constexpr double kDescentSeconds = 24.0;
// On foot.
constexpr double kEyeM = 1.7, kWalkMS = 5.0, kRunMS = 11.0;
constexpr double kBoardRangeM = 16.0, kConsoleRangeM = 4.5;
// Gate: seconds between two lock lamps, and how long an opened gate stays open.
constexpr double kGateOpenSeconds = 38.0;
// A lock: the band turns for 0.7 to 1.4 s according to the way to go, then the jaws take half a second to
// close. Crossing a gate is 2.4 s in its tunnel; the far side is reached half-way.
constexpr double kClampSeconds = 0.5, kTransitSeconds = 2.4;

const char* kBlitVs = R"(#version 450 core
out vec2 vUv;
void main() {
    vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));
    vUv = p;
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
})";
const char* kTonemapFs = R"(#version 450 core
in vec2 vUv;
uniform sampler2D uHdr;
uniform sampler3D uNoise;
uniform int uPortalMode;   // 0: normal space. 1: a window on hyperspace opens ahead (the tunnel shows inside
                           // its circle). 2: a window on normal space opens at the end of the tunnel.
uniform float uPortal;     // radius of that window, in screen heights; 3 or more covers the screen
uniform float uStretch;    // 0..1, how far the stars are drawn out towards the window
uniform float uBurst;      // 0..1, the blue-white glare when the ship crosses the window
uniform float uFlash;      // 0..1, the white flash of a wormhole
uniform float uGate;      // 1 in the tunnel between two gates
uniform float uRush;      // how far that tunnel has been run through
uniform float uTime, uAspect;
out vec4 oCol;
void main() {
    vec2 d = (vUv - 0.5) * vec2(uAspect, 1.0);
    float r = length(d) + 1e-4;
    // Normal space. When the ship lunges at the window, or has just dropped out of one, every light is
    // drawn out into a streak that points at the middle of the screen.
    vec3 c = vec3(0.0);
    if (uStretch > 0.001) {
        float reach = uStretch * 0.45 * smoothstep(0.0, 0.5, r);
        for (int i = 0; i < 12; ++i) c += texture(uHdr, 0.5 + (vUv - 0.5) * (1.0 - reach * float(i) / 11.0)).rgb;
        c *= (1.0 + 0.9 * uStretch) / 12.0;
    } else {
        c = texture(uHdr, vUv).rgb;
    }
    c = 1.0 - exp(-c * 1.15);
    if (uPortalMode != 0) {
        // Hyperspace is a tunnel of blue cloud that the ship flies along: its walls come out of the
        // bright mouth far ahead, grow and sweep past the ship, twisting slowly.
        float angle = atan(d.y, d.x);
        float depth = 0.30 / r;
        float flow = uTime + uRush;
        float twist = angle + depth * 0.22 + flow * 0.12;
        vec3 p1 = vec3(cos(twist) * 0.9, sin(twist) * 0.9, depth * 0.55 + flow * 1.5);
        vec3 p2 = vec3(cos(twist * 2.0) * 0.7 + 3.1, sin(twist * 2.0) * 0.7, depth * 1.6 + flow * 2.8);
        vec3 p3 = vec3(cos(angle * 3.0) * 1.6, sin(angle * 3.0) * 1.6, depth * 0.12 + flow * 0.8);
        float clouds = texture(uNoise, p1).r * 0.62 + texture(uNoise, p2).r * 0.38;
        float billow = smoothstep(0.36, 0.72, clouds);
        float filaments = pow(smoothstep(0.52, 0.80, texture(uNoise, p3).r), 2.0);
        vec3 tunnel = mix(vec3(0.01, 0.03, 0.16), vec3(0.10, 0.36, 0.95), billow);
        tunnel += vec3(0.45, 0.75, 1.0) * billow * billow * 0.35;
        tunnel += vec3(0.65, 0.88, 1.0) * filaments * (0.14 + 0.55 * uGate);
        tunnel = mix(tunnel, tunnel.grb * vec3(0.9, 1.25, 1.1) + vec3(0.02, 0.10, 0.16), uGate * 0.55);      // a gate's tunnel is paler and greener
        tunnel *= 0.30 + 0.95 * smoothstep(0.0, 0.55, r);           // the walls nearest the ship are brightest
        tunnel += vec3(0.75, 0.90, 1.0) * exp(-r * r * 55.0) * 1.3;  // the mouth of the tunnel

        // The window between the two spaces: a circle with a ragged, turning, burning edge.
        float ragged = texture(uNoise, vec3(cos(angle) * 0.9, sin(angle) * 0.9, uTime * 0.5)).r - 0.5;
        float lobes = texture(uNoise, vec3(cos(angle + uTime * 0.8) * 0.35, sin(angle + uTime * 0.8) * 0.35, uTime * 0.2 + 0.5)).r - 0.5;
        float radius = uPortal * (1.0 + 0.30 * ragged + 0.25 * lobes);
        float soft = 0.05 * radius + 0.003;
        float inside = 1.0 - smoothstep(radius - soft, radius + soft, r);
        float inTunnel = uPortalMode == 1 ? inside : 1.0 - inside;
        float rim = exp(-pow((r - radius) / (0.10 * radius + 0.006), 2.0));
        // Its light spills on the side of normal space.
        float spill = uPortalMode == 1 ? exp(-max(r - radius, 0.0) / (0.55 * radius + 0.01)) * (1.0 - inside)
                                       : exp(-max(radius - r, 0.0) / (0.55 * radius + 0.01)) * inside;
        c = mix(c, tunnel, inTunnel);
        c += vec3(0.55, 0.80, 1.0) * (rim * (1.3 + 0.8 * ragged) + spill * 0.35) * step(uPortal, 2.9);
    }
    c = mix(c, vec3(0.80, 0.92, 1.0), uBurst);
    c = mix(c, vec3(1.0), uFlash);
    oCol = vec4(pow(c, vec3(1.0 / 2.2)), 1.0);
})";

std::string fmt(const char* format, ...) {
    char buf[512];
    va_list args;
    va_start(args, format);
    std::vsnprintf(buf, sizeof buf, format, args);
    va_end(args);
    return buf;
}

std::string formatDistanceKm(double km) {
    if (km < 1.0) return fmt("%.1f m", km * 1000.0);
    if (km < 1.0e6) return fmt("%.0f km", km);
    if (km < 0.01 * kLyKm) return fmt("%.3f AU", km / kAuKm);
    return fmt("%.2f ly", km / kLyKm);
}
std::string formatSpeedKmS(double kmS) {
    if (kmS < 1.0) return fmt("%.1f m/s", kmS * 1000.0);
    if (kmS < kLightSpeedKmS) return fmt("%.0f km/s", kmS);
    if (kmS < 0.01 * kLyKm) return fmt("%.1f c", kmS / kLightSpeedKmS);
    return fmt("%.2f ly/s", kmS / kLyKm);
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
    void loadGame();
    bool applySave(const SaveGame& s, std::string& error);
    void newUniverse(uint64_t seed);
    // Keys.
    double fovY() const { return onFoot_ ? kFootFovY : kFovY; }
    bool held(Action action) const;
    void press(Action action);
    // The menu opened with Esc.
    enum class Menu { Closed, Main, Audio, Keys, NewGalaxy };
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
    void closeMenu();
    void storeSettings();
    std::vector<MenuRow> menuRows() const;
    MenuBox menuBox(int row, int count) const;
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
    bool project(const dvec3& rel, float& x, float& y) const;
    std::vector<std::string> starLines(const StarHit& hit) const;
    std::vector<std::string> planetLines(const Planet& p, double distKm) const;
    void saveScreenshot(const std::string& path) const;

    static void onScroll(GLFWwindow* w, double, double dy);
    static void onMouseButton(GLFWwindow* w, int button, int action, int);
    static void onKey(GLFWwindow* w, int key, int, int action, int);

    Options opt_;
    GLFWwindow* window_ = nullptr;
    int fbW_ = 0, fbH_ = 0;
    GLuint hdrFbo_ = 0, hdrColor_ = 0, hdrDepth_ = 0, lensFbo_ = 0, lensColor_ = 0, ldrFbo_ = 0, ldrColor_ = 0;
    GLuint tonemapProgram_ = 0, emptyVao_ = 0, noise_ = 0;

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
    std::unique_ptr<EffectsRenderer> effects_;
    std::unique_ptr<Synth> synth_;
    std::unique_ptr<AudioOutput> audio_;        // absent when muted, hidden or without a sound library
    void updateAudio();
    void saveRecordedSound() const;
    std::vector<int16_t> recordedSound_;        // soundtrack of a recording
    bool wasLanded_ = false;
    double warningTime_ = 0;
    std::unique_ptr<TextRenderer> text_;

    // A galaxy being generated on worker threads, usually the destination of the jump in progress.
    struct Loading {
        GalaxyDesc desc;
        std::future<std::shared_ptr<const GalaxyData>> future;
    };
    std::optional<Loading> loading_;
    std::vector<std::future<std::shared_ptr<const GalaxyData>>> abandoned_;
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
    double rippleAge_ = 1e9;            // seconds since something crossed the surface
    float rippleAt_[2] = {0, 0};
    GateWorld gateDest_;
    bool gateValid_ = false;
    bool gateIncoming_ = false;         // the open gate is the one just arrived through: it cannot be entered
    std::string gateMessage_;
    double gateMessageTime_ = -100;
    struct KnownGate {
        GateAddress address;
        std::string name;
        bool city, daylight;
    };
    GateAddress tourAddress_;           // address the demonstration dials
    std::vector<KnownGate> addressBook_;
    void dialSymbol(int symbol);
    void startBandTurn();
    void updateGate(double dt);
    void travelThroughGate();
    void arriveThroughGate();
    void buildAddressBook();
    void drawGlyph(int symbol, float x, float y, float size, Rgba color);
    void drawDialUi();
    bool dialUiClick();
    static void onChar(GLFWwindow* w, unsigned int codepoint);

    // Black hole capture.
    bool falling_ = false, danger_ = false;
    double fallTime_ = 0, fallStartRs_ = 0, flash_ = 0, time_ = 0;

    // Input
    bool looking_ = false, showHelp_ = false, showDetails_ = false;
    bool chaseView_ = true;             // false: cockpit view
    double thrust_ = 0;                 // 0..1, smoothed, for the engine glow
    double leanRoll_ = 0, leanPitch_ = 0;   // radians: how far the hull leans into the current turn
    Quat lastRot_;                      // attitude one frame ago, to measure the turn
    double shipHeat_ = 0;               // 0..1, glow of the hull rubbing against the air
    dvec3 shipVelDir_{0, 0, -1};
    double rampDown_ = 0;               // 0..1, boarding ramp of the parked ship
    SiteCollision solid_;               // what is solid on the gate site of the current system
    SiteView shadowSite_;               // the site drawn this frame, and its map of roof heights (0: none)
    GLuint shadowTex_ = 0;
    SitePortrait portrait_;             // the figures of the `portrait` scene
    double eye_ = 1.0;                  // 0..1, how much of the faint sky the eye lets through (1 in the dark)
    double eyeTime_ = -1e9;             // when it was last updated
    double tourClearKm_ = 0;            // height the demonstration's glide keeps, to pass over the roofs
    double fallMS_ = 0;                 // speed at which the walker is falling, metres per second
    bool shipTouching_ = false;         // the ship is against a building, the platform or the ring
    Settings settings_;                 // sound levels and keys
    std::string settingsPath_;          // where they are kept; empty: nowhere (scripted runs)
    Menu menu_ = Menu::Closed;
    int menuItem_ = 0;                  // the row the keyboard is on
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
};

Game::Game(const Options& options) : opt_(options), universe_(options.seed) {
    if (!glfwInit()) throw std::runtime_error("could not initialise GLFW (is a display available?)");
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 4);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 5);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    glfwWindowHint(GLFW_VISIBLE, opt_.hidden ? GLFW_FALSE : GLFW_TRUE);
    GLFWmonitor* monitor = nullptr;
    if (opt_.fullscreen) {
        monitor = glfwGetPrimaryMonitor();
        const GLFWvidmode* mode = glfwGetVideoMode(monitor);
        opt_.width = mode->width;
        opt_.height = mode->height;
    }
    window_ = glfwCreateWindow(opt_.width, opt_.height, "Wormhole Xtrem", monitor, nullptr);
    if (!window_) {
        glfwTerminate();
        throw std::runtime_error("could not create an OpenGL 4.5 window");
    }
    glfwMakeContextCurrent(window_);
    glfwSwapInterval(opt_.screenshot.empty() && opt_.record.empty() ? 1 : 0);
    glfwSetWindowUserPointer(window_, this);
    glfwSetScrollCallback(window_, onScroll);
    glfwSetMouseButtonCallback(window_, onMouseButton);
    glfwSetKeyCallback(window_, onKey);
    glfwSetCharCallback(window_, onChar);

    // Reversed depth (1 at the near plane, 0 at infinity) keeps precision from one metre to light-years.
    glClipControl(GL_LOWER_LEFT, GL_ZERO_TO_ONE);
    glClearDepth(0.0);
    glDepthFunc(GL_GREATER);

    tonemapProgram_ = makeProgram("tonemap", kBlitVs, kTonemapFs);
    noise_ = makeNoiseTexture3D();
    glGenVertexArrays(1, &emptyVao_);
    glfwGetFramebufferSize(window_, &fbW_, &fbH_);
    createTargets(fbW_, fbH_);

    jobs_ = std::make_unique<JobSystem>(std::max(2u, std::thread::hardware_concurrency() - 1));
    text_ = std::make_unique<TextRenderer>();
    frame_ = universe_.home();
    if (opt_.hasGalaxy) {
        auto desc = universe_.galaxyAt({opt_.galaxyX, opt_.galaxyY, opt_.galaxyZ});
        if (!desc) throw std::runtime_error(fmt("universe cell %lld,%lld,%lld holds no galaxy (try --list-galaxies)", opt_.galaxyX, opt_.galaxyY, opt_.galaxyZ));
        frame_ = *desc;
    }
    galaxy_ = std::make_shared<const Galaxy>(frame_.params);
    stars_ = std::make_unique<Starfield>(buildGalaxyData(galaxy_), *jobs_);
    planets_ = std::make_unique<PlanetRenderer>(*jobs_);
    far_ = std::make_unique<FarGalaxies>(universe_, *jobs_);
    nebulaRenderer_ = std::make_unique<NebulaRenderer>();
    blackHole_ = std::make_unique<BlackHoleRenderer>();
    ship_ = std::make_unique<ShipRenderer>();
    effects_ = std::make_unique<EffectsRenderer>();
    siteRenderer_ = std::make_unique<SiteRenderer>(findAssetsDirectory(opt_.assetsDir));
    synth_ = std::make_unique<Synth>(opt_.seed);
    if (!opt_.hidden && !opt_.mute) audio_ = std::make_unique<AudioOutput>(*synth_);

    gal_ = startPosition();
    rot_ = quatLookAt(dvec3(-1, 0, 0), dvec3(0, 1, 0));
    if (opt_.hasPosition) gal_ = {opt_.posX, opt_.posY, opt_.posZ};
    if (!opt_.scene.empty()) placeScene(opt_.scene);
    if (opt_.load) loadGame();
    // The player's settings; scripted runs keep the defaults unless a file is named.
    settingsPath_ = !opt_.settingsFile.empty() ? opt_.settingsFile : (opt_.hidden ? std::string() : defaultSettingsPath());
    if (!settingsPath_.empty()) {
        std::string error;
        readSettings(settingsPath_, settings_, error);
    }
    if (opt_.menu == "main") openMenu(Menu::Main);
    else if (opt_.menu == "audio") openMenu(Menu::Audio);
    else if (opt_.menu == "keys") openMenu(Menu::Keys);
    else if (opt_.menu == "galaxy") openMenu(Menu::NewGalaxy);
    else if (!opt_.menu.empty()) throw std::runtime_error("unknown menu '" + opt_.menu + "' (expected main, audio, keys or galaxy)");
    if (opt_.hasJumpGalaxy) {
        auto desc = universe_.galaxyAt({opt_.jumpGalaxyX, opt_.jumpGalaxyY, opt_.jumpGalaxyZ});
        if (!desc) throw std::runtime_error(fmt("universe cell %lld,%lld,%lld holds no galaxy (try --list-galaxies)", opt_.jumpGalaxyX, opt_.jumpGalaxyY, opt_.jumpGalaxyZ));
        Target t;
        t.kind = Target::Kind::Galaxy;
        t.galaxy = *desc;
        t.name = desc->name + " galaxy";
        target_ = t;
        startJump();
    }
    if (opt_.hasJump) startJumpBy(dvec3(opt_.jumpX, opt_.jumpY, opt_.jumpZ) - gal_, fmt("%.0f  %.0f  %.0f", opt_.jumpX, opt_.jumpY, opt_.jumpZ));
    if (opt_.mouseX >= 0) { cursorX_ = opt_.mouseX; cursorY_ = opt_.mouseY; }
    else if (!opt_.screenshot.empty() || !opt_.record.empty()) { opt_.mouseX = opt_.mouseY = 1e9; cursorX_ = cursorY_ = 1e9; }   // no info bubble
    chaseView_ = !opt_.cockpit;
}

Game::~Game() {
    loading_.reset();      // waits for the worker threads of a galaxy still being generated
    abandoned_.clear();
    audio_.reset();
    siteRenderer_.reset();
    ship_.reset();
    effects_.reset();
    blackHole_.reset();
    nebulaRenderer_.reset();
    far_.reset();
    planets_.reset();
    stars_.reset();
    text_.reset();
    jobs_.reset();
    glfwDestroyWindow(window_);
    glfwTerminate();
}

void Game::createTargets(int w, int h) {
    if (hdrFbo_) {
        glDeleteFramebuffers(1, &hdrFbo_);
        glDeleteFramebuffers(1, &ldrFbo_);
        glDeleteTextures(1, &hdrColor_);
        glDeleteTextures(1, &hdrDepth_);
        glDeleteTextures(1, &ldrColor_);
        glDeleteFramebuffers(1, &lensFbo_);
        glDeleteTextures(1, &lensColor_);
    }
    auto makeTexture = [&](GLenum internal) {
        GLuint t;
        glGenTextures(1, &t);
        glBindTexture(GL_TEXTURE_2D, t);
        glTexStorage2D(GL_TEXTURE_2D, 1, internal, w, h);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        return t;
    };
    hdrColor_ = makeTexture(GL_RGBA16F);
    hdrDepth_ = makeTexture(GL_DEPTH_COMPONENT32F);
    ldrColor_ = makeTexture(GL_RGBA8);
    lensColor_ = makeTexture(GL_RGBA16F);
    glGenFramebuffers(1, &lensFbo_);
    glBindFramebuffer(GL_FRAMEBUFFER, lensFbo_);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, lensColor_, 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) throw std::runtime_error("lensing framebuffer is incomplete");
    glGenFramebuffers(1, &hdrFbo_);
    glBindFramebuffer(GL_FRAMEBUFFER, hdrFbo_);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, hdrColor_, 0);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, hdrDepth_, 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) throw std::runtime_error("HDR framebuffer is incomplete");
    glGenFramebuffers(1, &ldrFbo_);
    glBindFramebuffer(GL_FRAMEBUFFER, ldrFbo_);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, ldrColor_, 0);
    // The ship is drawn over the finished picture and still needs the scene's depth.
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, hdrDepth_, 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) throw std::runtime_error("output framebuffer is incomplete");
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

// How good a gate world looks to a visitor, from 1 to 3: is it day at the gate, and is the sky blue?
int Game::gateWorldAppeal(const Planet& p) {
    const Terrain there(p);
    const double sun = dot(there.siteDir(), normalize(-p.posKm));
    if (sun < 0.25) return 1;
    return p.type == PlanetType::Terran || p.type == PlanetType::Ocean ? 3 : 2;
}

// Finds, near the default starting point, a star with the planet the scenes need: the type asked with
// --planet, or else a landable planet with an atmosphere (a terran one if possible).
bool Game::findDemoSystem(StarHit& hit, int& planetIndex) const {
    static const char* const names[] = {"lava", "barren", "desert", "terran", "ocean", "ice", "gas", "icegiant"};
    const bool wantNight = opt_.planetType == "nightcity";
    const bool wantCity = opt_.planetType == "city" || wantNight, wantGate = opt_.planetType == "gate";
    int wanted = wantCity || wantGate ? 100 : -1;
    for (int i = 0; i < 8; ++i)
        if (opt_.planetType == names[i]) wanted = i;
    if (!opt_.planetType.empty() && wanted < 0)
        throw std::runtime_error("unknown planet type '" + opt_.planetType + "' (expected lava, barren, desert, terran, ocean, ice, gas, icegiant, city, nightcity or gate)");
    const CellKey center = Galaxy::cellAt(1, startPosition());
    // Gates stand only on a world of the first star of a cell, so those are looked for further away.
    const bool site = wantCity || wantGate;
    const int reach = site ? 8 : (wanted >= 0 ? 4 : 1);
    int bestRank = 0;
    for (int dx = -reach; dx <= reach; ++dx)
        for (int dz = -reach; dz <= reach; ++dz) {
            CellKey key{1, center.x + dx, center.y, center.z + dz};
            auto cell = galaxy_->generateCell(key);
            for (uint32_t i = 0; i < (site ? std::min<uint32_t>(1, uint32_t(cell.size())) : uint32_t(cell.size())); ++i) {
                StarSystem sys = generateSystem(*galaxy_, {key, i}, cell[i]);
                for (const Planet& p : sys.planets) {
                    int rank = p.type == PlanetType::Terran ? 3 : (isLandable(p.type) && p.atmosphere ? 2 : (isLandable(p.type) ? 1 : 0));
                    if (wanted >= 0) rank = int(p.type) == wanted ? 3 : 0;
                    // Any city will do, but one in daylight is the better sight, and best under a blue sky.
                    if (wantCity) rank = p.city ? gateWorldAppeal(p) : 0;
                    // A city in the dark: one whose gate does not see its sun.
                    if (wantNight) rank = p.city && rank == 1 ? 3 : 0;
                    if (wantGate) rank = p.gate && !p.city ? 3 : 0;
                    if (rank > bestRank) {
                        bestRank = rank;
                        hit = {{key, i}, cell[i], sys.starPos, 0.0, 0.0};
                        planetIndex = p.index;
                    }
                }
                if (bestRank == 3) return true;
            }
        }
    return bestRank > 0;
}

// A point of a planet of the current system in daylight, the sun about 40 degrees up, on dry land.
dvec3 Game::landingDirection(int planetIndex) const {
    const Planet& p = system_.planets[size_t(planetIndex)];
    const Terrain* terrain = planets_->terrain(planetIndex);
    const dvec3 sunDir = normalize(-p.posKm);
    const dvec3 side = normalize(cross(sunDir, dvec3(0, 1, 0)));
    // On a gate world, the landing ground is the plaza, a little south-east of the gate.
    if (terrain->hasSite()) return normalize(terrain->siteDir() + (terrain->siteEast() * 0.024 - terrain->siteNorth() * 0.046) / p.radiusKm);
    dvec3 dir = normalize(sunDir + side * 1.2);
    for (int i = 0; i < 400 && terrain->hasSea() && terrain->rawHeight(dir, kMaxOctaves) < 0.05; ++i)
        dir = normalize(sunDir + side * (1.2 * std::cos(i * 0.3)) + dvec3(0, 1, 0) * (1.2 * std::sin(i * 0.3)) + side * (i * 0.004));
    return dir;
}

// Attitude of a ship standing at that point: looking along the ground, the sun off to one side.
Quat Game::groundView(int planetIndex, const dvec3& dir) const {
    const dvec3 sunDir = normalize(-system_.planets[size_t(planetIndex)].posKm);
    const dvec3 toSun = normalize(sunDir - dir * dot(sunDir, dir));
    const dvec3 east = normalize(cross(dir, toSun));
    return quatLookAt(normalize(toSun * 0.75 + east * 0.66 - dir * 0.04), dir);
}

// Attitude of the ship when the demonstration lands it. On a gate world it stands with the gate on
// its right, the side the pilot steps out on, so that the way to the console is clear.
Quat Game::landingView(int planetIndex, const dvec3& dir) const {
    const Terrain* terrain = planets_->terrain(planetIndex);
    if (!terrain->hasSite()) return groundView(planetIndex, dir);
    const dvec3 toGate = terrain->siteDir() - dir * dot(terrain->siteDir(), dir);
    if (length(toGate) < 1e-9) return groundView(planetIndex, dir);
    return quatLookAt(cross(dir, normalize(toGate)), dir);
}

// The demonstration flight, one step per frame.
void Game::updateTour(double dt) {
    tourTime_ += dt;
    switch (tour_) {
        case Tour::Off:
        case Tour::Done: break;
        case Tour::FootStart:
            if (tourTime_ > 2.5 && leavingShip_ <= 0) { tour_ = Tour::FootToConsole; tourTime_ = 0; }
            break;
        case Tour::FootToConsole:
        case Tour::FootThrough:
        case Tour::FootArrived: {
            // Walk towards a point of the site, turning to face it.
            const SiteFrame f = siteFrame();
            const dvec3 here = toSiteM(sysKm_);
            // To the gate, the way goes round the console, which is solid.
            const dvec3 throughM = here.z < -kConsoleDistanceM + 0.6 ? dvec3(2.6, 0, -kConsoleDistanceM + 1.4) : dvec3(0, 0, 3.0);
            const dvec3 goalM = tour_ == Tour::FootToConsole ? dvec3(0, 0, -kConsoleDistanceM - 2.2)
                              : tour_ == Tour::FootThrough ? throughM : dvec3(-9.0, 0, -34.0);
            dvec3 to(goalM.x - here.x, 0, goalM.z - here.z);
            const double left = length(to);
            if (left > 0.4) {
                const dvec3 wish = normalize(f.east * to.x + f.north * to.z);
                footHeading_ = normalize(footHeading_ + (wish - footHeading_) * std::min(1.0, 3.5 * dt));
                // A brisk pace across the plaza, a slower one for the last steps.
                const double pace = kWalkMS * (left > 22.0 ? 1.5 : 0.75);
                sysKm_ += footHeading_ * (std::min(pace * dt, left) / 1000.0);
            } else if (tour_ == Tour::FootToConsole) {
                // The address is composed once the eyes are on the ring.
                if (tourLookAtGate(dt) && tourTime_ > 1.0 && tourDestination(tourAddress_)) {
                    dialUi_ = true;
                    dialled_.clear();
                    tour_ = Tour::FootDial;
                    tourTime_ = 0;
                }
            } else if (tour_ == Tour::FootArrived) {
                // Turn round for a last look at the gate.
                const dvec3 back = normalize(f.north * 0.95 + f.east * 0.3);
                footHeading_ = normalize(footHeading_ + (back - footHeading_) * std::min(1.0, 2.0 * dt));
                footPitch_ += (0.12 - footPitch_) * std::min(1.0, 1.5 * dt);
                if (tourTime_ > 14.0) { tour_ = Tour::Done; tourTime_ = 0; }
            }
            if (tour_ == Tour::FootThrough && !(system_.id == tourStar_.id)) { tour_ = Tour::FootArrived; tourTime_ = 0; }
            break;
        }
        case Tour::FootDial:
            tourLookAtGate(dt);
            // One symbol every half second, as a player would.
            if (tourTime_ > 0.5 && dialUi_) {
                dialSymbol(tourAddress_.symbol[dialled_.size()]);
                tourTime_ = 0;
            }
            if (!dialUi_) { tour_ = Tour::FootWait; tourTime_ = 0; }
            break;
        case Tour::FootWait:
            tourLookAtGate(dt);
            // The eruption is watched from the console, then the pool for a moment once it is at rest.
            if (gate_ == GateState::Open && gateOpen_ > 0.95 && gateAge_ > 5.0) {
                tourStar_.id = system_.id;      // remembered, to notice the arrival on another world
                tour_ = Tour::FootThrough;
                tourTime_ = 0;
            }
            break;
        case Tour::Start:
            if (tourTime_ > 2.0) {
                Target t;
                t.kind = Target::Kind::Star;
                t.star = tourStar_;
                t.name = starName(galaxy_->seed(), tourStar_.id);
                target_ = t;
                startJump();
                tour_ = Tour::ToStar;
            }
            break;
        case Tour::ToStar:
            if (drive_ == Drive::Normal && inSystem_) { tour_ = Tour::AtStar; tourTime_ = 0; }
            break;
        case Tour::AtStar:
            if (tourTime_ > 2.5) {
                Target t;
                t.kind = Target::Kind::Planet;
                t.planetIndex = tourPlanet_;
                t.name = system_.planets[size_t(tourPlanet_)].name;
                target_ = t;
                startJump();
                tour_ = Tour::ToPlanet;
            }
            break;
        case Tour::ToPlanet:
            if (drive_ == Drive::Normal) { tour_ = Tour::AtPlanet; tourTime_ = 0; }
            break;
        case Tour::AtPlanet:
            if (tourTime_ > 2.0) {
                const Planet& p = system_.planets[size_t(tourPlanet_)];
                tourStartDir_ = normalize(sysKm_ - p.posKm);
                tourStartAltKm_ = length(sysKm_ - p.posKm) - p.radiusKm;
                tourEndDir_ = landingDirection(tourPlanet_);
                target_.reset();
                tour_ = Tour::Descent;
                tourTime_ = 0;
            }
            break;
        case Tour::Descent: {
            const Planet& p = system_.planets[size_t(tourPlanet_)];
            const double u = std::min(tourTime_ / kDescentSeconds, 1.0);
            // The altitude shrinks by the same factor every second, while the ship slides round the
            // planet towards the landing point.
            const double alt = tourStartAltKm_ * std::pow(kEyeHeightKm / tourStartAltKm_, smoothstep(0.0, 1.0, u));
            // It is over the landing ground by mid-course, then glides to it, three metres forward for
            // one down, so that the place comes into sight ahead and grows.
            const double slide = smoothstep(0.0, 0.5, u);
            const Basis landing = basisFromQuat(landingView(tourPlanet_, tourEndDir_));
            const double glideKm = 3.0 * std::min(alt, 6.0) * slide;
            const dvec3 dir = normalize(tourStartDir_ * (1.0 - slide) + tourEndDir_ * slide - landing.fwd * (glideKm / p.radiusKm));
            const double ground = planets_->terrain(tourPlanet_)->surfaceHeight(dir);
            // Over a city the glide stays above every roof between the ship and its landing ground: it
            // comes down in steps, each tower once passed.
            double clearKm = 0.0;
            if (sitePlanet_ == tourPlanet_ && slide > 0.97 && glideKm < 3.0) {
                const SiteFrame f = siteFrame();
                const dvec3 spot = toSiteM(p.posKm + tourEndDir_ * (p.radiusKm + ground));
                const double fx = dot(landing.fwd, f.east), fz = dot(landing.fwd, f.north);
                for (double back = 0.0; back <= glideKm * 1000.0 + 30.0; back += 8.0) {
                    const double roof = solid_.highestWithin(spot.x - fx * back, spot.z - fz * back, 27.0);
                    if (roof > 0) clearKm = std::max(clearKm, (roof + 14.0) / 1000.0);
                }
            }
            tourClearKm_ = clearKm > tourClearKm_ ? clearKm : tourClearKm_ + (clearKm - tourClearKm_) * std::min(1.0, 1.6 * dt);
            sysKm_ = p.posKm + dir * (p.radiusKm + ground + std::max(alt, tourClearKm_));
            gal_ = system_.starPos + sysKm_ / kLyKm;
            // Nose down from orbit, level with the horizon near the ground.
            const double level = 1.0 - smoothstep(std::log10(4.0), std::log10(2500.0), std::log10(std::max(alt, 1e-3)));
            // The heading it will stand on, carried to where it is now.
            const dvec3 ahead = normalize(landing.fwd - dir * dot(landing.fwd, dir));
            const dvec3 fwd = normalize(-dir * (1.0 - level) + ahead * level);
            const dvec3 up = normalize(ahead * (1.0 - level) + dir * level);
            rot_ = quatLookAt(fwd, up);
            // The engines brake the last kilometres, hardest just above the ground.
            thrust_ = std::max(thrust_, 0.85 * (1.0 - smoothstep(0.0, 3.5, std::log10(std::max(alt, 1e-3)) + 3.0)) * (u < 1.0 ? 1.0 : 0.0) + 0.25 * (alt < 8.0 && u < 0.97 ? 1.0 : 0.0));
            if (u >= 1.0) { tour_ = Tour::Landed; tourTime_ = 0; }
            break;
        }
        case Tour::Landed:
            // On a gate world the pilot gets out and goes to dial; elsewhere the flight ends here.
            if (tourTime_ > 2.5) {
                tourTime_ = 0;
                if (sitePlanet_ == tourPlanet_ && landed_) {
                    leaveShip();
                    tour_ = Tour::FootStart;
                } else {
                    tour_ = Tour::Done;
                }
            }
            break;
    }
}

// Default starting point: in the disk, a little under half-way out (the Sun's place in the home galaxy).
dvec3 Game::startPosition() const { return {galaxy_->radius() * (26.0 / 60.0), 20.0, galaxy_->radius() * 0.005}; }

// Centre of another galaxy, in the frame of the current one.
dvec3 Game::galaxyCenter(const GalaxyDesc& other) const {
    return frame_.rot.conjugate().rotate(Universe::separation(frame_, other));
}

void Game::placeScene(const std::string& scene) {
    const double radius = galaxy_->radius();
    if (scene == "far") {
        gal_ = {0.0, 0.75 * radius, 1.5833 * radius};
        rot_ = quatLookAt(-gal_, dvec3(0, 1, 0));
        return;
    }
    if (scene == "disk") {
        gal_ = startPosition();
        rot_ = quatLookAt(dvec3(-1, 0.05, 0.2), dvec3(0, 1, 0));
        return;
    }
    if (scene == "nebula") {
        // The nearest large emission nebula, seen from a little more than two radii away.
        const Nebula* best = nullptr;
        for (const Nebula& n : stars_->nebulae()) {
            if (n.type != NebulaType::Emission || n.radius < 30.0) continue;
            if (!best || length(n.pos - startPosition()) < length(best->pos - startPosition())) best = &n;
        }
        if (!best) throw std::runtime_error("this galaxy has no large emission nebula");
        gal_ = best->pos + normalize(dvec3(0.6, 0.35, 0.7)) * (best->radius * 2.4);
        rot_ = quatLookAt(best->pos - gal_, dvec3(0, 1, 0));
        return;
    }
    if (scene == "blackhole" || scene == "capture") {
        const StarId id{{kLevels - 1, 0, 0, 0}, 0};
        Star hole{};
        if (!galaxy_->isCentralBlackHole(id) || !stars_->find(id, hole)) throw std::runtime_error("this galaxy has no central black hole");
        gal_ = {0, 0, 0};
        enterSystem({id, hole, dvec3(0, 0, 0), 0.0, 0.0});
        const dvec3 n = blackHoleDiskNormal();
        const dvec3 side = normalize(cross(n, dvec3(0.2, 0.1, 1.0)));
        // "capture" starts just inside the point of no return, to watch the fall and the wormhole.
        sysKm_ = (side * std::cos(0.2) + n * std::sin(0.2)) * ((scene == "capture" ? 2.9 : 24.0) * blackHoleRadiusKm());
        rot_ = quatLookAt(-sysKm_, n);
        gal_ = system_.starPos + sysKm_ / kLyKm;
        return;
    }
    if (scene == "intergalactic") {
        // In the void, in front of the nearest large neighbour.
        std::optional<GalaxyDesc> best;
        for (int64_t x = -2; x <= 2; ++x)
            for (int64_t y = -2; y <= 2; ++y)
                for (int64_t z = -2; z <= 2; ++z) {
                    auto d = universe_.galaxyAt({frame_.cell.x + x, frame_.cell.y + y, frame_.cell.z + z});
                    if (!d || d->cell == frame_.cell || d->params.radius < 20000.0) continue;
                    if (!best || length(galaxyCenter(*d)) < length(galaxyCenter(*best))) best = d;
                }
        if (!best) throw std::runtime_error("no large galaxy near this one");
        const dvec3 center = galaxyCenter(*best);
        gal_ = center * (1.0 - 4.5 * best->params.radius / length(center));
        rot_ = quatLookAt(center - gal_, dvec3(0, 1, 0));
        return;
    }
    const bool footScene = scene == "city" || scene == "gate" || scene == "gatetour" || scene == "ship" || scene == "portrait";
    // The scenes on foot need a world with a gate and a city, and the tour ends on one.
    if ((footScene || scene == "tour") && opt_.planetType.empty()) opt_.planetType = "city";
    if (scene != "system" && scene != "orbit" && scene != "surface" && scene != "tour" && !footScene)
        throw std::runtime_error("unknown scene '" + scene + "' (expected far, disk, system, orbit, surface, tour, city, gate, gatetour, ship, portrait, nebula, blackhole, capture or intergalactic)");
    StarHit hit;
    int planetIndex = 0;
    if (!findDemoSystem(hit, planetIndex)) throw std::runtime_error("no suitable planet found near the starting point for this seed");
    if (scene == "tour") {
        // A third of a light-year from the star, facing it; updateTour flies from there.
        const dvec3 away = normalize(dvec3(0.8, 0.25, 0.55));
        gal_ = hit.pos + away * 0.35;
        rot_ = quatLookAt(-away, dvec3(0, 1, 0));
        tourStar_ = hit;
        tourPlanet_ = planetIndex;
        tour_ = Tour::Start;
        return;
    }
    enterSystem(hit);
    if (footScene) {
        if (sitePlanet_ < 0) throw std::runtime_error("the planet found has no gate");
        // The ship is parked on the plaza; the pilot stands in front of the gate.
        nearPlanet_ = sitePlanet_;
        const SiteFrame f = siteFrame();
        parked_ = {true, frame_.cell, system_.id, sitePlanet_, fromSiteM({46.0, 1.8, -30.0}), quatLookAt(f.north + f.east * 0.4, f.up)};
        onFoot_ = true;
        footPitch_ = scene == "city" ? 0.10 : 0.06;
        if (scene == "city") {
            sysKm_ = fromSiteM({-26.0, kEyeM, -64.0});
            footHeading_ = normalize(f.north * 0.9 + f.east * 0.35);
        } else if (scene == "portrait") {
            // Four passers-by stand in a row on the plaza, turned three quarters to the sun; the pilot
            // faces them from a little over a metre.
            const dvec3 sun = normalize(-system_.planets[size_t(sitePlanet_)].posKm);
            const double toSun = std::atan2(dot(sun, f.east), dot(sun, f.north));
            portrait_ = {true, -30.0, -52.0, toSun + 0.6, opt_.portraitFirst};
            const dvec3 facing = f.east * std::sin(portrait_.heading) + f.north * std::cos(portrait_.heading);
            const dvec3 along = f.east * std::cos(portrait_.heading) - f.north * std::sin(portrait_.heading);
            // In front of the whole row, or of one of the four, whose head is a little above or below the eyes.
            const int who = opt_.portraitWho;
            const double across = who >= 0 ? (who - 1.5) * 0.62 : 0.0, far = std::max(opt_.portraitDistance, 0.25);
            sysKm_ = fromSiteM({portrait_.x, kEyeM, portrait_.z}) + (facing * far + along * across) / 1000.0;
            footHeading_ = -facing;
            footPitch_ = who >= 0 ? std::atan2((who >= 2 ? 1.57 : 1.69) - kEyeM, far) : -0.04;
        } else if (scene == "ship") {
            // In front of the parked ship, a little to one side.
            sysKm_ = fromSiteM({46.0 + opt_.shipViewEast, kEyeM, -30.0 + opt_.shipViewNorth});
            footHeading_ = normalize(-(f.east * opt_.shipViewEast + f.north * opt_.shipViewNorth));
            footPitch_ = 0.0;
            rampDown_ = 1.0;
        } else {
            sysKm_ = fromSiteM({scene == "gate" ? 3.5 : 26.0, kEyeM, scene == "gate" ? -27.0 : -62.0});
            footHeading_ = normalize(f.north + f.east * (scene == "gate" ? -0.12 : 0.35));
        }
        gal_ = system_.starPos + sysKm_ / kLyKm;
        if (scene == "gate" && !addressBook_.empty()) {
            // Already dialled: the gate opens as the scene starts.
            dialUi_ = true;
            for (uint8_t symbol : addressBook_[0].address.symbol) dialSymbol(symbol);
        }
        if (scene == "gatetour") { tour_ = Tour::FootStart; tourTime_ = 0; }
        return;
    }
    const Planet& p = system_.planets[size_t(planetIndex)];
    const dvec3 sunDir = normalize(-p.posKm);
    const dvec3 side = normalize(cross(sunDir, dvec3(0, 1, 0)));
    if (scene == "system") {
        double reach = length(system_.planets.back().posKm);
        sysKm_ = dvec3(0, 0.7, 1.1) * reach;
        rot_ = quatLookAt(-sysKm_, dvec3(0, 1, 0));
    } else if (scene == "orbit") {
        sysKm_ = p.posKm + (sunDir * 2.6 + side * 1.6 + dvec3(0, 0.9, 0)) * p.radiusKm;
        rot_ = quatLookAt(p.posKm - sysKm_, dvec3(0, 1, 0));
    } else {
        if (!isLandable(p.type)) throw std::runtime_error("a " + std::string(planetTypeName(p.type)) + " has no surface to stand on; use --scene orbit");
        const dvec3 dir = landingDirection(planetIndex);
        sysKm_ = p.posKm + dir * (p.radiusKm + planets_->terrain(planetIndex)->surfaceHeight(dir) + kEyeHeightKm);
        rot_ = groundView(planetIndex, dir);
    }
    gal_ = system_.starPos + sysKm_ / kLyKm;
}

void Game::enterSystem(const StarHit& hit) {
    system_ = generateSystem(*galaxy_, hit.id, hit.star);
    sysKm_ = (gal_ - system_.starPos) * kLyKm;
    inSystem_ = true;
    planets_->setSystem(&system_);
    if (target_ && target_->kind == Target::Kind::Planet) target_.reset();
    sitePlanet_ = -1;
    for (const Planet& p : system_.planets)
        if (p.gate) sitePlanet_ = p.index;
    gate_ = GateState::Idle;
    gateOpen_ = 0;
    locks_ = 0;
    dialled_.clear();
    dialUi_ = false;
    if (sitePlanet_ >= 0) {
        site_ = generateSite(system_.planets[size_t(sitePlanet_)]);
        const PlanetType kind = system_.planets[size_t(sitePlanet_)].type;
        solid_ = SiteCollision(site_, kind == PlanetType::Terran || kind == PlanetType::Ocean);
        siteRenderer_->setSite(site_);
        buildAddressBook();
    }
}

void Game::leaveSystem() {
    gal_ = system_.starPos + sysKm_ / kLyKm;
    inSystem_ = false;
    nearPlanet_ = -1;
    planets_->setSystem(nullptr);
    sitePlanet_ = -1;
    dialUi_ = false;
    if (target_ && target_->kind == Target::Kind::Planet) target_.reset();
    hoverPlanet_ = -1;
    falling_ = danger_ = false;
}

Game::SiteFrame Game::siteFrame() const {
    const Planet& p = system_.planets[size_t(sitePlanet_)];
    const Terrain* t = planets_->terrain(sitePlanet_);
    return {p.posKm + t->siteDir() * (p.radiusKm + t->siteHeightKm()), t->siteEast(), t->siteDir(), t->siteNorth()};
}

// A position of the current system in the site's metres (x east, y up, z north), and back.
dvec3 Game::toSiteM(const dvec3& posKm) const {
    const SiteFrame f = siteFrame();
    const dvec3 rel = (posKm - f.originKm) * 1000.0;
    return {dot(rel, f.east), dot(rel, f.up), dot(rel, f.north)};
}
dvec3 Game::fromSiteM(const dvec3& m) const {
    const SiteFrame f = siteFrame();
    return f.originKm + (f.east * m.x + f.up * m.y + f.north * m.z) / 1000.0;
}

// Distance from a planet's centre to the surface one can stand on under a point at eye height: the
// terrain, the steps of the gate's platform, and the roofs that are under the feet.
double Game::groundRadiusKm(int planet, const dvec3& posKm) const {
    const Planet& p = system_.planets[size_t(planet)];
    const dvec3 dir = normalize(posKm - p.posKm);
    double radius = p.radiusKm + planets_->terrain(planet)->surfaceHeight(dir);
    if (planet == sitePlanet_) {
        const dvec3 m = toSiteM(posKm);
        const double r = std::hypot(m.x, m.z);
        if (r < kCityRadiusM + 100.0) {
            // The platform with its steps and ramp, or a roof that is under the feet.
            const double floor = std::max(gatePlatformHeightM(m.x, m.z), solid_.floorUnder(m.x, m.z, m.y - kEyeM));
            // Buildings stand on the flat plane of the site, the terrain follows the planet's curve:
            // a roof is as much higher above the ground as the ground has dropped under that plane.
            const double drop = floor > 2.5 ? r * r / (2.0 * p.radiusKm * 1000.0) : 0.0;
            radius += (floor + drop) / 1000.0;
        }
    }
    return radius;
}

// The ship against the buildings, the gate's platform and its ring: it slides along what it meets,
// however fast it came, and may come to rest on a roof. `beforeKm` is where it was a frame ago.
void Game::collideShip(const dvec3& beforeKm) {
    // The hull as a few balls, in the ship's own metres (x right, y up, bow towards -z); their
    // undersides are level with the landing feet.
    static const double kHull[][4] = {{0.0, 0.75, -20.0, 2.5}, {0.0, 1.75, -13.0, 3.5}, {0.0, 2.05, -6.0, 3.8}, {0.0, 2.05, 1.0, 3.8},
                                      {0.0, 2.05, 8.0, 3.8},   {0.0, 1.75, 15.5, 3.5},  {0.0, 5.4, 8.5, 2.6},   {-7.0, 0.85, -4.0, 2.6},
                                      {7.0, 0.85, -4.0, 2.6},  {-7.0, 0.85, 2.5, 2.6},  {7.0, 0.85, 2.5, 2.6},  {-7.0, 0.85, 8.5, 2.6},
                                      {7.0, 0.85, 8.5, 2.6}};
    const dvec3 to = toSiteM(sysKm_);
    if (std::hypot(to.x, to.z) > kCityRadiusM + 200.0 || to.y > 600.0) {
        shipTouching_ = false;
        return;
    }
    dvec3 from = toSiteM(beforeKm);
    if (length(to - from) > 5000.0) from = to;      // it has just arrived from far away
    const SiteFrame f = siteFrame();
    const Basis b = basisFromQuat(rot_);
    std::vector<BodyBall> balls;
    for (const auto& ball : kHull) {
        const dvec3 w = b.right * ball[0] + b.up * ball[1] - b.fwd * ball[2];
        balls.push_back({{dot(w, f.east), dot(w, f.up), dot(w, f.north)}, ball[3]});
    }
    bool hit = false;
    dvec3 normal;
    const dvec3 end = solid_.moveBody(from, to, balls, &hit, &normal);
    if (hit) {
        sysKm_ = fromSiteM(end);
        altitudeKm_ = std::min(altitudeKm_, planets_->altitude(nearPlanet_, sysKm_));
        // Standing on a roof or on the platform is being landed.
        if (normal.y > 0.7) landed_ = true;
        if (!shipTouching_) synth_->trigger(Sound::Land);
    }
    shipTouching_ = hit;
}

bool Game::shipIsHere() const {
    return parked_.valid && inSystem_ && parked_.galaxy == frame_.cell && parked_.system == system_.id;
}

void Game::leaveShip() {
    if (onFoot_ || !landed_ || nearPlanet_ < 0) return;
    const Basis b = basisFromQuat(rot_);
    parked_ = {true, frame_.cell, system_.id, nearPlanet_, sysKm_, rot_};
    const dvec3 up = normalize(sysKm_ - system_.planets[size_t(nearPlanet_)].posKm);
    // The pilot comes out beside the hull, on its right, and walks a few metres out from it, turning
    // to face the way the ship points.
    const dvec3 side = normalize(b.right - up * dot(b.right, up)), ahead = normalize(b.fwd - up * dot(b.fwd, up));
    leaveFromKm_ = sysKm_ + side * (kHatchRightM / 1000.0);
    leaveToKm_ = sysKm_ + side * (kLeaveOutM / 1000.0) + ahead * 0.002;
    leaveHeadFrom_ = side;
    leaveHeadTo_ = ahead;
    leavingShip_ = kLeaveSeconds;
    shipArriving_ = 0;
    sysKm_ = leaveFromKm_;
    footHeading_ = side;
    footPitch_ = -0.10;
    footBob_ = footBobAmount_ = 0;
    camYaw_ = camPitch_ = 0;
    onFoot_ = true;
    drive_ = Drive::Normal;
    target_.reset();
    synth_->trigger(Sound::Board);
}

void Game::boardShip() {
    if (shipArriving_ > 0) return;      // it is still in the air
    leavingShip_ = 0;
    sysKm_ = parked_.posKm;
    rot_ = parked_.rot;
    onFoot_ = false;
    dialUi_ = false;
    synth_->trigger(Sound::Board);
}

// The ship comes on its own and lands a few steps ahead of the walker: it lifts off from where it
// stands, or comes down from the sky if it is elsewhere, and flies to the spot.
void Game::callShip() {
    if (!onFoot_ || nearPlanet_ < 0 || shipArriving_ > 0 || leavingShip_ > 0) return;
    const dvec3 up = normalize(sysKm_ - system_.planets[size_t(nearPlanet_)].posKm);
    dvec3 spot = sysKm_ + footHeading_ * 0.034;
    // On a gate site the ship needs open ground: its spot is moved away from walls, trees and the gate.
    if (nearPlanet_ == sitePlanet_) {
        dvec3 m = toSiteM(spot);
        if (std::hypot(m.x, m.z) < kCityRadiusM + 100.0) {
            const dvec3 open = solid_.pushWalkerOut({m.x, m.y - kEyeM, m.z}, kShipHalfLength + 1.0);
            if (std::hypot(open.x, open.z) < 9.0 + kShipHalfLength) {       // not on the gate's platform either
                const double r = std::max(std::hypot(open.x, open.z), 1e-6), keep = 10.0 + kShipHalfLength;
                m.x = open.x / r * keep;
                m.z = open.z / r * keep;
            } else {
                m.x = open.x;
                m.z = open.z;
            }
            spot = fromSiteM(m);
        }
    }
    const dvec3 centre = system_.planets[size_t(nearPlanet_)].posKm;
    spot = centre + normalize(spot - centre) * (groundRadiusKm(nearPlanet_, spot) + kEyeHeightKm);
    arriveFromGround_ = shipIsHere() && parked_.planet == nearPlanet_ && length(parked_.posKm - spot) < 30.0;
    arriveFromKm_ = arriveFromGround_ ? parked_.posKm : spot + up * 0.42 - footHeading_ * 1.1 + normalize(cross(footHeading_, up)) * 0.35;
    arriveToKm_ = spot;
    arriveRot_ = quatLookAt(footHeading_, up);
    shipArriving_ = kArriveSeconds;
    parked_ = {true, frame_.cell, system_.id, nearPlanet_, arriveFromKm_, arriveFromGround_ ? parked_.rot : arriveRot_};
    gateMessage_ = "Your ship is on its way";
    gateMessageTime_ = time_;
    synth_->trigger(Sound::Board);
}

// Moves the called ship along its flight: up and over if it left the ground, a long descent otherwise,
// the nose turning to the heading it will stand on and rising a little before the gear touches.
void Game::updateShipArrival(double dt) {
    if (shipArriving_ <= 0) return;
    shipArriving_ = std::max(0.0, shipArriving_ - dt);
    const double u = 1.0 - shipArriving_ / kArriveSeconds;
    const Basis goal = basisFromQuat(arriveRot_);
    const dvec3 up = goal.up;
    // Along the way: slow to start, slow to end.
    const double along = smoothstep(0.0, 1.0, std::pow(u, 0.85));
    dvec3 at;
    if (arriveFromGround_) {
        // An arch whose height grows with the distance to cover.
        const double span = length(arriveToKm_ - arriveFromKm_);
        at = arriveFromKm_ + (arriveToKm_ - arriveFromKm_) * smoothstep(0.12, 0.92, u) + up * ((0.012 + 0.25 * span) * std::pow(std::sin(kPi * smoothstep(0.0, 1.0, u)), 1.5));
    } else {
        // Down a slope that flattens out over the spot, then straight down the last metres.
        const dvec3 over = arriveToKm_ + up * 0.012;
        at = u < 0.78 ? arriveFromKm_ + (over - arriveFromKm_) * (1.0 - std::pow(1.0 - smoothstep(0.0, 0.78, u), 1.6)) : over + (arriveToKm_ - over) * smoothstep(0.78, 1.0, u);
    }
    (void)along;
    // Heading: along the flight at first, then the heading it will stand on.
    const dvec3 travel = arriveToKm_ - arriveFromKm_;
    dvec3 flat = travel - up * dot(travel, up);
    if (length(flat) < 1e-6) flat = goal.fwd;
    const double turned = smoothstep(0.45, 0.85, u), flare = 0.10 * std::sin(kPi * smoothstep(0.55, 1.0, u));
    const dvec3 fwd = normalize(normalize(flat) * (1.0 - turned) + goal.fwd * turned + up * flare);
    parked_.posKm = at;
    parked_.rot = shipArriving_ > 0 ? quatLookAt(fwd, up) : arriveRot_;
    if (shipArriving_ <= 0) {
        parked_.posKm = arriveToKm_;
        gateMessage_ = "Your ship has landed ahead of you";
        gateMessageTime_ = time_;
        synth_->trigger(Sound::Land);
    }
}

// The E key: leave the ship, board it, or use the dialling console.
void Game::interact() {
    if (!onFoot_) {
        leaveShip();
        return;
    }
    if (dialUi_) {
        dialUi_ = false;
        return;
    }
    if (sitePlanet_ >= 0 && nearPlanet_ == sitePlanet_ && gate_ == GateState::Idle &&
        length(toSiteM(sysKm_) - dvec3(0, kEyeM, -kConsoleDistanceM - 1.2)) < kConsoleRangeM) {
        dialUi_ = true;
        dialled_.clear();
        synth_->trigger(Sound::Click);
        return;
    }
    if (shipIsHere() && length(parked_.posKm - sysKm_) * 1000.0 < kBoardRangeM) boardShip();
}

std::string Game::footPrompt() const {
    const std::string use = keyName(settings_.key[int(Action::Interact)]);
    if (dialUi_) return "Type or click seven symbols    Backspace: erase    " + use + ": close";
    if (gate_ == GateState::Open) return gateIncoming_ ? "You have arrived" : "The gate is open - walk through it";
    if (gate_ == GateState::Dialling) return "Dialling...";
    if (sitePlanet_ >= 0 && nearPlanet_ == sitePlanet_ && length(toSiteM(sysKm_) - dvec3(0, kEyeM, -kConsoleDistanceM - 1.2)) < kConsoleRangeM)
        return use + ": use the dialling console";
    if (shipIsHere() && length(parked_.posKm - sysKm_) * 1000.0 < kBoardRangeM) return use + ": board the ship";
    auto key = [&](Action a) { return keyName(settings_.key[int(a)]); };
    return key(Action::Forward) + key(Action::Left) + key(Action::Back) + key(Action::Right) + ": walk    " + key(Action::Fast) + ": run    " + key(Action::CallShip) + ": call the ship";
}

void Game::updateOnFoot(double dt) {
    const Planet& p = system_.planets[size_t(nearPlanet_)];
    dvec3 up = normalize(sysKm_ - p.posKm);
    const dvec3 before = sysKm_;
    updateShipArrival(dt);

    // Where the walker goes this frame. (The demonstration has already moved sysKm_ in updateTour.)
    dvec3 wanted = sysKm_;
    if (leavingShip_ > 0) {
        // Just out of the ship: a few steps away from the hull, turning to face forward.
        leavingShip_ = std::max(0.0, leavingShip_ - dt);
        const double u = 1.0 - leavingShip_ / kLeaveSeconds;
        wanted = leaveFromKm_ + (leaveToKm_ - leaveFromKm_) * smoothstep(0.02, 1.0, u);
        const double turned = smoothstep(0.40, 0.95, u);
        footHeading_ = normalize(leaveHeadFrom_ * (1.0 - turned) + leaveHeadTo_ * turned);
        footPitch_ += (0.0 - footPitch_) * std::min(1.0, 2.0 * dt);
    } else if (!dialUi_ && tour_ == Tour::Off) {
        const dvec3 side = normalize(cross(footHeading_, up));
        dvec3 move;
        if (held(Action::Forward)) move += footHeading_;
        if (held(Action::Back)) move -= footHeading_;
        if (held(Action::Right)) move += side;
        if (held(Action::Left)) move -= side;
        // For scripted checks: the walker goes straight ahead at a set speed, as if a key were held.
        if (opt_.walkMS != 0 && !dialUi_ && tour_ == Tour::Off) move += footHeading_ * (opt_.walkMS > 0 ? 1.0 : -1.0);
        const double pace = opt_.walkMS != 0 ? std::fabs(opt_.walkMS) : (held(Action::Fast) ? kRunMS : kWalkMS);
        if (length(move) > 0) wanted += normalize(move) * (pace * dt / 1000.0);
    }
    // Walls, the ring's sides, the console, the plaza's trees and fountains and the parked ship are
    // solid: the walker slides along them. While he walks away from the hull, or while the called ship
    // is still in the air, the ship does not stop him.
    if (nearPlanet_ == sitePlanet_) {
        dvec3 m = toSiteM(wanted);
        if (std::hypot(m.x, m.z) < kCityRadiusM + 100.0) {
            const SiteFrame f = siteFrame();
            ShipFootprint ship;
            const bool shipInWay = shipIsHere() && parked_.planet == nearPlanet_ && leavingShip_ <= 0 && shipArriving_ <= 0;
            if (shipInWay) {
                const dvec3 at = toSiteM(parked_.posKm), fwd = basisFromQuat(parked_.rot).fwd;
                const dvec3 dir = normalize(dvec3(dot(fwd, f.east), 0.0, dot(fwd, f.north)));
                ship = {at.x, at.z, dir.x, dir.z, kShipHalfWidth + 0.2, kShipHalfLength + 0.2};
            }
            const dvec3 feet(m.x, m.y - kEyeM, m.z);
            const dvec3 out = solid_.pushWalkerOut(feet, 0.4, shipInWay && std::fabs(toSiteM(parked_.posKm).y - m.y) < 8.0 ? &ship : nullptr);
            m.x = out.x;
            m.z = out.z;
            wanted = fromSiteM(m);
        }
    }
    // The walker's new position is decided here, before it is put on the ground.
    sysKm_ = wanted;
    // Feet on the ground, eyes above it; keep facing along the ground as the planet curves. Stepping
    // off a roof or a ledge, the walker falls instead of being put down at once.
    up = normalize(sysKm_ - p.posKm);
    {
        const double floorKm = groundRadiusKm(nearPlanet_, sysKm_) + kEyeM / 1000.0;
        double heightKm = length(sysKm_ - p.posKm);
        if (heightKm > floorKm + 0.0007 && leavingShip_ <= 0) {
            fallMS_ += 9.81 * dt;
            heightKm = std::max(floorKm, heightKm - fallMS_ * dt / 1000.0);
        } else {
            heightKm = floorKm;
        }
        if (heightKm <= floorKm) fallMS_ = 0;
        sysKm_ = p.posKm + up * heightKm;
    }
    footHeading_ = normalize(footHeading_ - up * dot(footHeading_, up));
    rot_ = quatLookAt(normalize(footHeading_ * std::cos(footPitch_) + up * std::sin(footPitch_)), up);
    gal_ = system_.starPos + sysKm_ / kLyKm;

    const double walked = length(sysKm_ - before) * 1000.0;
    speedKmS_ = dt > 0 ? walked / 1000.0 / dt : 0.0;
    stepDistance_ += walked;
    // The view rises and falls with the steps, one step every 0.8 m like the sound of them.
    footBob_ = std::fmod(footBob_ + walked / 0.8 * kPi, 2.0 * kPi);
    footBobAmount_ += ((dt > 0 && walked / dt > 0.4 ? 1.0 : 0.0) - footBobAmount_) * std::min(1.0, 6.0 * dt);
    if (stepDistance_ > 0.8) {
        stepDistance_ = 0;
        synth_->trigger(Sound::Step);
    }
    altitudeKm_ = kEyeM / 1000.0;
    landed_ = false;

    // Walking into the open gate.
    if (gate_ == GateState::Open && gateOpen_ > 0.9 && nearPlanet_ == sitePlanet_ && !gateIncoming_) {
        const dvec3 was = toSiteM(before), now = toSiteM(sysKm_);
        const bool crossed = (was.z < 0) != (now.z < 0) || std::fabs(now.z) < 0.35;
        if (crossed && std::hypot(now.x, now.y - kGateCentreHeightM) < 3.9) travelThroughGate();
    }
}

// The gate worlds around this one, for the console's address list.
void Game::buildAddressBook() {
    addressBook_.clear();
    const CellKey here = system_.id.cell;
    for (int radius = 1; radius <= 3 && addressBook_.size() < 7; ++radius)
        for (int dx = -radius; dx <= radius && addressBook_.size() < 7; ++dx)
            for (int dz = -radius; dz <= radius && addressBook_.size() < 7; ++dz) {
                if (std::max(std::abs(dx), std::abs(dz)) != radius) continue;
                const CellKey cell{1, here.x + dx, here.y, here.z + dz};
                GateWorld w;
                GateAddress a;
                if (!gateWorldOfCell(*galaxy_, cell, w) || !encodeGateAddress(cell, a)) continue;
                const StarSystem sys = generateSystem(*galaxy_, w.star, w.starData);
                const Planet& planet = sys.planets[size_t(w.planet)];
                // Is it day at that gate? The site looks at its sun or away from it.
                const Terrain there(planet);
                const bool daylight = dot(there.siteDir(), normalize(-planet.posKm)) > 0.15;
                addressBook_.push_back({a, planet.name + (planet.city ? "  city" : "") + (daylight ? "  day" : "  night"), planet.city, daylight});
            }
}

// Where the demonstration goes through the gate: the best-looking city within reach, a different
// kind of world from this one if possible.
bool Game::tourDestination(GateAddress& out) const {
    const CellKey here = system_.id.cell;
    const PlanetType now = system_.planets[size_t(sitePlanet_)].type;
    int best = 0;
    for (int dx = -8; dx <= 8; ++dx)
        for (int dz = -8; dz <= 8; ++dz) {
            const CellKey cell{1, here.x + dx, here.y, here.z + dz};
            GateWorld w;
            GateAddress a;
            if ((dx == 0 && dz == 0) || !gateWorldOfCell(*galaxy_, cell, w) || !encodeGateAddress(cell, a)) continue;
            const StarSystem sys = generateSystem(*galaxy_, w.star, w.starData);
            const Planet& planet = sys.planets[size_t(w.planet)];
            const int rank = (planet.city ? 10 : 1) * gateWorldAppeal(planet) + (planet.type != now ? 5 : 0);
            if (rank > best) { best = rank; out = a; }
        }
    return best > 0;
}

void Game::dialSymbol(int symbol) {
    if (!dialUi_ || gate_ != GateState::Idle || int(dialled_.size()) >= kGateLength) return;
    dialled_.push_back(uint8_t(symbol));
    synth_->trigger(Sound::Click);
    if (int(dialled_.size()) < kGateLength) return;
    // Seven symbols: the gate starts locking them one by one.
    dialUi_ = false;
    gate_ = GateState::Dialling;
    shownAddress_ = dialled_;
    locks_ = 0;
    startBandTurn();
}

// Sets the band turning to bring the next sign of the address under the next lock.
void Game::startBandTurn() {
    bandFrom_ = bandTurn_ - std::floor(bandTurn_);
    bandTurn_ = bandFrom_;
    bandTravel_ = gateBandTravel(bandFrom_, shownAddress_[size_t(locks_)], locks_);
    turnSeconds_ = 0.7 + 1.2 * std::fabs(bandTravel_);
    clamping_ = false;
    gateTimer_ = 0;
}

void Game::updateGate(double dt) {
    // In the tunnel between two gates: the far side is reached half-way, and the traveller steps out
    // of it at the end, which sends a ring across the surface.
    if (gateTransit_ > 0) {
        const double before = gateTransit_;
        gateTransit_ = std::max(0.0, gateTransit_ - dt);
        if (before > kTransitSeconds * 0.5 && gateTransit_ <= kTransitSeconds * 0.5) arriveThroughGate();
        if (gateTransit_ <= 0) {
            rippleAge_ = 0;
            rippleAt_[0] = 0;
            rippleAt_[1] = float(kGatePlatformM + 1.0 - kGateCentreHeightM);
        }
    }
    if (sitePlanet_ < 0) return;
    if (opt_.hasGateView && onFoot_ && nearPlanet_ == sitePlanet_) {
        // --gate-view: the walker is put where the option says, once.
        opt_.hasGateView = false;
        const SiteFrame f = siteFrame();
        const double yaw = opt_.gateViewYaw * kPi / 180.0;
        sysKm_ = fromSiteM({opt_.gateViewEast, gatePlatformHeightM(opt_.gateViewEast, opt_.gateViewNorth) + kEyeM, opt_.gateViewNorth});
        footHeading_ = normalize(f.north * std::cos(yaw) + f.east * std::sin(yaw));
        footPitch_ = opt_.gateViewPitch * kPi / 180.0;
    }
    gateAge_ += dt;
    rippleAge_ += dt;
    const double bandBefore = bandTurn_;
    if (gate_ == GateState::Dialling) {
        gateTimer_ += dt;
        if (!clamping_) {
            // The band starts slowly, runs, and slows down to stop with the sign under its lock.
            const double u = saturate(gateTimer_ / turnSeconds_);
            bandTurn_ = bandFrom_ + bandTravel_ * (u * u * u * (u * (u * 6.0 - 15.0) + 10.0));
            if (u >= 1.0) {
                clamping_ = true;
                gateTimer_ = 0;
                ++locks_;
                lockFlash_ = 1.0;
                synth_->trigger(Sound::GateLock);
            }
        } else if (gateTimer_ >= kClampSeconds) {
            if (locks_ < kGateLength) {
                startBandTurn();
            } else {
                GateAddress address;
                for (int i = 0; i < kGateLength; ++i) address.symbol[size_t(i)] = dialled_[size_t(i)];
                CellKey cell;
                gateValid_ = decodeGateAddress(address, cell) && gateWorldOfCell(*galaxy_, cell, gateDest_) && !(gateDest_.star == system_.id);
                if (gateValid_) {
                    gate_ = GateState::Open;
                    gateIncoming_ = false;
                    gateClosing_ = false;
                    gateOpen_ = 0;
                    gateAge_ = 0;
                    gateHold_ = kGateOpenSeconds;
                    synth_->trigger(Sound::GateOpen);
                } else {
                    gate_ = GateState::Idle;
                    locks_ = 0;
                    gateMessage_ = "No lock: this address leads nowhere";
                    gateMessageTime_ = time_;
                    synth_->trigger(Sound::GateFail);
                }
                dialled_.clear();
            }
        }
    } else if (gate_ == GateState::Open) {
        gateHold_ -= dt;
        if (gateHold_ <= 0) {
            gate_ = GateState::Idle;
            locks_ = 0;
            gateClosing_ = true;
            synth_->trigger(Sound::GateClose);
        }
    }
    // The surface takes a little over three seconds to form, erupt and settle, and one to tear up.
    if (gate_ == GateState::Open) gateOpen_ = std::min(1.0, gateOpen_ + dt / kGateSettleSeconds);
    else gateOpen_ = std::max(0.0, gateOpen_ - dt / 1.3);
    if (gateOpen_ <= 0) gateClosing_ = false;
    lockFlash_ = std::max(0.0, lockFlash_ - dt * 2.5);
    // A lock bites on its sign to read it, then eases off so that the band can turn again; when the
    // seventh has read its sign, all seven clamp down and stay so while the gate is open.
    for (int i = 0; i < kGateLength; ++i) {
        const bool biting = gate_ == GateState::Open || (clamping_ && i == locks_ - 1);
        const float wanted = i >= locks_ ? 0.0f : biting ? 1.0f : 0.3f;
        lockMove_[size_t(i)] += float(clampd(double(wanted) - lockMove_[size_t(i)], -dt / 0.6, dt / (kClampSeconds * 0.7)));
    }
    bandSpeed_ = dt > 0 ? std::fabs(bandTurn_ - bandBefore) / dt : 0.0;
}

// Walking into the open gate: the traveller is taken into the tunnel that joins the two gates.
void Game::travelThroughGate() {
    if (gateTransit_ > 0) return;
    gateTransit_ = kTransitSeconds;
    const dvec3 at = toSiteM(sysKm_);
    rippleAge_ = 0;
    rippleAt_[0] = float(at.x);
    rippleAt_[1] = float(at.y - 0.7 - kGateCentreHeightM);
    synth_->trigger(Sound::GateTravel);
}

// Steps out of the gate of the world that was dialled.
void Game::arriveThroughGate() {
    const GateWorld dest = gateDest_;
    leaveSystem();
    gal_ = Galaxy::starPosition(dest.star.cell, dest.starData);
    enterSystem({dest.star, dest.starData, gal_, 0.0, 0.0});
    nearPlanet_ = dest.planet;
    const SiteFrame f = siteFrame();
    sysKm_ = fromSiteM({0.0, kGatePlatformM + kEyeM, -2.5});
    footHeading_ = -f.north;
    footPitch_ = 0;
    gal_ = system_.starPos + sysKm_ / kLyKm;
    // The gate behind stays open a moment, then closes.
    gate_ = GateState::Open;
    gateIncoming_ = true;
    gateClosing_ = false;
    shownAddress_.clear();      // an incoming traveller dialled from the other side
    gateOpen_ = 1.0;
    gateAge_ = 1e3;             // long open: no eruption on this side
    gateHold_ = 4.0 + kTransitSeconds * 0.5;
    locks_ = kGateLength;
    lockMove_.fill(1.0f);
}

void Game::onChar(GLFWwindow* w, unsigned int codepoint) {
    auto* g = static_cast<Game*>(glfwGetWindowUserPointer(w));
    if (!g->dialUi_ || codepoint > 127) return;
    const int symbol = gateSymbolFromChar(char(codepoint));
    // The key that closes the console (see interact) is not a symbol; every other letter and digit is.
    const int closes = g->settings_.key[int(Action::Interact)];
    if (g->menu_ == Menu::Closed && symbol >= 0 && std::toupper(int(codepoint)) != closes) g->dialSymbol(symbol);
}

void Game::moveBy(const dvec3& ly) {
    if (inSystem_) {
        sysKm_ += ly * kLyKm;
        gal_ = system_.starPos + sysKm_ / kLyKm;
    } else {
        gal_ += ly;
    }
}

void Game::startJumpBy(const dvec3& vectorLy, const std::string& label, bool forced) {
    if ((drive_ != Drive::Normal && !forced) || length(vectorLy) <= 0) return;
    hyperVector_ = vectorLy;
    hyperLabel_ = label;
    hyperDone_ = 0;
    driveTime_ = 0;
    hyperForced_ = forced;
    // A jump lasts at least 12.5 s, even between two planets of a system: about one second to enter the
    // tunnel, one to leave it, and more than 10 s inside. It lasts longer with the distance: about 15 s
    // to a nearby star, 25 s across a galaxy, 31 s to another galaxy.
    hyperDuration_ = clampd(12.5 + 2.8 * std::log10(1.0 + length(vectorLy)), 12.5, 31.5);
    drive_ = forced ? Drive::Hyper : Drive::Charging;
    if (forced) synth_->trigger(Sound::GateTravel);
}

// Starts generating a galaxy on worker threads.
void Game::beginLoad(const GalaxyDesc& desc) {
    if (loading_ && loading_->desc.cell == desc.cell) return;
    if (loading_) abandoned_.push_back(std::move(loading_->future));
    loading_ = Loading{desc, std::async(std::launch::async, [params = desc.params] {
                           return buildGalaxyData(std::make_shared<const Galaxy>(params));
                       })};
}

bool Game::loadReady() const {
    return loading_ && loading_->future.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
}

// Makes the loaded galaxy the current one: the ship's position, attitude and jump vector are
// re-expressed in its frame, so nothing moves on screen.
void Game::switchGalaxy() {
    std::shared_ptr<const GalaxyData> data = loading_->future.get();
    const GalaxyDesc desc = loading_->desc;
    loading_.reset();
    if (inSystem_) leaveSystem();
    gal_ = Universe::convertPoint(frame_, desc, gal_);
    rot_ = Universe::convertOrientation(frame_, desc, rot_);
    hyperVector_ = Universe::convertDirection(frame_, desc, hyperVector_);
    frame_ = desc;
    galaxy_ = data->galaxy;
    stars_ = std::make_unique<Starfield>(data, *jobs_);
    target_.reset();
    hoverStar_.reset();
    hoverGalaxy_.reset();
    hoverNebula_.reset();
    nearestStar_.reset();
    hyperGalaxy_.reset();
}

// Vector from the ship to the centre of a target, in light-years.
dvec3 Game::targetOffsetLy(const Target& t) const {
    switch (t.kind) {
        case Target::Kind::Planet: return (system_.planets[size_t(t.planetIndex)].posKm - sysKm_) / kLyKm;
        case Target::Kind::Galaxy: return galaxyCenter(t.galaxy) - gal_;
        case Target::Kind::Nebula: return stars_->nebulae()[t.nebula].pos - gal_;
        case Target::Kind::Star: break;
    }
    return inSystem_ && system_.id == t.star.id ? -sysKm_ / kLyKm : t.star.pos - gal_;
}

// Arms a jump to the target, or straight ahead by the free-jump distance when there is none.
void Game::startJump() {
    if (drive_ != Drive::Normal || falling_) return;
    if (!target_) {
        startJumpBy(basisFromQuat(rot_).fwd * freeJumpLy_, formatDistanceKm(freeJumpLy_ * kLyKm) + " ahead");
        return;
    }
    const dvec3 to = targetOffsetLy(*target_);
    double stop = 0;    // light-years short of the target's centre
    switch (target_->kind) {
        case Target::Kind::Planet: stop = system_.planets[size_t(target_->planetIndex)].radiusKm * 3.0 / kLyKm; break;
        case Target::Kind::Galaxy: stop = target_->galaxy.params.radius * 1.3; break;
        case Target::Kind::Nebula: stop = stars_->nebulae()[target_->nebula].radius * 2.2; break;
        case Target::Kind::Star: {
            // Arrive just outside the outermost planet, so the whole system is in view.
            StarSystem sys = generateSystem(*galaxy_, target_->star.id, target_->star.star);
            const double starKm = sys.star.radius * kSolarRadiusKm;
            double arriveKm = std::max(2.0 * kAuKm, starKm * 30.0);
            if (!sys.planets.empty()) arriveKm = std::max(arriveKm, 1.25 * sys.planets.back().orbitAu * kAuKm);
            // From among its planets, a jump to the star goes close: ten radii, where it fills the view.
            // From further out the jump still ends at the edge of the system, for the view of the whole.
            if (sys.star.cls != StarClass::BlackHole && inSystem_ && system_.id == target_->star.id && length(sysKm_) < 3.0 * arriveKm) arriveKm = starKm * 10.0;
            if (sys.star.cls == StarClass::BlackHole) {
                // A black hole is too large to be approached on normal engines: light itself takes
                // minutes to cross what is left. The first jump ends where it fills the view, outside
                // its pull; each further jump halves the distance, down to twice the point of no return.
                arriveKm = starKm * kHoleArrival;
                if (inSystem_ && system_.id == target_->star.id) arriveKm = std::max(starKm * 2.0 * kCaptureRadius, std::min(arriveKm, 0.5 * length(sysKm_)));
            }
            stop = arriveKm / kLyKm;
            break;
        }
    }
    const double dist = length(to);
    if (dist <= stop * 1.05) return;
    if (target_->kind == Target::Kind::Galaxy) {
        hyperGalaxy_ = target_->galaxy;
        beginLoad(target_->galaxy);
    }
    startJumpBy(to / dist * (dist - stop), target_->name);
}

double Game::blackHoleRadiusKm() const { return system_.star.radius * kSolarRadiusKm; }

dvec3 Game::blackHoleDiskNormal() const {
    Rng rng(hashCombine(galaxy_->seed(), CellKeyHash{}(system_.id.cell), uint64_t(system_.id.index), 0x4449534Bull));
    return normalize(dvec3(rng.range(-0.4, 0.4), 1.0, rng.range(-0.4, 0.4)));
}

// Gravity of the black hole of the current system. Inside kPullRadius the ship drifts inwards, at most
// at half the speed of light, so full thrust still escapes. Inside kCaptureRadius it is lost: it
// spirals down to the horizon and leaves through a wormhole.
void Game::updateBlackHole(double dt) {
    danger_ = false;
    if (!inSystem_ || system_.star.cls != StarClass::BlackHole || drive_ == Drive::Hyper) {
        falling_ = false;
        return;
    }
    const double rs = blackHoleRadiusKm();
    const double d = length(sysKm_) / rs;
    if (falling_) {
        fallTime_ += dt;
        const double u = std::min(fallTime_ / kFallSeconds, 1.0);
        const dvec3 turned = Quat::axisAngle(blackHoleDiskNormal(), (0.6 + 5.0 * u * u) * dt).rotate(sysKm_);
        sysKm_ = normalize(turned) * (rs * (1.02 + (fallStartRs_ - 1.02) * std::pow(1.0 - u, 1.5)));
        const Basis b = basisFromQuat(rot_);
        rot_ = quatLookAt(normalize(b.fwd + (normalize(-sysKm_) - b.fwd) * std::min(1.0, 1.5 * dt)), b.up);
        flash_ = saturate((u - 0.75) / 0.25);
        if (u >= 1.0) ejectThroughWormhole();
    } else if (d < kCaptureRadius) {
        falling_ = true;
        fallTime_ = 0;
        fallStartRs_ = d;
        drive_ = Drive::Normal;
        synth_->trigger(Sound::Capture);
    } else if (d < kPullRadius) {
        danger_ = true;
        double pullKmS = std::min(0.35 * (kPullRadius - d) / (kPullRadius - kCaptureRadius) * length(sysKm_), 0.5 * kLightSpeedKmS);
        sysKm_ -= normalize(sysKm_) * (pullKmS * dt);
    }
}

// The far mouth of a black hole is a pure function of that hole: a stellar one opens elsewhere in the
// same galaxy, the supermassive one in another galaxy.
void Game::ejectThroughWormhole() {
    falling_ = false;
    flash_ = 1.0;
    const StarId id = system_.id;
    Rng rng(hashCombine(universe_.seed(), GalaxyCellHash{}(frame_.cell), CellKeyHash{}(id.cell), uint64_t(id.index), 0x574F524Dull));
    if (galaxy_->isCentralBlackHole(id)) {
        for (int attempt = 0; attempt < 1000; ++attempt) {
            GalaxyCell cell{frame_.cell.x + rng.rangeInt(-8, 8), frame_.cell.y + rng.rangeInt(-8, 8), frame_.cell.z + rng.rangeInt(-8, 8)};
            if (cell == frame_.cell) continue;
            auto dest = universe_.galaxyAt(cell);
            if (!dest) continue;
            const dvec3 to = galaxyCenter(*dest) - gal_;
            hyperGalaxy_ = *dest;
            beginLoad(*dest);
            rot_ = quatLookAt(to, basisFromQuat(rot_).up);   // come out facing the galaxy
            startJumpBy(to * (1.0 - 1.3 * dest->params.radius / length(to)), "wormhole to " + dest->name, true);
            return;
        }
    }
    const double r = 0.75 * galaxy_->radius() * std::sqrt(rng.uniform()), angle = rng.range(0, 2 * kPi);
    const dvec3 exit(r * std::cos(angle), galaxy_->params().halfHeight * 0.04 * rng.range(-1, 1), r * std::sin(angle));
    rot_ = quatLookAt(exit - gal_, basisFromQuat(rot_).up);
    startJumpBy(exit - gal_, "wormhole", true);
}

// Distance to the nearest thing the ship could run into. Speed is proportional to it, so the ship
// slows down by itself when it gets close to a star, a planet or the ground.
double Game::referenceDistanceLy(int* nearestPlanet, double* altitudeKm) const {
    if (nearestPlanet) *nearestPlanet = -1;
    if (altitudeKm) *altitudeKm = 1e30;
    if (inSystem_) {
        double best = std::max(length(sysKm_) - system_.star.radius * kSolarRadiusKm, 1.0);
        for (const Planet& p : system_.planets) {
            double rough = length(sysKm_ - p.posKm) - p.radiusKm;
            if (rough > best) continue;
            double alt = planets_->altitude(p.index, sysKm_);
            if (alt < best) {
                best = alt;
                if (nearestPlanet) *nearestPlanet = p.index;
                if (altitudeKm) *altitudeKm = alt;
            }
        }
        return std::max(best, 0.002) / kLyKm;
    }
    if (nearestStar_) return std::max(nearestStar_->distance, 1e-4);
    return std::max(galaxy_->radius() / 20.0, 0.5 * galaxy_->distanceOutside(gal_));
}

void Game::onScroll(GLFWwindow* w, double, double dy) {
    auto* g = static_cast<Game*>(glfwGetWindowUserPointer(w));
    if (g->menu_ != Menu::Closed) return;
    // With Ctrl held the wheel moves the chase camera nearer or further; alone it is the throttle.
    if (glfwGetKey(w, GLFW_KEY_LEFT_CONTROL) == GLFW_PRESS || glfwGetKey(w, GLFW_KEY_RIGHT_CONTROL) == GLFW_PRESS)
        g->camBackKm_ = clampd(g->camBackKm_ * std::pow(1.15, -dy), kChaseBackKm * kChaseNearFactor, kChaseBackKm * kChaseFarFactor);
    else
        g->throttle_ = clampd(g->throttle_ * std::pow(1.3, dy), 0.02, 50.0);
}

// The mouse can be captured only when someone holds it: not in the hidden, screenshot and recording runs.
bool Game::canCaptureMouse() const { return !opt_.hidden && opt_.screenshot.empty() && opt_.record.empty() && opt_.mouseX < 0; }

// Captured mouse-look: the cursor is hidden and the mouse steers without a button held.
void Game::setMouseLook(bool on) {
    if (on && (!canCaptureMouse() || dialUi_)) return;
    mouseLook_ = on;
    glfwSetInputMode(window_, GLFW_CURSOR, mouseLook_ || looking_ || orbiting_ ? GLFW_CURSOR_DISABLED : GLFW_CURSOR_NORMAL);
    if (glfwRawMouseMotionSupported()) glfwSetInputMode(window_, GLFW_RAW_MOUSE_MOTION, mouseLook_ ? GLFW_TRUE : GLFW_FALSE);
    glfwGetCursorPos(window_, &lastX_, &lastY_);
}

// The direction the picture is drawn along. In flight it is the ship's attitude turned by the angles
// of the free look; on foot, the walker's look, rolling a little with the steps.
Quat Game::viewRotation() const {
    if (onFoot_) return (rot_ * Quat::axisAngle({0, 0, 1}, 0.006 * footBobAmount_ * std::sin(footBob_))).normalized();
    return (rot_ * Quat::axisAngle({0, 1, 0}, camYaw_) * Quat::axisAngle({1, 0, 0}, camPitch_)).normalized();
}

void Game::onMouseButton(GLFWwindow* w, int button, int action, int) {
    auto* g = static_cast<Game*>(glfwGetWindowUserPointer(w));
    if (g->menu_ != Menu::Closed) {
        if (button == GLFW_MOUSE_BUTTON_LEFT && action == GLFW_PRESS) {
            g->menuPointer();
            g->menuClick();
        }
        return;
    }
    if (button == GLFW_MOUSE_BUTTON_RIGHT) {
        // Held: the mouse steers the ship, or the walker's look.
        g->looking_ = action == GLFW_PRESS;
        glfwSetInputMode(w, GLFW_CURSOR, g->looking_ || g->mouseLook_ || g->orbiting_ ? GLFW_CURSOR_DISABLED : GLFW_CURSOR_NORMAL);
        glfwGetCursorPos(w, &g->lastX_, &g->lastY_);
    } else if (button == GLFW_MOUSE_BUTTON_LEFT) {
        // A click selects what is under the cursor; a drag turns the camera round the ship (see handleInput).
        if (action == GLFW_PRESS) {
            g->leftDown_ = true;
            g->leftDragPx_ = 0;
        } else if (g->leftDown_) {
            if (!g->orbiting_) g->clickPending_ = true;
            g->leftDown_ = g->orbiting_ = false;
            glfwSetInputMode(w, GLFW_CURSOR, g->looking_ || g->mouseLook_ ? GLFW_CURSOR_DISABLED : GLFW_CURSOR_NORMAL);
            glfwGetCursorPos(w, &g->lastX_, &g->lastY_);
        }
    } else if (button == GLFW_MOUSE_BUTTON_MIDDLE && action == GLFW_PRESS) {
        g->camRecentre_ = true;
    }
}

void Game::onKey(GLFWwindow* w, int key, int, int action, int) {
    if (action != GLFW_PRESS) return;
    auto* g = static_cast<Game*>(glfwGetWindowUserPointer(w));
    if (g->menu_ != Menu::Closed) {
        g->menuKey(key);
        return;
    }
    // Keys that are not the player's to change: Esc, the digits and Backspace.
    if (key == GLFW_KEY_ESCAPE) {
        if (g->dialUi_) g->dialUi_ = false;
        else g->openMenu(Menu::Main);
        return;
    }
    if (key >= GLFW_KEY_0 && key <= GLFW_KEY_9 && !g->onFoot_ && !g->dialUi_) g->targetBody(key - GLFW_KEY_0);
    if (key == GLFW_KEY_BACKSPACE && g->dialUi_ && !g->dialled_.empty()) g->dialled_.pop_back();
    // A key may be bound to several actions (E rolls the ship in flight and opens its door on the ground).
    for (int i = 0; i < kActionCount; ++i)
        if (g->settings_.key[i] == key) g->press(Action(i));
}

bool Game::held(Action action) const { return glfwGetKey(window_, settings_.key[int(action)]) == GLFW_PRESS; }

// What a key does when it goes down; the keys that act while held are read in handleInput and updateShip.
void Game::press(Action action) {
    switch (action) {
        case Action::Help: showHelp_ = !showHelp_; break;
        case Action::Details: showDetails_ = !showDetails_; break;
        case Action::Save: saveGame(); break;
        case Action::Load: loadGame(); break;
        case Action::TargetCentre: if (!onFoot_ && !dialUi_) targetGalacticCentre(); break;
        case Action::View: chaseView_ = !chaseView_; break;
        case Action::MouseLook: setMouseLook(!mouseLook_); break;
        case Action::CameraBack: if (!dialUi_) camRecentre_ = true; break;
        case Action::Interact: if (onFoot_ || landed_) interact(); break;
        case Action::CallShip: callShip(); break;
        case Action::Jump: if (!onFoot_) startJump(); break;
        case Action::Abort:
            if (drive_ != Drive::Normal) {
                if (!hyperForced_) {   // drop out of hyperspace here; a wormhole cannot be left
                    drive_ = Drive::Normal;
                    hyperGalaxy_.reset();
                }
            }
            else target_.reset();
            break;
        case Action::JumpFurther: freeJumpLy_ = std::min(freeJumpLy_ * 10.0, 100000.0); break;
        case Action::JumpNearer: freeJumpLy_ = std::max(freeJumpLy_ / 10.0, 0.001); break;
        case Action::Darker: exposureGain_ = std::max(exposureGain_ / 1.5, 0.01); break;
        case Action::Brighter: exposureGain_ = std::min(exposureGain_ * 1.5, 1000.0); break;
        case Action::LevelHorizon:
            if (inSystem_ && nearPlanet_ >= 0) {
                dvec3 up = normalize(sysKm_ - system_.planets[size_t(nearPlanet_)].posKm);
                dvec3 fwd = basisFromQuat(rot_).fwd;
                dvec3 flat = fwd - up * dot(fwd, up);
                if (length(flat) > 1e-6) rot_ = quatLookAt(flat, up);
            }
            break;
        default: break;
    }
}

// ---- The menu (Esc) ----------------------------------------------------------------------------

void Game::openMenu(Menu menu) {
    if (menu_ == Menu::Closed) {
        // The game stands still behind the menu, and the cursor is free.
        setMouseLook(false);
        looking_ = orbiting_ = leftDown_ = false;
        glfwSetInputMode(window_, GLFW_CURSOR, GLFW_CURSOR_NORMAL);
    }
    menu_ = menu;
    menuItem_ = 0;
    rebind_ = -1;
    if (menu == Menu::NewGalaxy) seedText_ = std::to_string(universe_.seed());
}

void Game::closeMenu() {
    menu_ = Menu::Closed;
    rebind_ = -1;
    glfwGetCursorPos(window_, &lastX_, &lastY_);
}

void Game::storeSettings() {
    if (settingsPath_.empty()) return;
    std::string error;
    if (!writeSettings(settingsPath_, settings_, error)) notify("Settings not saved: " + error);
}

std::vector<Game::MenuRow> Game::menuRows() const {
    auto percent = [](float v) { return fmt("%3d %%", int(std::lround(v * 100.0f))); };
    switch (menu_) {
        case Menu::Main:
            return {{"Resume", "", RowKind::Button, 0}, {"Audio", "", RowKind::Button, 0}, {"Key bindings", "", RowKind::Button, 0},
                    {"Save the position", keyName(settings_.key[int(Action::Save)]), RowKind::Button, 0},
                    {"Load the position", keyName(settings_.key[int(Action::Load)]), RowKind::Button, 0},
                    {"New galaxy from a seed", "", RowKind::Button, 0}, {"Quit", "", RowKind::Button, 0}};
        case Menu::Audio:
            return {{"Master volume", percent(settings_.master), RowKind::Slider, settings_.master},
                    {"Music", percent(settings_.music), RowKind::Slider, settings_.music},
                    {"Effects", percent(settings_.effects), RowKind::Slider, settings_.effects},
                    {"Back", "", RowKind::Button, 0}};
        case Menu::Keys: {
            std::vector<MenuRow> rows;
            for (int i = 0; i < kActionCount; ++i)
                rows.push_back({actionInfo(Action(i)).label, rebind_ == i ? "press a key..." : keyName(settings_.key[i]), RowKind::Key, 0});
            rows.push_back({"Restore the default keys", "", RowKind::Button, 0});
            rows.push_back({"Back", "", RowKind::Button, 0});
            return rows;
        }
        case Menu::NewGalaxy:
            return {{"Seed", seedText_ + (std::fmod(glfwGetTime(), 1.0) < 0.5 ? "_" : " "), RowKind::Text, 0},
                    {"Pick a seed at random", "", RowKind::Button, 0},
                    {"Start in this galaxy", "", RowKind::Button, 0},
                    {"Back", "", RowKind::Button, 0}};
        default: return {};
    }
}

// Where a row of the open menu is drawn: one column, or two for the long list of keys.
Game::MenuBox Game::menuBox(int row, int count) const {
    const float lh = float(text_->lineHeight()), rowH = lh + 14.0f;
    const int perColumn = menu_ == Menu::Keys ? (count + 1) / 2 : count;
    const float width = menu_ == Menu::Keys ? 430.0f : 470.0f, gap = 16.0f;
    const int columns = menu_ == Menu::Keys ? 2 : 1;
    const float left = (float(fbW_) - (width * columns + gap * (columns - 1))) / 2, top = (float(fbH_) - rowH * perColumn) / 2 + 18.0f;
    return {left + float(row / perColumn) * (width + gap), top + float(row % perColumn) * rowH, width, rowH - 4.0f};
}

int Game::menuRowAt(double x, double y) const {
    const int count = int(menuRows().size());
    for (int i = 0; i < count; ++i) {
        const MenuBox b = menuBox(i, count);
        if (x >= b.x && x < b.x + b.w && y >= b.y && y < b.y + b.h) return i;
    }
    return -1;
}

void Game::setVolume(int row, double value) {
    float& level = row == 0 ? settings_.master : (row == 1 ? settings_.music : settings_.effects);
    level = float(clampd(std::round(value * 20.0) / 20.0, 0.0, 1.0));
    storeSettings();
    synth_->trigger(Sound::Click);
}

void Game::menuActivate(int row) {
    const std::vector<MenuRow> rows = menuRows();
    if (row < 0 || row >= int(rows.size())) return;
    synth_->trigger(Sound::Click);
    if (rows[size_t(row)].label == "Back") {
        openMenu(Menu::Main);
        return;
    }
    switch (menu_) {
        case Menu::Main:
            if (row == 0) closeMenu();
            else if (row == 1) openMenu(Menu::Audio);
            else if (row == 2) openMenu(Menu::Keys);
            else if (row == 3) { closeMenu(); saveGame(); }
            else if (row == 4) { closeMenu(); loadGame(); }
            else if (row == 5) openMenu(Menu::NewGalaxy);
            else if (row == 6) glfwSetWindowShouldClose(window_, GLFW_TRUE);
            break;
        case Menu::Keys:
            if (row < kActionCount) rebind_ = row;
            else {
                const Settings defaults;
                for (int i = 0; i < kActionCount; ++i) settings_.key[i] = defaults.key[i];
                storeSettings();
            }
            break;
        case Menu::NewGalaxy:
            if (row == 1) {
                std::random_device random;
                seedText_ = std::to_string(uint64_t(random()) % 1000000ull * 1000000ull + uint64_t(random()) % 1000000ull);
            } else if (row == 2 && !seedText_.empty()) {
                const uint64_t seed = std::strtoull(seedText_.c_str(), nullptr, 10);
                closeMenu();
                newUniverse(seed);
            }
            break;
        default: break;
    }
}

void Game::menuKey(int key) {
    const int count = int(menuRows().size());
    if (rebind_ >= 0) {
        // The next key pressed becomes the action's key; Esc leaves it as it was. The digits and
        // Backspace have their own work and cannot be taken.
        if (key != GLFW_KEY_ESCAPE && !(key >= GLFW_KEY_0 && key <= GLFW_KEY_9) && key != GLFW_KEY_BACKSPACE) {
            settings_.key[rebind_] = key;
            storeSettings();
        }
        rebind_ = -1;
        return;
    }
    if (menu_ == Menu::NewGalaxy) {
        const int digit = key >= GLFW_KEY_0 && key <= GLFW_KEY_9 ? key - GLFW_KEY_0 : (key >= GLFW_KEY_KP_0 && key <= GLFW_KEY_KP_9 ? key - GLFW_KEY_KP_0 : -1);
        if (digit >= 0 && seedText_.size() < 19) {
            seedText_ += char('0' + digit);
            return;
        }
        if (key == GLFW_KEY_BACKSPACE && !seedText_.empty()) {
            seedText_.pop_back();
            return;
        }
    }
    const int perColumn = menu_ == Menu::Keys ? (count + 1) / 2 : count;
    switch (key) {
        case GLFW_KEY_ESCAPE: if (menu_ == Menu::Main) closeMenu(); else openMenu(Menu::Main); break;
        case GLFW_KEY_UP: menuItem_ = (menuItem_ + count - 1) % count; break;
        case GLFW_KEY_DOWN: menuItem_ = (menuItem_ + 1) % count; break;
        case GLFW_KEY_LEFT:
        case GLFW_KEY_RIGHT:
            if (menu_ == Menu::Audio && menuItem_ < 3) {
                const float level = menuItem_ == 0 ? settings_.master : (menuItem_ == 1 ? settings_.music : settings_.effects);
                setVolume(menuItem_, double(level) + (key == GLFW_KEY_LEFT ? -0.05 : 0.05));
            } else if (menu_ == Menu::Keys) {
                menuItem_ = std::min(count - 1, (menuItem_ + perColumn) % (2 * perColumn));
            }
            break;
        case GLFW_KEY_ENTER:
        case GLFW_KEY_KP_ENTER:
        case GLFW_KEY_SPACE:
            menuActivate(menuItem_ == 0 && menu_ == Menu::NewGalaxy ? 2 : menuItem_);
            break;
        default: break;
    }
}

// A click in the open menu: on a slider it sets the level where it lands, elsewhere it activates the row.
void Game::menuClick() {
    const int row = menuRowAt(cursorX_, cursorY_);
    if (row < 0) return;
    menuItem_ = row;
    const std::vector<MenuRow> rows = menuRows();
    if (rows[size_t(row)].kind == RowKind::Slider) {
        const MenuBox b = menuBox(row, int(rows.size()));
        setVolume(row, (cursorX_ - (b.x + b.w * 0.42)) / (b.w * 0.38));
    } else {
        menuActivate(row);
    }
}

// While the menu is open the game does not read the mouse: only where the cursor is.
void Game::menuPointer() {
    double x, y;
    glfwGetCursorPos(window_, &x, &y);
    int winW, winH;
    glfwGetWindowSize(window_, &winW, &winH);
    if (opt_.mouseX < 0) {
        const double cx = x * fbW_ / std::max(winW, 1), cy = y * fbH_ / std::max(winH, 1);
        if (cx != cursorX_ || cy != cursorY_) {
            cursorX_ = cx;
            cursorY_ = cy;
            const int row = menuRowAt(cx, cy);
            if (row >= 0 && rebind_ < 0) menuItem_ = row;
        }
    }
    lastX_ = x;
    lastY_ = y;
}

void Game::drawMenu() {
    TextRenderer& t = *text_;
    const Rgba white{0.92f, 0.96f, 1.0f, 1.0f}, dim{0.60f, 0.72f, 0.82f, 0.95f}, cyan{0.45f, 0.92f, 1.0f, 1.0f}, amber{1.0f, 0.78f, 0.35f, 1.0f};
    const float W = float(fbW_), H = float(fbH_), lh = float(t.lineHeight());
    t.rect(0, 0, W, H, {0.0f, 0.02f, 0.05f, 0.62f});
    const std::vector<MenuRow> rows = menuRows();
    const int count = int(rows.size());
    const MenuBox first = menuBox(0, count), last = menuBox(count - 1, count);
    const char* titles[] = {"", "WORMHOLE XTREM  -  PAUSED", "AUDIO", "KEY BINDINGS", "NEW GALAXY"};
    const std::string title = titles[int(menu_)];
    std::string hint = "Arrows or mouse: choose    Enter or click: select    Esc: back";
    if (menu_ == Menu::Audio) hint = "Left / Right or click on the bar: change the level    Esc: back";
    if (menu_ == Menu::Keys) hint = rebind_ >= 0 ? "Press the new key    Esc: keep the old one" : "Enter or click: change a key    Esc: back";
    if (menu_ == Menu::NewGalaxy) hint = "Type the digits of a seed    Enter: start    Esc: back";
    const float panelW = std::max(last.x + last.w + 22 - (first.x - 22), float(t.textWidth(hint)) + 44.0f), panelX = (W - panelW) / 2;
    float bottom = first.y;
    for (int i = 0; i < count; ++i) bottom = std::max(bottom, menuBox(i, count).y + menuBox(i, count).h);
    const float panelY = first.y - lh - 34;
    t.rect(panelX, panelY, panelW, bottom + 22 + lh + 12 - panelY, {0.02f, 0.06f, 0.10f, 0.90f});
    t.rect(panelX, panelY, panelW, 2, cyan);
    t.text((W - float(t.textWidth(title))) / 2, first.y - lh - 20, title, cyan);
    for (int i = 0; i < count; ++i) {
        const MenuBox b = menuBox(i, count);
        const MenuRow& row = rows[size_t(i)];
        const bool chosen = i == menuItem_;
        t.rect(b.x, b.y, b.w, b.h, chosen ? Rgba{0.10f, 0.32f, 0.44f, 0.95f} : Rgba{0.05f, 0.11f, 0.16f, 0.85f});
        if (chosen) t.rect(b.x, b.y, 3, b.h, cyan);
        const float ty = b.y + (b.h - lh) / 2;
        t.text(b.x + 14, ty, row.label, chosen ? white : dim);
        if (row.kind == RowKind::Slider) {
            const float sx = b.x + b.w * 0.42f, sw = b.w * 0.38f;
            t.rect(sx, b.y + b.h / 2 - 2, sw, 4, {0.20f, 0.30f, 0.38f, 1.0f});
            t.rect(sx, b.y + b.h / 2 - 2, sw * float(row.fraction), 4, cyan);
            t.rect(sx + sw * float(row.fraction) - 4, b.y + b.h / 2 - 8, 8, 16, white);
        }
        if (!row.value.empty())
            t.text(b.x + b.w - 14 - float(t.textWidth(row.value)), ty, row.value, rebind_ == i && menu_ == Menu::Keys ? amber : (chosen ? white : cyan));
    }
    t.text((W - float(t.textWidth(hint))) / 2, bottom + 22, hint, dim);
    t.flush(fbW_, fbH_);
}

// A new universe from a seed: the ship starts in its home galaxy, where it starts a new game.
void Game::newUniverse(uint64_t seed) {
    SaveGame s;
    s.seed = seed;
    const double radius = Universe(seed).home().params.radius;
    s.gal = {radius * (26.0 / 60.0), 20.0, radius * 0.005};
    s.rot = quatLookAt(dvec3(-1, 0, 0), dvec3(0, 1, 0));
    s.throttle = throttle_;
    s.exposure = 1.0;
    s.chaseView = chaseView_;
    std::string error;
    if (applySave(s, error)) notify(fmt("New galaxy  -  seed %llu", static_cast<unsigned long long>(seed)));
    else notify("No galaxy: " + error);
}

void Game::handleInput(double dt) {
    double x, y;
    glfwGetCursorPos(window_, &x, &y);
    double yaw = 0, pitch = 0, roll = 0;
    if (dialUi_ && mouseLook_) setMouseLook(false);         // the console needs the cursor
    // A left drag of more than a few pixels turns the camera round the ship, not the ship.
    if (leftDown_ && !orbiting_) {
        leftDragPx_ += std::fabs(x - lastX_) + std::fabs(y - lastY_);
        if (leftDragPx_ > 6.0 && !onFoot_ && !dialUi_) {
            orbiting_ = true;
            camRecentre_ = false;
            if (canCaptureMouse()) glfwSetInputMode(window_, GLFW_CURSOR, GLFW_CURSOR_DISABLED);
            glfwGetCursorPos(window_, &x, &y);
            lastX_ = x;
            lastY_ = y;
        }
    }
    if (orbiting_) {
        camYaw_ = std::remainder(camYaw_ - (x - lastX_) * 0.004, 2.0 * kPi);
        camPitch_ = clampd(camPitch_ - (y - lastY_) * 0.004, -1.45, 1.45);
    } else if (looking_ || mouseLook_) {
        yaw -= (x - lastX_) * 0.0022;
        pitch -= (y - lastY_) * 0.0022;
    }
    if (mouseLook_) {
        // With the mouse captured, what is aimed at is what is in the middle of the picture.
        cursorX_ = fbW_ * 0.5;
        cursorY_ = fbH_ * 0.5;
    } else if (!looking_ && !orbiting_ && opt_.mouseX < 0) {
        int winW, winH;
        glfwGetWindowSize(window_, &winW, &winH);
        cursorX_ = x * fbW_ / std::max(winW, 1);
        cursorY_ = y * fbH_ / std::max(winH, 1);
    }
    lastX_ = x;
    lastY_ = y;
    auto down = [&](int key) { return glfwGetKey(window_, key) == GLFW_PRESS; };
    const double turn = 1.2 * dt;
    if (onFoot_) {
        // On foot the arrow keys turn the head at a rate that builds up and dies down, not at once.
        const double wantedRate = (down(GLFW_KEY_LEFT) ? 1.6 : 0.0) - (down(GLFW_KEY_RIGHT) ? 1.6 : 0.0);
        footTurnRate_ += (wantedRate - footTurnRate_) * std::min(1.0, 9.0 * dt);
        yaw += footTurnRate_ * dt;
    } else {
        if (down(GLFW_KEY_LEFT)) yaw += turn;
        if (down(GLFW_KEY_RIGHT)) yaw -= turn;
    }
    if (down(GLFW_KEY_UP)) pitch += turn;
    if (down(GLFW_KEY_DOWN)) pitch -= turn;
    if (held(Action::RollLeft)) roll += turn;
    if (held(Action::RollRight)) roll -= turn;
    if (onFoot_) {
        // A walker turns about the vertical and looks up or down; no roll.
        if (nearPlanet_ >= 0 && tour_ == Tour::Off && leavingShip_ <= 0) {
            const dvec3 up = normalize(sysKm_ - system_.planets[size_t(nearPlanet_)].posKm);
            footHeading_ = normalize(Quat::axisAngle(up, yaw).rotate(footHeading_));
            footPitch_ = clampd(footPitch_ + pitch, -1.4, 1.4);
        }
        return;
    }
    if (landed_) roll = 0;   // E leaves the ship when it stands on the ground
    rot_ = (rot_ * Quat::axisAngle({0, 1, 0}, yaw) * Quat::axisAngle({1, 0, 0}, pitch) * Quat::axisAngle({0, 0, 1}, roll)).normalized();
}

void Game::updateShip(double dt) {
    time_ += dt;
    if (!falling_) flash_ = std::max(0.0, flash_ - dt / 1.5);
    std::erase_if(abandoned_, [](auto& f) { return f.wait_for(std::chrono::seconds(0)) == std::future_status::ready; });

    // A ship that wandered into another galaxy without targeting it: load that galaxy, then move in.
    const GalaxyCell frameBefore = frame_.cell;
    if (drive_ != Drive::Hyper && !loading_) {
        GalaxyHit around;
        if (far_->containing(frame_, gal_, around)) beginLoad(around.desc);
    }
    if (!hyperGalaxy_ && loadReady()) switchGalaxy();

    // Which system are we in?
    StarHit near;
    nearestStar_.reset();
    if (stars_->nearest(gal_, near)) nearestStar_ = near;
    if (inSystem_) {
        if (length(sysKm_) / kLyKm > kLeaveSystemLy) leaveSystem();
    }
    // In hyperspace, the systems crossed on the way are not entered.
    const bool passingBy = drive_ == Drive::Hyper;
    if (!inSystem_ && !passingBy && nearestStar_ && nearestStar_->distance < kEnterSystemLy) enterSystem(*nearestStar_);

    updateGate(dt);
    // For scripted checks: the position is saved once, at a set time, as if the pilot pressed F5.
    if (opt_.saveAt >= 0 && time_ >= opt_.saveAt) {
        saveGame();
        opt_.saveAt = -1;
    }
    if (onFoot_ && inSystem_ && nearPlanet_ >= 0) {
        updateTour(dt);
        updateOnFoot(dt);
        updateShipLook(dt);
        return;
    }

    const dvec3 before = inSystem_ ? sysKm_ : gal_ * kLyKm;
    const bool wasInSystem = inSystem_;
    updateTour(dt);   // after `before`, so the speed gauge follows the demonstration flight too
    const double ref = referenceDistanceLy(nullptr, nullptr);
    const Basis b = basisFromQuat(rot_);
    auto down = [&](int key) { return glfwGetKey(window_, key) == GLFW_PRESS; };
    dvec3 dir;
    if (held(Action::Forward)) dir += b.fwd;
    if (held(Action::Back)) dir -= b.fwd;
    if (held(Action::Right)) dir += b.right;
    if (held(Action::Left)) dir -= b.right;
    if (held(Action::Up) || down(GLFW_KEY_SPACE)) dir += b.up;
    if (held(Action::Down)) dir -= b.up;      // Ctrl is kept for the camera (Ctrl + wheel)

    const double wanted = drive_ == Drive::Hyper ? 1.0 : (length(dir) > 0 && !falling_ ? 0.8 : 0.0);
    thrust_ += (wanted - thrust_) * std::min(1.0, 6.0 * dt);

    if (drive_ == Drive::Hyper) {
        double next = driveTime_ + dt;
        // A jump to another galaxy changes frame at mid-course, and waits there, in the tunnel, until
        // the destination has been generated.
        if (hyperGalaxy_ && next >= 0.5 * hyperDuration_) {
            if (loadReady()) switchGalaxy();
            else next = 0.5 * hyperDuration_;
        }
        driveTime_ = next;
        double u = std::min(driveTime_ / hyperDuration_, 1.0);
        double eased = u * u * u * (u * (u * 6.0 - 15.0) + 10.0);
        moveBy(hyperVector_ * (eased - hyperDone_));
        hyperDone_ = eased;
        if (u >= 1.0) {
            drive_ = Drive::Normal;
            hyperForced_ = false;
            synth_->trigger(Sound::JumpEnd);
        }
    } else if (falling_) {
        // Captured by a black hole: the controls are dead.
    } else if (drive_ == Drive::Charging && length(dir) > 0) {
        drive_ = Drive::Normal;   // touching the controls cancels the jump
    } else if (drive_ == Drive::Charging) {
        driveTime_ += dt;
        dvec3 fwd = normalize(b.fwd + (normalize(hyperVector_) - b.fwd) * std::min(1.0, 5.0 * dt));
        rot_ = quatLookAt(fwd, b.up);
        if (driveTime_ >= kChargeSeconds) {
            drive_ = Drive::Hyper;
            driveTime_ = 0;
            synth_->trigger(Sound::JumpStart);
        }
    } else if (length(dir) > 0) {
        // Normal engines: the speed follows the distance to the nearest body and never exceeds light.
        double boost = held(Action::Fast) ? 10.0 : 1.0;
        double step = std::min(throttle_ * boost * ref, kLightSpeedLyS) * dt;
        if (inSystem_) step = std::min(step, 0.5 * ref);   // never jump through a planet
        moveBy(normalize(dir) * step);
    }

    // For scripted checks: the ship flies straight ahead at a set speed, as if the pilot held the stick.
    if (opt_.flyMS != 0 && inSystem_ && !onFoot_ && drive_ == Drive::Normal) moveBy(b.fwd * (opt_.flyMS * dt / 1000.0 / kLyKm));
    // Stay out of the star and above the ground.
    landed_ = giantFloor_ = false;
    nearPlanet_ = -1;
    altitudeKm_ = 1e30;
    updateBlackHole(dt);
    if (inSystem_) {
        double starFloor = system_.star.radius * kSolarRadiusKm * 1.03;
        if (system_.star.cls != StarClass::BlackHole && length(sysKm_) < starFloor) sysKm_ = normalize(sysKm_) * starFloor;
        referenceDistanceLy(&nearPlanet_, &altitudeKm_);
        if (nearPlanet_ >= 0) {
            const Planet& p = system_.planets[size_t(nearPlanet_)];
            const bool solid = isLandable(p.type);
            const double floor = solid ? kEyeHeightKm : p.radiusKm * 0.02;
            if (altitudeKm_ < floor) {
                sysKm_ += normalize(sysKm_ - p.posKm) * (floor - altitudeKm_);
                altitudeKm_ = floor;
            }
            landed_ = solid && altitudeKm_ < kEyeHeightKm * 2.0;
            giantFloor_ = !solid && altitudeKm_ < floor * 1.5;
            // What is built on a gate site is solid too.
            if (solid && nearPlanet_ == sitePlanet_ && drive_ == Drive::Normal && wasInSystem && (tour_ == Tour::Off || tour_ == Tour::Done)) collideShip(before);
        }
        gal_ = system_.starPos + sysKm_ / kLyKm;
    }
    if (wasInSystem == inSystem_ && frameBefore == frame_.cell && dt > 0) {
        const dvec3 after = inSystem_ ? sysKm_ : gal_ * kLyKm;
        speedKmS_ = length(after - before) / dt;
        if (speedKmS_ > 1e-9) shipVelDir_ = normalize(after - before);
    }
    updateShipLook(dt);
}

// What the hull shows of the flight: it leans into its turns, glows when it rubs against air, and
// lowers its ramp once the pilot is out.
void Game::updateShipLook(double dt) {
    rampDown_ = clampd(rampDown_ + (onFoot_ && shipArriving_ <= 0 ? dt : -dt) / 1.6, 0.0, 1.0);
    if (dt <= 0) return;
    // Turn made during the frame, in the ship's own axes: x = nose up, y = nose left, z = roll.
    const Quat turn = lastRot_.conjugate() * rot_;
    lastRot_ = rot_;
    const double sign = turn.w < 0 ? -1.0 : 1.0;
    const double pitchRate = 2.0 * sign * turn.x / dt, yawRate = 2.0 * sign * turn.y / dt;
    const bool steady = onFoot_ || drive_ == Drive::Hyper;
    const double roll = steady ? 0.0 : clampd(yawRate * 0.45, -0.55, 0.55);
    double pitch = steady ? 0.0 : clampd(pitchRate * 0.25, -0.22, 0.22);

    // Coming down on a planet, the hull raises its nose as it sinks (more for a fast descent), and
    // when the gear touches it rocks once or twice before it is still. Lifting off, the nose comes up first.
    const bool low = !onFoot_ && inSystem_ && nearPlanet_ >= 0 && altitudeKm_ < 0.25;
    const double sink = low && lastAltitudeKm_ < 1.0 ? (lastAltitudeKm_ - altitudeKm_) * 1000.0 / dt : 0.0;
    lastAltitudeKm_ = altitudeKm_;
    sinkMS_ += (clampd(sink, -60.0, 60.0) - sinkMS_) * std::min(1.0, 5.0 * dt);
    if (low && !landed_) pitch += 0.17 * saturate(sinkMS_ / 18.0) * (1.0 - smoothstep(0.10, 0.25, altitudeKm_));
    if (!onFoot_ && landed_ != wasLandedLook_) {
        settleVel_ += landed_ ? -(0.25 + 0.5 * saturate(sinkMS_ / 6.0)) : 0.30;
        camSwayVel_.y += landed_ ? -(0.8 + 2.0 * saturate(sinkMS_ / 6.0)) : 0.0;
    }
    wasLandedLook_ = landed_;
    settleVel_ += (-70.0 * settle_ - 7.0 * settleVel_) * dt;
    settle_ = clampd(settle_ + settleVel_ * dt, -0.08, 0.08);
    leanRoll_ += (roll - leanRoll_) * std::min(1.0, 3.5 * dt);
    leanTurnPitch_ += (pitch - leanTurnPitch_) * std::min(1.0, 3.5 * dt);
    leanPitch_ = leanTurnPitch_ + (onFoot_ ? 0.0 : settle_);

    // Friction: the product of the air's density and the square of the speed, with a ceiling.
    double heat = 0.0;
    if (!onFoot_ && inSystem_ && nearPlanet_ >= 0 && system_.planets[size_t(nearPlanet_)].atmosphere && drive_ == Drive::Normal) {
        const double density = std::exp(-std::max(altitudeKm_, 0.0) / 9.0);
        heat = saturate(density * speedKmS_ * speedKmS_ / 9.0);
    }
    shipHeat_ += (heat - shipHeat_) * std::min(1.0, 2.5 * dt);

    // The chase camera is not bolted to the ship: it falls back when the engines push, swings to the
    // outside of a turn, and comes back like a weight on a spring.
    const dvec3 swayTo = onFoot_ ? dvec3() : dvec3(clampd(yawRate * 2.6, -5.0, 5.0), clampd(-pitchRate * 1.6, -3.0, 3.0),
                                                    3.5 * thrust_ + (drive_ == Drive::Hyper ? 7.0 : 0.0) + (drive_ == Drive::Charging ? -2.0 : 0.0));
    const double stiff = 4.5;
    camSwayVel_ += ((swayTo - camSwayM_) * (stiff * stiff) - camSwayVel_ * (2.0 * stiff)) * dt;
    camSwayM_ += camSwayVel_ * dt;
    // The free look eases back behind the ship when asked, and by itself when a jump starts.
    if (onFoot_) camYaw_ = camPitch_ = 0;
    if ((camRecentre_ || drive_ != Drive::Normal) && !orbiting_) {
        const double keep = std::exp(-4.0 * dt);
        camYaw_ *= keep;
        camPitch_ *= keep;
        if (std::fabs(camYaw_) < 1e-3 && std::fabs(camPitch_) < 1e-3) {
            camYaw_ = camPitch_ = 0;
            camRecentre_ = false;
        }
    }
}

dvec3 Game::cursorRay() const {
    const Basis b = viewBasis();
    const double tanY = std::tan(fovY() * 0.5), tanX = tanY * fbW_ / fbH_;
    double nx = cursorX_ / fbW_ * 2.0 - 1.0, ny = 1.0 - cursorY_ / fbH_ * 2.0;
    return normalize(b.right * (nx * tanX) + b.up * (ny * tanY) + b.fwd);
}

void Game::updateHover() {
    if (dialUi_) {
        hoverStar_.reset();
        hoverGalaxy_.reset();
        hoverNebula_.reset();
        hoverPlanet_ = -1;
        if (clickPending_) dialUiClick();
        clickPending_ = false;
        return;
    }
    if (looking_ || orbiting_ || cursorX_ < 0 || cursorY_ < 0 || cursorX_ >= fbW_ || cursorY_ >= fbH_) {
        hoverStar_.reset();
        hoverGalaxy_.reset();
        hoverNebula_.reset();
        hoverPlanet_ = -1;
        clickPending_ = false;
        return;
    }
    const dvec3 ray = cursorRay();
    const double pixelsPerRadian = fbH_ / (2.0 * std::tan(fovY() * 0.5));
    hoverPlanet_ = -1;
    bool overOwnStar = false, groundBelow = false;
    if (inSystem_) {
        double best = 1e300;
        auto angleTo = [&](const dvec3& rel, double radius, double& dist) {
            dist = length(rel);
            double angle = std::acos(clampd(dot(rel / dist, ray), -1.0, 1.0));
            return angle - std::max(std::asin(clampd(radius / dist, 0.0, 1.0)), kHoverPixels / pixelsPerRadian);
        };
        for (const Planet& p : system_.planets) {
            double dist;
            if (angleTo(p.posKm - sysKm_, p.radiusKm, dist) < 0 && dist < best) {
                best = dist;
                hoverPlanet_ = p.index;
            }
        }
        double dist;
        const double starKm = system_.star.radius * kSolarRadiusKm * (system_.star.cls == StarClass::BlackHole ? 3.0 : 1.0);
        if (hoverPlanet_ < 0 && angleTo(-sysKm_, starKm, dist) < 0) overOwnStar = true;
        // Standing on a planet, the ground hides everything below the horizon.
        if (nearPlanet_ >= 0 && altitudeKm_ < 50.0) {
            dvec3 up = normalize(sysKm_ - system_.planets[size_t(nearPlanet_)].posKm);
            groundBelow = dot(ray, up) < -0.02;
        }
    }
    if (groundBelow) {
        hoverPlanet_ = -1;
        hoverStar_.reset();
        hoverGalaxy_.reset();
        hoverNebula_.reset();
    } else if (hoverPlanet_ >= 0) {
        hoverStar_.reset();
        hoverGalaxy_.reset();
        hoverNebula_.reset();
    } else if (overOwnStar) {
        Star s{};
        hoverGalaxy_.reset();
        hoverNebula_.reset();
        if (stars_->find(system_.id, s)) hoverStar_ = StarHit{system_.id, s, system_.starPos, length(sysKm_) / kLyKm, 0.0};
    } else if (frameCount_ % 2 == 0) {
        const double exposure = starExposure();
        StarHit star;
        const bool hasStar = stars_->pick(gal_, ray, pixelsPerRadian, exposure, star) && !(inSystem_ && star.id == system_.id);
        NebulaHit nebula;
        const bool hasNebula = NebulaRenderer::pick(stars_->nebulae(), gal_, ray, pixelsPerRadian, nebula);
        GalaxyHit galaxy;
        const bool hasGalaxy = far_->pick(frame_, gal_, ray, pixelsPerRadian, galaxy);
        // A star wins when the cursor is right on it; otherwise the nebula or the galaxy behind it.
        hoverStar_.reset();
        hoverGalaxy_.reset();
        hoverNebula_.reset();
        if (hasStar && (star.pixels < 5.0 || (!hasNebula && !hasGalaxy))) hoverStar_ = star;
        else if (hasNebula) hoverNebula_ = nebula;
        else if (hasGalaxy) hoverGalaxy_ = galaxy;
    }

    if (clickPending_ && (hoverPlanet_ >= 0 || hoverStar_ || hoverNebula_ || hoverGalaxy_)) synth_->trigger(Sound::Target);
    if (clickPending_) {
        Target t;
        if (hoverPlanet_ >= 0) {
            t.kind = Target::Kind::Planet;
            t.planetIndex = hoverPlanet_;
            t.name = system_.planets[size_t(hoverPlanet_)].name;
            target_ = t;
        } else if (hoverStar_) {
            t.kind = Target::Kind::Star;
            t.star = *hoverStar_;
            t.name = starName(galaxy_->seed(), hoverStar_->id);
            target_ = t;
        } else if (hoverNebula_) {
            t.kind = Target::Kind::Nebula;
            t.nebula = hoverNebula_->index;
            t.name = stars_->nebulae()[hoverNebula_->index].name;
            target_ = t;
        } else if (hoverGalaxy_) {
            t.kind = Target::Kind::Galaxy;
            t.galaxy = hoverGalaxy_->desc;
            t.name = hoverGalaxy_->desc.name + " galaxy";
            target_ = t;
        }
    }
    clickPending_ = false;
}

// Tells the synthesiser what the ship is doing.
void Game::updateAudio() {
    AudioState a;
    a.master = settings_.master;
    a.effects = settings_.effects;
    a.thrust = float(drive_ == Drive::Hyper ? 0.35 : thrust_);
    a.charge = drive_ == Drive::Charging ? float(driveTime_ / kChargeSeconds) : 0.0f;
    a.tunnel = drive_ == Drive::Hyper ? 1.0f : 0.0f;
    if (inSystem_ && nearPlanet_ >= 0 && system_.planets[size_t(nearPlanet_)].atmosphere) {
        // Air: louder with speed, fading out with height; a breeze on the ground.
        const double thickness = std::exp(-std::max(altitudeKm_, 0.0) / 25.0);
        a.wind = float(saturate((0.08 + speedKmS_ / 1.5) * thickness));
    }
    if (inSystem_ && system_.star.cls == StarClass::BlackHole)
        a.danger = float(saturate((kPullRadius - length(sysKm_) / blackHoleRadiusKm()) / (kPullRadius - kCaptureRadius)));
    if (sitePlanet_ >= 0 && nearPlanet_ == sitePlanet_) {
        // The hum of the open surface and the grinding of the band, both fading with the distance.
        const double nearness = saturate(1.0 - length(toSiteM(sysKm_)) / 120.0);
        a.gate = float(gateOpen_ * nearness);
        a.gateTurn = float(saturate(bandSpeed_ / 0.45) * nearness);
    }
    a.music *= settings_.music;
    synth_->setState(a);

    if (landed_ && !wasLanded_) synth_->trigger(Sound::Land);
    wasLanded_ = landed_;
    if (danger_ && time_ - warningTime_ > 2.0) {
        synth_->trigger(Sound::Warning);
        warningTime_ = time_;
    }
}

std::vector<std::string> Game::starLines(const StarHit& hit) const {
    StarSystem sys = generateSystem(*galaxy_, hit.id, hit.star);
    int landable = 0, giants = 0;
    for (const Planet& p : sys.planets) (isLandable(p.type) ? landable : giants)++;
    std::vector<std::string> lines;
    lines.push_back(sys.name);
    lines.push_back(fmt("Class        %s  (%s)", sys.star.spectral.c_str(), sys.star.description.c_str()));
    lines.push_back(fmt("Coordinates  %.2f  %.2f  %.2f ly", hit.pos.x, hit.pos.y, hit.pos.z));
    lines.push_back("Distance     " + formatDistanceKm(length(hit.pos - gal_) * kLyKm));
    lines.push_back(fmt("Temperature  %.0f K", sys.star.temp));
    lines.push_back(fmt("Luminosity   %.4g Lsun", sys.star.lum));
    if (sys.star.cls == StarClass::BlackHole) {
        const double horizonKm = sys.star.radius * kSolarRadiusKm;
        lines.push_back(fmt("Mass         %.4g Msun", sys.star.mass));
        lines.push_back("Horizon      " + formatDistanceKm(horizonKm) + " radius");
        lines.push_back("No return    inside " + formatDistanceKm(horizonKm * kCaptureRadius));
        lines.push_back(galaxy_->isCentralBlackHole(hit.id) ? "Wormhole     leads to another galaxy" : "Wormhole     leads elsewhere in this galaxy");
    } else {
        lines.push_back(fmt("Mass         %.2f Msun    Radius %.3g Rsun", sys.star.mass, sys.star.radius));
    }
    if (sys.planets.empty()) {
        lines.push_back("Planets      none");
    } else {
        lines.push_back(fmt("Planets      %zu  (%d landable, %d giant%s)", sys.planets.size(), landable, giants, giants == 1 ? "" : "s"));
        for (const Planet& p : sys.planets)
            lines.push_back(fmt("  %c  %-13s %7.2f AU  %6.0f km%s", 'b' + p.index, planetTypeName(p.type), p.orbitAu, p.radiusKm,
                                p.city ? "  gate, city" : p.gate ? "  gate" : ""));
        GateAddress address;
        for (const Planet& p : sys.planets)
            if (p.gate && encodeGateAddress(hit.id.cell, address)) lines.push_back("Gate address " + gateAddressText(address));
    }
    return lines;
}

std::vector<std::string> Game::galaxyLines(const GalaxyHit& hit) {
    auto it = starCounts_.find(hit.desc.cell);
    if (it == starCounts_.end()) it = starCounts_.emplace(hit.desc.cell, Galaxy(hit.desc.params).totalStars()).first;
    const GalaxyParams& p = hit.desc.params;
    return {
        hit.desc.name + " galaxy",
        fmt("Type         %s  (%s)", galaxyTypeName(p.type), hit.desc.classLabel.c_str()),
        fmt("Distance     %.0f ly", hit.distance),
        fmt("Diameter     %.0f ly", 2.0 * p.radius),
        it->second >= 1e9 ? fmt("Stars        %.1f billion", it->second / 1e9) : fmt("Stars        %.0f million", it->second / 1e6),
        fmt("Black hole   %s", p.centralBlackHole ? "supermassive, at the centre" : "none at the centre"),
        fmt("Universe     cell %lld  %lld  %lld", static_cast<long long>(hit.desc.cell.x), static_cast<long long>(hit.desc.cell.y),
            static_cast<long long>(hit.desc.cell.z)),
    };
}

std::vector<std::string> Game::nebulaLines(const Nebula& n) const {
    return {
        n.name,
        fmt("Type         %s", nebulaTypeName(n.type)),
        fmt("Coordinates  %.1f  %.1f  %.1f ly", n.pos.x, n.pos.y, n.pos.z),
        "Distance     " + formatDistanceKm(length(n.pos - gal_) * kLyKm),
        fmt("Diameter     %.1f ly", 2.0 * n.radius),
    };
}

std::vector<std::string> Game::planetLines(const Planet& p, double distKm) const {
    std::vector<std::string> lines = {
        p.name,
        fmt("Type         %s", planetTypeName(p.type)),
        fmt("Landing      %s", isLandable(p.type) ? "possible" : "impossible (no solid surface)"),
        "Distance     " + formatDistanceKm(distKm),
        fmt("Orbit        %.3f AU    Year %.1f days", p.orbitAu, p.periodDays),
        fmt("Radius       %.0f km    Mass %.3g Earth", p.radiusKm, p.massEarth),
        fmt("Gravity      %.2f g     Day %.1f h", p.gravity, p.dayHours),
        fmt("Temperature  %.0f K", p.tempK),
        fmt("Atmosphere   %s        Moons %d", p.atmosphere ? "yes" : "no ", p.moons),
    };
    if (p.gate) {
        GateAddress address;
        if (encodeGateAddress(system_.id.cell, address)) lines.push_back("Gate         address " + gateAddressText(address));
        if (p.city) lines.push_back(fmt("City         %d inhabitants around the gate", generateSite(p).population));
    }
    return lines;
}

bool Game::project(const dvec3& rel, float& x, float& y) const {
    const Basis b = viewBasis();
    double z = dot(rel, b.fwd);
    if (z <= 0) return false;
    const double tanY = std::tan(fovY() * 0.5), tanX = tanY * fbW_ / fbH_;
    x = float((dot(rel, b.right) / (z * tanX) * 0.5 + 0.5) * fbW_);
    y = float((0.5 - dot(rel, b.up) / (z * tanY) * 0.5) * fbH_);
    return x > -200 && x < fbW_ + 200 && y > -200 && y < fbH_ + 200;
}

// A symbol of the gates: strokes between the points of a 3x3 grid.
void Game::drawGlyph(int symbol, float x, float y, float size, Rgba color) {
    for (const GlyphStroke& stroke : gateGlyph(symbol)) {
        const float step = size / 2;
        text_->line(x + float(stroke.from % 3) * step, y + float(stroke.from / 3) * step, x + float(stroke.to % 3) * step,
                    y + float(stroke.to / 3) * step, 2.0f, color);
    }
}

namespace {
// Layout of the dialling console on screen, shared by drawing and clicking.
struct DialLayout {
    float x, y, cell;          // top-left of the 6x6 grid of symbols, and the size of a key
    float bookX, bookY, bookW, bookRow;
};
DialLayout dialLayout(int width, int height) {
    const float cell = 62;
    return {float(width) / 2 - 3 * cell - 150, float(height) / 2 - 3 * cell + 30, cell, float(width) / 2 + 3 * cell - 110, float(height) / 2 - 3 * cell + 30,
            330, 30};
}
}  // namespace

void Game::drawDialUi() {
    TextRenderer& t = *text_;
    const DialLayout l = dialLayout(fbW_, fbH_);
    const Rgba cyan{0.45f, 0.92f, 1.0f, 0.95f}, amber{1.0f, 0.85f, 0.45f, 1.0f}, dim{0.62f, 0.90f, 1.0f, 0.75f}, glass{0.02f, 0.05f, 0.09f, 0.88f};
    const float lh = float(t.lineHeight());
    t.rect(l.x - 24, l.y - 130, l.bookX + l.bookW - l.x + 48, 6 * l.cell + 170, glass);
    t.rect(l.x - 24, l.y - 130, l.bookX + l.bookW - l.x + 48, 1, cyan);
    t.text(l.x, l.y - 118, "GATE CONSOLE  -  dial seven symbols", cyan);

    // The seven slots of the address being dialled.
    for (int i = 0; i < kGateLength; ++i) {
        const float sx = l.x + float(i) * 54;
        t.rect(sx, l.y - 88, 46, 64, {0.10f, 0.20f, 0.28f, 0.8f});
        if (i < int(dialled_.size())) {
            drawGlyph(dialled_[size_t(i)], sx + 9, l.y - 82, 28, amber);
            t.text(sx + 18, l.y - 46, std::string(1, gateSymbolChar(dialled_[size_t(i)])), amber);
        }
    }
    // The 36 symbols, each with the key that types it.
    for (int s = 0; s < kGateSymbols; ++s) {
        const float kx = l.x + float(s % 6) * l.cell, ky = l.y + float(s / 6) * l.cell;
        const bool hot = cursorX_ >= kx && cursorX_ < kx + l.cell - 6 && cursorY_ >= ky && cursorY_ < ky + l.cell - 6;
        t.rect(kx, ky, l.cell - 6, l.cell - 6, hot ? Rgba{0.16f, 0.36f, 0.48f, 0.95f} : Rgba{0.07f, 0.15f, 0.21f, 0.9f});
        drawGlyph(s, kx + 12, ky + 8, 30, cyan);
        t.text(kx + l.cell - 22, ky + l.cell - 6 - lh, std::string(1, gateSymbolChar(s)), dim);
    }
    // Known addresses: click one to dial it.
    t.text(l.bookX, l.bookY - 30, "Gates nearby (click to dial)", cyan);
    for (size_t i = 0; i < addressBook_.size(); ++i) {
        const float by = l.bookY + float(i) * l.bookRow * 2;
        const bool hot = cursorX_ >= l.bookX && cursorX_ < l.bookX + l.bookW && cursorY_ >= by && cursorY_ < by + l.bookRow * 2 - 6;
        t.rect(l.bookX, by, l.bookW, l.bookRow * 2 - 6, hot ? Rgba{0.16f, 0.36f, 0.48f, 0.95f} : Rgba{0.07f, 0.15f, 0.21f, 0.9f});
        t.text(l.bookX + 8, by + 4, addressBook_[i].name, dim);
        t.text(l.bookX + 8, by + 4 + lh, gateAddressText(addressBook_[i].address), amber);
        for (int k = 0; k < kGateLength; ++k) drawGlyph(addressBook_[i].address.symbol[size_t(k)], l.bookX + 110 + float(k) * 30, by + 8 + lh, 14, cyan);
    }
    GateAddress own;
    if (encodeGateAddress(system_.id.cell, own)) t.text(l.x, l.y + 6 * l.cell + 8, "This gate: " + gateAddressText(own), dim);
}

// A click while the console is open: a symbol key or an entry of the address list.
bool Game::dialUiClick() {
    const DialLayout l = dialLayout(fbW_, fbH_);
    for (int s = 0; s < kGateSymbols; ++s) {
        const float kx = l.x + float(s % 6) * l.cell, ky = l.y + float(s / 6) * l.cell;
        if (cursorX_ >= kx && cursorX_ < kx + l.cell - 6 && cursorY_ >= ky && cursorY_ < ky + l.cell - 6) {
            dialSymbol(s);
            return true;
        }
    }
    for (size_t i = 0; i < addressBook_.size(); ++i) {
        const float by = l.bookY + float(i) * l.bookRow * 2;
        if (cursorX_ >= l.bookX && cursorX_ < l.bookX + l.bookW && cursorY_ >= by && cursorY_ < by + l.bookRow * 2 - 6) {
            dialled_.clear();
            for (uint8_t symbol : addressBook_[i].address.symbol) dialSymbol(symbol);
            return true;
        }
    }
    return false;
}

void Game::drawHud() {
    TextRenderer& t = *text_;
    const Rgba white{0.86f, 0.92f, 1.0f, 1.0f}, dim{0.55f, 0.68f, 0.82f, 1.0f}, amber{1.0f, 0.85f, 0.45f, 1.0f};
    const float lh = float(t.lineHeight());

    // Labels of the bodies of the current system, nearest first; a label that would overlap one already
    // placed is skipped.
    if (inSystem_) {
        struct Box { float x, y, w, h; };
        std::vector<Box> placed;
        auto place = [&](float x, float y, const std::string& label, Rgba color) {
            Box box{x, y, float(t.textWidth(label)), lh};
            for (const Box& o : placed)
                if (box.x < o.x + o.w + 6 && o.x < box.x + box.w + 6 && box.y < o.y + o.h && o.y < box.y + box.h) return;
            placed.push_back(box);
            t.text(x, y, label, color);
        };
        std::vector<const Planet*> order;
        for (const Planet& p : system_.planets) order.push_back(&p);
        std::sort(order.begin(), order.end(), [&](const Planet* a, const Planet* b) {
            return length(a->posKm - sysKm_) < length(b->posKm - sysKm_);
        });
        float x, y;
        for (const Planet* p : order) {
            dvec3 rel = p->posKm - sysKm_;
            double dist = length(rel);
            if (!project(rel, x, y)) continue;
            double pixels = p->radiusKm / dist * fbH_ / (2.0 * std::tan(fovY() * 0.5));
            if (pixels > fbH_ * 0.2) continue;
            std::string label = (p->index < 9 ? std::to_string(p->index + 1) + ":" : std::string()) + std::string(1, char('b' + p->index)) + "  " + formatDistanceKm(dist);
            place(x - float(t.textWidth(label)) / 2, y - float(pixels) - lh - 10, label, isLandable(p->type) ? white : dim);
        }
        if (project(-sysKm_, x, y)) place(x + 14, y + 10, "0:" + system_.name, dim);
    }

    const Rgba cyan{0.45f, 0.92f, 1.0f, 0.95f}, faint{0.45f, 0.92f, 1.0f, 0.40f}, label{0.62f, 0.90f, 1.0f, 0.80f}, glass{0.02f, 0.06f, 0.10f, 0.55f};
    const float W = float(fbW_), H = float(fbH_), cx = W / 2, cy = H / 2;
    const double pixelsPerRadian = fbH_ / (2.0 * std::tan(fovY() * 0.5));
    const Basis basis = viewBasis();     // the instruments show what the camera sees

    // On foot: no flight instruments, just where one is and what can be done.
    if (onFoot_) {
        const Planet& p = system_.planets[size_t(nearPlanet_)];
        std::string where = "On foot  -  " + p.name + "  -  " + planetTypeName(p.type);
        std::string second = frame_.name + " (" + frame_.classLabel + ")";
        GateAddress own;
        if (p.gate && encodeGateAddress(system_.id.cell, own)) second += "   gate address " + gateAddressText(own);
        const float w = float(std::max(t.textWidth(where), t.textWidth(second))) + 28;
        t.rect(cx - w / 2, 10, w, 2 * lh + 12, glass);
        t.rect(cx - w / 2, 10, w, 1, faint);
        t.text(cx - float(t.textWidth(where)) / 2, 16, where, cyan);
        t.text(cx - float(t.textWidth(second)) / 2, 16 + lh, second, label);
        t.rect(cx - 1, cy - 1, 3, 3, cyan);
        const std::string prompt = footPrompt();
        const float pw = float(t.textWidth(prompt)) + 28;
        t.rect(cx - pw / 2, H - lh - 34, pw, lh + 14, glass);
        t.text(cx - float(t.textWidth(prompt)) / 2, H - lh - 27, prompt, cyan);
        if (time_ - gateMessageTime_ < 4.0) {
            const float mw = float(t.textWidth(gateMessage_));
            t.rect((W - mw) / 2 - 12, H * 0.16f - 6, mw + 24, lh + 12, {0.02f, 0.05f, 0.1f, 0.75f});
            t.text((W - mw) / 2, H * 0.16f, gateMessage_, amber);
        }
        // A marker over the parked ship.
        float x, y;
        if (shipIsHere() && project(parked_.posKm - sysKm_, x, y) && x > 0 && x < W && y > 0 && y < H) {
            const std::string tag = "ship  " + formatDistanceKm(length(parked_.posKm - sysKm_));
            t.text(x - float(t.textWidth(tag)) / 2, y - 60, tag, label);
        }
        if (dialUi_) drawDialUi();
        t.flush(fbW_, fbH_);
        return;
    }

    // Cockpit view: the canopy frame and the top of the dashboard.
    if (!chaseView_) {
        const Rgba frame{0.05f, 0.06f, 0.08f, 0.96f}, edge{0.25f, 0.55f, 0.70f, 0.6f};
        t.shape(0, H, 0, H * 0.86f, W * 0.30f, H * 0.90f, W * 0.30f, H, frame);
        t.shape(W, H, W, H * 0.86f, W * 0.70f, H * 0.90f, W * 0.70f, H, frame);
        t.shape(W * 0.30f, H, W * 0.30f, H * 0.90f, W * 0.70f, H * 0.90f, W * 0.70f, H, frame);
        t.line(0, H * 0.86f, W * 0.30f, H * 0.90f, 2, edge);
        t.line(W * 0.30f, H * 0.90f, W * 0.70f, H * 0.90f, 2, edge);
        t.line(W * 0.70f, H * 0.90f, W, H * 0.86f, 2, edge);
        t.line(W * 0.12f, H * 0.875f, W * 0.34f, 0, 14, frame);
        t.line(W * 0.88f, H * 0.875f, W * 0.66f, 0, 14, frame);
    }

    // Target marker; an arrow on the edge of the view when the target is not in sight.
    if (target_) {
        dvec3 rel = targetOffsetLy(*target_) * kLyKm;
        float x, y;
        const Rgba c{1.0f, 0.75f, 0.3f, 0.9f};
        const bool visible = project(rel, x, y) && x > 0 && x < W && y > 0 && y < H;
        if (visible) {
            t.rect(x - 14, y - 14, 8, 1, c); t.rect(x - 14, y - 14, 1, 8, c);
            t.rect(x + 6, y - 14, 8, 1, c);  t.rect(x + 13, y - 14, 1, 8, c);
            t.rect(x - 14, y + 13, 8, 1, c); t.rect(x - 14, y + 6, 1, 8, c);
            t.rect(x + 6, y + 13, 8, 1, c);  t.rect(x + 13, y + 6, 1, 8, c);
            t.text(x + 18, y - lh / 2, target_->name + "  " + formatDistanceKm(length(rel)), amber);
        } else {
            float dx = float(dot(rel, basis.right)), dy = float(-dot(rel, basis.up));
            float len = std::sqrt(dx * dx + dy * dy);
            if (len < 1e-9f) { dx = 0; dy = 1; len = 1; }
            dx /= len; dy /= len;
            const float r = std::min(W, H) * 0.40f, px = cx + dx * r, py = cy + dy * r;
            t.shape(px + dx * 16, py + dy * 16, px - dy * 9, py + dx * 9, px - dx * 4, py - dy * 4, px + dy * 9, py - dx * 9, c);
            std::string label = target_->name + "  " + formatDistanceKm(length(rel));
            t.text(px - dx * 26 - float(t.textWidth(label)) / 2, py - dy * 26 - lh / 2, label, amber);
        }
    }

    // Reticle.
    t.circle(cx, cy, 13, 1.5f, faint);
    t.line(cx - 26, cy, cx - 15, cy, 1.5f, cyan);
    t.line(cx + 15, cy, cx + 26, cy, 1.5f, cyan);
    t.line(cx, cy - 26, cx, cy - 15, 1.5f, cyan);
    t.rect(cx - 1, cy - 1, 2, 2, cyan);

    // Artificial horizon and pitch ladder, close to a planet.
    if (inSystem_ && nearPlanet_ >= 0 && altitudeKm_ < system_.planets[size_t(nearPlanet_)].radiusKm * 0.5 && !falling_) {
        const dvec3 up = normalize(sysKm_ - system_.planets[size_t(nearPlanet_)].posKm);
        const double pitch = std::asin(clampd(dot(basis.fwd, up), -1.0, 1.0));
        const double ux = dot(up, basis.right), uy = dot(up, basis.up);
        if (std::hypot(ux, uy) > 0.05) {
            const double roll = std::atan2(ux, uy);
            const float upX = float(std::sin(roll)), upY = float(-std::cos(roll));     // "up" on screen
            const float alongX = -upY, alongY = upX;
            for (int mark = -60; mark <= 60; mark += 10) {
                const float offset = float((mark * kPi / 180.0 - pitch) * pixelsPerRadian);
                if (std::fabs(offset) > H * 0.30f) continue;
                const float mx = cx + upX * offset, my = cy + upY * offset;
                const float half = mark == 0 ? 190.0f : 60.0f, gap = mark == 0 ? 44.0f : 22.0f;
                const Rgba color = mark == 0 ? cyan : faint;
                t.line(mx - alongX * half, my - alongY * half, mx - alongX * gap, my - alongY * gap, mark == 0 ? 2.0f : 1.5f, color);
                t.line(mx + alongX * gap, my + alongY * gap, mx + alongX * half, my + alongY * half, mark == 0 ? 2.0f : 1.5f, color);
                if (mark != 0) t.text(mx + alongX * (half + 8), my + alongY * (half + 8) - lh / 2, fmt("%+d", mark), faint);
            }
        }
    }

    // Vertical gauges on a logarithmic scale: speed on the left, range or altitude on the right.
    auto gauge = [&](float x, bool leftSide, const std::string& title, double value, double lo, double hi, const std::string& readout,
                     const std::vector<std::pair<double, const char*>>& ticks, bool alert) {
        const float top = H * 0.30f, bottom = H * 0.70f, height = bottom - top;
        const float dir = leftSide ? 1.0f : -1.0f;
        auto place = [&](double v) { return bottom - height * float(saturate(std::log10(std::max(v, lo) / lo) / std::log10(hi / lo))); };
        // A dark backing keeps the scale readable over a bright sky.
        t.rect(leftSide ? x - 78 : x - 150, top - lh - 16, 228, height + lh + 30, {0.02f, 0.06f, 0.10f, 0.30f});
        t.rect(x - 3, top - 4, 6, height + 8, glass);
        t.line(x, top, x, bottom, 1.5f, faint);
        for (const auto& [v, tickText] : ticks) {
            const float y = place(v);
            t.line(x, y, x + dir * 8, y, 1.5f, faint);
            const std::string text = tickText;
            t.text(leftSide ? x - 10 - float(t.textWidth(text)) : x + 10, y - lh / 2, text, label);
        }
        const float y = place(value);
        const Rgba color = alert ? amber : cyan;
        t.rect(x - 2, y, 4, bottom - y, {color.r, color.g, color.b, 0.55f});
        t.shape(x + dir * 6, y, x + dir * 18, y - 7, x + dir * 18, y + 7, x + dir * 6, y, color);
        t.text(leftSide ? x + 24 : x - 24 - float(t.textWidth(readout)), y - lh / 2, readout, color);
        t.text(x - float(t.textWidth(title)) / 2, top - lh - 10, title, cyan);
    };
    gauge(W * 0.085f, true, "SPEED", speedKmS_, 1e-3, kLightSpeedKmS, formatSpeedKmS(speedKmS_),
          {{1e-3, "1 m/s"}, {1.0, "1 km/s"}, {1e3, "1000"}, {kLightSpeedKmS, "c"}}, speedKmS_ > kLightSpeedKmS * 1.001);
    t.text(W * 0.085f - float(t.textWidth(fmt("THR x%.2f", throttle_))) / 2, H * 0.70f + 12, fmt("THR x%.2f", throttle_), label);
    {
        const bool nearGround = inSystem_ && nearPlanet_ >= 0 && altitudeKm_ < system_.planets[size_t(nearPlanet_)].radiusKm * 4.0;
        double rangeKm = nearGround ? altitudeKm_ : inSystem_ ? length(sysKm_) : nearestStar_ ? nearestStar_->distance * kLyKm : kLyKm * 1e6;
        gauge(W * 0.915f, false, nearGround ? "ALT" : "RANGE", rangeKm, 1e-3, kLyKm, formatDistanceKm(rangeKm),
              {{1e-3, "1 m"}, {1.0, "1 km"}, {1e3, "1000 km"}, {kAuKm, "1 AU"}, {kLyKm, "1 ly"}}, nearGround && altitudeKm_ < 0.05 && !landed_);
    }

    // Top: where the ship is.
    {
        std::string where;
        if (landed_) where = "LANDED ON " + system_.planets[size_t(nearPlanet_)].name;
        else if (inSystem_ && nearPlanet_ >= 0 && altitudeKm_ < system_.planets[size_t(nearPlanet_)].radiusKm * 4.0)
            where = system_.planets[size_t(nearPlanet_)].name + "  -  " + planetTypeName(system_.planets[size_t(nearPlanet_)].type);
        else if (inSystem_) where = system_.name + " system  -  " + system_.star.spectral + " " + system_.star.description;
        else if (galaxy_->distanceOutside(gal_) > 0) where = "Intergalactic space";
        else where = "Interstellar space";
        const std::string galaxyLine = frame_.name + " (" + frame_.classLabel + ")   " + fmt("%.2f  %.2f  %.2f ly", gal_.x, gal_.y, gal_.z);
        const float w = float(std::max(t.textWidth(where), t.textWidth(galaxyLine))) + 28;
        t.rect(cx - w / 2, 10, w, 2 * lh + 12, glass);
        t.rect(cx - w / 2, 10, w, 1, faint);
        t.text(cx - float(t.textWidth(where)) / 2, 16, where, cyan);
        t.text(cx - float(t.textWidth(galaxyLine)) / 2, 16 + lh, galaxyLine, label);
    }

    // Bottom: the hyperdrive and the target.
    {
        const float w = 520, h = 2 * lh + 26, x = cx - w / 2, y = H - h - 14;
        t.rect(x, y, w, h, glass);
        t.rect(x, y, w, 1, faint);
        std::string driveLine;
        double progress = -1;
        Rgba color = cyan;
        if (falling_) { driveLine = "DRIVES OFFLINE"; color = amber; }
        else if (drive_ == Drive::Charging) { driveLine = "HYPERDRIVE CHARGING  -  " + hyperLabel_; progress = driveTime_ / kChargeSeconds; color = amber; }
        else if (drive_ == Drive::Hyper) {
            driveLine = std::string(hyperForced_ ? "WORMHOLE" : "HYPERSPACE") + "  -  " + hyperLabel_;
            if (hyperGalaxy_ && !loadReady()) driveLine += "  (generating galaxy)";
            progress = driveTime_ / hyperDuration_;
            color = amber;
        } else {
            driveLine = target_ ? "HYPERDRIVE READY  -  J: jump to target" : "HYPERDRIVE READY  -  J: jump " + formatDistanceKm(freeJumpLy_ * kLyKm) + " ahead";
        }
        t.text(x + 14, y + 8, driveLine, color);
        const float barY = y + 8 + lh + 3;
        t.rect(x + 14, barY, w - 28, 4, {0.3f, 0.5f, 0.6f, 0.35f});
        if (progress >= 0) t.rect(x + 14, barY, (w - 28) * float(saturate(progress)), 4, amber);
        const std::string targetLine = target_ ? "TARGET  " + target_->name + "   " + formatDistanceKm(length(targetOffsetLy(*target_)) * kLyKm)
                                               : "NO TARGET  -  click a star, planet, nebula or galaxy";
        t.text(x + 14, barY + 9, targetLine, target_ ? amber : label);
    }

    // Top left: the game and the view.
    {
        const std::string title = fmt("WORMHOLE XTREM   seed %llu", static_cast<unsigned long long>(universe_.seed()));
        const std::string keys = std::string(chaseView_ ? "Chase view" : "Cockpit view") + " (V)   F1 controls   F2 details";
        t.rect(8, 10, float(std::max(t.textWidth(title), t.textWidth(keys))) + 14, 2 * lh + 6, {0.02f, 0.06f, 0.10f, 0.30f});
        t.text(14, 12, title, label);
        t.text(14, 12 + lh, keys, label);
    }

    // Details panel (F2).
    if (showDetails_) {
        std::vector<std::string> status;
        const double starCount = galaxy_->totalStars();
        status.push_back("Flight details");
        status.push_back("Galaxy     " + frame_.name + " (" + frame_.classLabel + "), " +
                         (starCount >= 1e9 ? fmt("%.1f billion stars", starCount / 1e9) : fmt("%.0f million stars", starCount / 1e6)));
        status.push_back(fmt("Position   %.3f  %.3f  %.3f ly", gal_.x, gal_.y, gal_.z));
        if (inSystem_) status.push_back("System     " + system_.name + ", " + formatDistanceKm(length(sysKm_)) + " from the star");
        if (nearestStar_ && !inSystem_)
            status.push_back("Nearest    " + starName(galaxy_->seed(), nearestStar_->id) + "  " + formatDistanceKm(nearestStar_->distance * kLyKm));
        status.push_back("Speed      " + formatSpeedKmS(speedKmS_) + fmt("   (throttle x%.2f)", throttle_));
        status.push_back(fmt("Loaded     %zu stars around the ship", stars_->loadedStars()));
        t.panel(12, 12 + 2 * lh + 10, status, white, fbW_, fbH_);
    }

    if (showHelp_) {
        // The keys as they are bound now, two to a line, then what the mouse does.
        std::vector<std::string> lines = {"Controls  (" + keyName(settings_.key[int(Action::Help)]) + " hides this, Esc opens the menu to change the keys)"};
        for (int i = 0; i + 1 < kActionCount; i += 2) {
            auto entry = [&](int k) { return fmt("%-27s %-11s", actionInfo(Action(k)).label, keyName(settings_.key[k]).c_str()); };
            lines.push_back(entry(i) + "  " + entry(i + 1));
        }
        lines.push_back("Right drag or arrows: steer    Left drag: look round the ship    Ctrl + wheel: camera distance");
        lines.push_back("Mouse wheel: throttle    Hover a star, planet, nebula or galaxy for details, click to target");
        lines.push_back("In a system: 0 targets its star, 1-9 its planets; the jump key then goes there");
        t.panel(cx - 380, H * 0.40f, lines, dim, fbW_, fbH_);
    }

    // Centre messages.
    std::string message;
    if (time_ - noticeTime_ < 4.0) message = notice_;
    else if (falling_) message = "CAPTURED BY THE BLACK HOLE";
    else if (drive_ == Drive::Hyper && hyperForced_) message = "WORMHOLE";
    else if (danger_) message = "DANGER - BLACK HOLE GRAVITY - FULL THRUST AWAY OR JUMP";
    else if (landed_) message = "LANDED";
    else if (giantFloor_) message = "GAS GIANT - NO SOLID SURFACE TO LAND ON";
    if (!message.empty()) {
        float w = float(t.textWidth(message));
        t.rect((W - w) / 2 - 12, H * 0.16f - 6, w + 24, lh + 12, {0.02f, 0.05f, 0.1f, 0.75f});
        t.text((W - w) / 2, H * 0.16f, message, amber);
    }

    // Info bubble under the cursor.
    if (hoverPlanet_ >= 0 && inSystem_) {
        const Planet& p = system_.planets[size_t(hoverPlanet_)];
        t.panel(float(cursorX_) + 18, float(cursorY_) + 18, planetLines(p, length(p.posKm - sysKm_)), white, fbW_, fbH_);
    } else if (hoverStar_) {
        t.panel(float(cursorX_) + 18, float(cursorY_) + 18, starLines(*hoverStar_), white, fbW_, fbH_);
    } else if (hoverNebula_) {
        t.panel(float(cursorX_) + 18, float(cursorY_) + 18, nebulaLines(stars_->nebulae()[hoverNebula_->index]), white, fbW_, fbH_);
    } else if (hoverGalaxy_) {
        t.panel(float(cursorX_) + 18, float(cursorY_) + 18, galaxyLines(*hoverGalaxy_), white, fbW_, fbH_);
    }
    t.flush(fbW_, fbH_);
}

// Where positions are saved: the file given with --save-file, or the user's data directory.
std::string Game::savePath() const { return opt_.saveFile.empty() ? defaultSavePath() : opt_.saveFile; }

// Shows a short message for a few seconds, in flight and on foot.
void Game::notify(const std::string& text) {
    notice_ = gateMessage_ = text;
    noticeTime_ = gateMessageTime_ = time_;
}

// F5: writes where the pilot is, with the seed of the universe, so that F9 or --load brings him back.
void Game::saveGame() {
    if (falling_) {
        notify("Cannot save while falling into a black hole");
        return;
    }
    SaveGame s;
    s.seed = universe_.seed();
    s.galaxy = frame_.cell;
    s.gal = gal_;
    s.rot = rot_;
    s.inSystem = inSystem_;
    if (inSystem_) {
        s.star = system_.id;
        s.sysKm = sysKm_;
    }
    s.onFoot = onFoot_;
    s.footHeading = footHeading_;
    s.footPitch = footPitch_;
    s.parked = parked_.valid;
    s.parkedGalaxy = parked_.galaxy;
    s.parkedStar = parked_.system;
    s.parkedPlanet = parked_.planet;
    s.parkedKm = parked_.posKm;
    s.parkedRot = parked_.rot;
    s.throttle = throttle_;
    s.exposure = exposureGain_;
    s.chaseView = chaseView_;
    std::string error;
    if (writeSave(savePath(), s, error)) notify(fmt("Position saved  -  seed %llu", static_cast<unsigned long long>(s.seed)));
    else notify("Not saved: " + error);
}

// F9: goes back to the saved position, rebuilding the universe of its seed and its galaxy if they
// are not the current ones. Nothing changes when the file cannot be read or names a place that does
// not exist.
void Game::loadGame() {
    SaveGame s;
    std::string error;
    if (!readSave(savePath(), s, error) || !applySave(s, error)) {
        notify("Not loaded: " + error);
        return;
    }
    notify(fmt("Position loaded  -  seed %llu", static_cast<unsigned long long>(s.seed)));
}

// Puts the pilot where a save says, in the universe of its seed. Nothing changes, and `error` says
// why, when the save names a place that does not exist.
bool Game::applySave(const SaveGame& s, std::string& error) {
    const Universe universe(s.seed);
    const std::optional<GalaxyDesc> desc = universe.galaxyAt(s.galaxy);
    if (!desc) {
        error = "the saved galaxy does not exist";
        return false;
    }
    const bool sameGalaxy = s.seed == universe_.seed() && s.galaxy == frame_.cell;
    std::shared_ptr<const Galaxy> galaxy = sameGalaxy ? galaxy_ : std::make_shared<const Galaxy>(desc->params);
    std::vector<Star> cell;
    if (s.inSystem) {
        cell = galaxy->generateCell(s.star.cell);
        if (s.star.index >= cell.size()) {
            error = "the saved star does not exist";
            return false;
        }
    }

    // Whatever was going on stops.
    tour_ = Tour::Off;
    drive_ = Drive::Normal;
    hyperGalaxy_.reset();
    hyperForced_ = false;
    falling_ = danger_ = false;
    flash_ = 0;
    if (inSystem_) leaveSystem();
    onFoot_ = false;
    target_.reset();
    hoverStar_.reset();
    hoverGalaxy_.reset();
    hoverNebula_.reset();
    nearestStar_.reset();
    if (loading_) abandoned_.push_back(std::move(loading_->future));
    loading_.reset();

    if (s.seed != universe_.seed()) {
        universe_ = universe;
        far_ = std::make_unique<FarGalaxies>(universe_, *jobs_);
    }
    if (!sameGalaxy) {
        frame_ = *desc;
        galaxy_ = galaxy;
        stars_ = std::make_unique<Starfield>(buildGalaxyData(galaxy_), *jobs_);
    }
    gal_ = s.gal;
    rot_ = lastRot_ = s.rot.normalized();
    throttle_ = clampd(s.throttle, 0.02, 50.0);
    exposureGain_ = clampd(s.exposure, 0.01, 1000.0);
    chaseView_ = s.chaseView;
    parked_ = {s.parked, s.parkedGalaxy, s.parkedStar, s.parkedPlanet, s.parkedKm, s.parkedRot.normalized()};
    if (s.inSystem) {
        const Star& star = cell[s.star.index];
        const dvec3 starPos = Galaxy::starPosition(s.star.cell, star);
        gal_ = starPos + s.sysKm / kLyKm;
        enterSystem({s.star, star, starPos, 0.0, 0.0});
        sysKm_ = s.sysKm;
        gal_ = system_.starPos + sysKm_ / kLyKm;
        referenceDistanceLy(&nearPlanet_, &altitudeKm_);
        if (s.onFoot && nearPlanet_ >= 0 && isLandable(system_.planets[size_t(nearPlanet_)].type)) {
            onFoot_ = true;
            footHeading_ = normalize(s.footHeading);
            footPitch_ = clampd(s.footPitch, -1.4, 1.4);
        }
    }
    return true;
}

// 0 to 9: in a system, takes its star (0) or one of its planets (1 for the first, b) as the target,
// so that J jumps to it without having to find it and click it.
void Game::targetBody(int number) {
    if (!inSystem_) {
        notify("No system here: click a star, then J to jump to it");
        return;
    }
    Target t;
    if (number == 0) {
        t.kind = Target::Kind::Star;
        const std::vector<Star> cell = galaxy_->generateCell(system_.id.cell);
        if (system_.id.index >= cell.size()) return;
        t.star = {system_.id, cell[system_.id.index], system_.starPos, length(sysKm_) / kLyKm, 0.0};
        t.name = system_.name;
    } else {
        if (number > int(system_.planets.size())) {
            notify(fmt("This system has %d planet%s", int(system_.planets.size()), system_.planets.size() == 1 ? "" : "s"));
            return;
        }
        t.kind = Target::Kind::Planet;
        t.planetIndex = number - 1;
        t.name = system_.planets[size_t(number - 1)].name;
    }
    target_ = t;
    synth_->trigger(Sound::Target);
    notify("Target: " + t.name + "  -  J to jump");
}

// G: takes the black hole at the centre of the galaxy as the target, wherever the ship is. It is hard
// to find by eye, in the middle of the densest crowd of stars there is.
void Game::targetGalacticCentre() {
    const StarId id{{kLevels - 1, 0, 0, 0}, 0};
    Star hole{};
    if (!galaxy_->isCentralBlackHole(id) || !stars_->find(id, hole)) {
        notify("This galaxy has no black hole at its centre");
        return;
    }
    Target t;
    t.kind = Target::Kind::Star;
    const dvec3 pos = Galaxy::starPosition(id.cell, hole);
    t.star = {id, hole, pos, length(pos - gal_), 0.0};
    t.name = starName(galaxy_->seed(), id);
    target_ = t;
    synth_->trigger(Sound::Target);
    notify("Target: the black hole at the centre of the galaxy  -  J to jump");
}

// What the star of the current system sends to the ship, 1 being the Sun seen from the Earth; 0
// between the stars, and near a black hole.
double Game::starLight() const {
    if (!inSystem_ || system_.star.cls == StarClass::BlackHole) return 0.0;
    const double au = std::max(length(sysKm_) / kAuKm, 1e-6);
    return double(system_.star.lum) / (au * au);
}

// How much of the faint sky is left to see with a sun in the view: near a star the eye closes down, and
// the other stars, the nebulae and the galaxies fade, as they do by day. Behind a planet, in its
// shadow, the eye opens again: that is the night.
double Game::eyeTarget() const {
    const double light = starLight();
    if (light <= 0) return 1.0;
    if (nearPlanet_ >= 0) {
        const Planet& p = system_.planets[size_t(nearPlanet_)];
        const dvec3 toStar = normalize(-sysKm_), toPlanet = p.posKm - sysKm_;
        const double along = dot(toPlanet, toStar);
        if (along > 0 && length(toPlanet - toStar * along) < p.radiusKm) return 1.0;
    }
    return 1.0 / (1.0 + 19.0 * std::pow(light, 0.75));
}

// The eye adapts to where it is. Where stars crowd, near the heart of a galaxy, the exposure drops so
// that the sky stays dark between them; outside a galaxy it rises, so that its whole body stays visible.
double Game::crowdDimming() const {
    constexpr double kSunNeighbourhood = 0.0037;     // stars per cubic light-year round the Sun
    return std::pow(std::max(galaxy_->density(gal_) / kSunNeighbourhood, 1.0), -0.55);
}
double Game::starExposure() const {
    const double outside = galaxy_->distanceOutside(gal_) / galaxy_->exposureScale();
    return 100.0 * exposureGain_ * (1.0 + outside * outside) * crowdDimming() * eye_;
}
// The glow of the galaxy's body: full from outside, a faint band from within, where it would
// otherwise veil the other galaxies and everything near.
double Game::glowGain() const {
    const double outside = galaxy_->distanceOutside(gal_) / galaxy_->exposureScale();
    return (0.28 + 0.72 * smoothstep(0.0, 3.0, outside)) * crowdDimming() * std::min(exposureGain_, 4.0) * eye_;
}

void Game::render() {
    const Basis basis = viewBasis();                 // the camera's axes
    const Basis shipBasis = basisFromQuat(rot_);     // the ship's own
    const double aspect = double(fbW_) / fbH_;
    const double tanHalf = std::tan(fovY() * 0.5);
    const double pixelsPerRadian = fbH_ / (2.0 * tanHalf);
    const Mat4 viewProj = viewProjection(basis, fovY(), aspect, kNearKm);

    // The eye takes about a second to close down in front of a sun, and longer to open again.
    {
        const double step = clampd(time_ - eyeTime_, 0.0, 0.25), target = eyeTarget();
        eyeTime_ = time_;
        eye_ += (target - eye_) * std::min(1.0, step * (target < eye_ ? 3.0 : 1.2));
        if (opt_.hidden && frameCount_ < 3) eye_ = target;       // a screenshot starts adapted
    }
    const double exposure = starExposure();

    glBindFramebuffer(GL_FRAMEBUFFER, hdrFbo_);
    glViewport(0, 0, fbW_, fbH_);
    glDepthMask(GL_TRUE);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    far_->draw(frame_, gal_, viewProj, pixelsPerRadian, eye_);
    stars_->draw(gal_, viewProj, exposure, pixelsPerRadian, inSystem_ ? &system_.id : nullptr, glowGain());
    nebulaRenderer_->draw(stars_->nebulae(), gal_, basis, tanHalf, aspect, pixelsPerRadian, fbW_, fbH_, 0.45 * eye_);

    // Chase view: the camera sits behind and above the ship, and never below the ground.
    dvec3 cameraOffsetKm;
    if (onFoot_) {
        // The eyes dip and sway with each step.
        const double step = std::sin(footBob_);
        cameraOffsetKm = (basis.up * (-0.030 * step * step) + basis.right * (0.012 * std::sin(footBob_ * 0.5 + 0.4))) * (footBobAmount_ / 1000.0);
    } else if (chaseView_) {
        // Behind and above the ship along the view, so a free look turns round the ship; then the lag.
        cameraOffsetKm = basis.up * (camBackKm_ * kChaseUpKm / kChaseBackKm) - basis.fwd * camBackKm_ +
                         (shipBasis.right * camSwayM_.x + shipBasis.up * camSwayM_.y - shipBasis.fwd * camSwayM_.z) / 1000.0;
        if (inSystem_ && nearPlanet_ >= 0 && altitudeKm_ < 1.0) {
            const dvec3 up = normalize(sysKm_ - system_.planets[size_t(nearPlanet_)].posKm);
            const double clearance = planets_->altitude(nearPlanet_, sysKm_ + cameraOffsetKm);
            if (clearance < 0.003) cameraOffsetKm += up * (0.003 - clearance);
            // Nor inside a building: it comes nearer to the ship when something is in the way.
            if (nearPlanet_ == sitePlanet_ && altitudeKm_ < 0.7) {
                const dvec3 from = toSiteM(sysKm_ + up * 0.006), to = toSiteM(sysKm_ + cameraOffsetKm);
                if (std::hypot(from.x, from.z) < kCityRadiusM + 200.0) {
                    const double clear = solid_.freeFraction(from, to, 1.5);
                    if (clear < 1.0) {
                        const double keep = std::max(clear - 0.04, 0.0);
                        cameraOffsetKm = up * 0.006 + (cameraOffsetKm - up * 0.006) * keep;
                    }
                }
            }
        }
    }

    shadowTex_ = 0;
    GLuint scene = hdrColor_;
    if (inSystem_) {
        FrameView view{sysKm_ + cameraOffsetKm, basis, viewProj, tanHalf, aspect, pixelsPerRadian, time_};
        planets_->draw(view);
        if (sitePlanet_ >= 0) {
            const SiteFrame f = siteFrame();
            const dvec3 origin = f.originKm - view.camKm;
            if (length(origin) < 80.0) {
                const Planet& p = system_.planets[size_t(sitePlanet_)];
                SiteView sv;
                sv.originKm = origin;
                sv.east = f.east; sv.up = f.up; sv.north = f.north;
                sv.viewProj = viewProj;
                sv.sunDir = normalize(-p.posKm);
                float rgb[3];
                temperatureToRgb(system_.star.temp, rgb);
                for (int i = 0; i < 3; ++i) sv.sunColor[i] = 0.6f + 0.4f * rgb[i];
                // The colour of the air lights the shadows; none without an atmosphere.
                const float air[3] = {p.type == PlanetType::Desert ? 0.85f : 0.35f, p.type == PlanetType::Desert ? 0.62f : 0.55f,
                                      p.type == PlanetType::Desert ? 0.45f : 1.0f};
                const double day = smoothstep(-0.15, 0.25, dot(f.up, sv.sunDir));
                for (int i = 0; i < 3; ++i) sv.skyColor[i] = p.atmosphere ? float(air[i] * (0.08 + 0.92 * day)) : 0.03f;
                sv.time = time_;
                // The surface is there a quarter of a second after the last lock; it fades as it tears up.
                sv.gateOpen = gateClosing_ ? gateOpen_ : (gate_ == GateState::Open ? saturate(gateAge_ / 0.25) : 0.0);
                sv.gateClosing = gateClosing_ ? 1.0 - gateOpen_ : 0.0;
                sv.gateAge = gateAge_;
                sv.rippleAge = rippleAge_;
                sv.rippleAt[0] = rippleAt_[0];
                sv.rippleAt[1] = rippleAt_[1];
                sv.bandTurn = bandTurn_;
                for (int i = 0; i < kGateLength; ++i) sv.lockMove[i] = lockMove_[size_t(i)];
                // Keys stay down from the moment they are pressed until the gate closes.
                const std::vector<uint8_t>& pressed = gate_ == GateState::Idle ? dialled_ : shownAddress_;
                for (int i = 0; i < kGateLength; ++i) sv.keys[i] = i < int(pressed.size()) ? int(pressed[size_t(i)]) : -1;
                sv.dome = gate_ == GateState::Open ? 1.0 : gate_ == GateState::Dialling ? 0.5 : 0.05 * double(dialled_.size());
                sv.locks = locks_;
                sv.planetRadiusM = (p.radiusKm + planets_->terrain(sitePlanet_)->siteHeightKm()) * 1000.0;
                sv.dial = gate_ == GateState::Dialling ? 1.0 : 0.0;
                sv.lockFlash = lockFlash_;
                // The signs of the address light up one after the other, each with its lamp.
                for (int i = 0; i < kGateLength; ++i) sv.dialled[i] = i < locks_ && i < int(shownAddress_.size()) ? int(shownAddress_[size_t(i)]) : -1;
                const float lawn[3][3] = {{0.16f, 0.30f, 0.10f}, {0.50f, 0.39f, 0.26f}, {0.72f, 0.76f, 0.80f}};
                const int ground = p.type == PlanetType::Desert ? 1 : (p.type == PlanetType::Ice ? 2 : 0);
                for (int i = 0; i < 3; ++i) sv.lawn[i] = lawn[ground][i];
                // The ship's shadow: under the parked ship, or under the one in flight when it is low.
                if (onFoot_ ? shipIsHere() : nearPlanet_ == sitePlanet_) {
                    const dvec3 at = onFoot_ ? parked_.posKm : sysKm_;
                    const Basis hull = basisFromQuat(onFoot_ ? parked_.rot : rot_);
                    sv.shipM = toSiteM(at);
                    sv.shipDir = {dot(hull.fwd, f.east), 0.0, dot(hull.fwd, f.north)};
                    sv.shipShadow = day * (1.0 - smoothstep(4.0, 60.0, sv.shipM.y));
                }
                sv.cameraM = toSiteM(view.camKm);
                sv.portrait = portrait_;
                siteRenderer_->draw(sv);
                // Kept for the ship, on which the same towers throw their shadows.
                shadowSite_ = sv;
                shadowTex_ = siteRenderer_->cityHeightTex();
            }
        }
        // A black hole large enough on screen is drawn by bending the picture; otherwise, like any
        // star seen from far, as a point of light.
        const bool hole = system_.star.cls == StarClass::BlackHole;
        if (hole && blackHoleRadiusKm() / length(sysKm_) * pixelsPerRadian > 0.25) {
            glBindFramebuffer(GL_FRAMEBUFFER, lensFbo_);
            blackHole_->apply(hdrColor_, {sysKm_ / blackHoleRadiusKm(), basis, tanHalf, aspect, blackHoleDiskNormal(), time_, falling_ ? flash_ : 0.0});
            scene = lensColor_;
        } else {
            stars_->drawGlare(-(sysKm_ + cameraOffsetKm), system_.star.temp, starLight(), viewProj, aspect);
        }
    }

    glBindFramebuffer(GL_FRAMEBUFFER, ldrFbo_);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glUseProgram(tonemapProgram_);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, scene);
    setInt(tonemapProgram_, "uHdr", 0);
    setFloat(tonemapProgram_, "uFlash", falling_ ? 0.0 : flash_);
    // The passage between normal space and hyperspace. While the drive charges, a window on the tunnel
    // opens ahead; the ship then lunges into it, and the window sweeps over the whole view. At the end
    // of the tunnel a window on normal space opens in the same way, and its glare fades once through.
    int portalMode = 0;
    double portal = 0.0, stretch = 0.0, burst = 0.0;
    if (drive_ == Drive::Charging) {
        const double u = driveTime_ / kChargeSeconds;
        portalMode = 1;
        portal = kWindowOpen * u * u * (3.0 - 2.0 * u);
        stretch = 0.15 * u;
    } else if (drive_ == Drive::Hyper) {
        const double left = hyperDuration_ - driveTime_;
        portalMode = 1;
        portal = 3.0;
        if (driveTime_ < kEnterSeconds) {
            const double e = driveTime_ / kEnterSeconds;
            portal = kWindowOpen * std::pow(3.0 / kWindowOpen, e);
            stretch = 0.15 + 0.85 * e;
            burst = 0.75 * std::exp(-std::pow((e - 0.80) / 0.22, 2.0));
        } else if (left < kExitSeconds) {
            const double e = 1.0 - left / kExitSeconds;
            portalMode = 2;
            portal = 0.012 * std::pow(3.0 / 0.012, e);
            stretch = 1.0 - 0.6 * e;
            burst = 0.55 * std::exp(-std::pow((e - 0.85) / 0.20, 2.0));
        }
    }
    if (drive_ != Drive::Hyper && lastDrive_ == Drive::Hyper) hyperExitTime_ = time_;
    lastDrive_ = drive_;
    if (drive_ == Drive::Normal) {
        const double since = time_ - hyperExitTime_;
        burst = 0.45 * std::exp(-since * 3.5);
        stretch = 0.4 * std::exp(-since * 3.0);
    }
    // Between two gates the same tunnel is crossed in a rush: a window opens on it as the traveller
    // steps into the surface, and another on the far world at the end.
    const double transit = gateTransit_ > 0 ? 1.0 - gateTransit_ / kTransitSeconds : 0.0;
    if (gateTransit_ > 0) {
        portalMode = 1;
        portal = 3.0;
        if (transit < 0.2) portal = 0.10 * std::pow(3.0 / 0.10, transit / 0.2);
        else if (transit > 0.75) {
            portalMode = 2;
            portal = 0.012 * std::pow(3.0 / 0.012, (transit - 0.75) / 0.25);
        }
        burst = std::max(burst, 0.5 * std::exp(-std::pow((transit - 0.95) / 0.10, 2.0)));
    }
    setFloat(tonemapProgram_, "uGate", gateTransit_ > 0 ? 1.0 : 0.0);
    setFloat(tonemapProgram_, "uRush", transit * kTransitSeconds * 7.0);
    setInt(tonemapProgram_, "uPortalMode", portalMode);
    setFloat(tonemapProgram_, "uPortal", portal);
    setFloat(tonemapProgram_, "uStretch", stretch);
    setFloat(tonemapProgram_, "uBurst", burst);
    setFloat(tonemapProgram_, "uTime", time_);
    setFloat(tonemapProgram_, "uAspect", aspect);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_3D, noise_);
    setInt(tonemapProgram_, "uNoise", 1);
    glActiveTexture(GL_TEXTURE0);
    glBindVertexArray(emptyVao_);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    const bool parkedInSight = onFoot_ && shipIsHere();
    if ((chaseView_ && !falling_ && !onFoot_) || parkedInSight) {
        ShipView ship;
        ship.cityHeightTex = shadowTex_;
        ship.siteOriginKm = shadowSite_.originKm;
        ship.siteEast = shadowSite_.east;
        ship.siteUp = shadowSite_.up;
        ship.siteNorth = shadowSite_.north;
        ship.positionKm = parkedInSight ? parked_.posKm - sysKm_ - cameraOffsetKm : -cameraOffsetKm;
        ship.ship = parkedInSight ? basisFromQuat(parked_.rot) : shipBasis;
        ship.viewProj = viewProj;
        // Lit by the star of the system; between the stars, by the glow of the galaxy's centre.
        float rgb[3] = {1.0f, 0.93f, 0.85f};
        if (inSystem_) temperatureToRgb(system_.star.temp, rgb);
        const double light = inSystem_ ? 1.0 : 0.45;
        for (int i = 0; i < 3; ++i) ship.sunColor[i] = float(light * (0.5 + 0.5 * rgb[i]));
        ship.sunDir = inSystem_ ? normalize(-sysKm_) : normalize(length(gal_) > 1.0 ? -gal_ : dvec3(0.3, 1.0, 0.2));
        ship.thrust = parkedInSight ? 0.0 : thrust_;
        ship.hyperspace = !parkedInSight && drive_ == Drive::Hyper;
        ship.gear = parkedInSight ? 1.0 : (inSystem_ && nearPlanet_ >= 0 ? 1.0 - smoothstep(0.02, 0.08, altitudeKm_) : 0.0);
        ship.ramp = parkedInSight ? rampDown_ : 0.0;
        ship.time = time_;
        ship.heat = parkedInSight ? 0.0 : shipHeat_;
        ship.velDir = shipVelDir_;
        // What the hull mirrors: near a world with air, its sky above and its ground below; elsewhere
        // the dim glow of space, a little brighter towards the lit side of a nearby world.
        if (inSystem_ && nearPlanet_ >= 0) {
            const Planet& world = system_.planets[size_t(nearPlanet_)];
            const dvec3 at = parkedInSight ? parked_.posKm : sysKm_;
            const dvec3 up = normalize(at - world.posKm);
            const double day = smoothstep(-0.15, 0.25, dot(up, normalize(-world.posKm)));
            const double air = world.atmosphere ? std::exp(-std::max(altitudeKm_, 0.0) / 30.0) : 0.0;
            const double close = std::exp(-std::max(altitudeKm_, 0.0) / (2.0 * world.radiusKm));
            const bool dusty = world.type == PlanetType::Desert || world.type == PlanetType::Lava;
            const float sky[3] = {dusty ? 0.85f : 0.35f, dusty ? 0.62f : 0.55f, dusty ? 0.45f : 1.0f};
            ship.skyUp = up;
            for (int i = 0; i < 3; ++i) {
                ship.skyAbove[i] = float(0.02 + 0.42 * (0.45 * 0.6 + 0.55 * sky[i]) * day * air);
                ship.skyBelow[i] = float(0.02 + (0.16 * air + 0.10 * (1.0 - air)) * day * close * ship.sunColor[i]);
            }
        }
        if (!parkedInSight) {
            // The hull leans into its turns and noses up or down a little ahead of the camera.
            const Quat lean = Quat::axisAngle(shipBasis.fwd, leanRoll_) * Quat::axisAngle(shipBasis.right, leanPitch_);
            ship.ship = {lean.rotate(shipBasis.right), lean.rotate(shipBasis.up), lean.rotate(shipBasis.fwd)};
        }
        ship_->draw(ship);
    }
    // What the ship's motion throws up: exhaust, shimmer, dust, plasma. Also for a ship flying in by itself.
    const bool shipFlyingIn = parkedInSight && shipArriving_ > 0;
    if ((!onFoot_ && !falling_) || shipFlyingIn) {
        EffectsView ev;
        ev.viewProj = viewProj;
        ev.camera = basis;
        ev.shipKm = shipFlyingIn ? parked_.posKm - sysKm_ - cameraOffsetKm : -cameraOffsetKm;
        ev.ship = shipFlyingIn ? basisFromQuat(parked_.rot) : shipBasis;
        for (int i = 0; i < 3; ++i) ev.nozzleM[i] = kNozzlesM[i];
        ev.thrust = shipFlyingIn ? 0.75 * smoothstep(0.0, 0.6, shipArriving_) : thrust_;
        ev.hyperspace = !shipFlyingIn && drive_ == Drive::Hyper;
        ev.heat = shipFlyingIn ? 0.0 : shipHeat_;
        ev.velDir = shipVelDir_;
        ev.time = time_;
        ev.pictureFbo = ldrFbo_;
        ev.width = fbW_;
        ev.height = fbH_;
        if (inSystem_ && nearPlanet_ >= 0) {
            const Planet& p = system_.planets[size_t(nearPlanet_)];
            const dvec3 shipAt = shipFlyingIn ? parked_.posKm : sysKm_;
            const double altM = (shipFlyingIn ? planets_->altitude(nearPlanet_, shipAt) : altitudeKm_) * 1000.0;
            ev.up = normalize(shipAt - p.posKm);
            ev.air = p.atmosphere ? std::exp(-std::max(altM, 0.0) / 12000.0) : 0.0;
            if (isLandable(p.type) && altM < 60.0) {
                // The engines blow the ground about when they work close to it, and a little while the ship sinks.
                const double push = std::max(ev.thrust, shipFlyingIn ? 0.0 : 0.6 * saturate(sinkMS_ / 6.0));
                ev.dust = (1.0 - smoothstep(8.0, 60.0, altM)) * push;
                ev.groundKm = ev.shipKm - ev.up * (altM / 1000.0);
                static const float dust[8][3] = {{0.20f, 0.14f, 0.12f}, {0.50f, 0.48f, 0.46f}, {0.72f, 0.58f, 0.40f}, {0.60f, 0.56f, 0.50f},
                                                 {0.80f, 0.84f, 0.86f}, {0.88f, 0.90f, 0.92f}, {0.5f, 0.5f, 0.5f}, {0.5f, 0.5f, 0.5f}};
                const double day = 0.08 + 0.92 * smoothstep(-0.10, 0.25, dot(ev.up, normalize(-p.posKm)));
                for (int i = 0; i < 3; ++i) ev.dustColor[i] = float(std::min(1.0, dust[int(p.type) % 8][i] * 1.2) * day);
            }
        }
        effects_->draw(ev);
    }
    drawHud();
    if (menu_ != Menu::Closed) drawMenu();

    glBindFramebuffer(GL_READ_FRAMEBUFFER, ldrFbo_);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    glBlitFramebuffer(0, 0, fbW_, fbH_, 0, 0, fbW_, fbH_, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

void Game::saveScreenshot(const std::string& path) const {
    std::vector<unsigned char> pixels(size_t(fbW_) * size_t(fbH_) * 3);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, ldrFbo_);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, fbW_, fbH_, GL_RGB, GL_UNSIGNED_BYTE, pixels.data());
    glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
    std::ofstream out(path, std::ios::binary);
    if (!out) throw std::runtime_error("cannot write screenshot to '" + path + "'");
    out << "P6\n" << fbW_ << " " << fbH_ << "\n255\n";
    for (int y = fbH_ - 1; y >= 0; --y) out.write(reinterpret_cast<const char*>(&pixels[size_t(y) * size_t(fbW_) * 3]), fbW_ * 3);
}

void Game::saveRecordedSound() const {
    const std::string path = opt_.record + "/sound.wav";
    std::ofstream out(path, std::ios::binary);
    if (!out) throw std::runtime_error("cannot write the soundtrack to '" + path + "'");
    const uint32_t dataBytes = uint32_t(recordedSound_.size() * sizeof(int16_t)), rate = uint32_t(synth_->sampleRate());
    auto put32 = [&](uint32_t v) { out.write(reinterpret_cast<const char*>(&v), 4); };
    auto put16 = [&](uint16_t v) { out.write(reinterpret_cast<const char*>(&v), 2); };
    out.write("RIFF", 4); put32(36 + dataBytes); out.write("WAVEfmt ", 8);
    put32(16); put16(1); put16(2); put32(rate); put32(rate * 4); put16(4); put16(16);
    out.write("data", 4); put32(dataBytes);
    out.write(reinterpret_cast<const char*>(recordedSound_.data()), dataBytes);
}

int Game::run() {
    auto last = std::chrono::steady_clock::now();
    const auto start = last;
    int settled = 0;
    while (!glfwWindowShouldClose(window_)) {
        glfwPollEvents();
        int w, h;
        glfwGetFramebufferSize(window_, &w, &h);
        if (w <= 0 || h <= 0) continue;
        if (w != fbW_ || h != fbH_) {
            fbW_ = w;
            fbH_ = h;
            createTargets(w, h);
        }
        auto now = std::chrono::steady_clock::now();
        double dt = std::min(std::chrono::duration<double>(now - last).count(), 0.1);
        last = now;
        if (!opt_.record.empty()) dt = 1.0 / kRecordFps;   // a recording advances by its own clock

        if (menu_ != Menu::Closed) {
            menuPointer();      // the game stands still behind the menu
        } else {
            handleInput(dt);
            updateShip(dt);
        }
        stars_->update(gal_);
        far_->update(frame_, gal_);
        updateHover();
        updateAudio();
        render();
        glfwSwapBuffers(window_);
        ++frameCount_;

        if (!opt_.record.empty()) {
            // Let everything in view finish loading before the frame is saved, so the film shows the
            // game as it looks on a machine that keeps up.
            for (int wait = 0; wait < 2000; ++wait) {
                if (stars_->idle() && planets_->idle() && far_->idle() && jobs_->pending() == 0) break;
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
                stars_->update(gal_);
                far_->update(frame_, gal_);
                render();
            }
            saveScreenshot(fmt("%s/frame_%05llu.ppm", opt_.record.c_str(), static_cast<unsigned long long>(frameCount_)));
            // The sound of this frame, so the film has its soundtrack.
            const int frames = int(synth_->sampleRate() / kRecordFps);
            std::vector<float> mix(size_t(frames) * 2);
            synth_->render(mix.data(), frames);
            for (float sample : mix) recordedSound_.push_back(int16_t(sample * 32000.0f));
            const bool tourOver = tour_ == Tour::Done && tourTime_ > 3.0;
            if (tourOver || double(frameCount_) / kRecordFps >= opt_.recordSeconds) {
                saveRecordedSound();
                std::printf("%llu frames and sound.wav written to %s\n", static_cast<unsigned long long>(frameCount_), opt_.record.c_str());
                return 0;
            }
        }

        if (!opt_.screenshot.empty()) {
            // Wait until nothing is loading any more, then a few frames for the picture to settle.
            const bool idle = stars_->idle() && planets_->idle() && far_->idle() && !loading_ && jobs_->pending() == 0;
            settled = idle ? settled + 1 : 0;
            double elapsed = std::chrono::duration<double>(now - start).count();
            const bool due = opt_.screenshotAt > 0 ? elapsed >= opt_.screenshotAt : (settled > 12 && drive_ == Drive::Normal && !falling_);
            if (due || elapsed > 60.0) {
                saveScreenshot(opt_.screenshot);
                std::printf("screenshot written to %s after %.1f s (%llu frames)\n", opt_.screenshot.c_str(), elapsed,
                            static_cast<unsigned long long>(frameCount_));
                return 0;
            }
        }
    }
    return 0;
}

}  // namespace

int runGame(const Options& options) {
    Game game(options);
    return game.run();
}

}  // namespace wx
