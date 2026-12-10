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
// Black holes, in Schwarzschild radii: gravity pulls inside the danger radius of the hole (twice its
// innermost stable orbit, or further out where its tides would tear the ship: see BlackHoleModel), and
// inside the innermost stable orbit neither the engines nor the hyperdrive can pull the ship out.
constexpr double kCaptureRadius = kIscoRs;
constexpr double kFallSeconds = 5.0;
// A screenshot taken once loaded while the ship falls (the capture scene) waits this far into the fall:
// a quarter of the way down, the shadow fills the view inside the ring of the disc, long before the
// white of the wormhole.
constexpr double kFallShotSeconds = 0.25 * kFallSeconds;
constexpr double kRecordFps = 30.0;
// Chase camera: behind and above the ship, in km.
constexpr double kChaseBackKm = 0.058, kChaseUpKm = 0.018;
// How near and how far Ctrl + wheel brings the chase camera, as multiples of its usual distance.
constexpr double kChaseNearFactor = 0.45, kChaseFarFactor = 2.6;
constexpr double kLeaveSeconds = 4.0;                           // the walk away from the hull after leaving the ship
constexpr double kHatchRightM = 10.0, kLeaveOutM = 15.0;        // where that walk starts (just clear of the hull) and ends, to the right of the ship's axis
constexpr double kArriveSeconds = 8.0;                          // the flight of a ship that was called
// Where the engines end, in the ship's frame (x right, y up, bow towards -z): the exhaust starts there.
const dvec3 kNozzlesM[3] = {{-kMainNozzleX, kMainNozzleY, kMainNozzleZ}, {kMainNozzleX, kMainNozzleY, kMainNozzleZ}, {0.0, kMainNozzleY, kMainNozzleZ}};
constexpr double kDescentSeconds = 24.0;
// On foot.
constexpr double kEyeM = 1.7, kWalkMS = 5.0, kRunMS = 11.0;
constexpr double kBoardRangeM = 16.0, kConsoleRangeM = 4.5;
// Gate: seconds between two lock lamps, and how long an opened gate stays open.
constexpr double kGateOpenSeconds = 38.0;
// A lock: the band turns for 1.1 to 2.0 s according to the way to go, then the jaws take 0.8 s to
// close.
constexpr double kClampSeconds = 0.8;
// Crossing a gate takes from 3 s in its tunnel, to a neighbouring cell, to 13 s across the galaxy;
// the far side is reached half-way. The light of the surface fades in the first seconds, and the
// window on the far world opens in the last ones.
constexpr double kTransitMinSeconds = 3.0, kTransitSpanSeconds = 10.0, kTransitMaxSeconds = 15.0;
constexpr double kTransitEnterSeconds = 0.55, kTransitExitSeconds = 1.1;
// How long "You have arrived" stays at the bottom once out of the gate.
constexpr double kArrivedNoticeSeconds = 4.0;

const char* kBlitVs = R"(#version 450 core
out vec2 vUv;
void main() {
    vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));
    vUv = p;
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
})";
// Copies a picture as it is, into every sample of a multisampled target.
const char* kCopyFs = R"(#version 450 core
uniform sampler2D uSrc;
out vec4 oCol;
void main() { oCol = texelFetch(uSrc, ivec2(gl_FragCoord.xy), 0); })";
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
uniform vec2 uBend;        // where its far end has swung to, away from the suns met
uniform int uPathCount;    // the real stars of the way now in sight
uniform vec4 uPathAt[32];  // each: where it is round the tunnel (xy), its size (z), its brightness (w)
uniform vec3 uPathTint[32];
uniform vec4 uBand;        // the galactic plane seen from the tunnel: its normal across the view (xy) and along it (z), and how far below or above the way lies the disk (w)
uniform float uCrowd;      // 0..1, how few stars there are round the way .. how many
uniform sampler2D uHeld;   // the last picture before stepping into a gate's surface
uniform float uHold;       // 0..1, how much of it is still seen
uniform float uHeldZoom;   // how far it has been run into
uniform float uTime, uAspect;
uniform sampler2D uBloom;  // the glow of bright lights
uniform float uBloomGain;
uniform float uFilm;       // 0 in space .. 1 near the ground of a world: how much of the filmic curve is used
uniform float uFilmExposure;
uniform float uDither;     // 1: break the smooth gradients (a black hole's disc) into noise finer than a step of 8 bits
out vec4 oCol;
float hash21(vec2 p) { return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453); }
// The stars seen through the walls of a gate's tunnel: they come out of the far end and stream past,
// in three layers at different speeds. `angle` and `depth` are polar coordinates round the tunnel;
// a star keeps its place in `q` while `flow` grows, so its depth falls and it comes towards the
// traveller, like the clouds of the walls. `crowd` is how many there are, from the real density of
// stars round the way.
vec3 passingStars(float angle, float depth, float flow, float crowd) {
    float keep = 0.88 - 0.36 * crowd;   // a cell holds a star when its hash is above this
    vec3 sum = vec3(0.0);
    for (int layer = 0; layer < 3; ++layer) {
        float n = 26.0 + 18.0 * float(layer);
        vec2 q = vec2(angle / 6.2831853 * n, log(depth + 1.0) * (5.0 + 2.0 * float(layer)) + flow * (0.9 + 0.5 * float(layer)));
        vec2 cell = floor(q), f = fract(q) - 0.5;
        float h = hash21(cell + float(layer) * 17.0);
        if (h > keep) {
            vec2 at = vec2(hash21(cell + 3.1) - 0.5, hash21(cell + 7.7) - 0.5) * 0.6;
            vec2 off = f - at;
            // Drawn out along the flight, and faded out before the edge of its cell so it is not cut.
            float streak = exp(-(off.x * off.x * 240.0 + off.y * off.y * 16.0)) * (1.0 - smoothstep(0.30, 0.5, abs(f.y))) * (1.0 - smoothstep(0.35, 0.5, abs(f.x)));
            vec3 tint = mix(vec3(1.0, 0.82, 0.62), vec3(0.70, 0.85, 1.0), hash21(cell + 11.0));
            sum += tint * streak * (h - keep) / (1.0 - keep) * 1.8;
        }
    }
    return sum;
}
// The filmic curve near the ground: Stephen Hill's fit of the ACES transforms, shadows darker and
// highlights rolling off, then a touch more saturation. Space keeps its plain exponential curve.
vec3 filmic(vec3 c) {
    const mat3 toAces = mat3(0.59719, 0.07600, 0.02840, 0.35458, 0.90834, 0.13383, 0.04823, 0.01566, 0.83777);
    const mat3 fromAces = mat3(1.60475, -0.10208, -0.00327, -0.53108, 1.10813, -0.07276, -0.07367, -0.00605, 1.07602);
    vec3 v = toAces * (c * uFilmExposure);
    v = (v * (v + 0.0245786) - 0.000090537) / (v * (0.983729 * v + 0.4329510) + 0.238081);
    v = clamp(fromAces * v, 0.0, 1.0);
    float grey = dot(v, vec3(0.2126, 0.7152, 0.0722));
    return clamp(mix(vec3(grey), v, 1.08), 0.0, 1.0);
}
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
    if (uBloomGain > 0.0) c += texture(uBloom, vUv).rgb * uBloomGain;
    // A stray NaN from the scene would stay black even under the tunnel, where mixing cannot hide it.
    if (any(isnan(c)) || any(isinf(c))) c = vec3(0.0);
    c = uFilm > 0.0 ? mix(1.0 - exp(-c * 1.15), filmic(c), uFilm) : 1.0 - exp(-c * 1.15);
    if (uPortalMode != 0) {
        // Hyperspace is a tunnel of blue cloud that the ship flies along: its walls come out of the
        // bright mouth far ahead, grow and sweep past the ship, twisting slowly.
        // A gate's tunnel winds between the stars: its far end swings away from each sun met on the
        // way as it nears, the more so the deeper, so that the way ahead bends round it.
        vec2 dw = d - uGate * uBend * (1.0 - smoothstep(0.0, 0.9, r));
        float rw = length(dw) + 1e-4;
        float angle = atan(dw.y, dw.x);
        float depth = 0.30 / rw;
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
        tunnel *= 0.30 + 0.95 * smoothstep(0.0, 0.55, rw);          // the walls nearest the ship are brightest
        tunnel += vec3(0.75, 0.90, 1.0) * exp(-rw * rw * 55.0) * 1.3;  // the mouth of the tunnel
        if (uGate > 0.5) {
            // Its walls are hardly more than a veil: through them space rushes past, the galaxy's band
            // of light across the sky where its plane truly lies, its stars streaming by, and the real
            // suns that lie near the way, each going by on its own side, on the outside of the bend.
            vec3 space = vec3(0.001, 0.002, 0.006) + vec3(0.008, 0.006, 0.016) * texture(uNoise, vec3(dw * 0.7, uRush * 0.01)).r;
            float off = (dot(dw, uBand.xy) + uBand.z) * inversesqrt(1.0 + dot(dw, dw)) + uBand.w;   // the sine of the height above the plane
            float dust = texture(uNoise, vec3(angle * 0.6, log(depth + 1.0) * 1.3 + flow * 0.35, 0.3)).r;
            space += vec3(0.090, 0.075, 0.056) * exp(-off * off * 20.0) * (0.25 + 1.1 * smoothstep(0.40, 0.70, dust)) * smoothstep(0.0, 0.25, rw);
            space += passingStars(angle, depth, flow, uCrowd) * 1.5;
            for (int k = 0; k < uPathCount; ++k) {
                vec4 at = uPathAt[k];
                float dist = length(dw - at.xy);
                space += uPathTint[k] * at.w * (exp(-dist * dist / (at.z * at.z)) * 2.5 + exp(-dist / (at.z * 4.0)) * 0.35);
            }
            float veil = 0.01 + 0.10 * billow * billow + 0.12 * filaments;   // how little cloud hides space
            tunnel = mix(space, tunnel, clamp(veil, 0.0, 1.0));
            tunnel += vec3(0.75, 0.90, 1.0) * exp(-rw * rw * 55.0) * 1.1;   // the far end still shines through
        }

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
    if (uHold > 0.0) {
        // Stepping into the surface: the picture of it that filled the view rushes past and melts
        // into the glare, which then thins on the tunnel.
        vec3 held = texture(uHeld, 0.5 + (vUv - 0.5) / uHeldZoom).rgb;
        c = mix(c, pow(held, vec3(2.2)), uHold);   // back from the gamma of the kept picture
    }
    c = mix(c, vec3(0.80, 0.92, 1.0), uBurst);
    c = mix(c, vec3(1.0), uFlash);
    oCol = vec4(pow(c, vec3(1.0 / 2.2)) + (hash21(gl_FragCoord.xy) - 0.5) * (uDither / 255.0), 1.0);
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

std::string planetShortLabel(const std::string& sysName, const Planet& p) {
    const std::string prefix = sysName + " ";
    if (p.name.size() > prefix.size() && p.name.compare(0, prefix.size(), prefix) == 0) {
        return p.name.substr(prefix.size());
    }
    return p.name;
}

const char* builtMaterialName(uint8_t m) {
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

Game::Game(const Options& options) : opt_(options), universe_(options.seed) {
    // A plain start opens the title menu with nothing loaded; anything asked on the command line
    // (a scene, a position, a save, a recording...) goes straight into the world as before.
    const bool asked = !opt_.scene.empty() || opt_.load || opt_.hasPosition || opt_.hasGalaxy || opt_.hasJump || opt_.hasJumpGalaxy ||
                       !opt_.record.empty() || !opt_.serverHost.empty() ||
                       (!opt_.menu.empty() && opt_.menu != "title" && opt_.menu.rfind("tutorial", 0) != 0);
    if (!asked) {
        // While the window opens and the player is on the title menu, the galaxy Play starts in is
        // made on other threads.
        const GalaxyDesc home = universe_.home();
        homeGalaxy_ = HomeGalaxy{universe_.seed(), home.cell, std::async(std::launch::async, [params = home.params] {
                                     return buildGalaxyData(std::make_shared<const Galaxy>(params));
                                 })};
    }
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
    glfwSetCursorPosCallback(window_, onCursorPos);
    glfwSetWindowSizeCallback(window_, onWindowSize);
    glfwSetFramebufferSizeCallback(window_, onFramebufferSize);
    glfwSetWindowPosCallback(window_, onWindowPos);
    glfwSetWindowIconifyCallback(window_, onIconify);
    glfwGetWindowSize(window_, &winW_, &winH_);
    glfwGetCursorPos(window_, &winCursorX_, &winCursorY_);

    // Reversed depth (1 at the near plane, 0 at infinity) keeps precision from one metre to light-years.
    glClipControl(GL_LOWER_LEFT, GL_ZERO_TO_ONE);
    glClearDepth(0.0);
    glDepthFunc(GL_GREATER);

    tonemapProgram_ = makeProgram("tonemap", kBlitVs, kTonemapFs);
    copyProgram_ = makeProgram("copy", kBlitVs, kCopyFs);
    noise_ = makeNoiseTexture3D();
    glGenVertexArrays(1, &emptyVao_);
    glfwGetFramebufferSize(window_, &fbW_, &fbH_);
    newFbW_ = fbW_;
    newFbH_ = fbH_;
    createTargets(fbW_, fbH_);
    sunShadows_ = std::make_unique<SunShadowMaps>(2048);
    occlusion_ = std::make_unique<AmbientOcclusion>();
    bloom_ = std::make_unique<Bloom>();

    jobs_ = std::make_unique<JobSystem>(std::max(2u, std::thread::hardware_concurrency() - 1));
    text_ = std::make_unique<TextRenderer>();
    ui_ = std::make_unique<ui::Canvas>(*text_);
    synth_ = std::make_unique<Synth>(opt_.seed);
    if (!opt_.hidden && !opt_.mute) audio_ = std::make_unique<AudioOutput>(*synth_);
    // The player's settings; scripted runs keep the defaults unless a file is named.
    settingsPath_ = !opt_.settingsFile.empty() ? opt_.settingsFile : (opt_.hidden ? std::string() : defaultSettingsPath());
    if (!settingsPath_.empty()) {
        std::string error;
        readSettings(settingsPath_, settings_, error);
        if (wantedSamples() != samples_) createTargets(fbW_, fbH_);
    }
    bookmarksPath_ = !opt_.bookmarksFile.empty() ? opt_.bookmarksFile : (opt_.hidden ? std::string() : defaultBookmarksPath());
    if (!bookmarksPath_.empty()) {
        std::string error;
        readBookmarks(bookmarksPath_, bookmarks_, error);
    }
    knownPath_ = !opt_.knownFile.empty() ? opt_.knownFile : (opt_.hidden ? std::string() : defaultKnownPath());
    if (!knownPath_.empty()) {
        std::string error;
        readKnownPlaces(knownPath_, known_, error);
    }
    if (!opt_.serverHost.empty()) {
        // --server and --name fill the Multiplayer page; the connection is made once in the world.
        settings_.server = opt_.serverHost + (opt_.serverPort != 7777 ? fmt(":%u", unsigned(opt_.serverPort)) : std::string());
        if (opt_.playerName != "Pilot" || settings_.playerName.empty()) settings_.playerName = opt_.playerName;
    }
    if (asked) startWorld();
    else openMenu(Menu::Main);
    if (opt_.menu == "main") openMenu(Menu::Main);
    else if (opt_.menu == "audio") openMenu(Menu::Audio);
    else if (opt_.menu == "keys") openMenu(Menu::Keys);
    else if (opt_.menu == "galaxy") openMenu(Menu::NewGalaxy);
    else if (opt_.menu == "multiplayer") openMenu(Menu::Multiplayer);
    else if (opt_.menu == "bookmarks") openMenu(Menu::Bookmarks);
    else if (opt_.menu == "hud-bookmarks") setBookmarkPanel(true);
    else if (opt_.menu.rfind("tutorial", 0) == 0) {
        // "tutorial" opens its first page, "tutorial:N" its page N.
        const size_t colon = opt_.menu.find(':');
        const int pages = int(tutorialPages().size());
        if (colon != std::string::npos) tutorialPage_ = std::clamp(std::atoi(opt_.menu.c_str() + colon + 1) - 1, 0, pages - 1);
        openMenu(Menu::Tutorial);
    } else if (!opt_.menu.empty() && opt_.menu != "title")
        throw std::runtime_error("unknown menu '" + opt_.menu + "' (expected title, main, audio, keys, galaxy, multiplayer, bookmarks, hud-bookmarks or tutorial[:page])");
    // For scripted checks: panels that a key would open, shown from the start.
    showHelp_ = opt_.panels.find("help") != std::string::npos;
    showDetails_ = opt_.panels.find("details") != std::string::npos;
    showDirectory_ = opt_.panels.find("directory") != std::string::npos;
    dscanOpen_ = opt_.panels.find("dscan") != std::string::npos;
    if (showDirectory_) bookmarkPanel_ = false;    // as with the keys: they share the right of the screen
    if (opt_.panels.find("chat") != std::string::npos) {
        ChatMessage nearby, everyone;
        nearby.senderName = "Ada";
        nearby.text = "Anyone near the gate?";
        everyone.senderName = "Tycho";
        everyone.text = "On my way, two jumps out";
        everyone.global = true;
        chatLog_ = {nearby, everyone};
    }
    if (opt_.panels.find("console") != std::string::npos && onFoot_ && !addressBook_.empty()) {
        // The dialling console, three symbols typed.
        dialUi_ = true;
        dialled_.assign(addressBook_[0].address.symbol.begin(), addressBook_[0].address.symbol.begin() + 3);
    }
    if (opt_.mouseX >= 0) { cursorX_ = opt_.mouseX; cursorY_ = opt_.mouseY; }
    else if (!opt_.screenshot.empty() || !opt_.record.empty()) { opt_.mouseX = opt_.mouseY = 1e9; cursorX_ = cursorY_ = 1e9; }   // no info bubble
    chaseView_ = !opt_.cockpit;
    camYaw_ = opt_.lookYaw * kPi / 180.0;
    camPitch_ = clampd(opt_.lookPitch * kPi / 180.0, -1.45, 1.45);
}

// While startWorld() works, the window shows a line saying so rather than the last frame, frozen.
void Game::showLoading(const std::string& what) {
    glBindFramebuffer(GL_FRAMEBUFFER, outFbo_);
    glViewport(0, 0, fbW_, fbH_);
    glClearColor(0.004f, 0.008f, 0.02f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    const std::string line = what + "...";
    text_->text((float(fbW_) - float(text_->textWidth(line))) / 2, float(fbH_) / 2, line, {0.45f, 0.92f, 1.0f, 1.0f});
    text_->flush(fbW_, fbH_);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, outFbo_);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    glBlitFramebuffer(0, 0, fbW_, fbH_, 0, 0, fbW_, fbH_, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glfwSwapBuffers(window_);
}

// The galaxy, its renderers and the starting place. Built once, when the player leaves the title
// menu (or at once when the command line asks for a place).
void Game::startWorld() {
    if (inWorld_) return;
    inWorld_ = true;
    frame_ = universe_.home();
    if (opt_.hasGalaxy) {
        auto desc = universe_.galaxyAt({opt_.galaxyX, opt_.galaxyY, opt_.galaxyZ});
        if (!desc) throw std::runtime_error(fmt("universe cell %lld,%lld,%lld holds no galaxy (try --list-galaxies)", opt_.galaxyX, opt_.galaxyY, opt_.galaxyZ));
        frame_ = *desc;
    }
    showLoading("Loading the galaxy");
    std::shared_ptr<const GalaxyData> data;
    if (homeGalaxy_) {
        if (homeGalaxy_->seed == universe_.seed() && homeGalaxy_->cell == frame_.cell) data = homeGalaxy_->future.get();
        else abandoned_.push_back(std::move(homeGalaxy_->future));
        homeGalaxy_.reset();
    }
    galaxy_ = data ? data->galaxy : std::make_shared<const Galaxy>(frame_.params);
    stars_ = std::make_unique<Starfield>(data ? data : buildGalaxyData(galaxy_), *jobs_);
    showLoading("Loading the planets");
    planets_ = std::make_unique<PlanetRenderer>(*jobs_);
    far_ = std::make_unique<FarGalaxies>(universe_, *jobs_);
    nebulaRenderer_ = std::make_unique<NebulaRenderer>();
    blackHole_ = std::make_unique<BlackHoleRenderer>();
    ship_ = std::make_unique<ShipRenderer>();
    cockpit_ = std::make_unique<CockpitRenderer>();
    effects_ = std::make_unique<EffectsRenderer>();
    scanRenderer_ = std::make_unique<ScanRenderer>();
    showLoading("Loading the cities");
    siteRenderer_ = std::make_unique<SiteRenderer>(findAssetsDirectory(opt_.assetsDir));
    buildRenderer_ = std::make_unique<build::BuildRenderer>();
    environment_ = std::make_unique<Environment>(findAssetsDirectory(opt_.assetsDir));
    warmUpSite();

    // The world's clock: where asked, and at the pace asked. A picture taken "once everything is
    // loaded" waits an unknown time for it, so the clock stands still for it unless told otherwise:
    // the same command always gives the same light.
    clock_ = std::max(opt_.clock, 0.0);
    clockRate_ = opt_.timeScale >= 0 ? opt_.timeScale : (!opt_.screenshot.empty() && opt_.screenshotAt <= 0 && opt_.record.empty() ? 0.0 : kGameSecondsPerSecond);
    planets_->setClock(clock_);

    gal_ = startPosition();
    rot_ = quatLookAt(dvec3(-1, 0, 0), dvec3(0, 1, 0));
    const bool explicitDest = opt_.hasPosition || !opt_.scene.empty() || opt_.load || opt_.hasGalaxy || opt_.hasJump || opt_.hasJumpGalaxy;
    if (!explicitDest && galaxy_->params().isMilkyWay) startInSolarSystem();
    if (opt_.hasPosition) gal_ = {opt_.posX, opt_.posY, opt_.posZ};
    if (!opt_.scene.empty()) {
        sceneKnowsSites_ = !opt_.fog;
        placeScene(opt_.scene);
        setSceneHour();
    }
    if (opt_.load) loadGame();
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
    if (!opt_.serverHost.empty() && !opt_.offline) connectToServer(true);
}

void Game::connectToServer(bool fromCommandLine) {
    if (opt_.hidden && !fromCommandLine) return;
    std::string host = settings_.server;
    uint16_t port = 7777;
    const size_t colon = host.rfind(':');
    if (colon != std::string::npos) {
        port = uint16_t(std::strtoul(host.c_str() + colon + 1, nullptr, 10));
        host.resize(colon);
    }
    if (host.empty() || port == 0) {
        notify("No server address");
        return;
    }
    disconnectFromServer();
    opt_.serverHost = host;
    opt_.serverPort = port;
    opt_.playerName = settings_.playerName.empty() ? std::string("Pilot") : settings_.playerName;
    netClient_ = std::make_unique<net::NetClient>();
    std::string err;
    if (!netClient_->connect(opt_.serverHost, opt_.serverPort, opt_.playerName, 0, err)) notify("Offline: " + err);
}

void Game::disconnectFromServer() {
    if (!netClient_) return;
    netClient_->disconnect();
    netClient_.reset();
    notify("Disconnected");
}

std::string Game::serverStatus() const {
    if (!netClient_) return "offline";
    switch (netClient_->state()) {
        case net::ConnectionState::Connected: return "connected";
        case net::ConnectionState::Connecting: return "connecting...";
        default: return "not connected";
    }
}

Game::~Game() {
    if (netClient_) netClient_->disconnect();
    netClient_.reset();
    loading_.reset();      // waits for the worker threads of a galaxy still being generated
    abandoned_.clear();
    audio_.reset();
    buildRenderer_.reset();
    siteRenderer_.reset();
    cockpit_.reset();
    ship_.reset();
    sunShadows_.reset();
    occlusion_.reset();
    bloom_.reset();
    environment_.reset();
    effects_.reset();
    scanRenderer_.reset();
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

int Game::wantedSamples() const {
    const int n = opt_.antialiasing > 0 ? opt_.antialiasing : settings_.antialiasing;
    GLint most = 1;
    glGetIntegerv(GL_MAX_SAMPLES, &most);
    return std::clamp(n, 1, std::max(1, int(most)));
}

void Game::createTargets(int w, int h) {
    releaseBackdrop();
    if (hdrFbo_) {
        const GLuint fbos[] = {hdrFbo_, ldrFbo_, lensFbo_, resolveFbo_, outFbo_ != ldrFbo_ ? outFbo_ : 0};
        for (GLuint f : fbos)
            if (f) glDeleteFramebuffers(1, &f);
        const GLuint textures[] = {hdrColor_, hdrDepth_, ldrColor_, lensColor_, msColor_, msDepth_, msLdrColor_};
        for (GLuint t : textures)
            if (t) glDeleteTextures(1, &t);
        resolveFbo_ = outFbo_ = msColor_ = msDepth_ = msLdrColor_ = 0;
    }
    if (heldFbo_) {
        glDeleteFramebuffers(1, &heldFbo_);
        glDeleteTextures(1, &heldColor_);
        heldFbo_ = heldColor_ = 0;
    }
    samples_ = wantedSamples();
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
    auto makeMultisampled = [&](GLenum internal) {
        GLuint t;
        glGenTextures(1, &t);
        glBindTexture(GL_TEXTURE_2D_MULTISAMPLE, t);
        glTexStorage2DMultisample(GL_TEXTURE_2D_MULTISAMPLE, samples_, internal, w, h, GL_TRUE);
        return t;
    };
    auto makeFbo = [](GLenum target, GLuint color, GLuint depth, const char* what) {
        GLuint f;
        glGenFramebuffers(1, &f);
        glBindFramebuffer(GL_FRAMEBUFFER, f);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, target, color, 0);
        if (depth) glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, target, depth, 0);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) throw std::runtime_error(std::string(what) + " framebuffer is incomplete");
        return f;
    };
    hdrColor_ = makeTexture(GL_RGBA16F);
    hdrDepth_ = makeTexture(GL_DEPTH_COMPONENT32F);
    ldrColor_ = makeTexture(GL_RGBA8);
    lensColor_ = makeTexture(GL_RGBA16F);
    lensFbo_ = makeFbo(GL_TEXTURE_2D, lensColor_, 0, "lensing");
    if (samples_ > 1) {
        msColor_ = makeMultisampled(GL_RGBA16F);
        msDepth_ = makeMultisampled(GL_DEPTH_COMPONENT32F);
        msLdrColor_ = makeMultisampled(GL_RGBA8);
        hdrFbo_ = makeFbo(GL_TEXTURE_2D_MULTISAMPLE, msColor_, msDepth_, "HDR");
        resolveFbo_ = makeFbo(GL_TEXTURE_2D, hdrColor_, hdrDepth_, "resolved HDR");
        // The ship is drawn over the finished picture and still needs the scene's depth.
        ldrFbo_ = makeFbo(GL_TEXTURE_2D_MULTISAMPLE, msLdrColor_, msDepth_, "output");
        outFbo_ = makeFbo(GL_TEXTURE_2D, ldrColor_, 0, "resolved output");
    } else {
        hdrFbo_ = makeFbo(GL_TEXTURE_2D, hdrColor_, hdrDepth_, "HDR");
        ldrFbo_ = makeFbo(GL_TEXTURE_2D, ldrColor_, hdrDepth_, "output");
        outFbo_ = ldrFbo_;
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

// With antialiasing, averages the samples of the scene into the textures the post passes read; the
// depth, wanted only by the ambient occlusion, keeps one sample per pixel. Leaves the HDR target bound.
void Game::resolveHdr(bool depth) {
    if (samples_ <= 1) return;
    const bool color = !hdrResolved_;
    depth = depth && !depthResolved_;
    if (!color && !depth) return;
    hdrResolved_ = true;
    depthResolved_ = depthResolved_ || depth;
    glBindFramebuffer(GL_READ_FRAMEBUFFER, hdrFbo_);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, resolveFbo_);
    if (color) glBlitFramebuffer(0, 0, fbW_, fbH_, 0, 0, fbW_, fbH_, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    if (depth) glBlitFramebuffer(0, 0, fbW_, fbH_, 0, 0, fbW_, fbH_, GL_DEPTH_BUFFER_BIT, GL_NEAREST);
    glBindFramebuffer(GL_FRAMEBUFFER, hdrFbo_);
}

// Nothing is being loaded or generated: the world drawn now is the one drawn next frame.
bool Game::worldSettled() const {
    return stars_->idle() && planets_->idle() && far_->idle() && !loading_ && jobs_->pending() == 0;
}

bool Game::canKeepBackdrop() const { return menu_ != Menu::Closed && !netClient_ && worldSettled(); }

// Copies the finished picture of the world, before the menu is drawn over it, sample for sample.
void Game::keepBackdrop() {
    if (!backdropFbo_) {
        glGenTextures(1, &backdropColor_);
        if (samples_ > 1) {
            glBindTexture(GL_TEXTURE_2D_MULTISAMPLE, backdropColor_);
            glTexStorage2DMultisample(GL_TEXTURE_2D_MULTISAMPLE, samples_, GL_RGBA8, fbW_, fbH_, GL_TRUE);
        } else {
            glBindTexture(GL_TEXTURE_2D, backdropColor_);
            glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, fbW_, fbH_);
        }
        glGenFramebuffers(1, &backdropFbo_);
        glBindFramebuffer(GL_FRAMEBUFFER, backdropFbo_);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, samples_ > 1 ? GL_TEXTURE_2D_MULTISAMPLE : GL_TEXTURE_2D, backdropColor_, 0);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) throw std::runtime_error("menu backdrop framebuffer is incomplete");
    }
    glBindFramebuffer(GL_READ_FRAMEBUFFER, ldrFbo_);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, backdropFbo_);
    glBlitFramebuffer(0, 0, fbW_, fbH_, 0, 0, fbW_, fbH_, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    glBindFramebuffer(GL_FRAMEBUFFER, ldrFbo_);
    backdropKept_ = true;
    backdropCursorX_ = cursorX_;
    backdropCursorY_ = cursorY_;
    backdropInputs_ = inputEvents_;
}

void Game::releaseBackdrop() {
    if (backdropFbo_) {
        glDeleteFramebuffers(1, &backdropFbo_);
        glDeleteTextures(1, &backdropColor_);
    }
    backdropFbo_ = backdropColor_ = 0;
    backdropKept_ = false;
}

// Copies the picture just tonemapped, before anything is drawn over it.
void Game::keepGateView() {
    if (!heldFbo_) {
        glGenTextures(1, &heldColor_);
        glBindTexture(GL_TEXTURE_2D, heldColor_);
        glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, fbW_, fbH_);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glGenFramebuffers(1, &heldFbo_);
        glBindFramebuffer(GL_FRAMEBUFFER, heldFbo_);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, heldColor_, 0);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) throw std::runtime_error("gate view framebuffer is incomplete");
    }
    glBindFramebuffer(GL_READ_FRAMEBUFFER, ldrFbo_);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, heldFbo_);
    glBlitFramebuffer(0, 0, fbW_, fbH_, 0, 0, fbW_, fbH_, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    glBindFramebuffer(GL_FRAMEBUFFER, ldrFbo_);
}

// The kept picture of the world, the menu over it, shown.
void Game::drawMenuOverBackdrop() {
    glBindFramebuffer(GL_READ_FRAMEBUFFER, backdropFbo_);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, ldrFbo_);
    glBlitFramebuffer(0, 0, fbW_, fbH_, 0, 0, fbW_, fbH_, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    glBindFramebuffer(GL_FRAMEBUFFER, ldrFbo_);
    glViewport(0, 0, fbW_, fbH_);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    drawMenu();
    showPicture();
}

// Resolves the finished picture into the one that is saved, and puts it in the window.
void Game::showPicture() {
    if (outFbo_ != ldrFbo_) {
        glBindFramebuffer(GL_READ_FRAMEBUFFER, ldrFbo_);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, outFbo_);
        glBlitFramebuffer(0, 0, fbW_, fbH_, 0, 0, fbW_, fbH_, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    }
    glBindFramebuffer(GL_READ_FRAMEBUFFER, outFbo_);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    glBlitFramebuffer(0, 0, fbW_, fbH_, 0, 0, fbW_, fbH_, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

// How good a gate world looks to a visitor, from 1 to 3: does the sun climb well above the gate in
// the course of its day, and is the sky blue?
int Game::gateWorldAppeal(const Planet& p) {
    const Terrain there(p);
    double lowest, highest;
    sunHeightRange(p, there.siteDir(), lowest, highest);
    if (highest < 0.5) return 1;
    return p.type == PlanetType::Terran || p.type == PlanetType::Ocean ? 3 : 2;
}

// Finds, near the default starting point, a star with the planet the scenes need: the type asked with
// --planet, or else a landable planet with an atmosphere (a terran one if possible).
// The stellar black hole nearest to the starting point, for the stellarhole scene; with `activeOnly`,
// the nearest one that blows jets, for the activehole scene.
bool Game::findStellarHole(StarHit& hit, bool activeOnly) const {
    const dvec3 from = startPosition();
    const CellKey center = Galaxy::cellAt(2, from);
    double best = 1e300;
    for (int dx = -6; dx <= 6; ++dx)
        for (int dy = -1; dy <= 1; ++dy)
            for (int dz = -6; dz <= 6; ++dz) {
                const CellKey key{2, center.x + dx, center.y + dy, center.z + dz};
                const std::vector<Star> cell = galaxy_->generateCell(key);
                for (uint32_t i = 0; i < cell.size(); ++i) {
                    const StarId id{key, i};
                    if (galaxy_->isCentralBlackHole(id)) continue;
                    const StarInfo info = galaxy_->describe(id, cell[i]);
                    if (info.cls != StarClass::BlackHole || (activeOnly && !holeModel(id, info.mass).jets)) continue;
                    const dvec3 pos = Galaxy::starPosition(key, cell[i]);
                    if (length(pos - from) < best) {
                        best = length(pos - from);
                        hit = {id, cell[i], pos, 0.0, 0.0};
                    }
                }
            }
    return best < 1e300;
}

bool Game::findDemoSystem(StarHit& hit, int& planetIndex) const {
    static const char* const names[] = {"lava", "barren", "desert", "terran", "ocean", "ice", "gas", "icegiant"};
    const bool wantNight = opt_.planetType == "nightcity";
    const bool wantCity = opt_.planetType == "city" || wantNight, wantGate = opt_.planetType == "gate";
    const bool wantRings = opt_.planetType == "ringed";
    // A planet of the Solar System, by its name.
    static const char* const solar[] = {"mercury", "venus", "earth", "mars", "jupiter", "saturn", "uranus", "neptune"};
    for (int i = 0; i < 8; ++i)
        if (opt_.planetType == solar[i] && galaxy_->params().isMilkyWay) {
            const std::vector<Star> sol = galaxy_->generateCell(kSolCell);
            if (sol.empty()) return false;
            hit = {kSolStarId, sol[0], Galaxy::starPosition(kSolCell, sol[0]), 0.0, 0.0};
            planetIndex = i;
            return true;
        }
    int wanted = wantCity || wantGate || wantRings ? 100 : -1;
    for (int i = 0; i < 8; ++i)
        if (opt_.planetType == names[i]) wanted = i;
    if (!opt_.planetType.empty() && wanted < 0)
        throw std::runtime_error("unknown planet type '" + opt_.planetType + "' (expected lava, barren, desert, terran, ocean, ice, gas, icegiant, ringed, city, nightcity, gate, or in the Milky Way a planet of the Solar System by its name, mercury to neptune)");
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
                    // A city in the dark: one where night falls. The scene then starts at night.
                    if (wantNight) {
                        double lowest = 1.0, highest = 1.0;
                        if (p.city) sunHeightRange(p, Terrain(p).siteDir(), lowest, highest);
                        rank = p.city && lowest < -0.3 ? 3 : 0;
                    }
                    if (wantGate) rank = p.gate && !p.city ? 3 : 0;
                    // Broad bright rings are the finest sight, then any rings.
                    if (wantRings) rank = p.rings.style == RingStyle::Icy ? 3 : p.rings.present() ? 2 : 0;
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
    const SpunTerrain terrain = planets_->ground(planetIndex);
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
    const SpunTerrain terrain = planets_->ground(planetIndex);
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
                t.name = galaxy_->starName(tourStar_.id);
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
            const double ground = planets_->ground(tourPlanet_)->surfaceHeight(dir);
            // Over a city the glide stays above every roof between the ship and its landing ground: it
            // comes down in steps, each tower once passed.
            double clearKm = 0.0;
            if (sitePlanet_ == tourPlanet_ && slide > 0.97 && glideKm < 3.0) {
                const SiteFrame f = siteFrame();
                const dvec3 spot = toSiteM(p.posKm + tourEndDir_ * (p.radiusKm + ground));
                const double fx = dot(landing.fwd, f.east), fz = dot(landing.fwd, f.north);
                // Only the roofs it still has to pass over count: none behind the start of what is left of the glide.
                for (double back = 0.0; back <= glideKm * 1000.0 + 8.0; back += 8.0) {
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
    if (scene == "blackhole" || scene == "capture" || scene == "stellarhole" || scene == "activehole") {
        StarHit hit{};
        const StarId centre{{kLevels - 1, 0, 0, 0}, 0};
        Star centreStar{};
        // activehole: the galaxy's central hole if it is active, else the nearest active stellar hole.
        const bool activeCentre = scene == "activehole" && galaxy_->isCentralBlackHole(centre) && stars_->find(centre, centreStar) &&
                                  holeModel(centre, galaxy_->describe(centre, centreStar).mass).jets;
        if (scene == "stellarhole" || (scene == "activehole" && !activeCentre)) {
            if (!findStellarHole(hit, scene == "activehole"))
                throw std::runtime_error(scene == "activehole" ? "no active black hole found near the starting point for this seed"
                                                               : "no stellar black hole found near the starting point for this seed");
        } else {
            hit.id = {{kLevels - 1, 0, 0, 0}, 0};
            if (!galaxy_->isCentralBlackHole(hit.id) || !stars_->find(hit.id, hit.star)) throw std::runtime_error("this galaxy has no central black hole");
            hit.pos = {0, 0, 0};
        }
        gal_ = hit.pos;
        enterSystem(hit);
        const dvec3 n = blackHoleDiskNormal();
        const dvec3 side = normalize(cross(n, dvec3(0.2, 0.1, 1.0)));
        // "capture" starts just inside the point of no return, to watch the fall and the wormhole; the
        // others --bh-radii from the centre, by default where a jump to the hole ends.
        const double radii = scene == "capture" ? 2.9 : (opt_.bhRadii > 0.0 ? std::max(opt_.bhRadii, 1.05) : blackHole().arrivalRs);
        sysKm_ = (side * std::cos(0.2) + n * std::sin(0.2)) * (radii * blackHoleRadiusKm());
        rot_ = quatLookAt(-sysKm_, n);
        gal_ = system_.starPos + sysKm_ / kLyKm;
        return;
    }
    if (scene == "star") {
        // In front of a star, --star-radii from its centre: the Sun in the home galaxy, elsewhere the
        // star of the demonstration.
        StarHit hit{};
        int planetIndex = 0;
        const std::vector<Star> cell = galaxy_->params().isMilkyWay ? galaxy_->generateCell(kSolCell) : std::vector<Star>{};
        if (!cell.empty()) hit = {kSolStarId, cell[0], Galaxy::starPosition(kSolCell, cell[0]), 0.0, 0.0};
        if (!opt_.starName.empty()) {
            // A real star of the Milky Way by its name, looked for in the cells of every level at its place.
            bool found = false;
            const std::optional<dvec3> at = galaxy_->params().isMilkyWay ? realStarPosition(opt_.starName) : std::nullopt;
            for (int level = 0; at && level < kLevels && !found; ++level) {
                const CellKey key = Galaxy::cellAt(level, *at);
                const std::vector<Star> stars = galaxy_->generateCell(key);
                for (uint32_t i = 0; i < stars.size() && !found; ++i) {
                    std::string name;
                    if (realStarName({key, i}, name) && name == opt_.starName) {
                        hit = {{key, i}, stars[i], Galaxy::starPosition(key, stars[i]), 0.0, 0.0};
                        found = true;
                    }
                }
            }
            if (!found) throw std::runtime_error("no real star named '" + opt_.starName + "' in this galaxy");
        } else if (cell.empty() && !findDemoSystem(hit, planetIndex)) {
            throw std::runtime_error("no star found near the starting point for this seed");
        }
        gal_ = hit.pos;
        enterSystem(hit);
        const dvec3 away = normalize(dvec3(0.75, 0.2, 0.63));
        sysKm_ = away * (std::max(opt_.starRadii, 1.03) * system_.star.radius * kSolarRadiusKm);
        rot_ = quatLookAt(-away, dvec3(0, 1, 0));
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
    if (scene == "outpost" || scene == "outpost-night") {
        const bool nightScene = scene == "outpost-night";
        StarHit hit{};
        int planetIndex = 0;
        bool haveHit = false;
        if (galaxy_->params().isMilkyWay) {
            const std::vector<Star> cell = galaxy_->generateCell(kSolCell);
            if (!cell.empty()) {
                hit = {kSolStarId, cell[0], Galaxy::starPosition(kSolCell, cell[0]), 0.0, 0.0};
                planetIndex = 2;
                haveHit = true;
            }
        }
        if (!haveHit) {
            if (opt_.planetType.empty()) opt_.planetType = "terran";
            if (!findDemoSystem(hit, planetIndex)) throw std::runtime_error("no suitable planet found for outpost scene");
        }
        enterSystem(hit);
        if (planetIndex < 0 || planetIndex >= int(system_.planets.size())) planetIndex = 0;
        const Planet& p = system_.planets[size_t(planetIndex)];
        const SpunTerrain terrain = planets_->ground(planetIndex);
        const dvec3 sunDir = normalize(-p.posKm);
        const dvec3 wantSun = nightScene ? -sunDir : sunDir;
        const dvec3 ref = std::abs(wantSun.y) < 0.9 ? dvec3(0, 1, 0) : dvec3(1, 0, 0);
        const dvec3 uAxis = normalize(cross(ref, wantSun));
        const dvec3 vAxis = cross(wantSun, uAxis);

        dvec3 bestDir = wantSun;
        double bestSlope = 1e9;
        dvec3 fallbackDir = wantSun;
        double fallbackSlope = 1e9;
        for (int i = 0; i < 240; ++i) {
            const double cosT = 0.52 + 0.46 * (double(i) / 239.0);
            const double sinT = std::sqrt(std::max(0.0, 1.0 - cosT * cosT));
            const double phi = double(i) * 2.399963229728653;
            const dvec3 dir = normalize(wantSun * cosT + (uAxis * std::cos(phi) + vAxis * std::sin(phi)) * sinT);
            if (terrain->hasSite()) {
                const double gateDistM = std::acos(clampd(dot(dir, terrain->siteDir()), -1.0, 1.0)) * p.radiusKm * 1000.0;
                if (gateDistM <= 500.0) continue;
            }
            const double rawH = terrain->rawHeight(dir, kMaxOctaves);
            const dvec3 rRef = std::abs(dir.y) < 0.9 ? dvec3(0, 1, 0) : dvec3(1, 0, 0);
            const dvec3 tangentA = normalize(cross(rRef, dir));
            const dvec3 tangentB = cross(dir, tangentA);
            const double delta = 0.020 / p.radiusKm;
            const double h0 = terrain->surfaceHeight(dir);
            const double slope = std::max({std::abs(terrain->surfaceHeight(normalize(dir + tangentA * delta)) - h0),
                                           std::abs(terrain->surfaceHeight(normalize(dir - tangentA * delta)) - h0),
                                           std::abs(terrain->surfaceHeight(normalize(dir + tangentB * delta)) - h0),
                                           std::abs(terrain->surfaceHeight(normalize(dir - tangentB * delta)) - h0)});
            if (rawH > 0.08 && slope < bestSlope) {
                bestSlope = slope;
                bestDir = dir;
            } else if (rawH >= 0.0 && slope < fallbackSlope) {
                fallbackSlope = slope;
                fallbackDir = dir;
            }
        }
        // The parcel is anchored to the ground, in the planet's own frame.
        const dvec3 anchorDir = terrain.toBody(bestSlope < 1e8 ? bestDir : fallbackDir);

        nearPlanet_ = planetIndex;
        syncCurrentPlanetState();

        ParcelRecord parcel;
        parcel.id = 1;
        parcel.planet = currentPlanetKey();
        parcel.ownerId = localOwnerId();
        parcel.ownerName = opt_.playerName;
        parcel.title = "New Geneva Outpost";
        parcel.anchorDir = anchorDir;
        parcel.anchorHeightKm = terrain.body().surfaceHeight(anchorDir);
        parcel.radiusM = 128.0f;
        parcel.flags = kParcelPublicVisit | kParcelCommunityBuild;
        planetParcels_.push_back(parcel);

        uint64_t nextSid = 1;
        auto addStruct = [&](uint16_t prefabId, float x, float y, float z, float yaw = 0.0f, float scale = 1.0f, int mat = -1) {
            StructureRecord s;
            s.id = nextSid++;
            s.parcelId = parcel.id;
            s.prefabId = prefabId;
            s.x = x;
            s.y = y;
            s.z = z;
            s.yaw = yaw;
            s.scale = scale;
            const auto* pd = build::getPrefab(prefabId);
            s.material = mat >= 0 ? uint8_t(mat) : (pd ? pd->defaultMaterial : uint8_t(build::kMatConcrete));
            s.colorRgba = 0xFFFFFFFFu;
            s.ownerId = parcel.ownerId;
            planetStructures_.push_back(s);
        };

        const float quarter = float(kPi * 0.5);
        // Foundation terrace (24x16 m, top at y=0.5)
        for (float fx : {-8.0f, 0.0f, 8.0f}) {
            for (float fz : {-8.0f, 0.0f}) addStruct(0, fx, 0.0f, fz);
        }
        // Glazed pavilion on east deck
        addStruct(2, 8.0f, 0.5f, -4.0f, 0.0f);
        addStruct(2, 12.0f, 0.5f, 0.0f, quarter);
        addStruct(1, 8.0f, 0.5f, 4.0f, 0.0f);
        addStruct(3, 4.0f, 0.5f, -4.0f);
        addStruct(3, 4.0f, 0.5f, 4.0f);
        addStruct(4, 8.0f, 4.5f, 0.0f);
        // Elevated skybridge & ramp
        addStruct(5, 0.0f, 0.5f, 8.0f, 0.0f);
        addStruct(4, 0.0f, 4.5f, 16.0f);
        addStruct(3, -3.5f, 0.5f, 12.5f);
        addStruct(3, 3.5f, 0.5f, 12.5f);
        addStruct(3, -3.5f, 0.5f, 19.5f);
        addStruct(3, 3.5f, 0.5f, 19.5f);
        // Stacked habitats & west quarters
        addStruct(6, -16.0f, 0.0f, 4.0f, 0.0f);
        addStruct(6, -16.0f, 4.5f, 4.0f, quarter, 1.0f, build::kMatCladding);
        addStruct(6, -16.0f, 0.0f, 16.0f, 0.0f);
        // Watchtowers
        addStruct(7, -8.0f, 0.0f, 18.0f, 0.0f, 1.25f);
        addStruct(7, 14.0f, 0.0f, 18.0f, 0.0f, 1.0f);
        // Landing pad & beacons & forecourt decor
        addStruct(8, 28.0f, 0.0f, -4.0f, 0.0f);
        addStruct(9, -10.0f, 0.0f, -18.0f);
        addStruct(9, 10.0f, 0.0f, -18.0f);
        addStruct(10, 0.0f, 0.5f, -11.5f);
        addStruct(11, -15.0f, 0.0f, -10.0f);
        addStruct(11, 15.0f, 0.0f, -10.0f);
        addStruct(11, -15.0f, 0.0f, -20.0f);
        addStruct(11, 4.0f, 0.0f, -20.0f);

        rebuildParcelCache();
        const build::ParcelFrame& f = activeParcels_[0].frame;
        parked_ = {true, frame_.cell, system_.id, planetIndex, p.posKm + build::parcelToWorldKm(f, {28.0, 2.8, -4.0}),
                   quatLookAt(normalize(f.north * 0.6 - f.east * 0.8), f.up)};
        rampDown_ = 1.0;
        onFoot_ = true;
        sysKm_ = p.posKm + build::parcelToWorldKm(f, {-8.0, kEyeM, -45.0});
        footHeading_ = normalize(f.north * 49.0 + f.east * 14.0);
        footPitch_ = 0.06;
        gal_ = system_.starPos + sysKm_ / kLyKm;
        altitudeKm_ = kEyeM / 1000.0;
        return;
    }
    const bool footScene = scene == "city" || scene == "gate" || scene == "gatetour" || scene == "ship" || scene == "portrait";
    // The scenes on foot need a world with a gate and a city, and the tour ends on one.
    if ((footScene || scene == "tour") && opt_.planetType.empty()) opt_.planetType = "city";
    if (scene != "system" && scene != "orbit" && scene != "surface" && scene != "tour" && !footScene)
        throw std::runtime_error("unknown scene '" + scene + "' (expected far, disk, system, star, orbit, surface, tour, city, gate, gatetour, ship, portrait, outpost, outpost-night, nebula, blackhole, stellarhole, activehole, capture or intergalactic)");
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
        if (opt_.planetType == "city" && opt_.timeOfDay < 0) {
            // The demo is shown in the late afternoon: the world is turned on its orbit so that the sun
            // stands 30 degrees up, off to the left of the view and a little ahead, and every tower,
            // tree and passer-by throws a long shadow across the plaza towards the camera.
            const SiteFrame g = siteFrame();
            const dvec3 view = normalize(g.north * 0.9 + g.east * 0.35), right = normalize(cross(view, g.up));
            const double azimuth = 1.2, elevation = 0.52;
            const dvec3 sun = normalize(g.up * std::sin(elevation) + (view * std::cos(azimuth) + right * std::sin(azimuth)) * std::cos(elevation));
            Planet& p = system_.planets[size_t(sitePlanet_)];
            p.posKm = -sun * length(p.posKm);
            planets_->setSystem(&system_);
        }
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
        syncCurrentPlanetState();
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
        if (opt_.hasOrbitView) {
            // Round the planet's own axis: azimuth from the direction of the sun, elevation above the equator.
            const dvec3 axis = planetAxis(p);
            const dvec3 east = normalize(cross(axis, length(cross(axis, sunDir)) > 1e-6 ? sunDir : dvec3(1, 0, 0)));
            const dvec3 toSun = cross(east, axis);
            const double az = opt_.orbitViewAzimuth * kPi / 180.0, el = opt_.orbitViewElevation * kPi / 180.0;
            const dvec3 dir = (toSun * std::cos(az) + east * std::sin(az)) * std::cos(el) + axis * std::sin(el);
            sysKm_ = p.posKm + dir * (opt_.orbitViewDistance * p.radiusKm);
        }
        rot_ = quatLookAt(p.posKm - sysKm_, dvec3(0, 1, 0));
    } else {
        if (!isLandable(p.type)) throw std::runtime_error("a " + std::string(planetTypeName(p.type)) + " has no surface to stand on; use --scene orbit");
        const dvec3 dir = landingDirection(planetIndex);
        sysKm_ = p.posKm + dir * (p.radiusKm + planets_->ground(planetIndex)->surfaceHeight(dir) + kEyeHeightKm);
        rot_ = groundView(planetIndex, dir);
    }
    gal_ = system_.starPos + sysKm_ / kLyKm;
    referenceDistanceLy(&nearPlanet_, &altitudeKm_);
    syncCurrentPlanetState();
}

void Game::enterSystem(const StarHit& hit) {
    WX_TRACE("enter-system");
    system_ = generateSystem(*galaxy_, hit.id, hit.star);
    sysKm_ = (gal_ - system_.starPos) * kLyKm;
    inSystem_ = true;
    {
        WX_TRACE("planets-system");
        planets_->setSystem(&system_);
    }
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
        const CivilizationProfile civ = planetCivilization(sitePlanet_);
        {
            WX_TRACE("site-generate");
            site_ = generateSite(system_.planets[size_t(sitePlanet_)], &civ);
        }
        const PlanetType kind = system_.planets[size_t(sitePlanet_)].type;
        {
            WX_TRACE("site-collision");
            solid_ = SiteCollision(site_, kind == PlanetType::Terran || kind == PlanetType::Ocean);
        }
        {
            WX_TRACE("site-upload");
            siteRenderer_->setSite(site_);
        }
        {
            WX_TRACE("address-book");
            buildAddressBook();
        }
    }
    carried_ = -1;
    settleParked(nullptr);      // a ship left here earlier stands where its planet has taken it since
    if (pendingBookmark_ && pendingBookmark_->star == system_.id) {
        const Bookmark b = *pendingBookmark_;
        pendingBookmark_.reset();
        if (b.planet >= 0 && b.planet < int(system_.planets.size())) {
            Target t;
            t.kind = Target::Kind::Planet;
            t.planetIndex = b.planet;
            t.name = system_.planets[size_t(b.planet)].name;
            target_ = t;
            notify("Bookmark: " + b.name + " targeted  -  " + keyName(settings_.key[int(Action::Jump)]) + " to jump there");
        }
    }
}

// The driver finishes compiling a program only when it first draws with it, for each state it draws
// in (into the sun's shadow maps, into the antialiased scene): for a city, its gate and its people
// that is about a second and a half (half of it for the buildings' program alone, which cannot be
// split), and it would freeze the picture when a city first comes into view, or when its system is
// entered at the end of a jump or in the tunnel of a gate. So while the game loads, behind its
// loading screen, a city made for the purpose is drawn once, as seen from its plaza with the gate
// open and the sun's shadows, into a single pixel. With the driver's own cache on disk this costs a
// few milliseconds at later starts.
void Game::warmUpSite() {
    if (siteWarm_ || fbW_ <= 0 || fbH_ <= 0) return;
    siteWarm_ = true;
    WX_TRACE("site-warm-up");
    Planet p;
    p.type = PlanetType::Terran;
    p.seed = 0x5741524D55505ull;
    p.radiusKm = 6000.0;
    p.atmosphere = p.gate = p.city = true;
    const CivilizationProfile civ = civilizationProfile(p, CivilizationEra::SciFi, SettlementState::Metropolis);
    siteRenderer_->setSite(generateSite(p, &civ));
    // The site's own axes (east, up, north) taken as the world's, the camera on the plaza.
    const dvec3 east(1, 0, 0), up(0, 1, 0), north(0, 0, -1), camM(-26.0, kEyeM, -64.0);
    Basis basis;
    basis.fwd = normalize(north * 0.9 + east * 0.35);
    basis.up = up;
    basis.right = normalize(cross(basis.fwd, basis.up));
    const double aspect = double(fbW_) / fbH_;
    SiteView sv;
    sv.originKm = -(east * camM.x + up * camM.y + north * camM.z) / 1000.0;
    sv.east = east; sv.up = up; sv.north = north;
    sv.viewProj = viewProjection(basis, kFootFovY, aspect, kNearKm);
    sv.sunDir = normalize(up * 2.0 + east);       // the sun up, so that everything casts a shadow
    for (int i = 0; i < 3; ++i) sv.sunColor[i] = sv.skyColor[i] = 1.0f;
    sv.time = time_;
    sv.gateOpen = 1.0;
    sv.gateAge = 0.5;
    sv.locks = kGateLength;
    sv.dome = 1.0;
    sv.planetRadiusM = p.radiusKm * 1000.0;
    sv.cameraM = camM;
    environment_->bind({0.45, 0.89, 0.0}, 0.0, 1.0);
    glEnable(GL_SCISSOR_TEST);
    glScissor(0, 0, 1, 1);
    SunShadowMaps::Fit fit;
    fit.originKm = sv.originKm;
    fit.east = sv.east; fit.up = sv.up; fit.north = sv.north;
    fit.sunDir = sv.sunDir;
    fit.camera = basis;
    fit.fovY = kFootFovY;
    fit.aspect = aspect;
    sunShadows_->off();
    if (sunShadows_->fit(fit)) {
        for (int i = 0; i < kSunCascades; ++i) {
            sunShadows_->begin(i);
            SiteView caster = sv;
            caster.viewProj = sunShadows_->caster(i);
            siteRenderer_->draw(caster);
        }
        sunShadows_->end();
    }
    glBindFramebuffer(GL_FRAMEBUFFER, hdrFbo_);
    glViewport(0, 0, fbW_, fbH_);
    siteRenderer_->draw(sv);
    // And the passes that only work near the ground: the darkening of corners, and the glow of lights.
    hdrResolved_ = depthResolved_ = false;
    resolveHdr(true);
    AmbientOcclusion::View ao;
    ao.camera = basis;
    ao.tanHalf = std::tan(kFootFovY * 0.5);
    ao.aspect = aspect;
    ao.nearKm = kNearKm;
    ao.sunDir = sv.sunDir;
    occlusion_->compute(hdrDepth_, fbW_, fbH_, ao);
    occlusion_->apply(hdrColor_, hdrDepth_, fbW_, fbH_);
    if (samples_ > 1) {
        glBindFramebuffer(GL_FRAMEBUFFER, hdrFbo_);
        glViewport(0, 0, fbW_, fbH_);
        glDisable(GL_DEPTH_TEST);
        glDepthMask(GL_FALSE);
        glDisable(GL_BLEND);
        glUseProgram(copyProgram_);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, hdrColor_);
        setInt(copyProgram_, "uSrc", 0);
        glBindVertexArray(emptyVao_);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        glDepthMask(GL_TRUE);
    }
    bloom_->compute(hdrColor_, fbW_, fbH_, 2.0);
    hdrResolved_ = depthResolved_ = false;
    // The scanner's spheres, drawn over the finished picture: one, so that the first scan does not
    // wait for the driver either.
    {
        glBindFramebuffer(GL_FRAMEBUFFER, ldrFbo_);
        glViewport(0, 0, fbW_, fbH_);
        ScanView scan;
        scan.viewProj = viewProjection(basis, kFootFovY, aspect, kNearKm);
        scan.camera = basis;
        ScanSphere sphere;
        sphere.centreKm = basis.fwd * 10.0;
        sphere.radiusKm = 1.0;
        scan.spheres.push_back(sphere);
        scanRenderer_->draw(scan);
    }
    glDisable(GL_SCISSOR_TEST);
    sunShadows_->off();
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

void Game::leaveSystem() {
    WX_TRACE("leave-system");
    settleParked(nullptr);      // where the ship stands on its planet is fixed before the system is left
    gal_ = system_.starPos + sysKm_ / kLyKm;
    inSystem_ = false;
    carried_ = -1;
    nearPlanet_ = -1;
    planets_->setSystem(nullptr);
    sitePlanet_ = -1;
    dialUi_ = false;
    if (target_ && target_->kind == Target::Kind::Planet) target_.reset();
    hoverPlanet_ = -1;
    falling_ = danger_ = false;
    clearParcelState();
    parcelPlanet_ = -1;
    netSubscribed_ = false;
    subscribedPlanet_ = {};
}

void Game::startInSolarSystem() {
    const std::vector<Star> cell = galaxy_->generateCell(kSolCell);
    if (cell.empty()) return;
    const dvec3 solPos = Galaxy::starPosition(kSolCell, cell[0]);
    gal_ = solPos;
    enterSystem({kSolStarId, cell[0], solPos, 0.0, 0.0});
    if (system_.planets.size() > 2) {
        const Planet& earth = system_.planets[2];
        const dvec3 sunDir = normalize(-earth.posKm);
        const dvec3 side = normalize(cross(sunDir, dvec3(0, 1, 0)));
        sysKm_ = earth.posKm + (sunDir * 2.4 + side * 1.5 + dvec3(0, 0.7, 0)) * earth.radiusKm;
        rot_ = quatLookAt(earth.posKm - sysKm_, dvec3(0, 1, 0));
        lastRot_ = rot_;
        gal_ = system_.starPos + sysKm_ / kLyKm;
        referenceDistanceLy(&nearPlanet_, &altitudeKm_);
        syncCurrentPlanetState();
    }
}

PlanetKey Game::currentPlanetKey() const {
    return {frame_.cell, inSystem_ ? system_.id : StarId{}, inSystem_ ? nearPlanet_ : -1};
}

PlanetKey Game::hubPlanetKey() const {
    if (netClient_ && netClient_->state() == net::ConnectionState::Connected) return netClient_->hubPlanet();
    if (galaxy_->params().isMilkyWay && frame_.cell == GalaxyCell{0, 0, 0}) return kEarthPlanetKey;
    return {};
}

CivilizationProfile Game::planetCivilization(int planetIndex) const {
    const Planet& p = system_.planets[size_t(planetIndex)];
    const PlanetKey pk{frame_.cell, system_.id, planetIndex};
    CivilizationProfile prof = classifyPlanet(p, pk == hubPlanetKey());
    if (opt_.era.empty() && opt_.state.empty()) return prof;
    CivilizationEra era = prof.era;
    SettlementState state = prof.state;
    if (!opt_.era.empty()) {
        parseCivilizationEra(opt_.era.c_str(), era);
        if (opt_.state.empty() && state == SettlementState::Wild && era != CivilizationEra::None) {
            state = (era == CivilizationEra::Prehistoric) ? SettlementState::Outpost : SettlementState::Metropolis;
        }
    }
    if (!opt_.state.empty()) {
        parseSettlementState(opt_.state.c_str(), state);
        if (state != SettlementState::Wild && era == CivilizationEra::None) era = CivilizationEra::SciFi;
    }
    return civilizationProfile(p, era, state);
}

std::string Game::planetDisplayName(const Planet& p) const {
    const PlanetKey pk{frame_.cell, system_.id, p.index};
    if (planetDiscovery_ && planetDiscovery_->planet == pk && !planetDiscovery_->customName.empty()) {
        return planetDiscovery_->customName;
    }
    return p.name;
}

uint64_t Game::localOwnerId() const {
    if (netClient_ && netClient_->state() == net::ConnectionState::Connected && netClient_->localPlayerId() != 0) {
        return netClient_->localPlayerId();
    }
    return 1;
}

void Game::syncCurrentPlanetState() {
    const int cur = inSystem_ ? nearPlanet_ : -1;
    if (cur == parcelPlanet_) return;
    clearParcelState();
    parcelPlanet_ = cur;
    netSubscribed_ = false;
}

void Game::clearParcelState() {
    planetDiscovery_.reset();
    planetParcels_.clear();
    planetStructures_.clear();
    activeParcels_.clear();
    buildMode_ = false;
    buildPreview_.reset();
    activeBuildParcel_ = -1;
    renderedParcelId_ = 0;
    ++parcelVersion_;
}

void Game::rebuildParcelCache() {
    activeParcels_.clear();
    if (!inSystem_ || nearPlanet_ < 0 || !planets_) {
        ++parcelVersion_;
        return;
    }
    const Terrain* terrain = planets_->terrain(nearPlanet_);
    if (!terrain) {
        ++parcelVersion_;
        return;
    }
    for (const ParcelRecord& pr : planetParcels_) {
        ActiveParcel ap;
        ap.record = pr;
        ap.bodyFrame = build::makeParcelFrame(*terrain, pr.anchorDir, pr.anchorHeightKm);
        ap.frame = ap.bodyFrame;
        for (const StructureRecord& sr : planetStructures_) {
            if (sr.parcelId == pr.id) ap.structures.push_back(sr);
        }
        ap.collision.setStructures(ap.structures);
        activeParcels_.push_back(std::move(ap));
    }
    turnParcelFrames();
    renderedParcelId_ = 0;
    ++parcelVersion_;
}

// The parcels are anchored to the ground, which turns: their frames as they stand now.
void Game::turnParcelFrames() {
    if (activeParcels_.empty() || !inSystem_ || nearPlanet_ < 0) return;
    const Quat turned = spin(nearPlanet_);
    for (ActiveParcel& ap : activeParcels_) {
        ap.frame = ap.bodyFrame;
        ap.frame.originKm = turned.rotate(ap.bodyFrame.originKm);
        ap.frame.east = turned.rotate(ap.bodyFrame.east);
        ap.frame.up = turned.rotate(ap.bodyFrame.up);
        ap.frame.north = turned.rotate(ap.bodyFrame.north);
    }
}

void Game::claimParcelHere(const std::string& title) {
    if (!inSystem_ || nearPlanet_ < 0 || (!onFoot_ && !landed_)) {
        notify("Land or step on foot before claiming a parcel");
        return;
    }
    const Terrain* terrain = planets_->terrain(nearPlanet_);
    if (!terrain || !terrain->solid()) {
        notify("Cannot claim parcel: no solid surface");
        return;
    }
    const Planet& p = system_.planets[size_t(nearPlanet_)];
    // Anchored to the ground under the feet, in the planet's own frame.
    const dvec3 anchorDir = spin(nearPlanet_).conjugate().rotate(normalize(sysKm_ - p.posKm));
    const double anchorHeightKm = terrain->surfaceHeight(anchorDir);
    ParcelRecord cand;
    cand.planet = currentPlanetKey();
    cand.ownerId = localOwnerId();
    cand.ownerName = opt_.playerName;
    cand.title = title.empty() ? (opt_.playerName + " Outpost") : title.substr(0, kMaxTitleLen);
    cand.anchorDir = anchorDir;
    cand.anchorHeightKm = anchorHeightKm;
    cand.radiusM = kDefaultParcelRadiusM;
    cand.flags = kParcelPublicVisit;

    std::string reason;
    if (build::validateParcelClaim(*terrain, cand, planetParcels_, reason) != ActionError::Ok) {
        notify("Cannot claim parcel: " + reason);
        return;
    }
    if (netClient_ && netClient_->state() == net::ConnectionState::Connected) {
        netClient_->claimParcel(cand.planet, cand.title, cand.anchorDir, cand.anchorHeightKm, cand.radiusM, cand.flags);
        notify("Claiming parcel: " + cand.title);
    } else {
        cand.id = nextLocalParcelId_++;
        planetParcels_.push_back(cand);
        rebuildParcelCache();
        notify("Parcel claimed: " + cand.title + "  -  K to build");
    }
}

void Game::updateBuildPreview() {
    buildPreview_.reset();
    activeBuildParcel_ = -1;
    if (!buildMode_ || !onFoot_ || !inSystem_ || nearPlanet_ < 0) return;
    const Planet& p = system_.planets[size_t(nearPlanet_)];
    const dvec3 relKm = sysKm_ - p.posKm;
    const uint64_t owner = localOwnerId();
    double bestDist = 1e30;
    for (size_t i = 0; i < activeParcels_.size(); ++i) {
        const ActiveParcel& ap = activeParcels_[i];
        const bool canBuild = ap.record.ownerId == owner || (ap.record.flags & kParcelCommunityBuild) != 0;
        if (!canBuild) continue;
        const dvec3 m = build::worldKmToParcel(ap.frame, relKm);
        const double d = std::hypot(m.x, m.z);
        if (d <= double(ap.record.radiusM) + 40.0 && d < bestDist) {
            bestDist = d;
            activeBuildParcel_ = int(i);
        }
    }
    if (activeBuildParcel_ < 0) return;
    const ActiveParcel& ap = activeParcels_[size_t(activeBuildParcel_)];
    const dvec3 rayOriginM = build::worldKmToParcel(ap.frame, relKm);
    const dvec3 rayDirW = mouseLook_ ? viewBasis().fwd : cursorRay();
    const dvec3 rayDirLocal{dot(rayDirW, ap.frame.east), dot(rayDirW, ap.frame.up), dot(rayDirW, ap.frame.north)};
    buildPreview_ = build::computePlacement(ap.record, ap.structures, ap.collision, rayOriginM, rayDirLocal, buildPrefab_, buildYaw_,
                                            buildMaterial_, 0xFFFFFFFFu, owner);
}

void Game::placeBuiltStructure() {
    updateBuildPreview();
    if (!buildPreview_ || activeBuildParcel_ < 0) return;
    if (!buildPreview_->valid) {
        notify("Cannot place: " + buildPreview_->reason);
        return;
    }
    if (netClient_ && netClient_->state() == net::ConnectionState::Connected) {
        netClient_->placeStructure(currentPlanetKey(), buildPreview_->candidate);
    } else {
        StructureRecord s = buildPreview_->candidate;
        s.id = nextLocalStructId_++;
        s.ownerId = localOwnerId();
        planetStructures_.push_back(s);
        rebuildParcelCache();
        updateBuildPreview();
    }
    synth_->trigger(Sound::Click);
}

void Game::removeAimedStructure() {
    if (!buildMode_ || !onFoot_ || activeBuildParcel_ < 0 || activeBuildParcel_ >= int(activeParcels_.size()) || !inSystem_ || nearPlanet_ < 0)
        return;
    const ActiveParcel& ap = activeParcels_[size_t(activeBuildParcel_)];
    const Planet& p = system_.planets[size_t(nearPlanet_)];
    const dvec3 rayOriginM = build::worldKmToParcel(ap.frame, sysKm_ - p.posKm);
    const dvec3 rayDirW = mouseLook_ ? viewBasis().fwd : cursorRay();
    const dvec3 rayDirLocal = normalize(dvec3{dot(rayDirW, ap.frame.east), dot(rayDirW, ap.frame.up), dot(rayDirW, ap.frame.north)});
    double hitT = 0.0;
    dvec3 hitN;
    StructureId hitId = 0;
    if (!ap.collision.raycast(rayOriginM, rayDirLocal, 80.0, hitT, hitN, &hitId) || hitId == 0) {
        notify("No structure aimed");
        return;
    }
    (void)hitT;
    (void)hitN;
    if (netClient_ && netClient_->state() == net::ConnectionState::Connected) {
        netClient_->removeStructure(currentPlanetKey(), hitId);
        synth_->trigger(Sound::Click);
    } else {
        const uint64_t owner = localOwnerId();
        auto it = std::find_if(planetStructures_.begin(), planetStructures_.end(), [&](const StructureRecord& s) { return s.id == hitId; });
        if (it != planetStructures_.end() && (it->ownerId == owner || ap.record.ownerId == owner)) {
            planetStructures_.erase(it);
            rebuildParcelCache();
            updateBuildPreview();
            synth_->trigger(Sound::Click);
        } else {
            notify("Cannot remove structure");
        }
    }
}

// The site stands on a planet that turns: its place and its axes in the frame of the system, now.
Game::SiteFrame Game::siteFrame() const { return siteFrame(spin(sitePlanet_)); }
Game::SiteFrame Game::siteFrame(const Quat& turned) const {
    const Planet& p = system_.planets[size_t(sitePlanet_)];
    const SpunTerrain t(planets_->terrain(sitePlanet_), turned);
    return {p.posKm + t.siteDir() * (p.radiusKm + t.siteHeightKm()), t.siteEast(), t.siteDir(), t.siteNorth()};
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
    double radius = p.radiusKm + planets_->ground(planet)->surfaceHeight(dir);
    if (planet == sitePlanet_) {
        const dvec3 m = toSiteM(posKm);
        const double r = std::hypot(m.x, m.z);
        if (r < kCityRadiusM + 100.0) {
            // The platform with its steps, or a roof that is under the feet.
            const double floor = std::max(gatePlatformHeightM(m.x, m.z), solid_.floorUnder(m.x, m.z, m.y - kEyeM));
            // Buildings stand on the flat plane of the site, the terrain follows the planet's curve:
            // a roof is as much higher above the ground as the ground has dropped under that plane.
            const double drop = floor > 2.5 ? r * r / (2.0 * p.radiusKm * 1000.0) : 0.0;
            radius += (floor + drop) / 1000.0;
        }
    }
    if (planet == nearPlanet_ && !activeParcels_.empty()) {
        const dvec3 relKm = posKm - p.posKm;
        for (const ActiveParcel& ap : activeParcels_) {
            if (ap.collision.boxCount() == 0) continue;
            const dvec3 m = build::worldKmToParcel(ap.frame, relKm);
            if (std::hypot(m.x, m.z) < double(ap.record.radiusM) + 20.0) {
                const double floor = ap.collision.floorUnder(m.x, m.z, m.y - kEyeM);
                if (floor > 0.0) {
                    radius = std::max(radius, length(build::parcelToWorldKm(ap.frame, {m.x, floor, m.z})));
                }
            }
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
                                      {0.0, 2.05, 8.0, 3.8},   {0.0, 1.75, 15.5, 3.5},  {0.0, 5.0, 12.5, 2.6},  {-6.6, 0.85, 5.0, 2.6},
                                      {6.6, 0.85, 5.0, 2.6},   {-6.6, 0.85, 9.5, 2.6},  {6.6, 0.85, 9.5, 2.6},  {-6.6, 0.85, 13.5, 2.6},
                                      {6.6, 0.85, 13.5, 2.6}};
    const Basis b = basisFromQuat(rot_);
    bool anyHit = false;
    if (nearPlanet_ == sitePlanet_) {
        const dvec3 to = toSiteM(sysKm_);
        if (std::hypot(to.x, to.z) <= kCityRadiusM + 200.0 && to.y <= 600.0) {
            dvec3 from = toSiteM(beforeKm);
            if (length(to - from) > 5000.0) from = to;      // it has just arrived from far away
            const SiteFrame f = siteFrame();
            std::vector<BodyBall> balls;
            balls.reserve(13);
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
                anyHit = true;
            }
        }
    }
    if (nearPlanet_ >= 0 && !activeParcels_.empty()) {
        const dvec3 pCentre = system_.planets[size_t(nearPlanet_)].posKm;
        for (const ActiveParcel& ap : activeParcels_) {
            if (ap.collision.boxCount() == 0) continue;
            const dvec3 to = build::worldKmToParcel(ap.frame, sysKm_ - pCentre);
            if (std::hypot(to.x, to.z) > double(ap.record.radiusM) + 60.0 || to.y > 600.0) continue;
            dvec3 from = build::worldKmToParcel(ap.frame, beforeKm - pCentre);
            if (length(to - from) > 5000.0) from = to;
            std::vector<BodyBall> balls;
            balls.reserve(13);
            for (const auto& ball : kHull) {
                const dvec3 w = b.right * ball[0] + b.up * ball[1] - b.fwd * ball[2];
                balls.push_back({{dot(w, ap.frame.east), dot(w, ap.frame.up), dot(w, ap.frame.north)}, ball[3]});
            }
            bool hit = false;
            dvec3 normal;
            const dvec3 end = ap.collision.moveBody(from, to, balls, &hit, &normal);
            if (hit) {
                sysKm_ = pCentre + build::parcelToWorldKm(ap.frame, end);
                altitudeKm_ = std::min(altitudeKm_, planets_->altitude(nearPlanet_, sysKm_));
                if (normal.y > 0.7) landed_ = true;
                anyHit = true;
            }
        }
    }
    if (anyHit && !shipTouching_) synth_->trigger(Sound::Land);
    shipTouching_ = anyHit;
}

bool Game::shipIsHere() const {
    return parked_.valid && inSystem_ && parked_.galaxy == frame_.cell && parked_.system == system_.id;
}

std::vector<Quat> Game::spins() const {
    std::vector<Quat> all;
    if (!inSystem_ || !planets_) return all;
    for (const Planet& p : system_.planets) all.push_back(spin(p.index));
    return all;
}

// The clock moves on by itself: at the pace of the server for everyone who plays on it, at the
// game's own pace otherwise. How much of its planet's turn the ship takes is settled first: all of it
// on the ground and in the low air, none in a jump, and a share that changes smoothly in between.
void Game::advanceClock(double dt) {
    if (inSystem_ && nearPlanet_ >= 0) {
        const bool held = onFoot_ || landed_;
        const double wanted = held ? 1.0 : (drive_ == Drive::Hyper || falling_ ? 0.0 : carriedShare(system_.planets[size_t(nearPlanet_)], altitudeKm_));
        carried_ = carried_ < 0 || held ? wanted : carried_ + clampd(wanted - carried_, -2.0 * dt, 2.0 * dt);
    } else {
        carried_ = -1;
    }
    setClock(sharedClock() ? netClient_->worldClock() : clock_ + dt * clockRate_);
}

void Game::setClock(double clock) {
    const std::vector<Quat> before = spins();
    clock_ = clock;
    if (planets_) planets_->setClock(clock_);
    carryWithPlanets(before);
}

// Turns what the planets carry from where their spin had it (`before`, one rotation per planet of
// the system) to where it has it now: the parked ship, what is built, the place the demonstration
// lands on, and, near a planet, the player, with the share of the turn that reaches that height.
// On the ground that share is the whole turn, so that someone who stands still stays on the same
// stone while the sun goes round; high in orbit it is none, and the planet is seen turning.
void Game::carryWithPlanets(const std::vector<Quat>& before) {
    if (!inSystem_ || before.size() != system_.planets.size()) return;
    settleParked(&before);
    turnParcelFrames();
    auto turnOf = [&](int planet) { return (spin(planet) * before[size_t(planet)].conjugate()).normalized(); };
    if (tour_ == Tour::Descent && tourPlanet_ >= 0 && tourPlanet_ < int(system_.planets.size())) tourEndDir_ = turnOf(tourPlanet_).rotate(tourEndDir_);
    if (nearPlanet_ < 0) return;
    const Planet& p = system_.planets[size_t(nearPlanet_)];
    const double share = carried_ >= 0 ? carried_ : (onFoot_ || landed_ ? 1.0 : carriedShare(p, altitudeKm_));
    if (share <= 0) return;
    Quat turn = turnOf(nearPlanet_);
    if (share < 1) {
        // A part of the turn: about the same axis, by that share of the angle.
        const dvec3 axis(turn.x, turn.y, turn.z);
        const double sine = length(axis);
        if (sine < 1e-15) return;
        const double angle = 2.0 * std::atan2(sine, std::fabs(turn.w));
        turn = Quat::axisAngle(axis / (turn.w < 0 ? -sine : sine), angle * share);
    }
    auto carry = [&](dvec3& atKm) { atKm = p.posKm + turn.rotate(atKm - p.posKm); };
    carry(sysKm_);
    rot_ = (turn * rot_).normalized();
    lastRot_ = (turn * lastRot_).normalized();
    footHeading_ = turn.rotate(footHeading_);
    shipVelDir_ = turn.rotate(shipVelDir_);
    if (leavingShip_ > 0) {
        carry(leaveFromKm_);
        carry(leaveToKm_);
        leaveHeadFrom_ = turn.rotate(leaveHeadFrom_);
        leaveHeadTo_ = turn.rotate(leaveHeadTo_);
    }
    if (shipArriving_ > 0) {
        carry(arriveFromKm_);
        carry(arriveToKm_);
        arriveRot_ = (turn * arriveRot_).normalized();
    }
    gal_ = system_.starPos + sysKm_ / kLyKm;
}

// The parked ship stands on its planet. parked_ holds it in the frame of the system, which is right
// for one reading of the clock only; so its place on the planet is kept too, in the planet's own
// frame, and parked_ is set from it each time the clock moves: it does not drift, however long it
// waits. A parked_ that is no longer what was written here has been given a new place by the game
// (the pilot left the ship, or called it): that place is the one that counts, and it is the place
// of the moment before the clock moved (`before`; null when the clock has not moved).
void Game::settleParked(const std::vector<Quat>* before) {
    if (!shipIsHere() || parked_.planet < 0 || parked_.planet >= int(system_.planets.size())) return;
    const Planet& p = system_.planets[size_t(parked_.planet)];
    const Quat now = spin(parked_.planet);
    auto same = [](const Quat& a, const Quat& b) { return a.w == b.w && a.x == b.x && a.y == b.y && a.z == b.z; };
    const bool moved = parked_.posKm.x != parkedSeenKm_.x || parked_.posKm.y != parkedSeenKm_.y || parked_.posKm.z != parkedSeenKm_.z ||
                       !same(parked_.rot, parkedSeenRot_);
    if (moved) {
        const Quat was = (before && before->size() == system_.planets.size() ? (*before)[size_t(parked_.planet)] : now).conjugate();
        parkedBodyKm_ = was.rotate(parked_.posKm - p.posKm);
        parkedBodyRot_ = (was * parked_.rot).normalized();
    }
    parked_.posKm = parkedSeenKm_ = p.posKm + now.rotate(parkedBodyKm_);
    parked_.rot = parkedSeenRot_ = (now * parkedBodyRot_).normalized();
}

// For scripted checks: prints once a second where the pilot and the parked ship stand on the ground
// of the nearest planet, in that planet's own frame (metres from where each stood at the first
// line) and, on a gate world, in the metres of the site. Someone who stands still must stay at zero
// while the hour goes by.
void Game::tracePlace() {
    if (!inSystem_ || nearPlanet_ < 0 || time_ - traceTime_ < 1.0) return;
    static bool first = true;
    static dvec3 pilotFrom, shipFrom;
    const Planet& p = system_.planets[size_t(nearPlanet_)];
    const Quat toBody = spin(nearPlanet_).conjugate();
    const dvec3 pilot = toBody.rotate(sysKm_ - p.posKm);
    const bool ship = shipIsHere() && parked_.planet == nearPlanet_;
    const dvec3 shipAt = ship ? toBody.rotate(parked_.posKm - p.posKm) : dvec3();
    if (first) {
        pilotFrom = pilot;
        shipFrom = shipAt;
        first = false;
    }
    traceTime_ = time_;
    const dvec3 moved = (pilot - pilotFrom) * 1000.0, shipMoved = (shipAt - shipFrom) * 1000.0;
    std::printf("place t=%6.1f s  clock=%9.1f  hour=%s  alt=%.4f km  carried=%.2f  pilot moved %.4f m (%.4f %.4f %.4f)", time_, clock_,
                hourText(nearPlanet_, sysKm_).c_str(), altitudeKm_, carried_, length(moved), moved.x, moved.y, moved.z);
    if (nearPlanet_ == sitePlanet_) {
        const dvec3 m = toSiteM(sysKm_);
        std::printf("  site %.3f %.3f %.3f", m.x, m.y, m.z);
    }
    if (ship) std::printf("  ship moved %.4f m", length(shipMoved));
    std::printf("  sun %.3f\n", dot(normalize(sysKm_ - p.posKm), normalize(-p.posKm)));
    std::fflush(stdout);
}

std::string Game::hourText(int planet, const dvec3& posKm) const {
    const Planet& p = system_.planets[size_t(planet)];
    const double hour = solarHour(p, clock_, spin(planet).conjugate().rotate(normalize(posKm - p.posKm)));
    const int minutes = int(std::lround(hour * 60.0)) % (24 * 60);
    return fmt("%02d:%02d", minutes / 60, minutes % 60);
}

// The hour a scene starts at: the one asked with --time-of-day, or the one the scene needs (a city
// by day in the morning, a city by night after midnight). The clock is moved to the next time it is
// that hour at the place: the gate of the scene's world if it has one, the ground under the ship
// otherwise. What stands on the ground turns with it, and so stays where the scene put it.
void Game::setSceneHour() {
    double hour = opt_.timeOfDay;
    if (hour < 0 && opt_.planetType == "nightcity") hour = 0.5;
    const bool footScene = opt_.scene == "city" || opt_.scene == "gate" || opt_.scene == "gatetour" || opt_.scene == "ship" || opt_.scene == "portrait";
    // The scenes on foot in a city have their own light (see placeScene); the others see it in the morning.
    if (hour < 0 && opt_.planetType == "city" && !footScene) hour = 10.0;
    if (hour < 0) return;
    hour = std::fmod(std::fmod(hour, 24.0) + 24.0, 24.0);
    if (tour_ == Tour::Start) {
        // The demonstration has not reached its world yet: the hour is that of its gate. Unless one
        // was asked, it starts early in the morning (or in the evening), so that the minute of
        // flight and the walk to the gate, which are hours on a world that turns fast, all pass by
        // day (or by night).
        const StarSystem sys = generateSystem(*galaxy_, tourStar_.id, tourStar_.star);
        if (tourPlanet_ < 0 || tourPlanet_ >= int(sys.planets.size())) return;
        const Planet& p = sys.planets[size_t(tourPlanet_)];
        const Terrain there(p);
        if (!there.hasSite()) return;
        const double start = opt_.timeOfDay >= 0 ? hour : (opt_.planetType == "nightcity" ? 19.5 : 7.5);
        clock_ = clockAtSolarHour(p, there.siteDir(), start, clock_);
        planets_->setClock(clock_);
        return;
    }
    if (!inSystem_) return;
    const int planet = nearPlanet_ >= 0 ? nearPlanet_ : sitePlanet_;
    if (planet < 0) return;
    const Planet& p = system_.planets[size_t(planet)];
    const Terrain* there = planets_->terrain(planet);
    const dvec3 place = there->hasSite() ? there->siteDir() : spin(planet).conjugate().rotate(normalize(sysKm_ - p.posKm));
    carried_ = -1;
    setClock(clockAtSolarHour(p, place, hour, clock_));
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
    buildMode_ = false;
    buildPreview_.reset();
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
        buildMode_ = false;
        buildPreview_.reset();
        dialUi_ = true;
        dialled_.clear();
        synth_->trigger(Sound::Click);
        return;
    }
    if (shipIsHere() && length(parked_.posKm - sysKm_) * 1000.0 < kBoardRangeM) boardShip();
}

std::string Game::footPrompt() const {
    const std::string use = keyName(settings_.key[int(Action::Interact)]);
    const std::string land = "    " + keyName(settings_.key[int(Action::ClaimParcel)]) + ": claim parcel    " +
                             keyName(settings_.key[int(Action::BuildMode)]) + ": build";
    if (dialUi_) return "Type or click seven symbols    Backspace: erase    " + use + ": close";
    if (buildMode_) {
        const auto* pd = build::getPrefab(buildPrefab_);
        const std::string pName = pd ? pd->name : "?";
        const std::string status = buildPreview_ ? (buildPreview_->valid ? "OK" : buildPreview_->reason) : "Move inside your parcel";
        return fmt("BUILD [%u:%s | %s] (%s)   LMB: place   Backspace: del   Q/R: rot   -/=/Wheel: prefab   M: mat   %s/Esc: exit",
                   unsigned(buildPrefab_ + 1), pName.c_str(), builtMaterialName(buildMaterial_), status.c_str(),
                   keyName(settings_.key[int(Action::BuildMode)]).c_str());
    }
    // In the tunnel there is nothing to do; out of it, the arrival is told for a few seconds, and a
    // gate opened from the far side for someone else has nothing to say to the walker.
    if (gateTransit_ > 0) return "";
    if (gate_ == GateState::Open && gateIncoming_ && time_ - gateExitTime_ < kArrivedNoticeSeconds) return "You have arrived";
    if (gate_ == GateState::Open && !gateIncoming_) return "The gate is open - walk through it";
    if (gate_ == GateState::Dialling) return "Dialling...";
    if (sitePlanet_ >= 0 && nearPlanet_ == sitePlanet_ && length(toSiteM(sysKm_) - dvec3(0, kEyeM, -kConsoleDistanceM - 1.2)) < kConsoleRangeM)
        return use + ": use the dialling console" + land;
    if (shipIsHere() && length(parked_.posKm - sysKm_) * 1000.0 < kBoardRangeM)
        return use + ": board the ship" + land;
    auto key = [&](Action a) { return keyName(settings_.key[int(a)]); };
    return key(Action::Forward) + key(Action::Left) + key(Action::Back) + key(Action::Right) + ": walk    " + key(Action::Fast) +
           ": run    " + key(Action::CallShip) + ": call ship    " + key(Action::ClaimParcel) + ": parcel    " +
           key(Action::BuildMode) + ": build    " + key(Action::Chat) + ": chat";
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
    } else if (!dialUi_ && !chatInput_ && tour_ == Tour::Off) {
        const dvec3 side = normalize(cross(footHeading_, up));
        dvec3 move;
        if (held(Action::Forward)) move += footHeading_;
        if (held(Action::Back)) move -= footHeading_;
        if (held(Action::Right)) move += side;
        if (held(Action::Left)) move -= side;
        // For scripted checks: the walker goes straight ahead at a set speed, as if a key were held.
        if (opt_.walkMS != 0 && !dialUi_ && !chatInput_ && tour_ == Tour::Off) move += footHeading_ * (opt_.walkMS > 0 ? 1.0 : -1.0);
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
    if (!activeParcels_.empty()) {
        for (const ActiveParcel& ap : activeParcels_) {
            if (ap.collision.boxCount() == 0) continue;
            dvec3 m = build::worldKmToParcel(ap.frame, wanted - p.posKm);
            if (std::hypot(m.x, m.z) < double(ap.record.radiusM) + 20.0) {
                const dvec3 out = ap.collision.pushWalkerOut({m.x, m.y - kEyeM, m.z}, 0.4);
                m.x = out.x;
                m.z = out.z;
                wanted = p.posKm + build::parcelToWorldKm(ap.frame, m);
            }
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
        } else if (floorKm > heightKm && floorKm - heightKm < 0.0006) {
            // Up a step (those of the gate's platform are 0.4 m): the eyes rise over a few frames
            // instead of jumping up with the feet.
            heightKm += (floorKm - heightKm) * std::min(1.0, 8.0 * dt);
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

    // Walking into the open gate. A gate that receives a call only lets travellers out: its surface
    // stops whoever walks into it.
    if (gate_ == GateState::Open && gateOpen_ > 0.3 && nearPlanet_ == sitePlanet_ && gateTransit_ <= 0) {
        const dvec3 was = toSiteM(before), now = toSiteM(sysKm_);
        // The surface is entered a little before the eye reaches it: closer, the near plane, whose
        // corners lie up to 0.7 m from the eye, would cut it and show the plaza behind the ring.
        const bool crossed = (was.z < 0) != (now.z < 0) || std::fabs(now.z) < 0.8;
        if (crossed && std::hypot(now.x, now.y - kGateCentreHeightM) < 3.9) {
            if (!gateIncoming_ && gateOpen_ > 0.9) travelThroughGate();
            else if (gateIncoming_) {
                sysKm_ = before;
                if (time_ - gateMessageTime_ > 3.0) {
                    gateMessage_ = "This gate only receives: dial out from its console";
                    gateMessageTime_ = time_;
                }
            }
        }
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
                // Whether it is day at that gate is told when the list is shown: its world turns.
                addressBook_.push_back({a, planet.name + (planet.city ? "  city" : ""), planet.city, planet, Terrain(planet).siteDir()});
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
    dialTarget_.reset();
    {
        GateAddress address;
        for (int i = 0; i < kGateLength; ++i) address.symbol[size_t(i)] = dialled_[size_t(i)];
        CellKey cell;
        GateWorld world;
        if (decodeGateAddress(address, cell) && gateWorldOfCell(*galaxy_, cell, world) && !(world.star == system_.id))
            dialTarget_ = PlanetKey{frame_.cell, world.star, world.planet};
    }
    startBandTurn();
}

void Game::sendGateEvent(net::GateEventKind kind) {
    if (!dialTarget_ || !netClient_ || netClient_->state() != net::ConnectionState::Connected) return;
    netClient_->sendGateEvent({PlanetKey{frame_.cell, system_.id, sitePlanet_}, *dialTarget_, kind, uint8_t(locks_)});
}

// A call coming in to the gate of this system: its locks close one by one as the far side's do, then
// the surface forms. It only receives: nobody can go back through it.
void Game::receiveGateEvent(const net::GateEventMsg& event) {
    if (!inSystem_ || sitePlanet_ < 0 || event.to != PlanetKey{frame_.cell, system_.id, sitePlanet_}) return;
    if (gate_ == GateState::Dialling || (gate_ == GateState::Open && !gateIncoming_)) return;   // busy dialling out
    switch (event.kind) {
        case net::GateEventKind::Lock:
            gate_ = GateState::Idle;
            locks_ = std::clamp(int(event.locks), 1, kGateLength);
            clamping_ = true;
            lockFlash_ = 1.0;
            shownAddress_.clear();
            synth_->trigger(Sound::GateLock);
            break;
        case net::GateEventKind::Open:
            gate_ = GateState::Open;
            gateIncoming_ = true;
            gateClosing_ = false;
            gateOpen_ = 0;
            gateAge_ = 0;
            gateHold_ = kGateOpenSeconds + 5.0;     // the far side closes it
            locks_ = kGateLength;
            synth_->trigger(Sound::GateOpen);
            break;
        case net::GateEventKind::Close:
            if (gate_ == GateState::Open) {
                gate_ = GateState::Idle;
                gateClosing_ = true;
                synth_->trigger(Sound::GateClose);
            }
            locks_ = 0;
            break;
    }
}

// Sets the band turning to bring the next sign of the address under the next lock.
void Game::startBandTurn() {
    bandFrom_ = bandTurn_ - std::floor(bandTurn_);
    bandTurn_ = bandFrom_;
    bandTravel_ = gateBandTravel(bandFrom_, shownAddress_[size_t(locks_)], locks_);
    turnSeconds_ = 1.1 + 1.8 * std::fabs(bandTravel_);
    clamping_ = false;
    gateTimer_ = 0;
}

// What the traveller sees of the real way through the veil of a gate's tunnel, `inside` seconds into
// it. The way is run at an even pace, so that the far side, reached half-way through the time, is
// also half-way along it. Each star met grows out of the mouth as it nears and sweeps past when the
// traveller goes by it, on its own side of the way; it is seen as it would be in perspective, with the
// distance ahead taken as the time left to it, so that it is seen to come even on a way across the
// galaxy. The far end of the tunnel swings away from a near star, and the galaxy's band lies where the
// plane of the disk is seen from the way.
void Game::setTunnelStars(double inside) {
    constexpr int kMaxShown = 32;   // as many as uPathAt holds
    static_assert(kPathStarCap <= size_t(kMaxShown));
    float at[kMaxShown * 4] = {}, tint[kMaxShown * 3] = {};
    int shown = 0;
    double bendX = 0, bendY = 0;
    const double total = std::max(gateTransitSeconds_, 1e-3);
    const double progress = gateTransit_ > 0 ? clampd(inside / total, 0.0, 1.0) : 0.0;
    if (gateTransit_ > 0) {
        for (const PathStar& star : pathStars_) {
            const double left = star.along * total - inside;   // seconds until the traveller goes by it
            const double sx = dot(star.offset, pathRight_), sy = dot(star.offset, pathUp_);
            const double side = std::max(std::hypot(sx, sy), 1e-9);
            const double near = std::min(side / kPathStarRadiusLy, 1.0);   // 0 on the line .. 1 at the edge
            // A star close to the line comes out of the mouth later and sweeps past faster.
            if (left > 0.02) {
                const double reach = (0.09 + 0.26 * near) / left;   // how far from the centre it is seen
                const double rise = smoothstep(0.012, 0.06, reach);
                if (rise > 0 && reach < 2.5 && shown < kMaxShown) {
                    // Its size grows with its true radius and as it nears; its light with how bright it
                    // would be at its closest, both held within what stays readable.
                    const double size = 0.003 + clampd(0.055 * std::pow(std::max(star.radius, 0.01), 0.3), 0.02, 0.12) * reach;
                    const double light = clampd(1.15 + 0.35 * std::log10(std::max(star.lum, 1e-6) / std::pow(std::max(side, 0.3), 2.0)), 0.45, 2.4);
                    float rgb[3];
                    starLightRgb(star.temp, rgb);
                    at[shown * 4 + 0] = float(sx / side * reach);
                    at[shown * 4 + 1] = float(sy / side * reach);
                    at[shown * 4 + 2] = float(std::min(size, 0.4));
                    at[shown * 4 + 3] = float(light * rise);
                    for (int c = 0; c < 3; ++c) tint[shown * 3 + c] = rgb[c];
                    ++shown;
                }
            }
            // The way bends away from it while it nears, most for a bright star close to the line.
            const double swerve = (1.0 - 0.7 * near) * clampd(0.6 + 0.15 * std::log10(std::max(star.lum, 1e-4)), 0.3, 1.2) *
                                  std::exp(-std::pow((left - 0.7) / 1.0, 2.0));
            bendX -= sx / side * swerve * 0.22;
            bendY -= sy / side * swerve * 0.22;
        }
        // A slow wander of its own, so that the way is never quite straight.
        const double rush = inside * 8.0;
        bendX += 0.08 * std::sin(rush * 0.31) + 0.04 * std::sin(rush * 0.83 + 1.3);
        bendY += 0.06 * std::cos(rush * 0.27 + 0.4) + 0.03 * std::sin(rush * 0.71);
        const double bend = std::hypot(bendX, bendY);
        if (bend > 0.32) {
            bendX *= 0.32 / bend;
            bendY *= 0.32 / bend;
        }
    }
    // The plane of the galaxy (y = 0), seen from the way: its normal in the traveller's frame. Above
    // the disk its band sinks below the way, the more so the higher.
    const dvec3 here = pathFrom_ + (pathTo_ - pathFrom_) * progress;
    const dvec3 normal(0.0, 1.0, 0.0);
    const double height = pathGalaxy_ ? std::tanh(here.y / (2.0 * pathGalaxy_->params().diskScaleHeight)) * 0.5 : 0.0;
    glUniform4f(glGetUniformLocation(tonemapProgram_, "uBand"), float(dot(normal, pathRight_)), float(dot(normal, pathUp_)),
                float(dot(normal, pathFwd_)), float(height));
    // As many streaking stars as the real crowd round the way: as many as near the Sun at one half.
    constexpr double kSunNeighbourhood = 0.0037;   // stars per cubic light-year
    const double crowd = pathGalaxy_ ? clampd(0.5 + 0.18 * std::log2(std::max(pathGalaxy_->density(here), 1e-9) / kSunNeighbourhood), 0.0, 1.0) : 0.5;
    setFloat(tonemapProgram_, "uCrowd", crowd);
    glUniform2f(glGetUniformLocation(tonemapProgram_, "uBend"), float(bendX), float(bendY));
    glUniform1i(glGetUniformLocation(tonemapProgram_, "uPathCount"), shown);
    glUniform4fv(glGetUniformLocation(tonemapProgram_, "uPathAt"), kMaxShown, at);
    glUniform3fv(glGetUniformLocation(tonemapProgram_, "uPathTint"), kMaxShown, tint);
}

// How long the tunnel to a world takes. The longer the way between the two stars, the longer the
// tunnel: the time grows with the logarithm of the distance, from the 64 light-years between
// neighbouring cells to the galaxy's diameter.
double Game::transitSecondsTo(const GateWorld& dest) const {
    const double ly = length(Galaxy::starPosition(dest.star.cell, dest.starData) - system_.starPos);
    const double reach = std::log(std::max(ly, 64.0) / 64.0) / std::log(std::max(2.0 * galaxy_->radius(), 128.0) / 64.0);
    return clampd(kTransitMinSeconds + kTransitSpanSeconds * reach, kTransitMinSeconds, kTransitMaxSeconds);
}

// The search for the stars of the way to the world just dialled: about two for every second of the
// tunnel, so that they come one after another rather than in a crowd.
void Game::startPathStars() {
    pathGalaxy_ = galaxy_;
    pathFrom_ = system_.starPos;
    pathTo_ = Galaxy::starPosition(gateDest_.star.cell, gateDest_.starData);
    const size_t cap = size_t(clampd(std::round(transitSecondsTo(gateDest_) * 2.0), 6.0, double(kPathStarCap)));
    pathSearch_ = PathStarSearch(*pathGalaxy_, pathFrom_, pathTo_, kPathStarRadiusLy, cap);
    pathSearching_ = true;
    pathStars_.clear();
}

// A couple of milliseconds of that search, the first cells being those of the beginning of the way.
void Game::stepPathStars() {
    if (!pathSearching_) return;
    // A gate that closes unused, or a tunnel left, needs it no more.
    if (gateTransit_ <= 0 && (gate_ != GateState::Open || gateIncoming_)) {
        pathSearching_ = false;
        return;
    }
    if (pathSearch_.done()) return;
    const auto start = std::chrono::steady_clock::now();
    while (!pathSearch_.step(1) && std::chrono::steady_clock::now() - start < std::chrono::microseconds(1500)) {}
    pathStars_ = pathSearch_.result();
}

void Game::updateGate(double dt) {
    stepPathStars();
    // In the tunnel between two gates: the far side is reached half-way, and the traveller steps out
    // of it at the end, which sends a ring across the surface.
    if (gateTransit_ > 0) {
        const double before = gateTransit_;
        gateTransit_ = std::max(0.0, gateTransit_ - dt);
        if (before > gateTransitSeconds_ * 0.5 && gateTransit_ <= gateTransitSeconds_ * 0.5) arriveThroughGate();
        if (gateTransit_ <= 0) {
            gateExitTime_ = time_;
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
                sendGateEvent(net::GateEventKind::Lock);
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
                    startPathStars();
                    gate_ = GateState::Open;
                    gateIncoming_ = false;
                    gateClosing_ = false;
                    gateOpen_ = 0;
                    gateAge_ = 0;
                    gateHold_ = kGateOpenSeconds;
                    synth_->trigger(Sound::GateOpen);
                    sendGateEvent(net::GateEventKind::Open);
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
            if (!gateIncoming_) sendGateEvent(net::GateEventKind::Close);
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
    gateTransitSeconds_ = transitSecondsTo(gateDest_);
    gateTransit_ = gateTransitSeconds_;
    // The tunnel is seen as the traveller looked on stepping in: straight ahead along the way, the
    // head kept up.
    if (!pathSearching_) startPathStars();
    pathFwd_ = normalize(pathTo_ - pathFrom_);
    pathRight_ = cross(pathFwd_, viewBasis().up);
    if (length(pathRight_) < 1e-6) pathRight_ = cross(pathFwd_, dvec3(1, 0, 0));
    pathRight_ = normalize(pathRight_);
    pathUp_ = cross(pathRight_, pathFwd_);
    const dvec3 at = toSiteM(sysKm_);
    rippleAge_ = 0;
    rippleAt_[0] = float(at.x);
    rippleAt_[1] = float(at.y - 0.7 - kGateCentreHeightM);
    synth_->trigger(Sound::GateTravel);
}

// Steps out of the gate of the world that was dialled.
void Game::arriveThroughGate() {
    const GateWorld dest = gateDest_;
    // A ship called just before stepping in lands where it was going, on the world left behind,
    // rather than go on flying among the coordinates of the new one.
    if (shipArriving_ > 0) {
        shipArriving_ = 0;
        parked_.posKm = arriveToKm_;
        parked_.rot = arriveRot_;
    }
    leaveSystem();
    gal_ = Galaxy::starPosition(dest.star.cell, dest.starData);
    enterSystem({dest.star, dest.starData, gal_, 0.0, 0.0});
    nearPlanet_ = dest.planet;
    syncCurrentPlanetState();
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
    gateHold_ = 4.0 + gateTransitSeconds_ * 0.5;
    locks_ = kGateLength;
    lockMove_.fill(1.0f);
}

void Game::onChar(GLFWwindow* w, unsigned int codepoint) {
    auto* g = static_cast<Game*>(glfwGetWindowUserPointer(w));
    ++g->inputEvents_;
    if (g->swallowNextChar_) {
        g->swallowNextChar_ = false;
        return;
    }
    if (g->menu_ == Menu::Multiplayer && g->menuItem_ <= 1) {
        // The address takes letters, digits, dots, colons and dashes; the name no spaces.
        std::string& field = g->menuItem_ == 0 ? g->serverText_ : g->nameText_;
        const bool fits = g->menuItem_ == 0 ? (std::isalnum(int(codepoint)) || codepoint == '.' || codepoint == ':' || codepoint == '-')
                                            : (codepoint > 32 && codepoint <= 126);
        if (codepoint < 128 && fits && field.size() < 40) field += char(codepoint);
        return;
    }
    if (g->chatInput_) {
        if (g->menu_ == Menu::Closed && codepoint >= 32 && codepoint <= 126 && g->chatDraft_.size() < kMaxChatLen) {
            g->chatDraft_ += char(codepoint);
        }
        return;
    }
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
    arriveFacingCity_ = -1;     // set again by the caller when the jump goes to a city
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
std::optional<dvec3> Game::citySiteKm() const {
    if (!inSystem_ || sitePlanet_ < 0 || !citySiteKnown(sitePlanet_)) return std::nullopt;
    const Terrain* terrain = planets_->terrain(sitePlanet_);
    if (!terrain || !terrain->hasSite()) return std::nullopt;
    return siteFrame().originKm;
}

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
    // A gate world whose city is known: the jump ends high above it, a little to its south, and the
    // ship comes out looking at it.
    if (target_->kind == Target::Kind::Planet && target_->planetIndex == sitePlanet_) {
        if (const std::optional<dvec3> city = citySiteKm()) {
            const Planet& p = system_.planets[size_t(sitePlanet_)];
            auto above = [&](const SiteFrame& f) { return p.posKm + normalize(f.up * 1.35 - f.north * 0.45) * (p.radiusKm * 1.5); };
            const dvec3 vectorKm = above(siteFrame()) - sysKm_;
            if (length(vectorKm) > p.radiusKm * 0.2) {
                startJumpBy(vectorKm / kLyKm, target_->name);
                if (drive_ == Drive::Charging) {
                    arriveFacingCity_ = sitePlanet_;
                    // The planet turns during the jump: the way out is above where the city will be then.
                    const double rate = sharedClock() ? kGameSecondsPerSecond : clockRate_;
                    const Quat then = planetSpin(p, clock_ + (kChargeSeconds + hyperDuration_) * rate);
                    hyperVector_ = (above(siteFrame(then)) - sysKm_) / kLyKm;
                }
            }
            return;
        }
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
            // From among its planets, a jump to the star goes close: three radii, where its disc takes two
            // thirds of the height of the view (at ten it took a fifth, and the star looked small).
            // From further out the jump still ends at the edge of the system, for the view of the whole.
            if (sys.star.cls != StarClass::BlackHole && inSystem_ && system_.id == target_->star.id && length(sysKm_) < 3.0 * arriveKm) arriveKm = starKm * 3.0;
            if (sys.star.cls == StarClass::BlackHole) {
                // A black hole is too large to be approached on normal engines: light itself takes
                // minutes to cross what is left. The first jump ends where its disc fills the view, safely
                // outside its pull and its tides; each further jump halves the distance, down to a
                // quarter outside the danger zone.
                const BlackHoleModel model = holeModel(target_->star.id, sys.star.mass);
                arriveKm = starKm * model.arrivalRs;
                if (inSystem_ && system_.id == target_->star.id) arriveKm = std::max(starKm * model.closestRs, std::min(arriveKm, 0.5 * length(sysKm_)));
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

BlackHoleModel Game::holeModel(const StarId& id, double mass) const {
    const bool central = galaxy_->isCentralBlackHole(id);
    BlackHoleModel m = blackHoleModel(mass, hashCombine(galaxy_->seed(), CellKeyHash{}(id.cell), uint64_t(id.index)), central,
                                      central && galaxy_->params().isMilkyWay);
    if (opt_.bhSpin >= 0.0) {
        m.spin = opt_.bhSpin;
        m.discInner = 0.5 * kerrIsco(m.spin);
    }
    return m;
}

dvec3 Game::blackHoleDiskNormal() const {
    Rng rng(hashCombine(galaxy_->seed(), CellKeyHash{}(system_.id.cell), uint64_t(system_.id.index), 0x4449534Bull));
    return normalize(dvec3(rng.range(-0.4, 0.4), 1.0, rng.range(-0.4, 0.4)));
}

// Speed of the falling ship, as a fraction of c, past the observers at rest where it is: dropped from
// rest at fallStartRs_, beta^2 = (1/r - 1/r0) / (1 - 1/r0) (Schwarzschild radii).
double Game::fallSpeed() const {
    if (!falling_) return 0.0;
    const double d = std::max(length(sysKm_) / blackHoleRadiusKm(), 1.0001), from = std::max(fallStartRs_, d + 1e-6);
    return std::sqrt(std::max(0.0, (1.0 / d - 1.0 / from) / (1.0 - 1.0 / from)));
}

// Gravity of the black hole of the current system. Inside its danger radius the ship drifts inwards, at most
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
        rot_ = quatLookAt(normalize(b.fwd + (normalize(-sysKm_) - b.fwd) * std::min(1.0, 4.0 * dt)), b.up);
        flash_ = saturate((u - 0.75) / 0.25);
        if (u >= 1.0) ejectThroughWormhole();
    } else if (d < kCaptureRadius) {
        falling_ = true;
        fallTime_ = 0;
        fallStartRs_ = d;
        drive_ = Drive::Normal;
        synth_->trigger(Sound::Capture);
    } else if (const double danger = blackHole().dangerRs; d < danger) {
        danger_ = true;
        double pullKmS = std::min(0.35 * (danger - d) / (danger - kCaptureRadius) * length(sysKm_), 0.5 * kLightSpeedKmS);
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

void Game::onCursorPos(GLFWwindow* w, double x, double y) {
    auto* g = static_cast<Game*>(glfwGetWindowUserPointer(w));
    g->winCursorX_ = x;
    g->winCursorY_ = y;
}

void Game::onWindowSize(GLFWwindow* w, int width, int height) {
    auto* g = static_cast<Game*>(glfwGetWindowUserPointer(w));
    g->winW_ = width;
    g->winH_ = height;
}

void Game::onIconify(GLFWwindow* w, int iconified) { static_cast<Game*>(glfwGetWindowUserPointer(w))->iconified_ = iconified == GLFW_TRUE; }

void Game::onWindowPos(GLFWwindow* w, int, int) { static_cast<Game*>(glfwGetWindowUserPointer(w))->windowMoved_ = true; }

void Game::onFramebufferSize(GLFWwindow* w, int width, int height) {
    auto* g = static_cast<Game*>(glfwGetWindowUserPointer(w));
    g->newFbW_ = width;
    g->newFbH_ = height;
}

// Where the cursor is now, asked of the window system: after the cursor was captured or let go, when
// the position kept from the events may not have caught up yet.
void Game::readCursor(GLFWwindow* w, double& x, double& y) {
    glfwGetCursorPos(w, &winCursorX_, &winCursorY_);
    x = winCursorX_;
    y = winCursorY_;
}

void Game::onScroll(GLFWwindow* w, double, double dy) {
    auto* g = static_cast<Game*>(glfwGetWindowUserPointer(w));
    ++g->inputEvents_;
    if (g->menu_ != Menu::Closed || g->chatInput_) return;
    if (g->bookmarkListOpen() && g->overBookmarkHud(g->cursorX_, g->cursorY_)) {   // the wheel scrolls the list
        g->bookmarkScroll_ = std::max(0, g->bookmarkScroll_ - (dy > 0 ? 1 : (dy < 0 ? -1 : 0)));
        return;
    }
    if (g->buildMode_ && g->onFoot_ && !g->dialUi_) {
        const int step = dy > 0 ? 1 : (dy < 0 ? -1 : 0);
        g->buildPrefab_ = uint16_t((int(g->buildPrefab_) + step + kPrefabCount) % kPrefabCount);
        if (const auto* pd = build::getPrefab(g->buildPrefab_)) g->buildMaterial_ = pd->defaultMaterial;
        return;
    }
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
    readCursor(window_, lastX_, lastY_);
}

// The direction the picture is drawn along. In flight it is the ship's attitude turned by the angles
// of the free look; on foot, the walker's look, rolling a little with the steps.
Quat Game::viewRotation() const {
    if (onFoot_) return (rot_ * Quat::axisAngle({0, 0, 1}, 0.006 * footBobAmount_ * std::sin(footBob_))).normalized();
    return (rot_ * Quat::axisAngle({0, 1, 0}, camYaw_) * Quat::axisAngle({1, 0, 0}, camPitch_)).normalized();
}

void Game::onMouseButton(GLFWwindow* w, int button, int action, int) {
    auto* g = static_cast<Game*>(glfwGetWindowUserPointer(w));
    ++g->inputEvents_;
    if (g->chatInput_) return;
    if (g->menu_ != Menu::Closed) {
        if (button == GLFW_MOUSE_BUTTON_LEFT && action == GLFW_PRESS) {
            g->menuPointer();
            g->menuClick();
        }
        return;
    }
    if (button == GLFW_MOUSE_BUTTON_LEFT && action == GLFW_PRESS) {
        double x, y;
        g->pointerPosition(x, y);
        if (g->bookmarkHudClick(x, y)) return;
    }
    if (button == GLFW_MOUSE_BUTTON_RIGHT) {
        // Held: the mouse steers the ship, or the walker's look.
        g->looking_ = action == GLFW_PRESS;
        glfwSetInputMode(w, GLFW_CURSOR, g->looking_ || g->mouseLook_ || g->orbiting_ ? GLFW_CURSOR_DISABLED : GLFW_CURSOR_NORMAL);
        g->readCursor(w, g->lastX_, g->lastY_);
    } else if (button == GLFW_MOUSE_BUTTON_LEFT) {
        // A click selects what is under the cursor; a drag turns the camera round the ship (see handleInput).
        if (action == GLFW_PRESS) {
            g->leftDown_ = true;
            g->leftDragPx_ = 0;
        } else if (g->leftDown_) {
            if (!g->orbiting_) g->clickPending_ = true;
            g->leftDown_ = g->orbiting_ = false;
            glfwSetInputMode(w, GLFW_CURSOR, g->looking_ || g->mouseLook_ ? GLFW_CURSOR_DISABLED : GLFW_CURSOR_NORMAL);
            g->readCursor(w, g->lastX_, g->lastY_);
        }
    } else if (button == GLFW_MOUSE_BUTTON_MIDDLE && action == GLFW_PRESS) {
        if (g->buildMode_ && g->onFoot_ && !g->dialUi_) g->removeAimedStructure();
        else g->camRecentre_ = true;
    }
}

void Game::onKey(GLFWwindow* w, int key, int, int action, int) {
    auto* g = static_cast<Game*>(glfwGetWindowUserPointer(w));
    ++g->inputEvents_;
    if (g->chatInput_) {
        if (action == GLFW_PRESS || action == GLFW_REPEAT) g->handleChatKey(key);
        return;
    }
    if (action != GLFW_PRESS) return;
    if (g->menu_ != Menu::Closed) {
        g->menuKey(key);
        return;
    }
    // One owner for each key (see game/input_focus.h): the open bookmarks list takes its keys before
    // the game, and the console's symbols are typed (onChar), not taken as actions as well.
    const KeyFocus focus = g->keyFocus();
    if (focus == KeyFocus::BookmarkList && g->bookmarkPanelKey(key)) return;
    if (focus == KeyFocus::Console && consoleSymbolKey(key, g->settings_.key[int(Action::Interact)])) return;
    // Keys that are not the player's to change: Esc, the digits and Backspace.
    if (key == GLFW_KEY_ESCAPE) {
        if (g->dialUi_) g->dialUi_ = false;
        else if (g->buildMode_) {
            g->buildMode_ = false;
            g->buildPreview_.reset();
        } else g->openMenu(Menu::Main);
        return;
    }
    // The chat, the beacons list, parcels and building: keys the player can change, which act before
    // the others and take the key for themselves. Enter always opens the chat as well.
    auto bound = [&](Action a) { return key == g->settings_.key[int(a)]; };
    if (!g->dialUi_ && (bound(Action::Chat) || key == GLFW_KEY_ENTER || key == GLFW_KEY_KP_ENTER)) {
        g->chatInput_ = true;
        g->chatDraft_.clear();
        g->swallowNextChar_ = key != GLFW_KEY_ENTER && key != GLFW_KEY_KP_ENTER;   // the key's own letter is not typed
        if (g->mouseLook_) g->setMouseLook(false);
        return;
    }
    if (!g->dialUi_ && bound(Action::BookmarksList)) {
        g->setBookmarkPanel(!g->bookmarkPanel_);
        return;
    }
    if (!g->dialUi_ && bound(Action::Directory)) {
        g->showDirectory_ = !g->showDirectory_;
        if (g->showDirectory_) g->setBookmarkPanel(false);   // they share the right of the screen
        if (g->showDirectory_ && g->netClient_ && g->netClient_->state() == net::ConnectionState::Connected) {
            g->netClient_->requestDirectory(24);
        }
        return;
    }
    if (g->onFoot_ && !g->dialUi_ && bound(Action::ClaimParcel)) {
        g->claimParcelHere("");
        return;
    }
    if (g->onFoot_ && !g->dialUi_ && bound(Action::BuildMode)) {
        if (g->buildMode_) {
            g->buildMode_ = false;
            g->buildPreview_.reset();
        } else if (g->activeParcels_.empty()) {
            g->notify("No parcel here - press " + keyName(g->settings_.key[int(Action::ClaimParcel)]) + " to claim a parcel first");
        } else {
            g->setBookmarkPanel(false);     // build mode and the list both want Backspace and the wheel
            g->buildMode_ = true;
            g->updateBuildPreview();
            if (g->activeBuildParcel_ < 0) {
                g->buildMode_ = false;
                g->buildPreview_.reset();
                g->notify("Move inside an owned parcel to build (" + keyName(g->settings_.key[int(Action::ClaimParcel)]) + " to claim)");
            }
        }
        return;
    }
    if (g->buildMode_ && g->onFoot_ && !g->dialUi_) {
        if (key >= GLFW_KEY_1 && key <= GLFW_KEY_9) {
            g->buildPrefab_ = uint16_t(key - GLFW_KEY_1);
            if (const auto* pd = build::getPrefab(g->buildPrefab_)) g->buildMaterial_ = pd->defaultMaterial;
            return;
        }
        if (key == GLFW_KEY_0) {
            g->buildPrefab_ = 9;
            if (const auto* pd = build::getPrefab(g->buildPrefab_)) g->buildMaterial_ = pd->defaultMaterial;
            return;
        }
        if (key == GLFW_KEY_MINUS || key == GLFW_KEY_EQUAL) {
            const int step = key == GLFW_KEY_EQUAL ? 1 : -1;
            g->buildPrefab_ = uint16_t((int(g->buildPrefab_) + step + kPrefabCount) % kPrefabCount);
            if (const auto* pd = build::getPrefab(g->buildPrefab_)) g->buildMaterial_ = pd->defaultMaterial;
            return;
        }
        if (key == GLFW_KEY_Q) {
            g->buildYaw_ -= float(kPi / 12.0);
            return;
        }
        if (key == GLFW_KEY_R) {
            g->buildYaw_ += float(kPi / 12.0);
            return;
        }
        if (key == GLFW_KEY_M) {
            g->buildMaterial_ = uint8_t((g->buildMaterial_ + 1) % kBuiltMaterialCount);
            return;
        }
        if (key == GLFW_KEY_BACKSPACE) {
            g->removeAimedStructure();
            return;
        }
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
        case Action::Bookmark: addBookmark(); break;
        case Action::DScan:
            if (onFoot_ || dialUi_) break;
            dscanOpen_ = !dscanOpen_;
            dscanAt_ = -1e9;     // made again at once
            break;
        case Action::Probes:
            if (onFoot_ || dialUi_) break;
            if (probes_.out) recallProbes("Probes recalled");
            else launchProbes();
            break;
        case Action::ProbeScan: if (!onFoot_ && !dialUi_) startProbeScan(); break;
        case Action::ProbeWider: if (!onFoot_ && !dialUi_) changeProbeRadius(-1); break;
        case Action::ProbeTighter: if (!onFoot_ && !dialUi_) changeProbeRadius(1); break;
        case Action::ProbeNext: if (!onFoot_ && !dialUi_) centreOnNextResult(); break;
        case Action::ProbeFormation: if (!onFoot_ && !dialUi_) toggleFormation(); break;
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

// ---- What the pilot knows ----------------------------------------------------------------------

bool Game::placeKnown(const GalaxyCell& galaxy, const StarId& star, int planet) const {
    if (galaxy == GalaxyCell{0, 0, 0} && star == kSolStarId) return true;
    const uint64_t seed = universe_.seed();
    if (planet < 0 ? known_.knowsSystem(seed, galaxy, star) : known_.knowsPlanet(seed, galaxy, star, planet)) return true;
    // A bookmark was taken there, or shared: its place is known.
    for (const Bookmark& b : bookmarks_)
        if (b.seed == seed && b.galaxy == galaxy && b.star == star && (planet < 0 || b.planet == planet)) return true;
    return false;
}

bool Game::markKnown(const GalaxyCell& galaxy, const StarId& star, int planet) {
    if (!known_.add({universe_.seed(), galaxy, star, planet})) return false;
    if (!knownPath_.empty()) {
        std::string error;
        if (!writeKnownPlaces(knownPath_, known_, error)) notify("Discoveries not saved: " + error);
    }
    return true;
}

// The system the ship is in is known, and so is a world once the ship comes within two of its radii
// of the ground, close enough to see its lights. A scripted scene knows its gate worlds beforehand,
// and so does the demonstration, which goes straight to their cities.
void Game::noteVisits() {
    if (!inWorld_ || !inSystem_) return;
    if (!systemKnown(system_.id)) markKnown(frame_.cell, system_.id, -1);
    if (nearPlanet_ >= 0 && nearPlanet_ < int(system_.planets.size()) &&
        (onFoot_ || altitudeKm_ < 2.0 * system_.planets[size_t(nearPlanet_)].radiusKm) && !planetKnown(nearPlanet_))
        markKnown(frame_.cell, system_.id, nearPlanet_);
    if ((sceneKnowsSites_ || tour_ != Tour::Off) && sitePlanet_ >= 0 && !planetKnown(sitePlanet_)) markKnown(frame_.cell, system_.id, sitePlanet_);
}

// ---- The scanner -------------------------------------------------------------------------------

std::vector<Signature> Game::galacticSignaturesNear(const dvec3& centreLy, double rangeLy, int& missing) {
    if (!(sigCellsGalaxy_ == frame_.cell) || sigCellsSeed_ != universe_.seed() || sigCells_.size() > 40000) {
        sigCells_.clear();
        sigCellsGalaxy_ = frame_.cell;
        sigCellsSeed_ = universe_.seed();
    }
    constexpr int kCellsPerCall = 40;     // about a millisecond
    int budget = kCellsPerCall;
    missing = 0;
    std::vector<Signature> out;
    const PlanetKey hub = hubPlanetKey();
    const CellKey lo = Galaxy::cellAt(1, centreLy - dvec3(rangeLy, rangeLy, rangeLy));
    const CellKey hi = Galaxy::cellAt(1, centreLy + dvec3(rangeLy, rangeLy, rangeLy));
    for (int z = lo.z; z <= hi.z; ++z)
        for (int y = lo.y; y <= hi.y; ++y)
            for (int x = lo.x; x <= hi.x; ++x) {
                const CellKey cell{1, x, y, z};
                auto it = sigCells_.find(cell);
                if (it == sigCells_.end()) {
                    if (budget <= 0) {
                        ++missing;
                        continue;
                    }
                    --budget;
                    Signature sig;
                    std::optional<Signature> found;
                    if (systemSignatureOfCell(*galaxy_, frame_.cell, cell, hub, sig)) found = sig;
                    it = sigCells_.emplace(cell, found).first;
                }
                if (it->second && length(it->second->pos - centreLy) <= rangeLy) out.push_back(*it->second);
            }
    return out;
}

std::vector<Signature> Game::systemSignaturesHere() const {
    std::vector<Signature> out;
    if (!inSystem_) return out;
    for (const Planet& p : system_.planets) {
        Signature sig;
        if (planetSignature(p, PlanetKey{frame_.cell, system_.id, p.index}, planetCivilization(p.index), sig)) out.push_back(sig);
    }
    return out;
}

std::vector<Signature> Game::scanSignatures(const dvec3& centre, double range, int& missing) {
    missing = 0;
    if (scanScale() == ScanScale::Galactic) return galacticSignaturesNear(centre, range, missing);
    std::vector<Signature> out;
    for (const Signature& s : systemSignaturesHere())
        if (length(s.pos - centre) <= range) out.push_back(s);
    return out;
}

ScanResult Game::scanView(const Signature& sig) const {
    ScanResult r;
    r.sig = sig;
    r.estimate = sig.pos;
    if (placeKnown(sig.key.galaxy, sig.key.star, sig.key.planet)) {
        r.lockPct = 100;
        return r;
    }
    const ProbeScanner& scanner = scanScale() == ScanScale::Galactic ? galacticScanner_ : systemScanner_;
    int lock = 0;
    if (scanner.bestOf(sig.key, lock, r.estimate, r.uncertainty)) r.lockPct = lock;
    return r;
}

std::string Game::scanDistance(const dvec3& from, const dvec3& to) const {
    const double d = length(to - from);
    if (scanScale() == ScanScale::Galactic) return d < 10.0 ? fmt("%.1f ly", d) : fmt("%.0f ly", d);
    return d < 10.0 ? fmt("%.2f AU", d) : fmt("%.1f AU", d);
}

// The directional scanner looks again once a second, and every frame while it has cells to look at.
void Game::updateScanner() {
    if (!dscanOpen_) return;
    if (onFoot_ || !inWorld_) {
        dscanOpen_ = false;
        return;
    }
    if (dscanMissing_ == 0 && time_ - dscanAt_ < 1.0) return;
    dscanAt_ = time_;
    const dvec3 ship = scanShipPos();
    dscan_ = scanSignatures(ship, dscanRange(scanScale()), dscanMissing_);
    std::sort(dscan_.begin(), dscan_.end(), [&](const Signature& a, const Signature& b) { return length(a.pos - ship) < length(b.pos - ship); });
}

// The colours of the lock tiers: red, yellow, amber, green.
static Rgba lockColour(int lockPct) {
    switch (lockTier(lockPct)) {
        case LockTier::Red: return {1.00f, 0.38f, 0.32f, 1.0f};
        case LockTier::Yellow: return {1.00f, 0.92f, 0.36f, 1.0f};
        case LockTier::Amber: return {1.00f, 0.70f, 0.25f, 1.0f};
        case LockTier::Green: return {0.42f, 1.00f, 0.55f, 1.0f};
    }
    return {1, 1, 1, 1};
}

// The scanner's panel, on the left under the game's name: what the directional scanner sees round
// the ship, each signature with what is known of it, coloured by its lock.
float Game::drawScanPanel(float x, float y) {
    if (!dscanOpen_ || onFoot_) return y;
    ui::Canvas& ui = *ui_;
    using ui::Align;
    using ui::Tone;
    using ui::Type;
    const float lh = ui.lineHeight(), lhSmall = ui.lineHeight(Type::Small), lhLabel = ui.lineHeight(Type::Label);
    const float pad = ui.px(14), rowH = std::round(lh + ui.px(6)), width = std::round(ui.px(470));
    const int shown = std::min<int>(int(dscan_.size()), 10);
    const float headH = std::round(lhLabel + ui.px(18)), hintH = lhSmall + ui.px(14);
    const float height = std::round(headH + float(std::max(shown, 1)) * rowH + hintH + ui.px(6));
    const ui::Rect box{x, y, width, height};
    ui.panel(box, 0.72f);
    const bool galactic = scanScale() == ScanScale::Galactic;
    const std::string title = galactic ? "D-SCAN  galactic" : "D-SCAN  " + system_.name;
    ui.text(x + pad, y + ui.px(10), title, Type::Label, ui.tone(Tone::Accent));
    const std::string count = dscanMissing_ > 0 ? "scanning..."
                            : fmt("%zu signature%s%s", dscan_.size(), dscan_.size() == 1 ? "" : "s", galactic ? " within 256 ly" : "");
    ui.text(x + width - pad, y + ui.px(10), count, Type::Small, ui.tone(Tone::Dim), Align::Right);
    const dvec3 ship = scanShipPos();
    float ry = y + headH;
    if (dscan_.empty())
        ui.text(x + pad, ry + std::round((rowH - lh) / 2), dscanMissing_ > 0 ? "Listening..." : "No signal", Type::Body, ui.tone(Tone::Dim));
    for (int i = 0; i < shown; ++i, ry += rowH) {
        const ScanResult r = scanView(dscan_[size_t(i)]);
        const float ty = ry + std::round((rowH - lh) / 2);
        const Rgba colour = r.lockPct > 0 ? lockColour(r.lockPct) : ui.tone(Tone::Text, 0.85f);
        ui.text(x + pad, ty, signatureName(r.sig), Type::Body, colour);
        const std::string dist = scanDistance(ship, r.sig.pos);
        const std::string lock = r.lockPct > 0 ? fmt("%d %%", r.lockPct) : std::string();
        const float distX = x + width - pad, lockX = distX - ui.px(80);
        ui.text(distX, ty, dist, Type::Body, ui.tone(Tone::Dim), Align::Right);
        if (!lock.empty()) ui.text(lockX, ty, lock, Type::Body, colour, Align::Right);
        const float labelX = x + pad + ui.textWidth("SIG-000  ", Type::Body);
        const std::string label = r.lockPct >= 25 ? scanResultLabel(r, frame_.cell) : rawSignalText(r.sig);
        ui.text(labelX, ty, ui.fit(label, lockX - ui.px(60) - labelX, Type::Body), Type::Body, r.lockPct >= 25 ? colour : ui.tone(Tone::Text, 0.85f));
    }
    const std::string hint = keyName(settings_.key[int(Action::DScan)]) + ": close";
    ui.hints(x + pad, y + height - hintH + ui.px(2), hint);
    return y + height;
}

// ---- The probes --------------------------------------------------------------------------------

void Game::launchProbes() {
    if (drive_ != Drive::Normal) {
        notify("Probes cannot be launched in hyperspace");
        return;
    }
    probes_.out = true;
    probes_.scale = scanScale();
    probes_.f = {probes_.kind, scanShipPos(), 0};
    probes_.system = inSystem_ ? system_.id : StarId{};
    probes_.scanLeft = 0;
    probes_.waiting = false;
    probes_.results.clear();
    probes_.selected = -1;
    synth_->trigger(Sound::Click);
    const std::string k = keyName(settings_.key[int(Action::ProbeScan)]);
    notify(fmt("%s launched round the ship, radius %g %s  -  %s to scan", formationName(probes_.kind), scanRadius(probes_.scale, 0),
               scanUnit(probes_.scale), k.c_str()));
}

void Game::recallProbes(const std::string& why) {
    if (!probes_.out) return;
    probes_.out = false;
    probes_.scanLeft = 0;
    probes_.waiting = false;
    probes_.results.clear();
    probes_.selected = -1;
    if (!why.empty()) notify(why);
}

void Game::startProbeScan() {
    if (!probes_.out) {
        notify("No probes out  -  " + keyName(settings_.key[int(Action::Probes)]) + " launches them");
        return;
    }
    if (probes_.scanLeft > 0 || probes_.waiting) return;
    probes_.scanLength = probes_.scanLeft = scanCooldownSeconds(probes_.f.kind);
    synth_->trigger(Sound::Ping);
}

// The end of a scan: the formation's lock on every signature it can reach. A signature locked at 100 %
// is known from then on.
void Game::finishProbeScan() {
    const double radius = scanRadius(probes_.scale, probes_.f.step);
    int missing = 0;
    const std::vector<Signature> sigs = scanSignatures(probes_.f.centre, radius * 1.5, missing);
    if (missing > 0) {
        probes_.waiting = true;     // the signatures of a few cells are still to be worked out
        return;
    }
    probes_.waiting = false;
    std::vector<ScanResult> results = probeScanner().scan(probes_.f, probes_.scale, sigs);
    int locked = 0;
    std::string lastLocked;
    std::optional<PlanetKey> firstLocked;
    for (const ScanResult& r : results)
        if (r.lockPct >= 100 && !placeKnown(r.sig.key.galaxy, r.sig.key.star, r.sig.key.planet) &&
            markKnown(r.sig.key.galaxy, r.sig.key.star, r.sig.key.planet)) {
            ++locked;
            lastLocked = signatureName(r.sig) + "  " + scanResultLabel(r, frame_.cell);
            if (!firstLocked) firstLocked = r.sig.key;
            // Online, the discovery goes to the public directory; offline it stays the pilot's own.
            if (netClient_ && netClient_->state() == net::ConnectionState::Connected)
                if (const uint32_t id = netClient_->publishScan(r.sig.key)) publishRequests_.push_back(id);
        }
    // A signature whose world was already known is shown as locked.
    for (ScanResult& r : results)
        if (r.lockPct < 100 && placeKnown(r.sig.key.galaxy, r.sig.key.star, r.sig.key.planet)) {
            r.lockPct = 100;
            r.estimate = r.sig.pos;
            r.uncertainty = 0;
        }
    std::stable_sort(results.begin(), results.end(), [](const ScanResult& a, const ScanResult& b) { return a.lockPct > b.lockPct; });
    // The formation stays centred on the same signature in the new list.
    PlanetKey selectedKey;
    const bool hadSelection = probes_.selected >= 0 && probes_.selected < int(probes_.results.size());
    if (hadSelection) selectedKey = probes_.results[size_t(probes_.selected)].sig.key;
    probes_.results = std::move(results);
    probes_.selected = -1;
    if (hadSelection)
        for (size_t i = 0; i < probes_.results.size(); ++i)
            if (probes_.results[i].sig.key == selectedKey) probes_.selected = int(i);
    // What was just locked is chosen and targeted: the jump key goes there, the bookmark key keeps it.
    if (firstLocked) {
        for (size_t i = 0; i < probes_.results.size(); ++i)
            if (probes_.results[i].sig.key == *firstLocked) {
                probes_.selected = int(i);
                if (drive_ == Drive::Normal) targetPlace(scanPlace(probes_.results[i]));
            }
    }
    auto key = [&](Action a) { return keyName(settings_.key[int(a)]); };
    if (locked == 1) notify("Locked: " + lastLocked + "  -  " + key(Action::Jump) + ": jump   " + key(Action::Bookmark) + ": bookmark");
    else if (locked > 1) notify(fmt("%d signatures locked", locked));
    else if (probes_.results.empty()) notify("Scan complete  -  no signature within reach");
    else notify(fmt("Scan complete  -  %zu signature%s, best lock %d %%", probes_.results.size(), probes_.results.size() == 1 ? "" : "s",
                    probes_.results.front().lockPct));
    synth_->trigger(locked > 0 ? Sound::Target : Sound::Click);
}

void Game::updateProbes(double dt) {
    // Scripted checks: the probes go out once the scene has settled, then scan and close in.
    if (opt_.probeScans > 0 && inWorld_ && !onFoot_ && frameCount_ > 5 && scriptedScans_ < opt_.probeScans) {
        if (!probes_.out && scriptedScans_ == 0) {
            launchProbes();
            probes_.f.step = std::clamp(opt_.probeStep, 0, scanStepCount(probes_.scale) - 1);
        }
        if (probes_.out && probes_.scanLeft <= 0 && !probes_.waiting) {
            if (scriptedScans_ > 0 && !probes_.results.empty()) {
                // The best signature not yet locked, or the one followed so far.
                if (probes_.selected < 0 || probes_.results[size_t(probes_.selected)].lockPct >= 100) {
                    probes_.selected = -1;
                    centreOnNextResult();
                } else {
                    probes_.f.centre = probes_.results[size_t(probes_.selected)].estimate;
                }
                probes_.f.step = std::min(probes_.f.step + 1, scanStepCount(probes_.scale) - 1);
            }
            startProbeScan();
            ++scriptedScans_;
        }
    }
    if (!probes_.out) return;
    // Probes stay at their scale: leaving the system they were launched in, or entering one from
    // between the stars, brings them back.
    if (probes_.scale != scanScale() || (probes_.scale == ScanScale::System && !(probes_.system == system_.id))) {
        recallProbes("Probes recalled: out of range");
        return;
    }
    if (onFoot_) return;
    if (probes_.scanLeft > 0) {
        probes_.scanLeft = std::max(0.0, probes_.scanLeft - dt);
        // Meanwhile the cells round the formation are worked out, a few a frame.
        if (probes_.scale == ScanScale::Galactic) {
            int missing = 0;
            galacticSignaturesNear(probes_.f.centre, scanRadius(probes_.scale, probes_.f.step) * 1.5, missing);
        }
        if (probes_.scanLeft <= 0) finishProbeScan();
    } else if (probes_.waiting) {
        finishProbeScan();
    }
}

// Centres the formation on where the next signature of the list was placed, the best lock first.
void Game::centreOnNextResult() {
    if (!probes_.out) return;
    if (probes_.results.empty()) {
        notify("No signature yet  -  " + keyName(settings_.key[int(Action::ProbeScan)]) + " scans");
        return;
    }
    // The next one not yet locked, or simply the next when all are.
    const int n = int(probes_.results.size());
    int next = (probes_.selected + 1) % n;
    for (int k = 0; k < n; ++k) {
        const int i = (probes_.selected + 1 + k) % n;
        if (probes_.results[size_t(i)].lockPct < 100) {
            next = i;
            break;
        }
    }
    probes_.selected = next;
    const ScanResult& r = probes_.results[size_t(probes_.selected)];
    probes_.f.centre = r.estimate;
    notify(fmt("Probes centred on %s  (%d %%)", signatureName(r.sig).c_str(), r.lockPct));
}

void Game::changeProbeRadius(int delta) {
    if (!probes_.out) return;
    probes_.f.step = std::clamp(probes_.f.step + delta, 0, scanStepCount(probes_.scale) - 1);
    notify(fmt("Probe radius %g %s", scanRadius(probes_.scale, probes_.f.step), scanUnit(probes_.scale)));
}

void Game::toggleFormation() {
    probes_.kind = probes_.kind == Formation::Tetra4 ? Formation::Pinpoint8 : Formation::Tetra4;
    if (probes_.out) probes_.f.kind = probes_.kind;
    notify(fmt("Formation: %s  (%d probes, %.1f s a scan)", formationName(probes_.kind), formationProbeCount(probes_.kind),
               scanCooldownSeconds(probes_.kind)));
}

dvec3 Game::scanToCameraKm(const dvec3& p, ScanScale scale, const dvec3& cameraOffsetKm) const {
    if (scale == ScanScale::Galactic) return (p - gal_) * kLyKm - cameraOffsetKm;
    return p * kAuKm - sysKm_ - cameraOffsetKm;
}

// In space: the probes and their reach, the spheres round what they found, and the directional
// scanner's reach between the stars.
void Game::drawScanSpheres(const Mat4& viewProj, const Basis& basis, const dvec3& cameraOffsetKm) {
    ScanView view;
    view.viewProj = viewProj;
    view.camera = basis;
    const double unitKm = [&](ScanScale s) { return s == ScanScale::Galactic ? kLyKm : kAuKm; }(probes_.out ? probes_.scale : scanScale());
    auto add = [&](const dvec3& centreKm, double radiusKm, Rgba c, bool limbOnly) {
        ScanSphere s;
        s.centreKm = centreKm;
        s.radiusKm = radiusKm;
        s.rgba[0] = c.r;
        s.rgba[1] = c.g;
        s.rgba[2] = c.b;
        s.rgba[3] = c.a;
        s.limbOnly = limbOnly;
        view.spheres.push_back(s);
    };
    if (dscanOpen_ && scanScale() == ScanScale::Galactic) add(-cameraOffsetKm, dscanRange(ScanScale::Galactic) * kLyKm, {0.40f, 0.90f, 1.00f, 0.10f}, false);
    if (probes_.out) {
        const double radius = scanRadius(probes_.scale, probes_.f.step);
        const float pulse = probes_.scanLeft > 0 ? float(0.5 + 0.5 * std::sin(time_ * 9.0)) : 0.0f;
        for (const dvec3& p : probePositions(probes_.f, probes_.scale)) {
            const dvec3 at = scanToCameraKm(p, probes_.scale, cameraOffsetKm);
            add(at, radius * unitKm, {0.40f, 0.90f, 1.00f, 0.16f + 0.20f * pulse}, true);
            add(at, radius * 0.035 * unitKm, {0.55f, 0.95f, 1.00f, 0.9f}, true);
        }
        // The spheres where the best-locked signatures are, and the one the formation is on.
        const int shown = std::min<int>(int(probes_.results.size()), 24);
        for (int i = 0; i < int(probes_.results.size()); ++i) {
            if (i >= shown && i != probes_.selected) continue;
            const ScanResult& r = probes_.results[size_t(i)];
            Rgba c = lockColour(r.lockPct);
            c.a = i == probes_.selected ? 0.85f : 0.45f;
            const double sphere = std::max(r.uncertainty, radius * 0.02);
            add(scanToCameraKm(r.estimate, probes_.scale, cameraOffsetKm), sphere * unitKm, c, i != probes_.selected);
        }
    }
    if (view.spheres.empty()) return;
    WX_TRACE("scan-spheres");
    scanRenderer_->draw(view);
}

// On the HUD: the name and lock of what the probes found, over where they placed it.
void Game::drawScanMarkers() {
    if (!probes_.out || onFoot_) return;
    ui::Canvas& ui = *ui_;
    const int shown = std::min<int>(int(probes_.results.size()), 12);
    for (int i = 0; i < int(probes_.results.size()); ++i) {
        if (i >= shown && i != probes_.selected) continue;
        const ScanResult& r = probes_.results[size_t(i)];
        float x, y;
        if (!project(scanToCameraKm(r.estimate, probes_.scale, dvec3()), x, y) || x < 0 || y < 0 || x > fbW_ || y > fbH_) continue;
        const Rgba c = lockColour(r.lockPct);
        // Under the point, so as not to cover the target's own marker over it.
        ui.text(x + ui.px(8), y + ui.px(8), signatureName(r.sig) + fmt("  %d %%", r.lockPct), ui::Type::Small, {c.r, c.g, c.b, i == probes_.selected ? 1.0f : 0.75f},
                ui::Align::Left, true);
    }
}

// Under the directional scanner: the formation, the scan under way, and what it found.
float Game::drawProbePanel(float x, float y) {
    if (!probes_.out || onFoot_) return y;
    ui::Canvas& ui = *ui_;
    using ui::Align;
    using ui::Tone;
    using ui::Type;
    const float lh = ui.lineHeight(), lhSmall = ui.lineHeight(Type::Small), lhLabel = ui.lineHeight(Type::Label);
    const float pad = ui.px(14), rowH = std::round(lh + ui.px(10)), width = std::round(ui.px(470));
    const int shown = std::min<int>(int(probes_.results.size()), 8);
    const float headH = std::round(lhLabel + ui.px(18)), barH = ui.px(14), hintH = 2 * lhSmall + ui.px(18);
    const float height = std::round(headH + barH + float(std::max(shown, 1)) * rowH + hintH + ui.px(4));
    ui.panel({x, y, width, height}, 0.72f);
    const double radius = scanRadius(probes_.scale, probes_.f.step);
    ui.text(x + pad, y + ui.px(10), fmt("PROBES  %s", formationName(probes_.f.kind)), Type::Label, ui.tone(Tone::Accent));
    ui.text(x + width - pad, y + ui.px(10), fmt("radius %g %s", radius, scanUnit(probes_.scale)), Type::Small, ui.tone(Tone::Text), Align::Right);
    // The scan under way.
    const float barY = y + headH;
    const bool busy = probes_.scanLeft > 0 || probes_.waiting;
    const float done = busy ? float(1.0 - probes_.scanLeft / std::max(probes_.scanLength, 1e-6)) : 0.0f;
    ui.progress({x + pad, barY + ui.px(4), width - 2 * pad, ui.px(3)}, busy ? done : 0.0f, Tone::Accent);
    float ry = barY + barH;
    const dvec3 ship = scanShipPos();
    if (probes_.results.empty())
        ui.text(x + pad, ry + std::round((rowH - lh) / 2), busy ? "Scanning..." : "No scan yet", Type::Body, ui.tone(Tone::Dim));
    // The rows, scrolled so that the one the formation is on stays in sight.
    const int first = probes_.selected >= shown ? probes_.selected - shown + 1 : 0;
    for (int k = 0; k < shown; ++k, ry += rowH) {
        const int i = first + k;
        if (i >= int(probes_.results.size())) break;
        const ScanResult& r = probes_.results[size_t(i)];
        const Rgba c = lockColour(r.lockPct);
        const bool chosen = i == probes_.selected;
        if (chosen) ui.button({x + ui.px(6), ry, width - ui.px(12), rowH - ui.px(2)}, "", "", true);
        const float ty = ry + ui.px(2);
        ui.text(x + pad, ty, signatureName(r.sig), Type::Body, c);
        const std::string right = fmt("%d %%   ", r.lockPct) + scanDistance(ship, r.estimate);
        ui.text(x + width - pad, ty, right, Type::Body, c, Align::Right);
        const float labelX = x + pad + ui.textWidth("SIG-000  ", Type::Body);
        ui.text(labelX, ty, ui.fit(scanResultLabel(r, frame_.cell), x + width - pad - ui.textWidth(right, Type::Body) - ui.px(10) - labelX, Type::Body),
                Type::Body, r.lockPct >= 25 ? c : ui.tone(Tone::Text, 0.85f));
        // The lock as a bar in the colour of its tier.
        ui.progress({labelX, ry + rowH - ui.px(5), x + width - pad - labelX, ui.px(2)}, float(r.lockPct) / 100.0f,
                    r.lockPct >= 100 ? Tone::Accent : (r.lockPct >= 25 ? Tone::Warn : Tone::Danger));
    }
    auto k = [&](Action a) { return keyName(settings_.key[int(a)]); };
    const float hy = y + height - hintH + ui.px(4);
    ui.hints(x + pad, hy, k(Action::ProbeScan) + ": scan   " + k(Action::ProbeWider) + " " + k(Action::ProbeTighter) + ": radius   " + k(Action::ProbeNext) +
                              ": centre on next");
    const bool lockedChosen = probes_.selected >= 0 && probes_.selected < int(probes_.results.size()) &&
                              probes_.results[size_t(probes_.selected)].lockPct >= 100;
    ui.hints(x + pad, hy + lhSmall + ui.px(6), k(Action::ProbeFormation) + ": formation   " + k(Action::Probes) + ": recall" +
                                                   (lockedChosen ? "   " + k(Action::Bookmark) + ": bookmark it" : std::string()));
    return y + height;
}

// ---- Bookmarks ---------------------------------------------------------------------------------

void Game::storeBookmarks() {
    if (bookmarksPath_.empty()) return;
    std::string error;
    if (!writeBookmarks(bookmarksPath_, bookmarks_, error)) notify("Bookmarks not saved: " + error);
}

// The place the ship is at, as a bookmark: the planet it is at (landed, on foot, or within a few
// radii), else the system. None between the stars.
std::optional<Bookmark> Game::placeHere() const {
    if (!inWorld_ || !inSystem_) return std::nullopt;
    Bookmark b;
    b.seed = universe_.seed();
    b.galaxy = frame_.cell;
    b.star = system_.id;
    b.name = system_.name;
    if (nearPlanet_ >= 0) {
        const Planet& p = system_.planets[size_t(nearPlanet_)];
        if (onFoot_ || landed_ || altitudeKm_ < p.radiusKm * 5.0) {
            b.planet = nearPlanet_;
            b.name = planetDisplayName(p);
        }
    }
    return b;
}

void Game::addBookmark() {
    // A world the probes have just locked, when it is the one chosen in their list; else this place.
    if (probes_.out && !onFoot_ && probes_.selected >= 0 && probes_.selected < int(probes_.results.size()) &&
        probes_.results[size_t(probes_.selected)].lockPct >= 100) {
        addBookmarkOf(scanPlace(probes_.results[size_t(probes_.selected)]));
        return;
    }
    const std::optional<Bookmark> here = placeHere();
    if (!here) {
        notify("Fly into a star system to bookmark it");
        return;
    }
    addBookmarkOf(*here);
}

Bookmark Game::scanPlace(const ScanResult& r) const {
    Bookmark b;
    b.name = r.sig.place;
    b.seed = universe_.seed();
    b.galaxy = r.sig.key.galaxy;
    b.star = r.sig.key.star;
    b.planet = r.sig.key.planet;
    return b;
}

void Game::addBookmarkOf(const Bookmark& b) {
    for (const Bookmark& old : bookmarks_)
        if (samePlace(old, b)) {
            notify("Already bookmarked: " + old.name);
            return;
        }
    if (shownBookmarks().size() >= kMaxBookmarks || bookmarks_.size() >= kMaxBookmarksInFile) {
        notify(fmt("Bookmarks full (%d in this universe): remove one in the list (%s)", int(kMaxBookmarks),
                   keyName(settings_.key[int(Action::BookmarksList)]).c_str()));
        return;
    }
    bookmarks_.push_back(b);
    storeBookmarks();
    synth_->trigger(Sound::Target);
    notify("Bookmarked: " + b.name + "  -  " + keyName(settings_.key[int(Action::BookmarksList)]) + " lists the bookmarks");
}

// Where a bookmark is, as seen from here: in this system, so many light-years away, in another
// galaxy, or in another universe.
std::string Game::bookmarkWhere(const Bookmark& b) const {
    if (b.seed != universe_.seed()) return fmt("universe %llu", static_cast<unsigned long long>(b.seed));
    if (!(b.galaxy == frame_.cell)) {
        const std::optional<GalaxyDesc> desc = universe_.galaxyAt(b.galaxy);
        return desc ? desc->name + " galaxy" : std::string("another galaxy");
    }
    if (inSystem_ && system_.id == b.star) return b.planet >= 0 ? "this system" : "here";
    const std::vector<Star> cell = galaxy_->generateCell(b.star.cell);
    if (b.star.index >= cell.size()) return "lost";
    const double ly = length(Galaxy::starPosition(b.star.cell, cell[b.star.index]) - gal_);
    return ly < 10.0 ? fmt("%.1f ly", ly) : fmt("%.0f ly", ly);
}

// Targets a bookmark, so that the jump key takes the ship there: the planet in this system, the
// star elsewhere in this galaxy (then the planet on arrival), or the galaxy it is in.
void Game::goToBookmark(size_t index) {
    if (index >= bookmarks_.size()) return;
    targetPlace(bookmarks_[index]);
}

void Game::targetPlace(const Bookmark& b) {
    const std::string jump = keyName(settings_.key[int(Action::Jump)]);
    if (b.seed != universe_.seed()) {
        notify(fmt("%s is in another universe: start New galaxy with seed %llu first", b.name.c_str(), static_cast<unsigned long long>(b.seed)));
        return;
    }
    if (drive_ != Drive::Normal) {
        notify("Wait for the end of the jump");
        return;
    }
    Target t;
    if (!(b.galaxy == frame_.cell)) {
        const std::optional<GalaxyDesc> desc = universe_.galaxyAt(b.galaxy);
        if (!desc) {
            notify("This bookmark's galaxy no longer exists");
            return;
        }
        t.kind = Target::Kind::Galaxy;
        t.galaxy = *desc;
        t.name = desc->name + " galaxy";
        target_ = t;
        closeMenu();
        notify(t.name + " targeted  -  " + jump + " to jump, then pick the bookmark again");
        return;
    }
    if (inSystem_ && system_.id == b.star) {
        if (b.planet >= 0 && b.planet < int(system_.planets.size())) {
            t.kind = Target::Kind::Planet;
            t.planetIndex = b.planet;
            t.name = system_.planets[size_t(b.planet)].name;
            target_ = t;
            closeMenu();
            notify(b.name + " targeted  -  " + jump + " to jump there");
        } else {
            closeMenu();
            notify("You are in " + b.name);
        }
        return;
    }
    const std::vector<Star> cell = galaxy_->generateCell(b.star.cell);
    if (b.star.index >= cell.size()) {
        notify("This bookmark's star no longer exists");
        return;
    }
    const Star& star = cell[b.star.index];
    const dvec3 pos = Galaxy::starPosition(b.star.cell, star);
    t.kind = Target::Kind::Star;
    t.star = {b.star, star, pos, length(pos - gal_), 0.0};
    t.name = galaxy_->starName(b.star);
    target_ = t;
    pendingBookmark_.reset();
    if (b.planet >= 0) pendingBookmark_ = b;
    closeMenu();
    synth_->trigger(Sound::Target);
    notify(b.name + " targeted  -  " + jump + " to jump" + (b.planet >= 0 ? " to its star, then again to the planet" : ""));
}

// ---- Bookmarks on the HUD ---------------------------------------------------------------------

void Game::removeBookmark(size_t index) {
    if (index >= bookmarks_.size()) return;
    notify("Bookmark removed: " + bookmarks_[index].name);
    bookmarks_.erase(bookmarks_.begin() + long(index));
    storeBookmarks();
}

void Game::setBookmarkPanel(bool open) {
    if (open && (!inWorld_ || !bookmarkHudShown())) return;
    bookmarkPanel_ = open;
    if (!open) return;
    showDirectory_ = false;                  // they share the right of the screen
    if (buildMode_) {                        // the list and build mode both want Backspace and the wheel
        buildMode_ = false;
        buildPreview_.reset();
    }
    if (mouseLook_) setMouseLook(false);     // the list wants the cursor
}

// The keys of the open list: Up and Down choose, Enter goes (or adds this place), Delete removes,
// Esc closes. The others go on to the game, which keeps running.
bool Game::bookmarkPanelKey(int key) {
    const std::vector<size_t> shown = shownBookmarks();
    const int count = int(shown.size()) + 1;      // the bookmarks, then "Bookmark this place"
    bookmarkItem_ = std::clamp(bookmarkItem_, 0, count - 1);
    switch (key) {
        case GLFW_KEY_ESCAPE: setBookmarkPanel(false); return true;
        case GLFW_KEY_UP:
        case GLFW_KEY_DOWN:
            bookmarkItem_ = (bookmarkItem_ + (key == GLFW_KEY_UP ? count - 1 : 1)) % count;
            if (bookmarkItem_ < count - 1) {      // keep it in sight
                if (bookmarkItem_ < bookmarkScroll_) bookmarkScroll_ = bookmarkItem_;
                if (bookmarkItem_ >= bookmarkScroll_ + bookmarkVisible_) bookmarkScroll_ = bookmarkItem_ - bookmarkVisible_ + 1;
            }
            return true;
        case GLFW_KEY_ENTER:
        case GLFW_KEY_KP_ENTER:
            if (bookmarkItem_ < count - 1) {
                setBookmarkPanel(false);
                goToBookmark(shown[size_t(bookmarkItem_)]);
            } else {
                addBookmark();
                bookmarkItem_ = int(shownBookmarks().size());    // stays on this row
            }
            return true;
        case GLFW_KEY_DELETE:
        case GLFW_KEY_BACKSPACE:
            if (bookmarkItem_ < count - 1) removeBookmark(shown[size_t(bookmarkItem_)]);
            return true;
        default: return false;
    }
}

bool Game::overBookmarkHud(double x, double y) const {
    for (const HudButton& b : bookmarkButtons_)
        if (x >= b.x && x < b.x + b.w && y >= b.y && y < b.y + b.h) return true;
    return false;
}

void Game::pointerPosition(double& x, double& y) const {
    if (opt_.mouseX >= 0 || mouseLook_) {     // a scripted cursor, or the middle of the picture
        x = cursorX_;
        y = cursorY_;
        return;
    }
    x = winCursorX_ * fbW_ / std::max(winW_, 1);
    y = winCursorY_ * fbH_ / std::max(winH_, 1);
}

// A click on the tab opens or closes the list; on a bookmark it targets it and closes the list.
bool Game::bookmarkHudClick(double x, double y) {
    for (auto it = bookmarkButtons_.rbegin(); it != bookmarkButtons_.rend(); ++it) {     // the topmost first
        const HudButton b = *it;
        if (!(x >= b.x && x < b.x + b.w && y >= b.y && y < b.y + b.h)) continue;
        const std::vector<size_t> shown = shownBookmarks();
        const bool valid = b.row >= 0 && b.row < int(shown.size());
        switch (b.hit) {
            case HudHit::Panel: break;
            case HudHit::Tab: setBookmarkPanel(!bookmarkPanel_); break;
            case HudHit::Close: setBookmarkPanel(false); break;
            case HudHit::Go:
                if (valid) {
                    setBookmarkPanel(false);
                    goToBookmark(shown[size_t(b.row)]);
                }
                break;
            case HudHit::Remove:
                if (valid) {
                    bookmarkItem_ = b.row;
                    removeBookmark(shown[size_t(b.row)]);
                }
                break;
            case HudHit::Add:
                addBookmark();
                bookmarkItem_ = int(shownBookmarks().size());    // stays on this row
                break;
        }
        return true;
    }
    return false;
}

// The tab in the top right corner and, when open, the list under it. topRight and topBottom: the
// right edge and the bottom of the place's name at the top, not to be covered; bottomLimit: where
// the list must stop (the range gauge in flight).
void Game::drawBookmarkHud(float topRight, float topBottom, float bottomLimit) {
    bookmarkButtons_.clear();
    if (!bookmarkHudShown()) return;
    TextRenderer& t = *text_;
    ui::Canvas& ui = *ui_;
    using ui::Align;
    using ui::Tone;
    using ui::Type;
    const Rgba amber{1.0f, 0.85f, 0.45f, 1.0f};
    const float W = float(fbW_), lh = ui.lineHeight(), lhSmall = ui.lineHeight(Type::Small), lhLabel = ui.lineHeight(Type::Label);
    const float margin = ui.px(12), top = ui.px(14), tabH = std::round(lh + ui.px(14)), pad = ui.px(14), signW = ui.px(16), gap = ui.px(9);
    const std::vector<size_t> shown = shownBookmarks();
    const int count = int(shown.size());
    const std::string key = keyName(settings_.key[int(Action::BookmarksList)]);
    const std::string title = fmt("Bookmarks  %d", count);
    auto hovered = [&](float x, float y, float w, float h) {
        return !mouseLook_ && !looking_ && cursorX_ >= x && cursorX_ < x + w && cursorY_ >= y && cursorY_ < y + h;
    };
    // A small four-pointed star, the sign of the bookmarks, with a dark copy under it for bright skies.
    auto star = [&](float x, float y) {
        const float r = ui.px(8);
        for (int pass = 0; pass < 2; ++pass) {
            const float o = pass == 0 ? 1.0f : 0.0f;
            const Rgba c = pass == 0 ? Rgba{0.0f, 0.012f, 0.03f, 0.45f} : amber;
            t.shape(x + o, y - r + o, x + r * 0.3f + o, y + o, x + o, y + r + o, x - r * 0.3f + o, y + o, c);
            t.shape(x - r + o, y + o, x + o, y - r * 0.3f + o, x + r + o, y + o, x + o, y + r * 0.3f + o, c);
        }
    };
    // The heading of the tab and of the list: the sign and the count, in small capitals.
    auto heading = [&](float x, float y, float h, bool hot) {
        star(x + pad + signW / 2, y + h / 2);
        ui.text(x + pad + signW + gap, y + std::round((h - lhLabel) / 2), title, Type::Label, hot ? ui.tone(Tone::Text) : ui.tone(Tone::Accent));
    };

    if (!bookmarkPanel_) {
        const float w = std::round(pad + signW + gap + ui.textWidth(title, Type::Label) + gap + ui.keycapWidth(key) + pad);
        const float x = W - margin - w, y = x < topRight + ui.px(10) ? topBottom + ui.px(8) : top;
        const bool hot = hovered(x, y, w, tabH);
        ui.panel({x, y, w, tabH}, 0.62f, hot);
        heading(x, y, tabH, hot);
        ui.keycap(x + w - pad - ui.keycapWidth(key), y + std::round((tabH - lhSmall) / 2), key);
        bookmarkButtons_.push_back({x, y, w, tabH, HudHit::Tab, -1});
        return;
    }

    // Open: as wide as a third of the screen, kept clear of the place's name.
    float width = std::round(std::clamp(W * 0.30f, ui.px(460), ui.px(600))), x = W - margin - width, y = top;
    if (x < topRight + ui.px(10)) {
        if (W - margin - (topRight + ui.px(10)) >= ui.px(440)) {
            x = topRight + ui.px(10);
            width = W - margin - x;
        } else y = topBottom + ui.px(8);
    }
    const float inner = ui.px(8), rowH = std::round(lh + ui.px(8)), rowGap = ui.px(2), step = rowH + rowGap, rowsTop = y + tabH + ui.px(4);
    const float hintH = lhSmall + ui.px(14);
    // As many bookmarks as fit above the limit, with room for the last row and the hint; on a small
    // screen the hint gives its room to the bookmarks.
    const int withHint = int((bottomLimit - rowsTop - step - hintH - inner) / step), withoutHint = int((bottomLimit - rowsTop - step - inner) / step);
    const bool showHint = withHint >= 4 || withHint >= count;
    bookmarkVisible_ = std::max(2, showHint ? withHint : withoutHint);
    const int visible = std::min(count, bookmarkVisible_);
    bookmarkItem_ = std::clamp(bookmarkItem_, 0, count);
    bookmarkScroll_ = std::clamp(bookmarkScroll_, 0, std::max(0, count - visible));
    const int listed = std::max(visible, 1);     // an empty list still takes a row, to say so
    const float addY = rowsTop + float(listed) * step, hintY = addY + step, height = std::round((showHint ? hintY + hintH : addY + rowH + inner) - y);

    ui.panel({x, y, width, height}, 0.86f, true);
    bookmarkButtons_.push_back({x, y, width, height, HudHit::Panel, -1});
    // The heading: the sign, the count, which ones are shown when they do not all fit, and a close button.
    heading(x, y, tabH, false);
    const float closeW = std::round(lh + ui.px(8)), closeH = tabH - ui.px(12), closeX = x + width - inner - closeW, closeY = y + ui.px(6);
    const bool closeHot = hovered(closeX, closeY, closeW, closeH);
    ui.button({closeX, closeY, closeW, closeH}, "", "", closeHot);
    ui.text(closeX + closeW / 2, closeY + std::round((closeH - lh) / 2), "x", Type::Body, ui.tone(closeHot ? Tone::Text : Tone::Dim), Align::Centre);
    bookmarkButtons_.push_back({closeX, closeY, closeW, closeH, HudHit::Close, -1});
    float headRight = closeX - gap;
    headRight -= ui.keycapWidth(key);
    ui.keycap(headRight, y + std::round((tabH - lhSmall) / 2), key);
    if (count > visible)
        ui.text(headRight - gap, y + std::round((tabH - lhSmall) / 2), fmt("%d-%d of %d", bookmarkScroll_ + 1, bookmarkScroll_ + visible, count), Type::Small,
                ui.tone(Tone::Dim), Align::Right);

    // The bookmarks: the name, where it is, Go and x (remove). The one of this place is in amber.
    const std::optional<Bookmark> here = placeHere();
    const float rowX = x + inner, rowW = width - 2 * inner - (count > visible ? ui.px(8) : 0.0f);
    if (count == 0) ui.text(rowX + ui.px(10), rowsTop + std::round((rowH - lh) / 2), "No bookmarks in this universe yet", Type::Body, ui.tone(Tone::Dim));
    for (int r = 0; r < visible; ++r) {
        const int i = bookmarkScroll_ + r;
        const Bookmark& b = bookmarks_[shown[size_t(i)]];
        const float ry = rowsTop + float(r) * step;
        const bool chosen = i == bookmarkItem_, isHere = here && samePlace(b, *here);
        const float removeW = std::round(lh + ui.px(10)), removeX = rowX + rowW - removeW, goW = std::round(ui.textWidth("Go") + ui.px(24)),
                    goX = removeX - ui.px(4) - goW;
        const bool rowHot = hovered(rowX, ry, goX + goW - rowX, rowH), removeHot = hovered(removeX, ry, removeW, rowH);
        ui.button({rowX, ry, goX - ui.px(4) - rowX, rowH}, "", "", chosen || rowHot);
        const float ty = ry + std::round((rowH - lh) / 2);
        const std::string where = isHere ? "here" : bookmarkWhere(b);
        const float whereX = goX - ui.px(14) - ui.textWidth(where, Type::Small);
        const Rgba nameColour = isHere ? amber : ui.tone(Tone::Text, chosen || rowHot ? 1.0f : 0.80f);
        ui.text(rowX + ui.px(14), ty, ui.fit(b.name, whereX - ui.px(12) - (rowX + ui.px(14)), Type::Body), Type::Body, nameColour);
        ui.text(whereX, ry + std::round((rowH - lhSmall) / 2), where, Type::Small, isHere ? amber : ui.tone(Tone::Dim));
        ui.button({goX, ry, goW, rowH}, "", "", rowHot || chosen);
        ui.text(goX + goW / 2, ty, "Go", Type::Body, ui.tone(rowHot || chosen ? Tone::Text : Tone::Accent), Align::Centre);
        ui.button({removeX, ry, removeW, rowH}, "", "", removeHot);
        ui.text(removeX + removeW / 2, ty, "x", Type::Body, ui.tone(removeHot ? Tone::Danger : Tone::Dim), Align::Centre);
        bookmarkButtons_.push_back({rowX, ry, goX + goW - rowX, rowH, HudHit::Go, i});
        bookmarkButtons_.push_back({removeX, ry, removeW, rowH, HudHit::Remove, i});
    }
    // A thin bar on the right when the list scrolls.
    if (count > visible) {
        const float barX = x + width - inner - ui.px(3), barH = float(listed) * step - rowGap, barTop = rowsTop + barH * float(bookmarkScroll_) / float(count);
        t.rect(barX, rowsTop, ui.px(2), barH, ui.tone(Tone::Accent, 0.25f));
        t.rect(barX, barTop, ui.px(2), barH * float(visible) / float(count), ui.tone(Tone::Accent, 0.95f));
    }

    // The last row adds this place.
    {
        const bool chosen = bookmarkItem_ == count, hot = hovered(rowX, addY, width - 2 * inner, rowH);
        const bool known = here && std::any_of(shown.begin(), shown.end(), [&](size_t i) { return samePlace(bookmarks_[i], *here); });
        const bool canAdd = here && !known;
        const std::string value = !here ? "no system here" : (known ? "bookmarked" : keyName(settings_.key[int(Action::Bookmark)]));
        ui.button({rowX, addY, width - 2 * inner, rowH}, "", canAdd ? value : "", chosen || hot, Tone::Accent, true);
        ui.text(rowX + ui.px(14), addY + std::round((rowH - lh) / 2), "+  Add this place", Type::Body, ui.tone(canAdd ? Tone::Accent : Tone::Dim));
        if (!canAdd) ui.text(rowX + width - 2 * inner - ui.px(16), addY + std::round((rowH - lhSmall) / 2), value, Type::Small, ui.tone(Tone::Dim), Align::Right);
        bookmarkButtons_.push_back({rowX, addY, width - 2 * inner, rowH, HudHit::Add, -1});
    }
    if (showHint) ui.hints(x + width / 2, hintY + ui.px(4), "Enter: go   Del: remove   Esc: close", Align::Centre);
}

// ---- The menu (Esc) ----------------------------------------------------------------------------

void Game::openMenu(Menu menu) {
    chatInput_ = false;
    swallowNextChar_ = false;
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
    if (menu == Menu::Multiplayer) {
        serverText_ = settings_.server;
        nameText_ = settings_.playerName;
    }
}

void Game::closeMenu() {
    if (!inWorld_) return;      // the title menu stays until the player picks a way into the game
    menu_ = Menu::Closed;
    rebind_ = -1;
    readCursor(window_, lastX_, lastY_);
}

void Game::storeSettings() {
    if (settingsPath_.empty()) return;
    std::string error;
    if (!writeSettings(settingsPath_, settings_, error)) notify("Settings not saved: " + error);
}

// The tutorial: one page per thing to learn, in the order a new player meets them. The keys are the
// player's own, read from the settings, so a key changed in the menu is shown changed here.
std::vector<Game::TutorialPage> Game::tutorialPages() const {
    auto k = [&](Action a) { return keyName(settings_.key[int(a)]); };
    const std::string move = k(Action::Forward) + " " + k(Action::Left) + " " + k(Action::Back) + " " + k(Action::Right);
    return {
        {"1. Welcome",
         {"Wormhole Xtrem is a whole universe to fly through: galaxies, stars, planets,",
          "black holes, and on some worlds a city round a ring gate.",
          "",
          "Play puts you aboard your ship, in your home galaxy.",
          "Esc opens the menu at any time and pauses the game.",
          k(Action::Help) + " shows every control on the screen, " + k(Action::Details) + " the flight details.",
          "These pages show your own keys: change them in Key bindings."}},
        {"2. Flying",
         {move + ": forward, left, back, right.   " + k(Action::Up) + " / " + k(Action::Down) + ": up, down.",
          k(Action::RollLeft) + " / " + k(Action::RollRight) + ": roll.   Hold the right mouse button, or the arrows, to steer.",
          "Mouse wheel: throttle.   " + k(Action::Fast) + ": ten times faster.",
          "The speed follows the distance to the nearest thing: fast in deep space,",
          "a few metres per second near the ground. Nothing goes faster than light.",
          "",
          k(Action::View) + ": chase or cockpit view.   Left button held: look round the ship.",
          k(Action::CameraBack) + ": camera back behind the ship.   " + k(Action::MouseLook) + ": the mouse steers without a button."}},
        {"3. Targets and hyperspace",
         {"Hover a star, planet, nebula or galaxy for its details; click it to target it.",
          k(Action::Jump) + ": jump through hyperspace to the target (straight ahead with no target).",
          k(Action::JumpFurther) + " / " + k(Action::JumpNearer) + ": how far a jump straight ahead goes.",
          k(Action::Abort) + ": abort the jump, or clear the target.",
          "",
          "Fly close to a star to enter its system. There, 0 targets the star",
          "and 1 to 9 its planets: then " + k(Action::Jump) + " takes you there.",
          k(Action::TargetCentre) + ": target the black hole at the centre of the galaxy. Keep your distance."}},
        {"4. Landing and walking",
         {"Rocky, desert, ice, ocean and terran worlds can be landed on.",
          "Fly down slowly; " + k(Action::LevelHorizon) + " levels the ship. It is landed once it rests on flat ground.",
          "",
          "Landed, " + k(Action::Interact) + " leaves the ship. Walk with " + move + ", run with " + k(Action::Fast) + ",",
          "look round with the right mouse button or the arrows.",
          k(Action::CallShip) + " calls the ship to you. Next to it, " + k(Action::Interact) + " boards it again."}},
        {"5. Ring gates",
         {"One world in each region has a ring gate, often inside a city.",
          "Once found, planets and stars show their gate address in their info bubble.",
          "A jump to such a world ends above its city; the cyan City marker leads you down.",
          "",
          "Walk to the console in front of the ring and press " + k(Action::Interact) + ".",
          "It lists the gates nearby. Dial an address of seven signs by clicking",
          "the signs or typing their keys. Each lock closes in turn; at the seventh",
          "the gate opens. Wait for the pool to settle, then walk through it.",
          "Esc closes the console."}},
        {"6. Claiming land and building",
         {"On foot on solid ground, " + k(Action::ClaimParcel) + " claims a parcel round you, away from the gate.",
          "Inside your parcel, " + k(Action::BuildMode) + " starts building: the wheel, 1 to 0 or - and = choose a piece,",
          "Q and R turn it, M changes its material.",
          "Left click places the piece, right click removes the one you aim at.",
          "",
          k(Action::Chat) + " opens the chat. Near a planet, type /claim and a name to give it that name.",
          "Offline, parcels, buildings and names last until you quit; on a server they are kept."}},
        {"7. Playing together",
         {"Multiplayer, in the menu: type the server's address (host, or host:port)",
          "and your name, then Connect. Disconnect lets you go on alone.",
          "",
          k(Action::Chat) + " opens the chat for the players near you; start a line with /g",
          "to speak to everyone. Other players fly and walk where you see them.",
          "On a server, the first to /claim a planet names it, and parcels",
          "and buildings are kept for everyone."}},
        {"8. Scanning with probes",
         {"Until a world is found, its info bubble shows only what a telescope tells: no code,",
          "no civilization, no gate, no city. Going there, a bookmark or the probes find it.",
          k(Action::DScan) + ": the directional scanner lists the raw signatures round the ship:",
          "within 256 light-years between the stars, the worlds of the system inside one.",
          k(Action::Probes) + " launches a formation of probes round the ship, " + k(Action::ProbeScan) + " scans with it.",
          k(Action::ProbeWider) + " widens their radius, " + k(Action::ProbeTighter) + " tightens it.   " + k(Action::ProbeNext) +
              ": centre on the next signature.   " + k(Action::ProbeFormation) + ": 4 or 8 probes.",
          "Centre, tighten, scan again: red, yellow, amber, then green at 100 %.",
          "A locked world is known and targeted: " + k(Action::Jump) + " jumps there, " + k(Action::Bookmark) + " bookmarks it."}},
        {"9. Saving and going further",
         {k(Action::Save) + " saves your position, " + k(Action::Load) + " brings you back to it.",
          "Load the saved position, in the title menu, starts from there.",
          "New galaxy from a seed starts again in another universe: the same seed",
          "always gives the same universe, so you can share one with friends.",
          k(Action::Bookmark) + " bookmarks the system or planet you are at. " + k(Action::BookmarksList) + ", or the BOOKMARKS tab",
          "at the top right, lists them: click one, or Enter, to target it again.",
          "",
          "Other galaxies are visible from afar: hover one, click it and jump.",
          "Enjoy the trip."}},
    };
}

float Game::tutorialBodyHeight() const {
    const ui::Canvas& ui = *ui_;
    size_t most = 0;
    for (const TutorialPage& page : tutorialPages()) most = std::max(most, page.lines.size());
    return ui.lineHeight(ui::Type::Title) + ui.px(12) + float(most) * (ui.lineHeight() + ui.px(4)) + ui.px(20);
}

std::string Game::sharedWith(int action) const {
    std::string others;
    for (int i = 0; i < kActionCount; ++i)
        if (i != action && settings_.key[i] == settings_.key[action]) others += (others.empty() ? "" : ", ") + std::string(actionInfo(Action(i)).label);
    return others;
}

std::vector<Game::MenuRow> Game::menuRows() const {
    auto percent = [](float v) { return fmt("%3d %%", int(std::lround(v * 100.0f))); };
    switch (menu_) {
        case Menu::Main:
            if (!inWorld_)
                return {{"Play", "", RowKind::Button, 0}, {"Multiplayer", settings_.server, RowKind::Button, 0},
                        {"Load the saved position", "", RowKind::Button, 0}, {"New galaxy from a seed", "", RowKind::Button, 0},
                        {"Tutorial", "", RowKind::Button, 0}, {"Audio", "", RowKind::Button, 0}, {"Key bindings", "", RowKind::Button, 0}, {"Quit", "", RowKind::Button, 0}};
            return {{"Resume", "", RowKind::Button, 0}, {"Multiplayer", serverStatus(), RowKind::Button, 0},
                    {"Bookmarks", shownBookmarks().empty() ? std::string() : std::to_string(shownBookmarks().size()), RowKind::Button, 0},
                    {"Tutorial", "", RowKind::Button, 0}, {"Audio", "", RowKind::Button, 0}, {"Key bindings", "", RowKind::Button, 0},
                    {"Save the position", keyName(settings_.key[int(Action::Save)]), RowKind::Button, 0},
                    {"Load the position", keyName(settings_.key[int(Action::Load)]), RowKind::Button, 0},
                    {"New galaxy from a seed", "", RowKind::Button, 0}, {"Quit", "", RowKind::Button, 0}};
        case Menu::Multiplayer: {
            const bool blink = std::fmod(glfwGetTime(), 1.0) < 0.5;
            auto field = [&](const std::string& text, int row) { return text + (menuItem_ == row && blink ? "_" : " "); };
            const bool online = netClient_ != nullptr;
            return {{"Server (address:port)", field(serverText_, 0), RowKind::Text, 0},
                    {"Your name", field(nameText_, 1), RowKind::Text, 0},
                    {online ? "Reconnect" : "Connect", inWorld_ ? serverStatus() : "", RowKind::Button, 0},
                    {"Disconnect", "", RowKind::Button, 0},
                    {"Back", "", RowKind::Button, 0}};
        }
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
        case Menu::Bookmarks: {
            std::vector<MenuRow> rows;
            for (size_t i : shownBookmarks()) rows.push_back({bookmarks_[i].name, bookmarkWhere(bookmarks_[i]), RowKind::Button, 0});
            rows.push_back({"Bookmark this place", keyName(settings_.key[int(Action::Bookmark)]), RowKind::Button, 0});
            rows.push_back({"Back", "", RowKind::Button, 0});
            return rows;
        }
        case Menu::Tutorial: {
            const int pages = int(tutorialPages().size());
            return {{"Next page", fmt("%d / %d", tutorialPage_ + 1, pages), RowKind::Button, 0},
                    {"Previous page", "", RowKind::Button, 0},
                    {"Back", "", RowKind::Button, 0}};
        }
        case Menu::NewGalaxy:
            return {{"Seed", seedText_ + (std::fmod(glfwGetTime(), 1.0) < 0.5 ? "_" : " "), RowKind::Text, 0},
                    {"Pick a seed at random", "", RowKind::Button, 0},
                    {"Start in this galaxy", "", RowKind::Button, 0},
                    {"Back", "", RowKind::Button, 0}};
        default: return {};
    }
}

// Where a row of the open menu is drawn: one column, or two for the long list of keys. The sizes
// follow the scale of the interface, as everything drawn does.
Game::MenuBox Game::menuBox(int row, int count) const {
    const ui::Canvas& ui = *ui_;
    const bool two = twoColumns(count);
    const float rowH = ui.px(two ? 36 : 40);
    const int perColumn = two ? (count + 1) / 2 : count;
    const float width = ui.px(two ? 470 : 540), gap = ui.px(18);
    const int columns = two ? 2 : 1;
    const float body = menu_ == Menu::Tutorial ? tutorialBodyHeight() : 0.0f;
    // The title menu has the name of the game above its panel: its rows start lower.
    const float lower = menu_ == Menu::Main && !inWorld_ ? ui.px(64) : 0.0f;
    const float left = std::round((float(fbW_) - (width * columns + gap * (columns - 1))) / 2),
                top = std::round((float(fbH_) - rowH * perColumn - body) / 2 + ui.px(18) + body + lower);
    return {left + float(row / perColumn) * (width + gap), top + float(row % perColumn) * rowH, width, rowH - ui.px(5)};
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
            if (!inWorld_) {
                if (row == 0) { startWorld(); closeMenu(); }
                else if (row == 1) openMenu(Menu::Multiplayer);
                else if (row == 2) { startWorld(); closeMenu(); loadGame(); }
                else if (row == 3) openMenu(Menu::NewGalaxy);
                else if (row == 4) openMenu(Menu::Tutorial);
                else if (row == 5) openMenu(Menu::Audio);
                else if (row == 6) openMenu(Menu::Keys);
                else if (row == 7) glfwSetWindowShouldClose(window_, GLFW_TRUE);
                break;
            }
            {
                const std::string& label = rows[size_t(row)].label;
                if (label == "Resume") closeMenu();
                else if (label == "Multiplayer") openMenu(Menu::Multiplayer);
                else if (label == "Bookmarks") openMenu(Menu::Bookmarks);
                else if (label == "Tutorial") openMenu(Menu::Tutorial);
                else if (label == "Audio") openMenu(Menu::Audio);
                else if (label == "Key bindings") openMenu(Menu::Keys);
                else if (label == "Save the position") { closeMenu(); saveGame(); }
                else if (label == "Load the position") { closeMenu(); loadGame(); }
                else if (label == "New galaxy from a seed") openMenu(Menu::NewGalaxy);
                else if (label == "Quit") glfwSetWindowShouldClose(window_, GLFW_TRUE);
            }
            break;
        case Menu::Bookmarks:
        {
            const std::vector<size_t> shown = shownBookmarks();
            if (row < int(shown.size())) goToBookmark(shown[size_t(row)]);
            else addBookmark();
            break;
        }
        case Menu::Multiplayer:
            if (row == 2) {
                settings_.server = serverText_;
                settings_.playerName = nameText_.empty() ? std::string("Pilot") : nameText_;
                storeSettings();
                startWorld();
                closeMenu();
                connectToServer();
            } else if (row == 3) {
                disconnectFromServer();
            }
            break;
        case Menu::Tutorial: {
            const int pages = int(tutorialPages().size());
            if (row == 0) tutorialPage_ = std::min(tutorialPage_ + 1, pages - 1);
            else if (row == 1) tutorialPage_ = std::max(tutorialPage_ - 1, 0);
            break;
        }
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
                startWorld();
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
    if (menu_ == Menu::Multiplayer && menuItem_ <= 1 && key == GLFW_KEY_BACKSPACE) {
        std::string& field = menuItem_ == 0 ? serverText_ : nameText_;
        if (!field.empty()) field.pop_back();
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
    if (menu_ == Menu::Tutorial && (key == GLFW_KEY_LEFT || key == GLFW_KEY_RIGHT)) {
        const int pages = int(tutorialPages().size());
        tutorialPage_ = std::clamp(tutorialPage_ + (key == GLFW_KEY_RIGHT ? 1 : -1), 0, pages - 1);
        synth_->trigger(Sound::Click);
        return;
    }
    if (menu_ == Menu::Bookmarks && (key == GLFW_KEY_DELETE || key == GLFW_KEY_BACKSPACE) && menuItem_ < int(shownBookmarks().size())) {
        removeBookmark(shownBookmarks()[size_t(menuItem_)]);
        menuItem_ = std::min(menuItem_, int(menuRows().size()) - 1);
        return;
    }
    const int perColumn = twoColumns(count) ? (count + 1) / 2 : count;
    switch (key) {
        case GLFW_KEY_ESCAPE: if (menu_ == Menu::Main) closeMenu(); else openMenu(Menu::Main); break;
        case GLFW_KEY_TAB: menuItem_ = (menuItem_ + 1) % count; break;
        case GLFW_KEY_UP: menuItem_ = (menuItem_ + count - 1) % count; break;
        case GLFW_KEY_DOWN: menuItem_ = (menuItem_ + 1) % count; break;
        case GLFW_KEY_LEFT:
        case GLFW_KEY_RIGHT:
            if (menu_ == Menu::Audio && menuItem_ < 3) {
                const float level = menuItem_ == 0 ? settings_.master : (menuItem_ == 1 ? settings_.music : settings_.effects);
                setVolume(menuItem_, double(level) + (key == GLFW_KEY_LEFT ? -0.05 : 0.05));
            } else if (twoColumns(count)) {
                menuItem_ = std::min(count - 1, (menuItem_ + perColumn) % (2 * perColumn));
            }
            break;
        case GLFW_KEY_ENTER:
        case GLFW_KEY_KP_ENTER:
        case GLFW_KEY_SPACE:
            if (menu_ == Menu::Multiplayer && menuItem_ <= 1 && key == GLFW_KEY_SPACE) break;   // typed, not a click
            menuActivate(menuItem_ == 0 && menu_ == Menu::NewGalaxy ? 2 : (menu_ == Menu::Multiplayer && menuItem_ <= 1 ? 2 : menuItem_));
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
    if (opt_.mouseX < 0) {
        const double cx = winCursorX_ * fbW_ / std::max(winW_, 1), cy = winCursorY_ * fbH_ / std::max(winH_, 1);
        if (cx != cursorX_ || cy != cursorY_) {
            cursorX_ = cx;
            cursorY_ = cy;
            const int row = menuRowAt(cx, cy);
            if (row >= 0 && rebind_ < 0) menuItem_ = row;
        }
    }
    lastX_ = winCursorX_;
    lastY_ = winCursorY_;
}

void Game::drawMenu() {
    TextRenderer& t = *text_;
    ui::Canvas& ui = *ui_;
    using ui::Align;
    using ui::Tone;
    using ui::Type;
    const float W = float(fbW_), H = float(fbH_), lh = ui.lineHeight();
    const bool titleMenu = menu_ == Menu::Main && !inWorld_;
    const std::vector<MenuRow> rows = menuRows();
    const int count = int(rows.size());
    const MenuBox first = menuBox(0, count), last = menuBox(count - 1, count);
    const char* titles[] = {"", "WORMHOLE XTREM  -  PAUSED", "AUDIO", "KEY BINDINGS", "NEW GALAXY", "MULTIPLAYER", "TUTORIAL", "BOOKMARKS"};
    const std::string title = titleMenu ? "WORMHOLE XTREM" : titles[int(menu_)];
    std::string hint = "Arrows or mouse: choose    Enter or click: select    Esc: back";
    if (menu_ == Menu::Audio) hint = "Left / Right or click on the bar: change the level    Esc: back";
    if (menu_ == Menu::Keys) {
        hint = rebind_ >= 0 ? "Press the new key    Esc: keep the old one" : "Enter or click: change a key    Esc: back";
        // A key on several actions does all of them: shown in amber, and named for the chosen row.
        if (rebind_ < 0 && menuItem_ < kActionCount) {
            const std::string others = sharedWith(menuItem_);
            if (!others.empty()) hint = keyName(settings_.key[menuItem_]) + " also does: " + others;
        }
    }
    if (menu_ == Menu::NewGalaxy) hint = "Type the digits of a seed    Enter: start    Esc: back";
    if (menu_ == Menu::Multiplayer) hint = "Type in the fields    Tab: next    Enter: connect    Esc: back";
    if (titleMenu) hint = "Arrows or mouse: choose    Enter or click: select";
    if (menu_ == Menu::Tutorial) hint = "Left / Right: turn the page    Enter or click: select    Esc: back";
    if (menu_ == Menu::Bookmarks) hint = "Enter or click: target it    Delete: remove it    Esc: back";

    // The panel holds the rows, the page of the tutorial above them and the hint under them.
    const float pad = ui.px(26);
    float panelW = std::max(last.x + last.w + pad - (first.x - pad), ui.hintsWidth(hint) + 2 * pad);
    const float body = menu_ == Menu::Tutorial ? tutorialBodyHeight() : 0.0f;
    std::vector<TutorialPage> pages;
    if (menu_ == Menu::Tutorial) {
        pages = tutorialPages();
        for (const std::string& line : pages[size_t(tutorialPage_)].lines) panelW = std::max(panelW, ui.textWidth(line) + 2 * pad + ui.px(12));
    }
    const float panelX = std::round((W - panelW) / 2);
    float bottom = first.y;
    for (int i = 0; i < count; ++i) bottom = std::max(bottom, menuBox(i, count).y + menuBox(i, count).h);
    const float head = titleMenu ? ui.px(22) : ui.windowHeader() + ui.px(16);
    const float panelY = first.y - body - head;
    const ui::Rect panel{panelX, panelY, panelW, bottom + ui.px(18) + ui.lineHeight(Type::Small) + ui.px(20) - panelY};

    if (inWorld_) {
        ui.scrim(0.62f);
    } else {
        // Nothing of the galaxy exists yet: a great faint ring turns slowly behind the menu.
        const float cx = W / 2, cy = H / 2, radius = H * 0.44f, turn = float(std::fmod(uiClock_ * 0.03, 6.2831853));
        t.circle(cx, cy, radius, ui.px(30), ui.tone(Tone::Accent, 0.030f));
        t.circle(cx, cy, radius + ui.px(17), std::max(1.25f, 1.5f * ui.scale()), ui.tone(Tone::Accent, 0.16f));
        t.circle(cx, cy, radius - ui.px(17), std::max(1.25f, 1.5f * ui.scale()), ui.tone(Tone::Accent, 0.10f));
        for (int i = 0; i < 36; ++i) {
            const float a = turn + float(i) * 6.2831853f / 36.0f;
            t.arc(cx, cy, radius, a, a + 0.085f, ui.px(10), ui.tone(Tone::Accent, i % 4 == 0 ? 0.16f : 0.06f));
        }
    }
    if (titleMenu) {
        // The name of the game, with the ring that gives it, above the panel.
        const float nameY = panelY - ui.px(26) - ui.lineHeight(Type::Display), mark = ui.px(58);
        ui.icon(ui::Icon::Gate, W / 2, nameY - ui.px(18) - mark * 0.5f, mark, ui.tone(Tone::Accent));
        ui.text(W / 2, nameY, title, Type::Display, ui.tone(Tone::Text), Align::Centre);
        ui.panel(panel, 0.90f, true);
    } else {
        // "NAME  -  STATE" gives the panel its title and a note at the right of its bar.
        const size_t dash = title.find("  -  ");
        ui.window(panel, title.substr(0, dash), dash == std::string::npos ? std::string() : title.substr(dash + 5));
    }
    if (menu_ == Menu::Tutorial) {
        // The page: its heading, then its lines, left-aligned in the panel.
        const TutorialPage& page = pages[size_t(tutorialPage_)];
        float y = panelY + head;
        ui.text(panelX + pad, y, page.heading, Type::Title, ui.tone(Tone::Text));
        y += ui.lineHeight(Type::Title) + ui.px(12);
        for (const std::string& line : page.lines) {
            ui.text(panelX + pad, y, line, Type::Body, ui.tone(Tone::Text, 0.86f));
            y += lh + ui.px(4);
        }
    }
    for (int i = 0; i < count; ++i) {
        const MenuBox b = menuBox(i, count);
        const MenuRow& row = rows[size_t(i)];
        const bool chosen = i == menuItem_;
        const ui::Rect r{b.x, b.y, b.w, b.h};
        if (row.kind == RowKind::Text) {
            // A field to type in: its text starts at the left of a darker box, so the cursor does not make it jump.
            ui.button(r, row.label, "", chosen);
            const float fx = std::round(b.x + b.w * 0.44f), fy = b.y + ui.px(4), fw = b.x + b.w - ui.px(8) - fx, fh = b.h - 2 * ui.px(4);
            t.box(fx, fy, fw, fh, {ui.px(2), 0}, {0.0f, 0.02f, 0.04f, 0.60f}, {0.0f, 0.02f, 0.04f, 0.60f});
            t.boxOutline(fx, fy, fw, fh, {ui.px(2), 0}, 1.0f, ui.tone(Tone::Accent, chosen ? 0.70f : 0.22f));
            ui.text(fx + ui.px(10), b.y + std::round((b.h - lh) / 2), row.value, Type::Body, ui.tone(Tone::Text));
            continue;
        }
        const bool alert = menu_ == Menu::Keys && (rebind_ == i || (i < kActionCount && !sharedWith(i).empty()));
        ui.button(r, row.label, row.value, chosen, alert ? Tone::Warn : Tone::Accent, row.kind == RowKind::Key);
        if (row.kind == RowKind::Slider) ui.slider({b.x + b.w * 0.42f, b.y, b.w * 0.38f, b.h}, float(row.fraction), chosen);
    }
    ui.hints(W / 2, bottom + ui.px(18), hint, Align::Centre);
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
    s.clock = clock_;       // the hour goes on
    std::string error;
    if (applySave(s, error)) notify(fmt("New galaxy  -  seed %llu", static_cast<unsigned long long>(seed)));
    else notify("No galaxy: " + error);
}

void Game::handleInput(double dt) {
    double x = winCursorX_, y = winCursorY_;
    if (chatInput_) {
        lastX_ = x;
        lastY_ = y;
        return;
    }
    double yaw = 0, pitch = 0, roll = 0;
    if (dialUi_ && mouseLook_) setMouseLook(false);         // the console needs the cursor
    // A left drag of more than a few pixels turns the camera round the ship, not the ship.
    if (leftDown_ && !orbiting_) {
        leftDragPx_ += std::fabs(x - lastX_) + std::fabs(y - lastY_);
        if (leftDragPx_ > 6.0 && !onFoot_ && !dialUi_) {
            orbiting_ = true;
            camRecentre_ = false;
            if (canCaptureMouse()) glfwSetInputMode(window_, GLFW_CURSOR, GLFW_CURSOR_DISABLED);
            readCursor(window_, x, y);
            lastX_ = x;
            lastY_ = y;
        }
    }
    // The mouse reports its moves in bursts that do not fall evenly on the frames; what it moved
    // is spread over about two frames, so a steady sweep turns at a steady rate.
    const double spread = dt > 0 ? 1.0 - std::exp(-dt / 0.035) : 0.0;
    if (orbiting_) {
        orbitYaw_ -= (x - lastX_) * 0.004;
        orbitPitch_ -= (y - lastY_) * 0.004;
    } else if (looking_ || mouseLook_) {
        mouseYaw_ -= (x - lastX_) * 0.0022;
        mousePitch_ -= (y - lastY_) * 0.0022;
    } else {
        mouseYaw_ = mousePitch_ = 0;
    }
    if (!orbiting_) orbitYaw_ = orbitPitch_ = 0;
    camYaw_ = std::remainder(camYaw_ + orbitYaw_ * spread, 2.0 * kPi);
    camPitch_ = clampd(camPitch_ + orbitPitch_ * spread, -1.45, 1.45);
    orbitYaw_ -= orbitYaw_ * spread;
    orbitPitch_ -= orbitPitch_ * spread;
    yaw += mouseYaw_ * spread;
    pitch += mousePitch_ * spread;
    mouseYaw_ -= mouseYaw_ * spread;
    mousePitch_ -= mousePitch_ * spread;
    if (mouseLook_) {
        // With the mouse captured, what is aimed at is what is in the middle of the picture.
        cursorX_ = fbW_ * 0.5;
        cursorY_ = fbH_ * 0.5;
    } else if (!looking_ && !orbiting_ && opt_.mouseX < 0) {
        cursorX_ = x * fbW_ / std::max(winW_, 1);
        cursorY_ = y * fbH_ / std::max(winH_, 1);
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
        if (!bookmarkListOpen()) {    // the open bookmarks list takes Up and Down
            if (down(GLFW_KEY_UP)) pitch += turn;
            if (down(GLFW_KEY_DOWN)) pitch -= turn;
        }
        turnRate_ = {};
    } else {
        // In flight the keys turn the ship at a rate that takes about a tenth of a second to build up
        // and to die down: quick enough to aim, without the jolt of a turn that starts at full rate.
        const double rate = 1.2;
        const bool upDown = !bookmarkListOpen();      // the open bookmarks list takes Up and Down
        const dvec3 wanted((down(GLFW_KEY_LEFT) ? rate : 0.0) - (down(GLFW_KEY_RIGHT) ? rate : 0.0),
                           upDown ? (down(GLFW_KEY_UP) ? rate : 0.0) - (down(GLFW_KEY_DOWN) ? rate : 0.0) : 0.0,
                           landed_ ? 0.0 : (held(Action::RollLeft) ? rate : 0.0) - (held(Action::RollRight) ? rate : 0.0));
        turnRate_ += (wanted - turnRate_) * (1.0 - std::exp(-11.0 * dt));
        if (length(wanted) == 0.0 && length(turnRate_) < 1e-3) turnRate_ = {};
        yaw += turnRate_.x * dt;
        pitch += turnRate_.y * dt;
        roll += turnRate_.z * dt;
    }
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
    advanceClock(dt);       // before anything looks at the ground: the planets turn, and carry what stands on them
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
        flyVel_ = {};
        boostLevel_ = 0;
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
    if (!chatInput_) {
        if (held(Action::Forward)) dir += b.fwd;
        if (held(Action::Back)) dir -= b.fwd;
        if (held(Action::Right)) dir += b.right;
        if (held(Action::Left)) dir -= b.right;
        if (held(Action::Up) || down(GLFW_KEY_SPACE)) dir += b.up;
        if (held(Action::Down)) dir -= b.up;      // Ctrl is kept for the camera (Ctrl + wheel)
    }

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
            if (arriveFacingCity_ >= 0 && arriveFacingCity_ == sitePlanet_) {
                if (const std::optional<dvec3> city = citySiteKm()) {
                    rot_ = lastRot_ = quatLookAt(normalize(*city - sysKm_), siteFrame().up);
                    notify("Above the city  -  fly down to the cyan marker");
                }
            }
            arriveFacingCity_ = -1;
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
    }
    if (drive_ == Drive::Normal && !falling_) {
        // Normal engines: the speed follows the distance to the nearest body and never exceeds light.
        // It is kept as a fraction of that distance per second, in the ship's axes, and eases towards
        // what the keys ask for (a quarter of a second to get going, a little more to coast to a stop),
        // so a ship that brakes near a planet still brakes at once with the distance.
        const bool boosting = held(Action::Fast) && length(dir) > 0;
        boostLevel_ += ((boosting ? 1.0 : 0.0) - boostLevel_) * (1.0 - std::exp(-(boosting ? 5.0 : 4.0) * dt));
        const dvec3 local = length(dir) > 0 ? normalize(dvec3(dot(dir, b.right), dot(dir, b.up), dot(dir, b.fwd))) : dvec3();
        const dvec3 wantedVel = local * (throttle_ * std::pow(10.0, boostLevel_));
        const double ease = length(wantedVel) >= length(flyVel_) ? 9.0 : 7.0;
        flyVel_ += (wantedVel - flyVel_) * (1.0 - std::exp(-ease * dt));
        if (length(wantedVel) == 0.0 && length(flyVel_) < 0.01 * throttle_) flyVel_ = {};
        if (length(flyVel_) > 0) {
            double step = std::min(length(flyVel_) * ref, kLightSpeedLyS) * dt;
            if (inSystem_) step = std::min(step, 0.5 * ref);   // never jump through a planet
            const dvec3 heading = normalize(b.right * flyVel_.x + b.up * flyVel_.y + b.fwd * flyVel_.z);
            moveBy(heading * step);
        }
    } else {
        flyVel_ = {};
        boostLevel_ = 0;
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
            // What is built on a gate site or parcel is solid too.
            if (solid && (nearPlanet_ == sitePlanet_ || !activeParcels_.empty()) && drive_ == Drive::Normal && wasInSystem &&
                (tour_ == Tour::Off || tour_ == Tour::Done))
                collideShip(before);
        }
        syncCurrentPlanetState();
        gal_ = system_.starPos + sysKm_ / kLyKm;
    }
    if (wasInSystem == inSystem_ && frameBefore == frame_.cell && dt > 0) {
        const dvec3 after = inSystem_ ? sysKm_ : gal_ * kLyKm;
        speedKmS_ = length(after - before) / dt;
        if (speedKmS_ > 1e-9) shipVelDir_ = normalize(after - before);
        // Falling into a black hole, the ship passes the observers at rest ever faster, but never as
        // fast as light (the picture's swirl round the hole is not its speed).
        if (falling_) speedKmS_ = fallSpeed() * kLightSpeedKmS;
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
    if (buildMode_ && onFoot_) {
        hoverStar_.reset();
        hoverGalaxy_.reset();
        hoverNebula_.reset();
        hoverPlanet_ = -1;
        updateBuildPreview();
        if (clickPending_) {
            placeBuiltStructure();
            clickPending_ = false;
        }
        return;
    }
    if (looking_ || orbiting_ || cursorX_ < 0 || cursorY_ < 0 || cursorX_ >= fbW_ || cursorY_ >= fbH_ || overBookmarkHud(cursorX_, cursorY_)) {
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
        const double starKm = system_.star.radius * kSolarRadiusKm * (system_.star.cls == StarClass::BlackHole ? kShadowRs : 1.0);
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
            t.name = galaxy_->starName(hoverStar_->id);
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
    a.master = paused_ ? 0.0f : settings_.master;       // the sound fades out while the window is minimised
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
        a.danger = float(saturate((blackHole().dangerRs - length(sysKm_) / blackHoleRadiusKm()) / (blackHole().dangerRs - kCaptureRadius)));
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
    if (sys.star.cls == StarClass::BlackHole) lines.push_back(fmt("Temperature  %.0f K (hottest ring of the disc, as seen)", holeModel(hit.id, sys.star.mass).discTemp));
    else lines.push_back(fmt("Temperature  %.0f K", sys.star.temp));
    lines.push_back(fmt("Luminosity   %.4g Lsun", sys.star.lum));
    if (sys.star.cls == StarClass::BlackHole) {
        const double horizonKm = sys.star.radius * kSolarRadiusKm;
        const BlackHoleModel model = holeModel(hit.id, sys.star.mass);
        lines.push_back(fmt("Mass         %.4g Msun", sys.star.mass));
        // Sizes of a hole that turns, in r_s: half of those of kerr.h, which are in units of M.
        lines.push_back(fmt("Spin         a = %.2f (prograde disc, innermost stable orbit %.2f r_s)", model.spin, model.discInner));
        lines.push_back("Horizon      " + formatDistanceKm(horizonKm * 0.5 * kerrHorizon(model.spin)) + " radius");
        lines.push_back("Shadow       " + formatDistanceKm(horizonKm * 0.5 * kerrCriticalLMin(model.spin)) + " to " +
                        formatDistanceKm(horizonKm * 0.5 * kerrCriticalLMax(model.spin)) + " across the equator, from the centre");
        lines.push_back("Disc         " + formatDistanceKm(horizonKm * model.discInner) + " to " + formatDistanceKm(horizonKm * model.discOuter) +
                        (model.jets ? ", jets" : ""));
        lines.push_back("No return    inside " + formatDistanceKm(horizonKm * kCaptureRadius) + " (innermost stable orbit without spin)");
        if (model.tidalRs > kCaptureRadius) lines.push_back("Tides        tear ships apart inside " + formatDistanceKm(horizonKm * model.tidalRs));
        lines.push_back(galaxy_->isCentralBlackHole(hit.id) ? "Wormhole     leads to another galaxy" : "Wormhole     leads elsewhere in this galaxy");
    } else {
        lines.push_back(fmt("Mass         %.2f Msun    Radius %.3g Rsun", sys.star.mass, sys.star.radius));
    }
    if (sys.planets.empty()) {
        lines.push_back("Planets      none");
    } else {
        lines.push_back(fmt("Planets      %zu  (%d landable, %d giant%s)", sys.planets.size(), landable, giants, giants == 1 ? "" : "s"));
        // A gate shows once the system is known, its city once its world is.
        const bool known = systemKnown(hit.id);
        for (const Planet& p : sys.planets) {
            const char* mark = "";
            if (known && p.gate) mark = p.city && placeKnown(frame_.cell, hit.id, p.index) ? "  gate, city" : "  gate";
            lines.push_back(fmt("  %-9s %-13s %7.2f AU  %6.0f km%s", planetShortLabel(sys.name, p).c_str(), planetTypeName(p.type), p.orbitAu,
                                p.radiusKm, mark));
        }
        GateAddress address;
        if (known) {
            for (const Planet& p : sys.planets)
                if (p.gate && encodeGateAddress(hit.id.cell, address)) lines.push_back("Gate address " + gateAddressText(address));
        } else {
            lines.push_back("Signals      unscanned, probe it to learn more");
        }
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
    const PlanetKey pk{frame_.cell, system_.id, p.index};
    std::string pCode;
    encodePlanetCode(pk, frame_.cell, pCode);
    const bool known = planetKnown(p.index);
    const CivilizationProfile civ = planetCivilization(p.index);
    std::vector<std::string> lines;
    // Before it is known only a telescope's data: no code, civilization, gate or city.
    if (known) {
        lines.push_back(formatDisplayAddress(planetDisplayName(p), pCode));
        lines.push_back(fmt("Code         %s", pCode.c_str()));
        lines.push_back(fmt("Civilization %s (%s)", civilizationEraName(civ.era), settlementStateName(civ.state)));
    } else {
        lines.push_back(planetDisplayName(p));
        lines.push_back("Signals      unscanned, probe it to learn more");
    }
    const std::vector<std::string> passive = {
        fmt("Type         %s", planetTypeName(p.type)),
        fmt("Landing      %s", isLandable(p.type) ? "possible" : "impossible (no solid surface)"),
        "Distance     " + formatDistanceKm(distKm),
        fmt("Orbit        %.3f AU    Year %.1f days", p.orbitAu, p.periodDays),
        fmt("Radius       %.0f km    Mass %.3g Earth", p.radiusKm, p.massEarth),
        fmt("Gravity      %.2f g     Day %.1f h", p.gravity, p.dayHours),
        std::isfinite(solarDaySeconds(p)) ? fmt("Axis         tilted %.0f deg    Hour below %s", planetObliquity(p) * 180.0 / kPi, hourText(p.index, sysKm_).c_str())
                                          : fmt("Axis         tilted %.0f deg    Always the same face to its sun", planetObliquity(p) * 180.0 / kPi),
        fmt("Temperature  %.0f K", p.tempK),
        fmt("Atmosphere   %s        Moons %d", p.atmosphere ? "yes" : "no ", p.moons),
    };
    lines.insert(lines.end(), passive.begin(), passive.end());
    if (p.rings.present())
        lines.push_back(fmt("Ringed       %.2f to %.2f radii, tilt %.1f deg", p.rings.innerRadii, p.rings.outerRadii, planetObliquity(p) * 180.0 / kPi));
    if (!known) return lines;
    if (civ.lightPollution > 0.01f) {
        lines.push_back(fmt("Light glow   %d %%", int(std::lround(civ.lightPollution * 100.0f))));
    }
    if (p.gate) {
        GateAddress address;
        std::string gCode;
        encodeGateCode(system_.id.cell, gCode);
        if (encodeGateAddress(system_.id.cell, address)) {
            lines.push_back("Gate         " + gateAddressText(address) + (gCode.empty() ? "" : "   [" + gCode + "]"));
        }
        const Site previewSite = generateSite(p, &civ);
        if (previewSite.city && previewSite.population > 0) {
            lines.push_back(fmt("City         %d inhabitants around the gate", previewSite.population));
        }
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
    const float width = std::max(1.5f, 2.0f * ui_->scale());
    for (const GlyphStroke& stroke : gateGlyph(symbol)) {
        const float step = size / 2;
        text_->line(x + float(stroke.from % 3) * step, y + float(stroke.from / 3) * step, x + float(stroke.to % 3) * step,
                    y + float(stroke.to / 3) * step, width, color);
    }
}

namespace {
// Layout of the dialling console on screen, shared by drawing and clicking.
struct DialLayout {
    float x, y, cell, key;     // top-left of the 6x6 grid of symbols, the pitch of its keys and their size
    float slot;                // the pitch of the seven slots of the address, above the grid
    float bookX, bookY, bookW, bookRow, bookH;   // the list of known gates: its rows' pitch and height
    ui::Rect window;           // the panel round it all
};
DialLayout dialLayout(const ui::Canvas& ui, int width, int height, size_t entries) {
    DialLayout l;
    const float gap = ui.px(36), pad = ui.px(28);
    l.cell = ui.px(62);
    l.key = l.cell - ui.px(6);
    l.slot = std::floor(6 * l.cell / 7);
    l.bookW = ui.px(340);
    // The list is as tall as the grid: seven gates fit, more make the rows a little lower.
    l.bookRow = std::clamp(std::floor(6 * l.cell / float(std::max<size_t>(entries, 1))), ui.px(48), ui.px(60));
    l.bookH = l.bookRow - ui.px(6);
    const float total = 6 * l.cell + gap + l.bookW;
    l.x = std::round((float(width) - total) / 2);
    l.y = std::round(float(height) / 2 - 3 * l.cell + ui.px(56));
    l.bookX = l.x + 6 * l.cell + gap;
    l.bookY = l.y;
    l.window = {l.x - pad, l.y - ui.px(104) - ui.windowHeader(), total + 2 * pad, ui.windowHeader() + ui.px(104) + 6 * l.cell + ui.px(58)};
    return l;
}

// The tone of a notice, from what it says: a refusal or a failure is a warning.
ui::Tone noticeTone(const std::string& text) {
    for (const char* word : {"Cannot", "cannot", "failed", "not saved", "No ", "Not ", "refused", "denied", "lost"})
        if (text.find(word) != std::string::npos) return ui::Tone::Warn;
    return ui::Tone::Accent;
}

// How visible a notice is, from its age: it fades and slides in, stays, then fades out.
float noticeVisible(double age, double life) {
    if (age < 0 || age >= life) return 0.0f;
    const double in = saturate(age / 0.22), out = saturate((life - age) / 0.45);
    return float(std::min(in * in * (3.0 - 2.0 * in), out));
}
}  // namespace

void Game::drawDialUi() {
    TextRenderer& t = *text_;
    ui::Canvas& ui = *ui_;
    using ui::Tone;
    using ui::Type;
    const DialLayout l = dialLayout(ui, fbW_, fbH_, addressBook_.size());
    const float lh = ui.lineHeight(), lhSmall = ui.lineHeight(Type::Small);
    ui.window(l.window, "Gate console", "dial seven symbols");

    // The seven slots of the address being dialled; the next one to fill breathes.
    const float slotW = l.slot - ui.px(6), slotH = ui.px(66), slotY = l.y - ui.px(88);
    for (int i = 0; i < kGateLength; ++i) {
        const float sx = l.x + float(i) * l.slot;
        const bool filled = i < int(dialled_.size()), next = i == int(dialled_.size());
        const float pulse = next ? 0.35f + 0.25f * float(std::sin(uiClock_ * 4.0)) : 0.0f;
        const Corners corners{ui.px(2), ui.px(7)};
        if (filled) t.boxGlow(sx, slotY, slotW, slotH, corners, ui.px(10), ui.tone(Tone::Accent, 0.16f));
        t.box(sx, slotY, slotW, slotH, corners, filled ? Rgba{0.08f, 0.26f, 0.35f, 0.92f} : Rgba{0.03f, 0.07f, 0.11f, 0.85f},
              filled ? Rgba{0.05f, 0.17f, 0.25f, 0.92f} : Rgba{0.02f, 0.05f, 0.08f, 0.85f});
        t.boxOutline(sx, slotY, slotW, slotH, corners, 1.0f, ui.tone(Tone::Accent, filled ? 0.80f : 0.18f + pulse));
        if (filled) {
            const float g = std::round(slotW * 0.56f);
            drawGlyph(dialled_[size_t(i)], sx + std::round((slotW - g) / 2), slotY + ui.px(8), g, ui.tone(Tone::Text));
            ui.text(sx + slotW / 2, slotY + slotH - lhSmall - ui.px(3), std::string(1, gateSymbolChar(dialled_[size_t(i)])), Type::Small,
                    ui.tone(Tone::Accent), ui::Align::Centre);
        } else {
            ui.text(sx + slotW / 2, slotY + std::round((slotH - lhSmall) / 2), std::to_string(i + 1), Type::Small, ui.tone(Tone::Dim, 0.45f),
                    ui::Align::Centre);
        }
    }
    // The 36 symbols, each with the key that types it.
    for (int s = 0; s < kGateSymbols; ++s) {
        const ui::Rect key{l.x + float(s % 6) * l.cell, l.y + float(s / 6) * l.cell, l.key, l.key};
        const bool hot = key.contains(cursorX_, cursorY_);
        ui.button(key, "", "", hot);
        const float g = std::round(l.key * 0.52f);
        drawGlyph(s, key.x + std::round((l.key - g) / 2) - ui.px(3), key.y + ui.px(9), g, ui.tone(hot ? Tone::Text : Tone::Accent));
        ui.text(key.x + l.key - ui.px(7), key.y + l.key - lhSmall - ui.px(2), std::string(1, gateSymbolChar(s)), Type::Small,
                ui.tone(Tone::Dim, hot ? 1.0f : 0.85f), ui::Align::Right);
    }
    // Known addresses: click one to dial it.
    ui.text(l.bookX, l.bookY - ui.px(84), "Gates nearby", Type::Label, ui.tone(Tone::Accent, 0.9f));
    ui.text(l.bookX, l.bookY - ui.px(84) + ui.lineHeight(Type::Label) + ui.px(4), "click one to dial it", Type::Small, ui.tone(Tone::Dim));
    for (size_t i = 0; i < addressBook_.size(); ++i) {
        const ui::Rect row{l.bookX, l.bookY + float(i) * l.bookRow, l.bookW, l.bookH};
        const bool hot = row.contains(cursorX_, cursorY_);
        ui.button(row, "", "", hot);
        const float top = row.y + std::round((row.h - lh - lhSmall) / 2);
        // Whether it is day at that gate is told now: its world turns.
        const KnownGate& known = addressBook_[i];
        const std::string name = known.name + (sunHeight(known.world, clock_, known.siteDir) > 0.15 ? "  day" : "  night");
        ui.text(row.x + ui.px(14), top, name, Type::Body, ui.tone(Tone::Text, hot ? 1.0f : 0.88f));
        const float ay = top + lh;
        const std::string code = gateAddressText(addressBook_[i].address);
        ui.text(row.x + ui.px(14), ay, code, Type::Small, ui.tone(Tone::Accent));
        const float g = ui.px(13), gx = row.x + row.w - ui.px(14) - 7 * (g + ui.px(8)) + ui.px(8);
        for (int k = 0; k < kGateLength; ++k)
            drawGlyph(addressBook_[i].address.symbol[size_t(k)], gx + float(k) * (g + ui.px(8)), ay + std::round((lhSmall - g) / 2), g, ui.tone(Tone::Accent, 0.85f));
    }
    GateAddress own;
    if (encodeGateAddress(system_.id.cell, own)) {
        const float fy = l.y + 6 * l.cell + ui.px(10);
        ui.text(l.x, fy + std::round(0.975f * (ui.style(Type::Body).size - ui.style(Type::Label).size)), "This gate", Type::Label, ui.tone(Tone::Dim));
        ui.text(l.x + ui.textWidth("THIS GATE", Type::Label) + ui.px(12), fy, gateAddressText(own), Type::Body, ui.tone(Tone::Text));
    }
}

// A click while the console is open: a symbol key or an entry of the address list.
bool Game::dialUiClick() {
    const DialLayout l = dialLayout(*ui_, fbW_, fbH_, addressBook_.size());
    for (int s = 0; s < kGateSymbols; ++s) {
        const ui::Rect key{l.x + float(s % 6) * l.cell, l.y + float(s / 6) * l.cell, l.key, l.key};
        if (key.contains(cursorX_, cursorY_)) {
            dialSymbol(s);
            return true;
        }
    }
    for (size_t i = 0; i < addressBook_.size(); ++i) {
        const ui::Rect row{l.bookX, l.bookY + float(i) * l.bookRow, l.bookW, l.bookH};
        if (row.contains(cursorX_, cursorY_)) {
            dialled_.clear();
            for (uint8_t symbol : addressBook_[i].address.symbol) dialSymbol(symbol);
            return true;
        }
    }
    return false;
}

void Game::drawHud() {
    TextRenderer& t = *text_;
    ui::Canvas& ui = *ui_;
    using ui::Align;
    using ui::Icon;
    using ui::Tone;
    using ui::Type;
    const float lh = ui.lineHeight(), lhSmall = ui.lineHeight(Type::Small);

    // Labels of the bodies of the current system, nearest first; a label that would overlap one already
    // placed is skipped. The digit that targets a body is shown as its key.
    if (inSystem_) {
        struct Box { float x, y, w, h; };
        std::vector<Box> placed;
        auto place = [&](float x, float y, bool centred, const std::string& key, const std::string& name, const std::string& detail, Tone tone) {
            const float keyW = key.empty() ? 0.0f : ui.keycapWidth(key) + ui.px(7);
            Box box{x, y, keyW + ui.tagWidth(name, detail), lh};
            if (centred) box.x = std::round(x - box.w / 2);
            // Whole, and clear of the bands of the headline at the top and of the panels at the bottom.
            if (box.x < ui.px(6) || box.x + box.w > float(fbW_) - ui.px(6) || box.y < ui.px(76) || box.y + box.h > float(fbH_) - ui.px(84)) return;
            for (const Box& o : placed)
                if (box.x < o.x + o.w + ui.px(8) && o.x < box.x + box.w + ui.px(8) && box.y < o.y + o.h && o.y < box.y + box.h) return;
            placed.push_back(box);
            if (!key.empty()) ui.keycap(box.x, box.y + std::round((lh - lhSmall) / 2), key, 0.85f);
            ui.tag(box.x + keyW, box.y, name, detail, tone);
        };
        // The two arcs of the flight instruments, with their marks, keep their room (see below).
        if (!onFoot_ && (chaseView_ || gateTransit_ > 0)) {
            const float W = float(fbW_), H = float(fbH_), radius = std::round(std::min(H * 0.37f, W * 0.30f));
            const float inner = radius * std::cos(0.5f) - ui.px(12), outer = radius + ui.px(110);
            const float top = H / 2 - radius * std::sin(0.5f) - ui.px(52), bottom = H / 2 + radius * std::sin(0.5f) + ui.px(64);
            placed.push_back({W / 2 - outer, top, outer - inner, bottom - top});
            placed.push_back({W / 2 + inner, top, outer - inner, bottom - top});
        }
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
            place(x, y - float(pixels) - lh - ui.px(10), true, p->index < 9 ? std::to_string(p->index + 1) : std::string(),
                  planetShortLabel(system_.name, *p), formatDistanceKm(dist), isLandable(p->type) ? Tone::Text : Tone::Dim);
        }
        if (project(-sysKm_, x, y)) place(x + ui.px(14), y + ui.px(10), false, "0", system_.name, "", Tone::Dim);
    }

    const float W = float(fbW_), H = float(fbH_), cx = std::round(W / 2), cy = std::round(H / 2);
    const double pixelsPerRadian = fbH_ / (2.0 * std::tan(fovY() * 0.5));
    const Basis basis = viewBasis();     // the instruments show what the camera sees

    // On foot: no flight instruments, just where one is and what can be done.
    if (onFoot_) {
        const Planet& p = system_.planets[size_t(nearPlanet_)];
        std::string pCode;
        encodePlanetCode({frame_.cell, system_.id, nearPlanet_}, frame_.cell, pCode);
        std::string where = "On foot  -  " + formatDisplayAddress(planetDisplayName(p), pCode) + "  -  " + planetTypeName(p.type);
        std::string second = frame_.name + " (" + frame_.classLabel + ")";
        GateAddress own;
        if (p.gate && encodeGateAddress(system_.id.cell, own)) second += "   gate address " + gateAddressText(own);
        second += "   local time " + hourText(nearPlanet_, sysKm_);
        const ui::Rect head = ui.headline(cx, ui.px(14), Icon::Walker, where, second);
        drawBookmarkHud(head.x + head.w, head.y + head.h, H * 0.40f - ui.px(8));
        // What is aimed at: a dot in a faint ring.
        t.circle(cx, cy, ui.px(5), std::max(1.0f, 1.25f * ui.scale()), {0.0f, 0.012f, 0.03f, 0.35f});
        t.disc(cx, cy, std::max(1.5f, 2.0f * ui.scale()), ui.tone(Tone::Accent));
        // What can be done here, at the bottom.
        const std::string prompt = footPrompt();
        if (!prompt.empty()) {
            const float pw = ui.hintsWidth(prompt) + 2 * ui.px(24), ph = lhSmall + ui.px(20);
            const ui::Rect bar{std::round(cx - pw / 2), H - ph - ui.px(18), pw, ph};
            ui.panel(bar, 0.68f);
            ui.hints(cx, bar.y + ui.px(10), prompt, Align::Centre);
        }
        ui.notice(cx, H * 0.16f, gateMessage_, noticeTone(gateMessage_), noticeVisible(time_ - gateMessageTime_, 4.0));
        // A marker over the parked ship.
        float x, y;
        if (shipIsHere() && gateTransit_ <= 0 && project(parked_.posKm - sysKm_, x, y) && x > 0 && x < W && y > 0 && y < H) {
            const std::string distance = formatDistanceKm(length(parked_.posKm - sysKm_));
            const float size = ui.px(16), w = size + ui.px(7) + ui.tagWidth("ship", distance), left = std::round(x - w / 2), top = y - ui.px(60);
            ui.icon(Icon::Ship, left + size / 2 + 1, top + lh / 2 + 1, size, {0.0f, 0.012f, 0.03f, 0.5f});
            ui.icon(Icon::Ship, left + size / 2, top + lh / 2, size, ui.tone(Tone::Accent));
            ui.tag(left + size + ui.px(7), top, "ship", distance, Tone::Accent);
        }
        drawMultiplayerOverlay();
        if (dialUi_) drawDialUi();
        else if (showHelp_) drawControls();
        t.flush(fbW_, fbH_);
        return;
    }

    // A marker round a place (rel: from the eye, km), or an arrow on the edge of the view when the
    // place is not in sight.
    auto marker = [&](const dvec3& rel, const std::string& name, Tone tone, float opacity) {
        float x, y;
        const std::string distance = formatDistanceKm(length(rel));
        if (project(rel, x, y) && x > 0 && x < W && y > 0 && y < H) {
            ui.marker(x, y, name, distance, tone, opacity);
            return;
        }
        ui.edgeArrow(cx, cy, float(dot(rel, basis.right)), float(-dot(rel, basis.up)), std::min(W, H) * 0.40f, name, distance, tone, opacity);
    };

    // Target marker.
    if (target_) marker(targetOffsetLy(*target_) * kLyKm, target_->name, Tone::Text, 1.0f);

    // The city of a gate world, once known, from its planet's neighbourhood until one is in it.
    if (const std::optional<dvec3> city = citySiteKm()) {
        const Planet& p = system_.planets[size_t(sitePlanet_)];
        const double away = length(*city - sysKm_);
        if (away < p.radiusKm * 40.0 && away > 3.0) {
            // Beyond the horizon it is still shown, fainter: the planet hides it.
            const bool inView = dot(sysKm_ - *city, normalize(*city - p.posKm)) > 0;
            marker(*city - sysKm_, "City", Tone::Accent, inView ? 1.0f : 0.5f);
        }
    }

    ui.reticle(cx, cy);

    // In the cockpit view the dashboard's screens show the speed, the throttle, the range, the horizon,
    // the drive and the target (cockpitInstruments): the HUD does not draw them a second time.
    const bool cockpit = !chaseView_ && gateTransit_ <= 0;

    // Artificial horizon and pitch ladder, close to a planet.
    if (!cockpit && inSystem_ && nearPlanet_ >= 0 && altitudeKm_ < system_.planets[size_t(nearPlanet_)].radiusKm * 0.5 && !falling_) {
        const dvec3 up = normalize(sysKm_ - system_.planets[size_t(nearPlanet_)].posKm);
        const double pitch = std::asin(clampd(dot(basis.fwd, up), -1.0, 1.0));
        const double ux = dot(up, basis.right), uy = dot(up, basis.up);
        if (std::hypot(ux, uy) > 0.05) {
            const double roll = std::atan2(ux, uy);
            const float upX = float(std::sin(roll)), upY = float(-std::cos(roll));     // "up" on screen
            const float alongX = -upY, alongY = upX;
            const float thin = std::max(1.25f, 1.5f * ui.scale());
            for (int mark = -60; mark <= 60; mark += 10) {
                const float offset = float((mark * kPi / 180.0 - pitch) * pixelsPerRadian);
                if (std::fabs(offset) > H * 0.30f) continue;
                const float mx = cx + upX * offset, my = cy + upY * offset;
                const float half = H * (mark == 0 ? 0.25f : 0.085f), gap = H * (mark == 0 ? 0.06f : 0.03f);
                const Rgba color = ui.tone(Tone::Accent, mark == 0 ? 0.95f : 0.45f);
                const float width = mark == 0 ? thin + 0.75f : thin;
                for (float side : {-1.0f, 1.0f}) {
                    const float x0 = mx + side * alongX * gap, y0 = my + side * alongY * gap, x1 = mx + side * alongX * half, y1 = my + side * alongY * half;
                    t.line(x0 + 1, y0 + 1, x1 + 1, y1 + 1, width, {0.0f, 0.012f, 0.03f, 0.30f});
                    t.line(x0, y0, x1, y1, width, color);
                }
                if (mark != 0)
                    ui.text(mx + alongX * (half + ui.px(10)), my + alongY * (half + ui.px(10)) - lhSmall / 2, fmt("%+d", mark), Type::Small,
                            ui.tone(Tone::Accent, 0.60f), Align::Left, true);
            }
        }
    }

    // Two arcs round the centre, on a logarithmic scale: speed on the left, range or altitude on the right.
    if (!cockpit) {
        auto along = [](double v, double lo, double hi) { return float(saturate(std::log10(std::max(v, lo) / lo) / std::log10(hi / lo))); };
        const float radius = std::round(std::min(H * 0.37f, W * 0.30f));
        ui::ArcGauge speed;
        speed.left = true;
        speed.title = "SPEED";
        speed.readout = formatSpeedKmS(speedKmS_);
        speed.note = fmt("THR x%.2f", throttle_);
        speed.value = along(speedKmS_, 1e-3, kLightSpeedKmS);
        speed.ticks = {{along(1e-3, 1e-3, kLightSpeedKmS), "1 m/s"}, {along(1.0, 1e-3, kLightSpeedKmS), "1 km/s"},
                       {along(1e3, 1e-3, kLightSpeedKmS), "1000"}, {1.0f, "c"}};
        if (speedKmS_ > kLightSpeedKmS * 1.001) speed.tone = Tone::Warn;
        ui.arcGauge(cx, cy, radius, speed);

        const bool nearGround = inSystem_ && nearPlanet_ >= 0 && altitudeKm_ < system_.planets[size_t(nearPlanet_)].radiusKm * 4.0;
        const double rangeKm = nearGround ? altitudeKm_ : inSystem_ ? length(sysKm_) : nearestStar_ ? nearestStar_->distance * kLyKm : kLyKm * 1e6;
        ui::ArcGauge range;
        range.left = false;
        range.title = nearGround ? "ALT" : "RANGE";
        range.readout = formatDistanceKm(rangeKm);
        range.value = along(rangeKm, 1e-3, kLyKm);
        range.ticks = {{0.0f, "1 m"}, {along(1.0, 1e-3, kLyKm), "1 km"}, {along(1e3, 1e-3, kLyKm), "1000 km"}, {along(kAuKm, 1e-3, kLyKm), "1 AU"}, {1.0f, "1 ly"}};
        if (nearGround && altitudeKm_ < 0.05 && !landed_) range.tone = Tone::Warn;
        ui.arcGauge(cx, cy, radius, range);
    }

    // Top: where the ship is.
    {
        std::string where;
        Icon icon = Icon::Galaxy;
        if (inSystem_ && nearPlanet_ >= 0 && (landed_ || altitudeKm_ < system_.planets[size_t(nearPlanet_)].radiusKm * 4.0)) {
            const Planet& p = system_.planets[size_t(nearPlanet_)];
            std::string pCode;
            encodePlanetCode({frame_.cell, system_.id, nearPlanet_}, frame_.cell, pCode);
            // Its code is shown once the world is known.
            const std::string title = planetKnown(nearPlanet_) ? formatDisplayAddress(planetDisplayName(p), pCode) : planetDisplayName(p);
            where = landed_ ? ("LANDED ON " + title) : (title + "  -  " + planetTypeName(p.type));
            icon = Icon::Planet;
        } else if (inSystem_) {
            where = system_.name + " system  -  " + system_.star.spectral + " " + system_.star.description;
            icon = Icon::Star;
        } else if (galaxy_->distanceOutside(gal_) > 0) where = "Intergalactic space";
        else where = "Interstellar space";
        const std::string galaxyLine = frame_.name + " (" + frame_.classLabel + ")   " + fmt("%.2f  %.2f  %.2f ly", gal_.x, gal_.y, gal_.z);
        const ui::Rect head = ui.headline(cx, ui.px(14), icon, where, galaxyLine);
        // The bookmarks, in the top right corner, above the range gauge.
        drawBookmarkHud(head.x + head.w, head.y + head.h, cockpit ? H * 0.62f : H * 0.30f - lh - ui.px(22));
    }

    // Bottom: the hyperdrive and the target.
    if (!cockpit) {
        std::string state, detail, hint;
        double progress = -1;
        Tone tone = Tone::Accent;
        if (falling_) { state = "DRIVES OFFLINE"; tone = Tone::Danger; }
        else if (drive_ == Drive::Charging) { state = "HYPERDRIVE CHARGING"; detail = hyperLabel_; progress = driveTime_ / kChargeSeconds; tone = Tone::Warn; }
        else if (drive_ == Drive::Hyper) {
            state = hyperForced_ ? "WORMHOLE" : "HYPERSPACE";
            detail = hyperLabel_;
            if (hyperGalaxy_ && !loadReady()) detail += "  (generating galaxy)";
            progress = driveTime_ / hyperDuration_;
            tone = Tone::Warn;
        } else {
            state = "HYPERDRIVE READY";
            hint = keyName(settings_.key[int(Action::Jump)]) + (target_ ? ": jump to target" : ": jump " + formatDistanceKm(freeJumpLy_ * kLyKm) + " ahead");
        }
        const std::string targetName = target_ ? target_->name : std::string();
        const std::string targetDistance = target_ ? formatDistanceKm(length(targetOffsetLy(*target_)) * kLyKm) : std::string();
        const float pad = ui.px(20), iconSize = ui.px(16), textX = pad + iconSize + ui.px(10);
        const float stateW = ui.textWidth(state, Type::Label);
        const float need1 = textX + stateW + ui.px(28) + std::max(ui.textWidth(detail), ui.hintsWidth(hint)) + pad;
        const float need2 = textX + ui.textWidth("NO TARGET", Type::Label) + ui.px(14) + ui.textWidth(targetName) + ui.px(28) + ui.textWidth(targetDistance) + pad;
        const float w = std::round(std::max({ui.px(580), need1, need2})), rowH = lh + ui.px(8);
        const float h = ui.px(8) + rowH + ui.px(4) + rowH + ui.px(6);
        const ui::Rect box{std::round(cx - w / 2), H - h - ui.px(16), w, h};
        ui.panel(box, 0.68f);
        const float y1 = box.y + ui.px(8), labelDrop = std::round(0.975f * (ui.style(Type::Body).size - ui.style(Type::Label).size));
        ui.icon(Icon::Drive, box.x + pad + iconSize / 2, y1 + rowH / 2, iconSize, ui.tone(tone));
        ui.text(box.x + textX, y1 + ui.px(4) + labelDrop, state, Type::Label, ui.tone(tone));
        if (!hint.empty()) ui.hints(box.x + w - pad, y1 + ui.px(4) + std::round((lh - lhSmall) / 2), hint, Align::Right);
        else ui.text(box.x + w - pad, y1 + ui.px(4), detail, Type::Body, ui.tone(Tone::Text), Align::Right);
        ui.progress({box.x + pad, y1 + rowH, w - 2 * pad, ui.px(3)}, float(std::max(progress, 0.0)), Tone::Warn);
        const float y2 = y1 + rowH + ui.px(4);
        ui.icon(Icon::Target, box.x + pad + iconSize / 2, y2 + rowH / 2, iconSize, ui.tone(target_ ? Tone::Text : Tone::Dim, target_ ? 1.0f : 0.7f));
        if (target_) {
            ui.text(box.x + textX, y2 + ui.px(4) + labelDrop, "TARGET", Type::Label, ui.tone(Tone::Accent));
            ui.text(box.x + textX + ui.textWidth("TARGET", Type::Label) + ui.px(14), y2 + ui.px(4), targetName, Type::Body, ui.tone(Tone::Text));
            ui.text(box.x + w - pad, y2 + ui.px(4), targetDistance, Type::Body, ui.tone(Tone::Text), Align::Right);
        } else {
            ui.text(box.x + textX, y2 + ui.px(4) + labelDrop, "NO TARGET", Type::Label, ui.tone(Tone::Dim));
            ui.text(box.x + w - pad, y2 + ui.px(4) + std::round((lh - lhSmall) / 2), "click a star, planet, nebula or galaxy", Type::Small,
                    ui.tone(Tone::Dim), Align::Right);
        }
    }

    // Top left: the game and the view.
    const float lhLabel = ui.lineHeight(Type::Label);
    ui::Rect status{ui.px(12), ui.px(14), 0, ui.px(9) + lhLabel + ui.px(8) + lhSmall + ui.px(10)};
    {
        auto key = [&](Action a) { return keyName(settings_.key[int(a)]); };
        const std::string seed = fmt("seed %llu", static_cast<unsigned long long>(universe_.seed()));
        const std::string keys = key(Action::View) + (chaseView_ ? ": chase view    " : ": cockpit view    ") + key(Action::Help) + ": controls    " +
                                 key(Action::Details) + ": details";
        const float mark = ui.px(18), pad = ui.px(14), nameX = pad + mark + ui.px(8), nameW = ui.textWidth("WORMHOLE XTREM", Type::Label);
        status.w = std::round(std::max(nameX + nameW + ui.px(14) + ui.textWidth(seed, Type::Label), pad + ui.hintsWidth(keys)) + pad);
        ui.panel(status, 0.55f);
        ui.icon(Icon::Gate, status.x + pad + mark / 2, status.y + ui.px(9) + lhLabel / 2, mark, ui.tone(Tone::Accent));
        ui.text(status.x + nameX, status.y + ui.px(9), "WORMHOLE XTREM", Type::Label, ui.tone(Tone::Accent));
        ui.text(status.x + nameX + nameW + ui.px(14), status.y + ui.px(9), seed, Type::Label, ui.tone(Tone::Dim));
        ui.hints(status.x + pad, status.y + ui.px(9) + lhLabel + ui.px(8), keys);
    }

    // Details panel (F2), and the scanner's under it.
    ui::Rect scanTop;
    if (showDetails_) {
        std::vector<std::string> details;
        const double starCount = galaxy_->totalStars();
        details.push_back("Flight details");
        details.push_back("Galaxy     " + frame_.name + " (" + frame_.classLabel + "), " +
                         (starCount >= 1e9 ? fmt("%.1f billion stars", starCount / 1e9) : fmt("%.0f million stars", starCount / 1e6)));
        details.push_back(fmt("Position   %.3f  %.3f  %.3f ly", gal_.x, gal_.y, gal_.z));
        if (inSystem_) details.push_back("System     " + system_.name + ", " + formatDistanceKm(length(sysKm_)) + " from the star");
        if (nearestStar_ && !inSystem_)
            details.push_back("Nearest    " + galaxy_->starName(nearestStar_->id) + "  " + formatDistanceKm(nearestStar_->distance * kLyKm));
        details.push_back("Speed      " + formatSpeedKmS(speedKmS_) + fmt("   (throttle x%.2f)", throttle_));
        details.push_back(fmt("Loaded     %zu stars around the ship", stars_->loadedStars()));
        if (netClient_) {
            const char* st = netClient_->state() == net::ConnectionState::Connected    ? "Connected"
                           : netClient_->state() == net::ConnectionState::Connecting   ? "Connecting"
                           : netClient_->state() == net::ConnectionState::Handshaking  ? "Handshaking"
                           : netClient_->state() == net::ConnectionState::Failed       ? "Failed"
                                                                                       : "Disconnected";
            details.push_back(fmt("Server     %s:%u (%s)", opt_.serverHost.c_str(), unsigned(opt_.serverPort), st));
        }
        scanTop = ui.infoPanel(status.x, status.y + status.h + ui.px(10), details);
    }
    const float scanBottom = drawScanPanel(status.x, (showDetails_ ? scanTop.y + scanTop.h : status.y + status.h) + ui.px(10));
    drawProbePanel(status.x, scanBottom + ui.px(10));
    drawScanMarkers();

    // The chat and the beacons list, then the controls over them: F1 is asked for, it goes in front.
    drawMultiplayerOverlay();
    if (showHelp_) drawControls();

    // Centre messages: a notice fades in and out with its age, a state of the flight stays while it lasts.
    {
        std::string message;
        Tone tone = Tone::Accent;
        float visible = 1.0f;
        if (time_ - noticeTime_ < 4.0) {
            message = notice_;
            tone = noticeTone(notice_);
            visible = noticeVisible(time_ - noticeTime_, 4.0);
        } else {
            if (falling_) { message = "CAPTURED BY THE BLACK HOLE"; tone = Tone::Danger; }
            else if (drive_ == Drive::Hyper && hyperForced_) message = "WORMHOLE";
            else if (danger_) {
                const bool tides = length(sysKm_) < blackHole().tidalRs * blackHoleRadiusKm();
                message = tides ? "DANGER - TIDAL FORCES - THE HULL IS BEING STRETCHED - FULL THRUST AWAY OR JUMP"
                                : "DANGER - INNERMOST STABLE ORBIT AHEAD - FULL THRUST AWAY OR JUMP";
                tone = Tone::Danger;
            }
            else if (inSystem_ && !onFoot_ && system_.star.cls != StarClass::BlackHole && length(sysKm_) < 1.5 * system_.star.radius * kSolarRadiusKm) {
                message = "DANGER - STELLAR HEAT - THE HULL HOLDS NO CLOSER THAN THE CORONA";
                tone = Tone::Danger;
            }
            else if (landed_) message = "LANDED";
            else if (giantFloor_) { message = "GAS GIANT - NO SOLID SURFACE TO LAND ON"; tone = Tone::Warn; }
            visible = ui.appear("flight-state", message);
        }
        ui.notice(cx, H * 0.16f, message, tone, visible);
    }

    // Info bubble under the cursor.
    const float bubbleX = float(cursorX_) + ui.px(20), bubbleY = float(cursorY_) + ui.px(20);
    if (hoverPlanet_ >= 0 && inSystem_) {
        const Planet& p = system_.planets[size_t(hoverPlanet_)];
        ui.infoPanel(bubbleX, bubbleY, planetLines(p, length(p.posKm - sysKm_)));
    } else if (hoverStar_) {
        ui.infoPanel(bubbleX, bubbleY, starLines(*hoverStar_));
    } else if (hoverNebula_) {
        ui.infoPanel(bubbleX, bubbleY, nebulaLines(stars_->nebulae()[hoverNebula_->index]));
    } else if (hoverGalaxy_) {
        ui.infoPanel(bubbleX, bubbleY, galaxyLines(*hoverGalaxy_));
    }
    t.flush(fbW_, fbH_);
}

// The controls (F1): the keys as they are bound now, two to a line, then what the mouse does. In
// flight and on foot, in front of the other panels.
void Game::drawControls() {
    TextRenderer& t = *text_;
    ui::Canvas& ui = *ui_;
    using ui::Tone;
    using ui::Type;
    const float lh = ui.lineHeight(), lhSmall = ui.lineHeight(Type::Small), H = float(fbH_), cx = std::round(float(fbW_) / 2);
    const std::vector<std::string> mouse = {
        "Right drag or arrows: steer    Left drag: look round the ship    Ctrl + wheel: camera distance",
        "Mouse wheel: throttle    Hover a star, planet, nebula or galaxy for details, click to target",
        "In a system: 0 targets its star, 1-9 its planets; the jump key then goes there"};
    const float pad = ui.px(26), colGap = ui.px(40), step = lhSmall + ui.px(11);
    float colW = ui.px(360), wide = 0;
    for (int i = 0; i < kActionCount; ++i)
        colW = std::max(colW, ui.textWidth(actionInfo(Action(i)).label) + ui.px(24) + ui.keycapWidth(keyName(settings_.key[i])));
    for (const std::string& line : mouse) wide = std::max(wide, ui.hintsWidth(line));
    const int tableRows = (kActionCount + 1) / 2;
    const float w = std::round(std::max(2 * colW + colGap, wide) + 2 * pad);
    const float h = ui.windowHeader() + ui.px(16) + float(tableRows) * step + ui.px(12) + float(mouse.size()) * (lhSmall + ui.px(5)) + ui.px(18);
    const ui::Rect inside = ui.window({std::round(cx - w / 2), std::round(std::max(ui.px(90), (H - h) / 2)), w, std::round(h)}, "Controls",
                                      keyName(settings_.key[int(Action::Help)]) + " hides this  -  Esc opens the menu to change the keys");
    const float tableW = 2 * colW + colGap, tableX = std::round(inside.x + (inside.w - tableW) / 2);
    for (int i = 0; i < kActionCount; ++i) {
        const float x = tableX + float(i % 2) * (colW + colGap), y = inside.y + float(i / 2) * step;
        if (i % 2 == 0 && (i / 2) % 2 == 1) t.rect(tableX - ui.px(8), y - ui.px(5), tableW + 2 * ui.px(8), step, ui.tone(Tone::Accent, 0.035f));
        const std::string name = keyName(settings_.key[i]);
        ui.text(x, y + std::round((lhSmall - lh) / 2), actionInfo(Action(i)).label, Type::Body, ui.tone(Tone::Text, 0.88f));
        ui.keycap(x + colW - ui.keycapWidth(name), y, name);
    }
    float y = inside.y + float(tableRows) * step + ui.px(6);
    t.rect(inside.x, y - ui.px(4), inside.w, 1, ui.tone(Tone::Accent, 0.20f));
    y += ui.px(8);
    for (const std::string& line : mouse) {
        ui.hints(inside.x, y, line);
        y += lhSmall + ui.px(5);
    }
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
    settleParked(nullptr);
    SaveGame s;
    s.clock = clock_;
    s.parkedBodyKm = parkedBodyKm_;
    s.parkedBodyRot = parkedBodyRot_;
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
    // Where the ship stands on its planet, in the planet's own frame: the save says it, or, for a save
    // made before planets turned, it is where the ship was from the centre of a planet that stood still.
    parkedSeenKm_ = parked_.posKm;
    parkedSeenRot_ = parked_.rot;
    parkedBodyKm_ = s.parkedBodyKm;
    parkedBodyRot_ = s.parkedBodyRot.normalized();
    if (s.parked && !s.hasClock) {
        std::optional<dvec3> centre;
        std::shared_ptr<const Galaxy> there = s.parkedGalaxy == s.galaxy ? galaxy : nullptr;
        if (!there)
            if (const std::optional<GalaxyDesc> other = universe.galaxyAt(s.parkedGalaxy)) there = std::make_shared<const Galaxy>(other->params);
        if (there) {
            const std::vector<Star> stars = there->generateCell(s.parkedStar.cell);
            if (s.parkedStar.index < stars.size()) {
                const StarSystem sys = generateSystem(*there, s.parkedStar, stars[s.parkedStar.index]);
                if (s.parkedPlanet >= 0 && s.parkedPlanet < int(sys.planets.size())) centre = sys.planets[size_t(s.parkedPlanet)].posKm;
            }
        }
        parked_.valid = centre.has_value();
        if (centre) {
            parkedBodyKm_ = s.parkedKm - *centre;
            parkedBodyRot_ = parked_.rot;
        }
    }
    // The clock goes back to what the save read, unless it is the clock of a server.
    const bool ownClock = s.hasClock && !sharedClock();
    if (ownClock) {
        clock_ = s.clock;
        planets_->setClock(clock_);
    }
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
        if (!ownClock) {
            // The save's positions are those of another reading of the clock (or of planets that
            // stood still): the planets have turned since, and take along what was on them.
            std::vector<Quat> saved;
            for (const Planet& p : system_.planets) saved.push_back(s.hasClock ? planetSpin(p, s.clock) : Quat());
            if (nearPlanet_ >= 0) {
                // How high the pilot was, over the ground as the save had it.
                const Planet& p = system_.planets[size_t(nearPlanet_)];
                const dvec3 rel = sysKm_ - p.posKm;
                altitudeKm_ = length(rel) - p.radiusKm - planets_->terrain(nearPlanet_)->surfaceHeight(saved[size_t(nearPlanet_)].conjugate().rotate(normalize(rel)));
            }
            carried_ = -1;
            carryWithPlanets(saved);
            lastRot_ = rot_;
            referenceDistanceLy(&nearPlanet_, &altitudeKm_);
        }
        syncCurrentPlanetState();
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
    t.name = galaxy_->starName(id);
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
    double base = 1.0;
    if (light > 0.0) {
        bool shadowed = false;
        if (nearPlanet_ >= 0) {
            const Planet& p = system_.planets[size_t(nearPlanet_)];
            const dvec3 toStar = normalize(-sysKm_), toPlanet = p.posKm - sysKm_;
            const double along = dot(toPlanet, toStar);
            if (along > 0 && length(toPlanet - toStar * along) < p.radiusKm) shadowed = true;
        }
        if (!shadowed) base = 1.0 / (1.0 + 19.0 * std::pow(light, 0.75));
    }
    if (inSystem_ && nearPlanet_ >= 0) {
        const Planet& p = system_.planets[size_t(nearPlanet_)];
        const dvec3 up = normalize(sysKm_ - p.posKm);
        const double night = 1.0 - smoothstep(-0.15, 0.12, dot(up, normalize(-p.posKm)));
        if (night > 0.01) {
            const CivilizationProfile civ = planetCivilization(nearPlanet_);
            if (civ.lightPollution > 0.01f) {
                double distFromCityM = 1e9;
                if (nearPlanet_ == sitePlanet_) {
                    const dvec3 m = toSiteM(sysKm_);
                    distFromCityM = std::hypot(m.x, m.z);
                } else if (civ.state == SettlementState::Outpost || civ.state == SettlementState::Metropolis) {
                    distFromCityM = 0.0;
                }
                const double glow = localUrbanGlow(civ, distFromCityM, std::max(0.0, altitudeKm_), night);
                base = std::min(base, 1.0 / (1.0 + 14.0 * glow));
            }
        }
    }
    return base;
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

// What the screens of the cockpit show: the same flight data as the instruments of the picture.
CockpitInstruments Game::cockpitInstruments() const {
    CockpitInstruments c;
    c.speedText = formatSpeedKmS(speedKmS_);
    c.speedFraction = std::log10(std::max(speedKmS_, 1e-3) / 1e-3) / std::log10(kLightSpeedKmS / 1e-3);
    c.speedAlert = speedKmS_ > kLightSpeedKmS * 1.001;
    c.throttle = throttle_;
    c.thrust = drive_ == Drive::Hyper ? 1.0 : thrust_;
    const Planet* world = inSystem_ && nearPlanet_ >= 0 ? &system_.planets[size_t(nearPlanet_)] : nullptr;
    const bool nearGround = world && altitudeKm_ < world->radiusKm * 4.0;
    const double rangeKm = nearGround ? altitudeKm_ : inSystem_ ? length(sysKm_) : nearestStar_ ? nearestStar_->distance * kLyKm : kLyKm * 1e6;
    c.rangeTitle = nearGround ? "ALT" : "RANGE";
    c.rangeText = formatDistanceKm(rangeKm);
    c.rangeFraction = std::log10(std::max(rangeKm, 1e-3) / 1e-3) / std::log10(kLyKm / 1e-3);
    c.rangeAlert = nearGround && altitudeKm_ < 0.05 && !landed_;
    if (falling_) c.driveText = "DRIVES OFFLINE";
    else if (drive_ == Drive::Charging) { c.driveText = "CHARGING  " + hyperLabel_; c.driveProgress = driveTime_ / kChargeSeconds; }
    else if (drive_ == Drive::Hyper) { c.driveText = std::string(hyperForced_ ? "WORMHOLE  " : "HYPERSPACE  ") + hyperLabel_; c.driveProgress = driveTime_ / hyperDuration_; }
    else c.driveText = "HYPERDRIVE READY";
    // What the bottom panel of the HUD says beside the drive, which the cockpit view does not show.
    const std::string jump = keyName(settings_.key[int(Action::Jump)]);
    if (drive_ == Drive::Hyper && hyperGalaxy_ && !loadReady()) c.driveHint = "GENERATING GALAXY";
    else if (drive_ == Drive::Normal && !falling_)
        c.driveHint = jump + "  " + (target_ ? std::string("JUMP TO TARGET") : "JUMP " + formatDistanceKm(freeJumpLy_ * kLyKm) + " AHEAD");
    c.driveBusy = falling_ || drive_ != Drive::Normal;
    c.hasTarget = target_.has_value();
    c.targetText = target_ ? "TGT " + target_->name + "  " + formatDistanceKm(length(targetOffsetLy(*target_)) * kLyKm) : "NO TARGET";
    // The horizon is the ground's near a world, the plane of the galaxy elsewhere.
    const Basis ship = basisFromQuat(rot_);
    dvec3 up(0, 1, 0), north(0, 0, -1);
    c.ground = nearGround;
    if (nearGround) {
        up = normalize(sysKm_ - world->posKm);
        const dvec3 pole = dvec3(0, 1, 0) - up * up.y;
        if (length(pole) > 1e-6) north = normalize(pole);
    }
    const dvec3 east = cross(north, up);
    c.pitch = std::asin(clampd(dot(ship.fwd, up), -1.0, 1.0));
    c.roll = std::atan2(dot(up, ship.right), dot(up, ship.up));
    c.heading = std::atan2(dot(ship.fwd, east), dot(ship.fwd, north));
    c.gearDown = world && altitudeKm_ < 0.05;
    c.landed = landed_;
    c.warning = falling_ || danger_ || c.rangeAlert;
    return c;
}

// The pilot's head is not bolted to the ship: it is pressed back when the engines push, swings to the
// outside of a turn, and shakes with the engines, the air and the tunnel. Metres, in the ship's axes
// (x right, y up, z aft).
dvec3 Game::cockpitHeadM() const {
    const double shake = 0.0012 * thrust_ + 0.004 * shipHeat_ + (drive_ == Drive::Hyper ? 0.0025 : 0.0);
    return dvec3(0.012 * camSwayM_.x + shake * std::sin(time_ * 61.0), 0.012 * camSwayM_.y + shake * std::sin(time_ * 47.0 + 1.3), 0.010 * camSwayM_.z);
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

    hdrResolved_ = depthResolved_ = false;
    // A black hole bends the light of the whole sky, also of what is off the screen: the background is
    // drawn all round the camera into a cube map. The far sky hardly changes: after the first picture,
    // one face is drawn again every quarter of a second, so each is fresh every second and a half (for
    // the stars that have come in and the eye that has adapted since) and the cost of a face, a
    // millisecond or two, is spread out instead of coming in a burst of six frames.
    const bool hole = inSystem_ && system_.star.cls == StarClass::BlackHole;
    const double holeDistRs = hole ? length(sysKm_) / blackHoleRadiusKm() : 0.0;
    const bool lensing = hole && (einsteinAngle(holeDistRs) * pixelsPerRadian > 0.4 || blackHole().discOuter / holeDistRs * pixelsPerRadian > 1.0);
    if (lensing && (!holeSkyReady_ || time_ - holeSkyTime_ > 0.25)) {
        holeSkyTime_ = time_;
        blackHole_->updateSky(BlackHoleRenderer::skySizeFor(pixelsPerRadian), !holeSkyReady_, [&](const Basis& face, const Mat4& vp, double tanHalfFace, double ppr, int size) {
            far_->draw(frame_, gal_, vp, ppr, eye_);
            stars_->draw(gal_, vp, exposure, ppr, &system_.id, glowGain());
            nebulaRenderer_->draw(stars_->nebulae(), gal_, face, tanHalfFace, 1.0, ppr, size, size, 0.45 * eye_);
        });
    }
    holeSkyReady_ = lensing;
    environment_->bind(dvec3(0, 1, 0), 0.0, 0.0);
    glBindFramebuffer(GL_FRAMEBUFFER, hdrFbo_);
    glViewport(0, 0, fbW_, fbH_);
    glDepthMask(GL_TRUE);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    {
        WX_TRACE("sky");
        far_->draw(frame_, gal_, viewProj, pixelsPerRadian, eye_);
        stars_->draw(gal_, viewProj, exposure, pixelsPerRadian, inSystem_ ? &system_.id : nullptr, glowGain());
        nebulaRenderer_->draw(stars_->nebulae(), gal_, basis, tanHalf, aspect, pixelsPerRadian, fbW_, fbH_, 0.45 * eye_);
    }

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
            double keepClear = 1.0;
            if (nearPlanet_ == sitePlanet_ && altitudeKm_ < 0.7) {
                const dvec3 from = toSiteM(sysKm_ + up * 0.006), to = toSiteM(sysKm_ + cameraOffsetKm);
                if (std::hypot(from.x, from.z) < kCityRadiusM + 200.0) {
                    keepClear = std::min(keepClear, solid_.freeFraction(from, to, 1.5));
                }
            }
            if (altitudeKm_ < 0.7 && !activeParcels_.empty()) {
                const dvec3 pCentre = system_.planets[size_t(nearPlanet_)].posKm;
                for (const ActiveParcel& ap : activeParcels_) {
                    if (ap.collision.boxCount() == 0) continue;
                    const dvec3 from = build::worldKmToParcel(ap.frame, sysKm_ + up * 0.006 - pCentre);
                    if (std::hypot(from.x, from.z) > double(ap.record.radiusM) + 80.0) continue;
                    const dvec3 to = build::worldKmToParcel(ap.frame, sysKm_ + cameraOffsetKm - pCentre);
                    keepClear = std::min(keepClear, ap.collision.freeFraction(from, to, 1.5));
                }
            }
            if (keepClear < 1.0) {
                const double keep = std::max(keepClear - 0.04, 0.0);
                cameraOffsetKm = up * 0.006 + (cameraOffsetKm - up * 0.006) * keep;
            }
        }
    } else {
        // Cockpit view: the eyes are under the canopy on the hull's back, a little off their
        // place of rest when the ship pushes or turns.
        const dvec3 eye = dvec3(kCockpitEyeX, kCockpitEyeY, kCockpitEyeZ) + cockpitHeadM();
        cameraOffsetKm = (shipBasis.right * eye.x + shipBasis.up * eye.y - shipBasis.fwd * eye.z) / 1000.0;
    }

    shadowTex_ = 0;
    GLuint scene = hdrColor_;
    const bool parkedInSight = onFoot_ && shipIsHere();
    // The player's ship as it is drawn this frame, if it is: in front of the chase camera, round the
    // cockpit, or parked. `always` gives it even when it is not drawn, for the light that falls on it.
    auto shipView = [&](bool always = false) -> std::optional<ShipView> {
        if (!always && !((!falling_ && !onFoot_) || parkedInSight)) return std::nullopt;
        ShipView ship;
        ship.cityHeightTex = shadowTex_;
        if (shadowTex_) {
            ship.siteOriginKm = shadowSite_.originKm;
            ship.siteEast = shadowSite_.east;
            ship.siteUp = shadowSite_.up;
            ship.siteNorth = shadowSite_.north;
        }
        ship.positionKm = parkedInSight ? parked_.posKm - sysKm_ - cameraOffsetKm : -cameraOffsetKm;
        ship.ship = parkedInSight ? basisFromQuat(parked_.rot) : shipBasis;
        ship.viewProj = viewProj;
        // Lit by the star of the system; between the stars, by the glow of the galaxy's centre.
        float rgb[3] = {1.0f, 0.93f, 0.85f};
        if (inSystem_) temperatureToRgb(system_.star.temp, rgb);
        const double light = inSystem_ ? 1.0 : 0.45;
        for (int i = 0; i < 3; ++i) ship.sunColor[i] = float(light * (0.5 + 0.5 * rgb[i]));
        ship.sunDir = inSystem_ ? normalize(-sysKm_) : normalize(length(gal_) > 1.0 ? -gal_ : dvec3(0.3, 1.0, 0.2));
        // A parked ship's engines are out, unless it is flying in by itself.
        const bool flyingIn = parkedInSight && shipArriving_ > 0;
        ship.thrust = flyingIn ? 0.75 * smoothstep(0.0, 0.6, shipArriving_) : (parkedInSight ? 0.0 : thrust_);
        ship.enginesOn = !parkedInSight || flyingIn;
        if (inSystem_ && nearPlanet_ >= 0 && system_.planets[size_t(nearPlanet_)].atmosphere)
            ship.air = std::exp(-std::max(parkedInSight ? 0.0 : altitudeKm_, 0.0) / 12.0);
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
        ship.cockpitOpen = !chaseView_ && !parkedInSight;
        if (!parkedInSight && chaseView_) {
            // The hull leans into its turns and noses up or down a little ahead of the camera.
            const Quat lean = Quat::axisAngle(shipBasis.fwd, leanRoll_) * Quat::axisAngle(shipBasis.right, leanPitch_);
            ship.ship = {lean.rotate(shipBasis.right), lean.rotate(shipBasis.up), lean.rotate(shipBasis.fwd)};
        }
        return ship;
    };
    if (!inSystem_) sunShadows_->off();
    if (inSystem_) {
        FrameView view{sysKm_ + cameraOffsetKm, basis, viewProj, tanHalf, aspect, pixelsPerRadian, time_};
        std::optional<SiteView> siteView;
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
                siteView = sv;
            }
        }
        // The parcels near enough to be seen, each with the view it is drawn with.
        std::vector<std::pair<size_t, build::BuildView>> parcelViews;
        if (nearPlanet_ >= 0 && !activeParcels_.empty()) {
            const Planet& p = system_.planets[size_t(nearPlanet_)];
            for (size_t idx = 0; idx < activeParcels_.size(); ++idx) {
                const ActiveParcel& ap = activeParcels_[idx];
                const dvec3 origin = p.posKm + ap.frame.originKm - view.camKm;
                if (length(origin) >= 40.0) continue;
                const build::PlacementPreview* ghost = (buildMode_ && int(idx) == activeBuildParcel_ && buildPreview_) ? &(*buildPreview_) : nullptr;
                if (ap.structures.empty() && !ghost) continue;

                build::BuildView bv;
                bv.originKm = origin;
                bv.east = ap.frame.east;
                bv.up = ap.frame.up;
                bv.north = ap.frame.north;
                bv.viewProj = viewProj;
                bv.sunDir = normalize(-p.posKm);
                float rgb[3];
                temperatureToRgb(system_.star.temp, rgb);
                for (int i = 0; i < 3; ++i) bv.sunColor[i] = 0.6f + 0.4f * rgb[i];
                const float air[3] = {p.type == PlanetType::Desert ? 0.85f : 0.35f, p.type == PlanetType::Desert ? 0.62f : 0.55f,
                                      p.type == PlanetType::Desert ? 0.45f : 1.0f};
                const double day = smoothstep(-0.15, 0.25, dot(ap.frame.up, bv.sunDir));
                for (int i = 0; i < 3; ++i) bv.skyColor[i] = p.atmosphere ? float(air[i] * (0.08 + 0.92 * day)) : 0.03f;
                bv.time = time_;
                bv.cityHeightTex = 0;
                parcelViews.emplace_back(idx, bv);
            }
        }
        auto drawParcels = [&](const Mat4* caster) {
            if (parcelViews.empty()) return;
            glEnable(GL_DEPTH_TEST);
            glDepthFunc(GL_GREATER);
            glDepthMask(GL_TRUE);
            glDisable(GL_CULL_FACE);
            for (auto [idx, bv] : parcelViews) {
                const ActiveParcel& ap = activeParcels_[idx];
                const build::PlacementPreview* ghost = (buildMode_ && int(idx) == activeBuildParcel_ && buildPreview_) ? &(*buildPreview_) : nullptr;
                if (renderedParcelId_ != ap.record.id || renderedParcelVersion_ != parcelVersion_) {
                    buildRenderer_->setStructures(ap.structures);
                    renderedParcelId_ = ap.record.id;
                    renderedParcelVersion_ = parcelVersion_;
                }
                if (caster) {
                    bv.viewProj = *caster;
                    ghost = nullptr;            // a structure not yet built casts no shadow
                }
                buildRenderer_->draw(bv, ghost);
            }
            glDisable(GL_DEPTH_TEST);
        };

        // The photographed sky, turned to the sun as seen in the frame of the site or of the nearest parcel.
        {
            double strength = 0.0, night = 0.0;
            dvec3 sunSite(0, 1, 0);
            auto frameSun = [&](const dvec3& sun, const dvec3& east, const dvec3& up, const dvec3& north) {
                sunSite = {dot(sun, east), dot(sun, up), dot(sun, north)};
            };
            if (siteView) frameSun(siteView->sunDir, siteView->east, siteView->up, siteView->north);
            else if (!parcelViews.empty()) {
                const build::BuildView& bv = parcelViews.front().second;
                frameSun(bv.sunDir, bv.east, bv.up, bv.north);
            }
            if ((siteView || !parcelViews.empty()) && nearPlanet_ >= 0 && system_.planets[size_t(nearPlanet_)].atmosphere) {
                strength = 1.0;
                night = 1.0 - smoothstep(-0.10, 0.15, sunSite.y);
            }
            environment_->bind(sunSite, night, strength);
        }
        // The sun's shadows: what stands near the camera is drawn as seen from the sun, in the frame of
        // the site, or else of the nearest parcel.
        sunShadows_->off();
        if (shadowsWanted() && (siteView || !parcelViews.empty())) {
            SunShadowMaps::Fit fit;
            if (siteView) {
                fit.originKm = siteView->originKm;
                fit.east = siteView->east; fit.up = siteView->up; fit.north = siteView->north;
                fit.sunDir = siteView->sunDir;
            } else {
                const build::BuildView& bv = parcelViews.front().second;
                fit.originKm = bv.originKm;
                fit.east = bv.east; fit.up = bv.up; fit.north = bv.north;
                fit.sunDir = bv.sunDir;
            }
            fit.camera = basis;
            fit.fovY = fovY();
            fit.aspect = aspect;
            if (sunShadows_->fit(fit)) {
                WX_TRACE("shadows");
                std::optional<ShipView> ship = shipView();
                for (int i = 0; i < kSunCascades; ++i) {
                    sunShadows_->begin(i);
                    if (siteView) {
                        SiteView sv = *siteView;
                        sv.viewProj = sunShadows_->caster(i);
                        siteRenderer_->draw(sv);
                    }
                    drawParcels(&sunShadows_->caster(i));
                    if (ship) {
                        ship->viewProj = sunShadows_->caster(i);
                        ship_->draw(*ship);
                    }
                }
                sunShadows_->end();
                // The parked ship is in the maps: no need for the patch of shade painted under it.
                if (siteView && ship) siteView->shipShadow = 0.0;
                glBindFramebuffer(GL_FRAMEBUFFER, hdrFbo_);
                glViewport(0, 0, fbW_, fbH_);
            }
        }
        {
            WX_TRACE("planets");
            planets_->draw(view);
        }
        if (siteView) {
            WX_TRACE("site");
            siteRenderer_->draw(*siteView);
            // Kept for the ship, on which the same towers throw their shadows.
            shadowSite_ = *siteView;
            shadowTex_ = siteRenderer_->cityHeightTex();
        }
        drawParcels(nullptr);
        // A black hole near enough to bend the light of the stars behind it by a part of a pixel is drawn
        // by following the light round it; from further, like any star, as a point of light with its glare.
        const dvec3 toStar = -(sysKm_ + cameraOffsetKm);
        if (lensing) {
            resolveHdr(true);
            glBindFramebuffer(GL_FRAMEBUFFER, lensFbo_);
            const BlackHoleModel model = blackHole();
            const double rs = blackHoleRadiusKm();
            BlackHoleView v;
            v.camRs = -toStar / rs;
            v.basis = basis;
            v.tanHalfFovY = tanHalf;
            v.aspect = aspect;
            v.pixelsPerRadian = pixelsPerRadian;
            v.diskNormal = blackHoleDiskNormal();
            v.discInner = model.discInner;
            v.discOuter = model.discOuter;
            v.discTemp = model.discTemp;
            v.jets = model.jets;
            v.spin = model.spin;
            // The gas of a giant hole turns as fast as the planets of the game (sixty times its true
            // speed: half a minute per turn at the inner edge round Sagittarius A*); that of a small one,
            // which turns hundreds of times a second, no faster than a turn in two seconds.
            v.discTime = time_ * std::min(60.0 * kLightSpeedKmS / rs, 23.0);
            v.fallSpeed = fallSpeed();
            v.whiteout = falling_ ? flash_ : 0.0;
            v.foregroundKm = std::max(length(toStar) - model.discOuter * rs, 0.0);
            v.nearKm = kNearKm;
            blackHole_->apply(hdrColor_, hdrDepth_, v);
            scene = lensColor_;
        }
        if (hole) {
            // The light of its disc while it is a point, too bright to look at, in a glare that is gone once
            // the hot inner disc (a dozen radii) is a few pixels wide. Most of that light is ultraviolet and
            // X-rays: a tenth of it is seen.
            const BlackHoleModel model = blackHole();
            const double au = std::max(length(toStar) / kAuKm, 1e-9);
            const double inner = starDiscHalf(12.0 * blackHoleRadiusKm(), length(toStar), tanHalf);
            const double light = 0.1 * double(system_.star.lum) / (au * au) * (1.0 - smoothstep(0.01, 0.08, inner));
            if (light > 0.0) stars_->drawGlare(toStar, model.discTemp, light, viewProj, aspect, inner);
        } else {
            stars_->drawGlare(toStar, system_.star.temp, starLight(), viewProj, aspect,
                              starDiscHalf(system_.star.radius * kSolarRadiusKm, length(toStar), tanHalf));
        }
    }

    // Near the ground of a world: the darkening of corners, and the glow of bright lights, stronger at
    // night when the lights are what shows.
    double surfaceDay = 1.0, nearGround = 0.0, lowAir = 0.0;
    if (inSystem_ && nearPlanet_ >= 0) {
        const Planet& p = system_.planets[size_t(nearPlanet_)];
        const dvec3 camKm = sysKm_ + cameraOffsetKm;
        const double altKm = planets_->altitude(nearPlanet_, camKm);
        surfaceDay = smoothstep(-0.10, 0.20, dot(normalize(camKm - p.posKm), normalize(-p.posKm)));
        nearGround = 1.0 - smoothstep(2.0, 6.0, altKm);
        lowAir = 1.0 - smoothstep(20.0, 120.0, altKm);
    }
    double bloomGain = settings_.bloom && !opt_.noBloom ? lowAir * (0.05 + 0.13 * (1.0 - surfaceDay)) : 0.0;
    double bloomThreshold = 1.4 + 1.6 * surfaceDay;
    // The hot inner disc of a black hole glows into its surroundings.
    if (lensing && settings_.bloom && !opt_.noBloom) {
        bloomGain = std::max(bloomGain, 0.07);
        bloomThreshold = 2.5;
    }

    // The player's ship and the other players': into the HDR picture like the rest of the scene, so that
    // they take its exposure and their flames and lights its bloom. When the picture is remade round
    // them (the light bent by a black hole, the window on hyperspace and the streaks of a jump), they
    // are drawn over the finished picture instead. In the tunnel between two gates nothing of the world
    // left behind is drawn: the ship parked by the gate, the other players' ships and their exhaust
    // would seem to follow the traveller into it.
    const bool inTunnel = gateTransit_ > 0;
    const bool shipsOver = lensing || drive_ != Drive::Normal || lastDrive_ == Drive::Hyper || time_ - hyperExitTime_ < 1.5;
    auto drawShips = [&](bool over) {
        if (inTunnel) return;
        const double bloom = over ? 0.0 : saturate(bloomGain / 0.12);
        if (std::optional<ShipView> ship = shipView()) {
            ship->overPicture = over;
            ship->bloom = bloom;
            ship_->draw(*ship);
        }
        if (!netClient_ || netClient_->state() != net::ConnectionState::Connected || !inSystem_) return;
        for (const RemotePlayerState& rp : netClient_->remotePlayers()) {
            if (rp.zone.galaxy != frame_.cell || !rp.zone.inSystem || !(rp.zone.star == system_.id)) continue;
            dvec3 rpSysKm = rp.posKm;
            Quat rpRot = rp.rot;
            if (rp.zone.planet >= 0 && rp.zone.planet < int(system_.planets.size())) {
                // Near a planet a player is placed in that planet's own frame: out of it, as it stands now.
                const Quat turned = spin(rp.zone.planet);
                rpSysKm = system_.planets[size_t(rp.zone.planet)].posKm + turned.rotate(rp.posKm);
                rpRot = (turned * rp.rot).normalized();
            }
            const dvec3 relKm = rpSysKm - (sysKm_ + cameraOffsetKm);
            if (length(relKm) >= 50000.0) continue;
            ShipView rship;
            rship.positionKm = relKm;
            rship.ship = basisFromQuat(rpRot);
            rship.viewProj = viewProj;
            float rgb[3] = {1.0f, 0.93f, 0.85f};
            temperatureToRgb(system_.star.temp, rgb);
            for (int i = 0; i < 3; ++i) rship.sunColor[i] = float(0.5 + 0.5 * rgb[i]);
            rship.sunDir = normalize(-rpSysKm);
            rship.thrust = rp.thrust;
            rship.hyperspace = false;
            rship.gear = rp.gear;
            rship.ramp = rp.onFoot ? 1.0 : 0.0;
            rship.enginesOn = !rp.onFoot;
            if (rp.zone.planet >= 0 && rp.zone.planet < int(system_.planets.size()) && system_.planets[size_t(rp.zone.planet)].atmosphere)
                rship.air = std::exp(-std::max(planets_->altitude(rp.zone.planet, rpSysKm), 0.0) / 12.0);
            rship.time = time_;
            rship.overPicture = over;
            rship.bloom = bloom;
            ship_->draw(rship);
        }
    };
    const bool occlude = settings_.ambientOcclusion && !opt_.noAmbientOcclusion && nearGround > 0.0 && scene == hdrColor_;
    if (!shipsOver && !occlude) {
        glBindFramebuffer(GL_FRAMEBUFFER, hdrFbo_);
        glViewport(0, 0, fbW_, fbH_);
        drawShips(false);
    }
    resolveHdr(occlude);
    if (occlude) {
        AmbientOcclusion::View ao;
        ao.camera = basis;
        ao.tanHalf = tanHalf;
        ao.aspect = aspect;
        ao.nearKm = kNearKm;
        ao.sunDir = inSystem_ ? normalize(-(sysKm_ + cameraOffsetKm)) : dvec3(0, 1, 0);
        ao.day = surfaceDay;
        ao.strength = nearGround;
        occlusion_->compute(hdrDepth_, fbW_, fbH_, ao);
        occlusion_->apply(hdrColor_, hdrDepth_, fbW_, fbH_);
        // The darkening of corners is for the ground and what is built on it, whose depth it reads: the
        // ships come after it, so that their smooth hulls keep no smudges of it. With antialiasing the
        // darkened picture goes back into every sample of the scene's target first, the ships are drawn
        // there against the scene's depth, and the whole is averaged again.
        if (!shipsOver) {
            glBindFramebuffer(GL_FRAMEBUFFER, hdrFbo_);
            glViewport(0, 0, fbW_, fbH_);
            if (samples_ > 1) {
                glDisable(GL_DEPTH_TEST);
                glDepthMask(GL_FALSE);
                glDisable(GL_BLEND);
                glUseProgram(copyProgram_);
                glActiveTexture(GL_TEXTURE0);
                glBindTexture(GL_TEXTURE_2D, hdrColor_);
                setInt(copyProgram_, "uSrc", 0);
                glBindVertexArray(emptyVao_);
                glDrawArrays(GL_TRIANGLES, 0, 3);
                glDepthMask(GL_TRUE);
            }
            drawShips(false);
            hdrResolved_ = false;
            resolveHdr(false);
        }
    }
    if (bloomGain > 0.0) bloom_->compute(scene, fbW_, fbH_, bloomThreshold);

    glBindFramebuffer(GL_FRAMEBUFFER, ldrFbo_);
    glViewport(0, 0, fbW_, fbH_);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glUseProgram(tonemapProgram_);
    glActiveTexture(GL_TEXTURE4);
    glBindTexture(GL_TEXTURE_2D, bloomGain > 0.0 ? bloom_->result() : 0);
    setInt(tonemapProgram_, "uBloom", 4);
    setFloat(tonemapProgram_, "uBloomGain", bloomGain);
    setFloat(tonemapProgram_, "uFilm", lowAir);
    // The eye opens at night: the dim plaza under its lamps is shown brighter than it is.
    setFloat(tonemapProgram_, "uFilmExposure", 0.9 + 0.8 * (1.0 - surfaceDay));
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, scene);
    setInt(tonemapProgram_, "uHdr", 0);
    setFloat(tonemapProgram_, "uFlash", falling_ ? 0.0 : flash_);
    setFloat(tonemapProgram_, "uDither", lensing ? 1.0 : 0.0);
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
    // Between two gates the same tunnel is crossed in a rush: the traveller steps into the light of the
    // surface, which fades on the tunnel all round, and a window opens on the far world at the end.
    // Nothing of the world left behind shows: past the surface it is the plaza behind the ring.
    // The surface that filled the view on stepping in is kept on screen at first, rushes past and
    // melts into its light, which thins out on the tunnel; the glare of the way out fades on the far
    // world after the last step, rather than stop with the tunnel.
    const double inside = gateTransit_ > 0 ? gateTransitSeconds_ - gateTransit_ : 0.0;   // seconds in the tunnel
    double hold = 0.0;
    if (gateTransit_ > 0) {
        portalMode = 1;
        portal = 3.0;
        if (inside < kTransitEnterSeconds) {
            hold = heldFbo_ ? 1.0 - smoothstep(0.08, 0.42, inside) : 0.0;
            burst = std::max(burst, 0.85 * smoothstep(0.0, 0.20, inside) * (1.0 - smoothstep(0.20, kTransitEnterSeconds, inside)));
        } else if (gateTransit_ < kTransitExitSeconds) {
            portalMode = 2;
            portal = 0.012 * std::pow(3.0 / 0.012, 1.0 - gateTransit_ / kTransitExitSeconds);
        }
    }
    const double outFor = gateTransit_ > 0 ? -gateTransit_ : time_ - gateExitTime_;   // seconds since the last step out
    if (outFor < 1.5) burst = std::max(burst, 0.5 * std::exp(-std::pow((outFor + 0.225) / 0.45, 2.0)));
    glActiveTexture(GL_TEXTURE5);
    glBindTexture(GL_TEXTURE_2D, heldColor_);
    setInt(tonemapProgram_, "uHeld", 5);
    setFloat(tonemapProgram_, "uHold", hold);
    setFloat(tonemapProgram_, "uHeldZoom", 1.0 + 1.6 * inside * inside);
    setFloat(tonemapProgram_, "uGate", gateTransit_ > 0 ? 1.0 : 0.0);
    setFloat(tonemapProgram_, "uRush", inside * 8.0);
    setTunnelStars(inside);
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
    // Before the walker steps into the open gate, the picture is kept for the first instants of the tunnel.
    if (onFoot_ && gate_ == GateState::Open && !gateIncoming_ && gateTransit_ <= 0 && nearPlanet_ == sitePlanet_) keepGateView();
    if (shipsOver) drawShips(true);
    // What the ship's motion throws up: exhaust, shimmer, dust, plasma. Also for a ship flying in by itself.
    const bool shipFlyingIn = parkedInSight && shipArriving_ > 0;
    if (!inTunnel && ((!onFoot_ && !falling_) || shipFlyingIn)) {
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
        WX_TRACE("effects");
        effects_->draw(ev);
    }
    // The scanner's spheres, over the picture and under the cockpit.
    if (!inTunnel && !onFoot_) drawScanSpheres(viewProj, basis, cameraOffsetKm);
    // Cockpit view: the room round the pilot, over everything that is outside it.
    if (!chaseView_ && !onFoot_ && !inTunnel) {
        cockpit_->drawInstruments(*text_, cockpitInstruments());
        CockpitView cv;
        cv.ship = *shipView(true);
        cv.camera = basis;
        cv.fovY = fovY();
        cv.aspect = aspect;
        cv.headM = cockpitHeadM();
        // The star's light: none in the shadow of the world the ship is near, little between the stars.
        cv.sunVisible = !inSystem_ ? 0.5 : (system_.star.cls == StarClass::BlackHole ? 0.3 : 1.0);
        if (inSystem_ && nearPlanet_ >= 0) {
            const Planet& p = system_.planets[size_t(nearPlanet_)];
            const dvec3 toStar = normalize(-sysKm_), toPlanet = p.posKm - sysKm_;
            const double along = dot(toPlanet, toStar);
            if (along > 0) cv.sunVisible *= smoothstep(0.997 * p.radiusKm, 1.004 * p.radiusKm, length(toPlanet - toStar * along));
        }
        cv.stickRoll = -leanRoll_ / 0.55;
        cv.stickPitch = -leanTurnPitch_ / 0.22;
        cv.pictureFbo = ldrFbo_;
        cv.width = fbW_;
        cv.height = fbH_;
        WX_TRACE("cockpit");
        cockpit_->draw(cv);
    }
    {
        WX_TRACE("hud");
        drawHud();
    }
    if (menu_ != Menu::Closed) {
        // A few frames after the last load, as some passes use what the frame before them drew.
        settledFrames_ = canKeepBackdrop() ? settledFrames_ + 1 : 0;
        if (settledFrames_ >= 12) keepBackdrop();
        drawMenu();
    }
    showPicture();
}

void Game::saveScreenshot(const std::string& path) const {
    std::vector<unsigned char> pixels(size_t(fbW_) * size_t(fbH_) * 3);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, outFbo_);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, fbW_, fbH_, GL_RGB, GL_UNSIGNED_BYTE, pixels.data());
    glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
    std::ofstream out(fsPath(path), std::ios::binary);
    if (!out) throw std::runtime_error("cannot write screenshot to '" + path + "'");
    out << "P6\n" << fbW_ << " " << fbH_ << "\n255\n";
    for (int y = fbH_ - 1; y >= 0; --y) out.write(reinterpret_cast<const char*>(&pixels[size_t(y) * size_t(fbW_) * 3]), fbW_ * 3);
}

void Game::saveRecordedSound() const {
    const std::string path = opt_.record + "/sound.wav";
    std::ofstream out(fsPath(path), std::ios::binary);
    if (!out) throw std::runtime_error("cannot write the soundtrack to '" + path + "'");
    const uint32_t dataBytes = uint32_t(recordedSound_.size() * sizeof(int16_t)), rate = uint32_t(synth_->sampleRate());
    auto put32 = [&](uint32_t v) { out.write(reinterpret_cast<const char*>(&v), 4); };
    auto put16 = [&](uint16_t v) { out.write(reinterpret_cast<const char*>(&v), 2); };
    out.write("RIFF", 4); put32(36 + dataBytes); out.write("WAVEfmt ", 8);
    put32(16); put16(1); put16(2); put32(rate); put32(rate * 4); put16(4); put16(16);
    out.write("data", 4); put32(dataBytes);
    out.write(reinterpret_cast<const char*>(recordedSound_.data()), dataBytes);
}

namespace {

// The refresh period of the display the window is shown on: the monitor it fills, else the one that
// holds its centre, else the primary one. 0 when it is not known.
double displayPeriod(GLFWwindow* window) {
    GLFWmonitor* monitor = glfwGetWindowMonitor(window);
    if (!monitor) {
        int x = 0, y = 0, w = 0, h = 0, count = 0;
        glfwGetWindowPos(window, &x, &y);
        glfwGetWindowSize(window, &w, &h);
        const int cx = x + w / 2, cy = y + h / 2;
        GLFWmonitor** monitors = glfwGetMonitors(&count);
        for (int i = 0; i < count && !monitor; ++i) {
            int mx = 0, my = 0;
            glfwGetMonitorPos(monitors[i], &mx, &my);
            const GLFWvidmode* m = glfwGetVideoMode(monitors[i]);
            if (m && cx >= mx && cx < mx + m->width && cy >= my && cy < my + m->height) monitor = monitors[i];
        }
        if (!monitor) monitor = glfwGetPrimaryMonitor();
    }
    const GLFWvidmode* mode = monitor ? glfwGetVideoMode(monitor) : nullptr;
    return mode && mode->refreshRate > 0 ? 1.0 / mode->refreshRate : 0.0;
}

}  // namespace

int Game::run() {
    // The display's beat, when vertical sync paces the frames.
    const bool paced = opt_.screenshot.empty() && opt_.record.empty();
    double beat = paced ? displayPeriod(window_) : 0.0;
    FramePacer pacer(beat);
    auto last = std::chrono::steady_clock::now();
    const auto start = last;
    int settled = 0;
    // For a timed screenshot, the frame rate over the second half of the run, once loading is over.
    double rateFrom = -1.0;
    uint64_t rateFrames = 0;
    trace::FrameTrace& frameTrace = trace::FrameTrace::get();
    const bool stepped = !opt_.screenshot.empty() && opt_.screenshotAt <= 0 && opt_.record.empty() && !opt_.precompile;
    // Renders again until what is in view has loaded (at most two seconds).
    auto waitForLoads = [&](bool galaxyToo) {
        for (int wait = 0; wait < 2000; ++wait) {
            if (stars_->idle() && planets_->idle() && far_->idle() && jobs_->pending() == 0 && !(galaxyToo && loading_)) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            stars_->update(gal_);
            far_->update(frame_, gal_);
            render();
        }
    };
    {
        std::string log = opt_.frameLog;
        if (log.empty()) log = environment("WORMHOLE_FRAME_LOG");
        if (!log.empty() && !frameTrace.open(log)) std::fprintf(stderr, "cannot write the frame log to '%s'\n", log.c_str());
    }
    while (!glfwWindowShouldClose(window_)) {
        frameTrace.beginFrame();
        {
            WX_TRACE("events");
            glfwPollEvents();
        }
        swallowNextChar_ = false;
        const int w = newFbW_, h = newFbH_;
        if (iconified_ || w <= 0 || h <= 0) {
            // Minimised (on some systems the picture is then 0 by 0): nothing is drawn and the world
            // stands still, silent, while the loop sleeps until the window comes back; a connection to
            // a server is kept alive.
            const auto now = std::chrono::steady_clock::now();
            if (!paused_) {
                paused_ = true;
                if (inWorld_) updateAudio();
            }
            if (netClient_) updateNetwork(std::min(std::chrono::duration<double>(now - last).count(), 0.1));
            last = now;
            glfwWaitEventsTimeout(0.1);
            continue;
        }
        if (paused_) {
            // Back: the time spent minimised is not the world's.
            paused_ = false;
            last = std::chrono::steady_clock::now();
            pacer.restart();
            frameTrace.skip();
        }
        if (windowMoved_ && paced) {
            // Moved onto another display, the beat may be another.
            windowMoved_ = false;
            if (const double now = displayPeriod(window_); now != beat) pacer = FramePacer(beat = now);
        }
        if (w != fbW_ || h != fbH_) {
            fbW_ = w;
            fbH_ = h;
            createTargets(w, h);
        }
        auto now = std::chrono::steady_clock::now();
        double dt = std::min(pacer.step(std::chrono::duration<double>(now - last).count()), 0.1);
        last = now;
        if (!opt_.record.empty()) dt = 1.0 / kRecordFps;   // a recording advances by its own clock
        // So does a screenshot taken once everything is loaded: each frame waits for what it asked to
        // load (below) and the world moves on a sixtieth of a second, so the same command always takes
        // its picture at the same moment of the same world, whatever the speed of the machine.
        if (stepped) dt = 1.0 / 60.0;
        uiClock_ += dt;
        ui_->begin(fbW_, fbH_, uiClock_);                   // the scale of the interface, for drawing and for clicks

        if (!inWorld_) {
            // The title menu: nothing of the galaxy exists yet.
            menuPointer();
            glBindFramebuffer(GL_FRAMEBUFFER, outFbo_);   // the single-sampled picture that is shown and saved
            glViewport(0, 0, fbW_, fbH_);
            glClearColor(0.004f, 0.008f, 0.02f, 1.0f);
            glClear(GL_COLOR_BUFFER_BIT);
            drawMenu();
            glBindFramebuffer(GL_READ_FRAMEBUFFER, outFbo_);
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
            glBlitFramebuffer(0, 0, fbW_, fbH_, 0, 0, fbW_, fbH_, GL_COLOR_BUFFER_BIT, GL_NEAREST);
            glBindFramebuffer(GL_FRAMEBUFFER, 0);
            glfwSwapBuffers(window_);
            ++frameCount_;
            if (!opt_.screenshot.empty()) {
                const double elapsed = std::chrono::duration<double>(now - start).count();
                if (elapsed >= std::max(opt_.screenshotAt, 0.5)) {
                    saveScreenshot(opt_.screenshot);
                    std::printf("screenshot written to %s after %.1f s (title menu)\n", opt_.screenshot.c_str(), elapsed);
                    return 0;
                }
            }
            continue;
        }

        if (menu_ != Menu::Closed) {
            menuPointer();      // the game stands still behind the menu
        } else {
            WX_TRACE("update");
            handleInput(dt);
            updateShip(dt);
            noteVisits();
            updateScanner();
            updateProbes(dt);
            if (opt_.tracePlace) tracePlace();
        }
        if (netClient_) updateNetwork(dt);
        {
            WX_TRACE("stars");
            stars_->update(gal_);
        }
        {
            WX_TRACE("galaxies");
            far_->update(frame_, gal_);
        }
        {
            WX_TRACE("hover");
            updateHover();
        }
        {
            WX_TRACE("audio");
            updateAudio();
        }
        if (menu_ == Menu::Closed && backdropFbo_) releaseBackdrop();
        if (backdropKept_ && (backdropInputs_ != inputEvents_ || backdropCursorX_ != cursorX_ || backdropCursorY_ != cursorY_)) {
            backdropKept_ = false;      // the menu was used: the world is drawn again until it settles
            settledFrames_ = 0;
        }
        if (backdropKept_ && canKeepBackdrop()) drawMenuOverBackdrop();
        else {
            WX_TRACE("render");
            render();
        }
        {
            WX_TRACE("swap");
            glfwSwapBuffers(window_);
            if (frameTrace.on()) glFinish();     // what the frame asked of the GPU counts in the frame
        }
        frameTrace.endFrame(frameCount_);
        ++frameCount_;
        if (opt_.precompile) {
            // What this start made is in the cache now; the built materials are waited for, in case
            // nothing in view needed them yet.
            builtTextures();
            const std::string dir = cacheDirectory();
            std::printf("%s\n", dir.empty() ? "the cache is off (WORMHOLE_CACHE=off): nothing was kept" : ("textures and shaders kept in " + dir).c_str());
            return 0;
        }

        if (!opt_.record.empty()) {
            // Let everything in view finish loading before the frame is saved, so the film shows the
            // game as it looks on a machine that keeps up.
            waitForLoads(false);
            saveScreenshot(fmt("%s/frame_%05llu.ppm", opt_.record.c_str(), static_cast<unsigned long long>(frameCount_)));
            // The sound of this frame, so the film has its soundtrack.
            const int frames = int(synth_->sampleRate() / kRecordFps);
            std::vector<float> mix(size_t(frames) * 2);
            synth_->render(mix.data(), frames);
            for (float sample : mix) recordedSound_.push_back(int16_t(sample * 32000.0f));
            frameTrace.skip();
            const bool tourOver = tour_ == Tour::Done && tourTime_ > 3.0;
            if (tourOver || double(frameCount_) / kRecordFps >= opt_.recordSeconds) {
                saveRecordedSound();
                std::printf("%llu frames and sound.wav written to %s\n", static_cast<unsigned long long>(frameCount_), opt_.record.c_str());
                return 0;
            }
        }

        if (!opt_.screenshot.empty()) {
            // Wait until nothing is loading any more, then a few frames for the picture to settle.
            if (stepped && menu_ == Menu::Closed) {
                waitForLoads(true);
                frameTrace.skip();
            }
            const bool idle = stars_->idle() && planets_->idle() && far_->idle() && !loading_ && jobs_->pending() == 0;
            settled = idle ? settled + 1 : 0;
            double elapsed = std::chrono::duration<double>(now - start).count();
            const bool due = opt_.screenshotAt > 0 ? elapsed >= opt_.screenshotAt : (settled > 12 && drive_ == Drive::Normal && (!falling_ || fallTime_ >= kFallShotSeconds));
            if (rateFrom < 0.0 && opt_.screenshotAt > 0 && elapsed >= 0.5 * opt_.screenshotAt) {
                rateFrom = elapsed;
                rateFrames = frameCount_;
            }
            if (due || elapsed > 60.0) {
                saveScreenshot(opt_.screenshot);
                const double rate = rateFrom >= 0.0 && elapsed > rateFrom ? double(frameCount_ - rateFrames) / (elapsed - rateFrom) : 0.0;
                std::printf("screenshot written to %s after %.1f s (%llu frames, %.1f fps over the second half)\n", opt_.screenshot.c_str(), elapsed,
                            static_cast<unsigned long long>(frameCount_), rate);
                return 0;
            }
        }
    }
    return 0;
}

void Game::addChatLine(const std::string& sender, const std::string& text, bool global) {
    ChatMessage m;
    m.senderName = sender;
    m.text = text;
    m.global = global;
    chatLog_.push_back(std::move(m));
    if (chatLog_.size() > 40) chatLog_.erase(chatLog_.begin(), chatLog_.begin() + ptrdiff_t(chatLog_.size() - 40));
}

void Game::handleChatKey(int key) {
    if (key == GLFW_KEY_ESCAPE) {
        chatInput_ = false;
        chatDraft_.clear();
        return;
    }
    if (key == GLFW_KEY_BACKSPACE) {
        if (!chatDraft_.empty()) chatDraft_.pop_back();
        return;
    }
    if (key == GLFW_KEY_ENTER || key == GLFW_KEY_KP_ENTER) {
        submitChat();
        chatInput_ = false;
        chatDraft_.clear();
    }
}

void Game::submitChat() {
    if (chatDraft_.empty()) return;
    const ZoneKey zone{frame_.cell, inSystem_, inSystem_ ? system_.id : StarId{}, inSystem_ ? nearPlanet_ : -1};
    const bool online = netClient_ && netClient_->state() == net::ConnectionState::Connected;
    if (chatDraft_.rfind("/g ", 0) == 0) {
        const std::string msg = chatDraft_.substr(3);
        if (!msg.empty()) {
            if (online) netClient_->sendChat(true, zone, msg);
            else addChatLine(opt_.playerName, msg, true);
        }
        return;
    }
    if (chatDraft_.rfind("/claim ", 0) == 0) {
        const std::string name = chatDraft_.substr(7, kMaxTitleLen);
        if (!inSystem_ || nearPlanet_ < 0) {
            notify("Fly near a planet to claim it");
            return;
        }
        if (name.empty()) {
            notify("Usage: /claim <planet name>");
            return;
        }
        if (online) {
            netClient_->claimPlanet(currentPlanetKey(), name);
            notify("Claiming planet as " + name);
        } else {
            planetDiscovery_ = DiscoveryRecord{currentPlanetKey(), name, opt_.playerName, 0};
            notify("Named planet: " + name);
        }
        return;
    }
    if (chatDraft_.rfind("/parcel", 0) == 0) {
        std::string title;
        if (chatDraft_.size() > 8 && chatDraft_[7] == ' ') title = chatDraft_.substr(8);
        claimParcelHere(title);
        return;
    }
    if (online) netClient_->sendChat(false, zone, chatDraft_);
    else addChatLine(opt_.playerName, chatDraft_, false);
}

void Game::updateNetwork(double dt) {
    if (!netClient_) return;
    netClient_->poll(dt);
    const net::ConnectionState st = netClient_->state();
    if (st != lastNetState_) {
        if (st == net::ConnectionState::Connected) {
            notify("Connected to " + opt_.serverHost + " as " + opt_.playerName);
            netClient_->requestDirectory(24);
            netSubscribed_ = false;
        } else if (st == net::ConnectionState::Failed) {
            notify("Server disconnected: " + netClient_->lastError());
        }
        lastNetState_ = st;
    }
    if (st != net::ConnectionState::Connected) return;

    if (inSystem_ && nearPlanet_ >= 0) {
        const PlanetKey cur = currentPlanetKey();
        if (!netSubscribed_ || subscribedPlanet_ != cur) {
            netClient_->subscribePlanet(cur);
            netSubscribed_ = true;
            subscribedPlanet_ = cur;
        }
    }

    netSendAccum_ += dt;
    if (netSendAccum_ >= 1.0 / 15.0) {
        netSendAccum_ = 0.0;
        RemotePlayerState ps;
        std::snprintf(ps.name, sizeof(ps.name), "%s", opt_.playerName.c_str());
        ps.zone = {frame_.cell, inSystem_, inSystem_ ? system_.id : StarId{}, inSystem_ ? nearPlanet_ : -1};
        ps.rot = rot_;
        ps.velKmS = shipVelDir_ * speedKmS_;
        if (inSystem_ && nearPlanet_ >= 0) {
            // Near a planet: in that planet's own frame, which turns with it, so that the others see
            // this player on the same ground whatever their clock reads.
            const Quat toBody = spin(nearPlanet_).conjugate();
            ps.posKm = toBody.rotate(sysKm_ - system_.planets[size_t(nearPlanet_)].posKm);
            ps.rot = (toBody * rot_).normalized();
            ps.velKmS = toBody.rotate(ps.velKmS);
        } else if (inSystem_) {
            ps.posKm = sysKm_;
        } else {
            ps.posKm = dvec3();
        }
        ps.onFoot = onFoot_;
        ps.thrust = float(thrust_);
        ps.gear = float(onFoot_ ? 1.0 : (inSystem_ && nearPlanet_ >= 0 ? 1.0 - smoothstep(0.02, 0.08, altitudeKm_) : 0.0));
        ps.walked = float(stepDistance_);
        netClient_->sendPlayerState(ps);
    }

    for (const net::GateEventMsg& e : netClient_->drainGateEvents()) receiveGateEvent(e);
    for (ChatMessage& m : netClient_->drainChat()) {
        addChatLine(m.senderName, m.text, m.global);
    }
    for (const net::PlanetSnapshotMsg& snap : netClient_->drainSnapshots()) {
        if (!inSystem_ || nearPlanet_ < 0 || snap.planet != currentPlanetKey()) continue;
        planetDiscovery_.reset();
        if (snap.hasDiscovery) planetDiscovery_ = snap.discovery;
        planetParcels_ = snap.parcels;
        planetStructures_ = snap.structures;
        rebuildParcelCache();
    }
    bool parcelChanged = false;
    const PlanetKey curPlanet = currentPlanetKey();
    for (const net::DeltaBroadcastMsg& d : netClient_->drainDeltas()) {
        if (!inSystem_ || nearPlanet_ < 0 || d.planet != curPlanet) continue;
        switch (d.kind) {
            case net::DeltaKind::DiscoveryAdded:
                planetDiscovery_ = d.discovery;
                break;
            case net::DeltaKind::ParcelAdded: {
                const bool exists = std::any_of(planetParcels_.begin(), planetParcels_.end(),
                                                [&](const ParcelRecord& p) { return p.id == d.parcel.id; });
                if (!exists) {
                    planetParcels_.push_back(d.parcel);
                    parcelChanged = true;
                }
                break;
            }
            case net::DeltaKind::StructureAdded: {
                const bool exists = std::any_of(planetStructures_.begin(), planetStructures_.end(),
                                                [&](const StructureRecord& s) { return s.id == d.structure.id; });
                if (!exists) {
                    planetStructures_.push_back(d.structure);
                    parcelChanged = true;
                }
                break;
            }
            case net::DeltaKind::StructureRemoved: {
                const size_t before = planetStructures_.size();
                std::erase_if(planetStructures_, [&](const StructureRecord& s) { return s.id == d.removedStructureId; });
                if (planetStructures_.size() != before) parcelChanged = true;
                break;
            }
        }
    }
    if (parcelChanged) {
        rebuildParcelCache();
        if (buildMode_) updateBuildPreview();
    }
    for (const net::ActionResultMsg& r : netClient_->drainActionResults()) {
        // A discovery someone else published first is no failure: it is in the directory already.
        if (const auto it = std::find(publishRequests_.begin(), publishRequests_.end(), r.requestId); it != publishRequests_.end()) {
            publishRequests_.erase(it);
            if (r.error == ActionError::Ok) notify(r.message);
            continue;
        }
        if (r.error != ActionError::Ok) notify("Action failed: " + r.message);
        else if (!r.message.empty()) notify(r.message);
    }
    auto dirs = netClient_->drainDirectory();
    if (!dirs.empty()) {
        directoryEntries_ = std::move(dirs.back().entries);
        // What the directory lists was shared: its worlds are known.
        for (const BeaconRecord& b : directoryEntries_)
            if (b.planet.planet >= 0 && universe_.seed() == netClient_->universeSeed()) markKnown(b.planet.galaxy, b.planet.star, b.planet.planet);
    }
}

void Game::drawMultiplayerOverlay() {
    ui::Canvas& ui = *ui_;
    using ui::Tone;
    using ui::Type;
    const float W = float(fbW_), H = float(fbH_), lh = ui.lineHeight();

    if (netClient_ && netClient_->state() == net::ConnectionState::Connected && inSystem_) {
        for (const RemotePlayerState& rp : netClient_->remotePlayers()) {
            if (rp.zone.galaxy != frame_.cell || !rp.zone.inSystem || !(rp.zone.star == system_.id)) continue;
            dvec3 rpSysKm = rp.posKm;
            if (rp.zone.planet >= 0 && rp.zone.planet < int(system_.planets.size())) {
                rpSysKm = system_.planets[size_t(rp.zone.planet)].posKm + spin(rp.zone.planet).rotate(rp.posKm);
            }
            const dvec3 relKm = rpSysKm - sysKm_;
            const double distKm = length(relKm);
            if (distKm > 50000.0) continue;
            float x = 0, y = 0;
            if (project(relKm, x, y) && x > 0 && x < W && y > 0 && y < H) {
                // The name of another player, over them, with a small figure in front.
                const std::string distance = formatDistanceKm(distKm);
                const float size = ui.px(15), w = size + ui.px(6) + ui.tagWidth(rp.name, distance), left = std::round(x - w / 2), top = y - ui.px(38);
                ui.icon(ui::Icon::Walker, left + size / 2, top + lh / 2, size, ui.tone(Tone::Accent));
                ui.tag(left + size + ui.px(6), top, rp.name, distance, Tone::Accent);
            }
        }
    }

    const bool showChat = chatInput_ || (netClient_ && netClient_->state() == net::ConnectionState::Connected) || !chatLog_.empty();
    if (showChat) {
        const size_t keep = 6;
        const size_t first = chatLog_.size() > keep ? chatLog_.size() - keep : 0;
        const size_t rows = (chatLog_.size() - first) + (chatInput_ ? 1u : 0u);
        if (rows > 0) {
            const float pad = ui.px(14), bw = ui.px(500), bh = float(rows) * lh + ui.px(20), bx = ui.px(16),
                        by = H - bh - ui.px(16) - (onFoot_ ? ui.lineHeight(Type::Small) + ui.px(30) : 0.0f);   // on foot, above the bar of prompts
            ui.panel({bx, by, bw, bh}, chatInput_ ? 0.78f : 0.55f, chatInput_);
            float y = by + ui.px(10);
            for (size_t i = first; i < chatLog_.size(); ++i) {
                // Who speaks, then what is said; a message to everyone is marked [G] and in the accent colour.
                const ChatMessage& m = chatLog_[i];
                const std::string who = std::string(m.global ? "[G] " : "") + (m.senderName.empty() ? "" : m.senderName + ":");
                const TextStyle bold{FontFace::SemiBold, ui.style(Type::Body).size, 0, 0};
                float x = bx + pad;
                if (!who.empty()) {
                    text_->text(x, y, who, ui.tone(m.global ? Tone::Accent : Tone::Dim), bold);
                    x += text_->textWidth(who, bold) + ui.px(7);
                }
                ui.text(x, y, ui.fit(m.text, bx + bw - pad - x, Type::Body), Type::Body, ui.tone(Tone::Text, m.global ? 1.0f : 0.90f));
                y += lh;
            }
            if (chatInput_) {
                // The line being typed, after a mark; the cursor blinks.
                ui.text(bx + pad, y, ">", Type::Body, ui.tone(Tone::Accent));
                const float x = bx + pad + ui.textWidth(">") + ui.px(8);
                const std::string draft = ui.fit(chatDraft_, bx + bw - pad - x - ui.px(10), Type::Body, true);
                ui.text(x, y, draft, Type::Body, ui.tone(Tone::Text));
                if (std::fmod(time_, 1.0) < 0.5) text_->rect(x + ui.textWidth(draft) + ui.px(2), y + ui.px(2), ui.px(2), lh - ui.px(4), ui.tone(Tone::Accent));
            }
        }
    }

    if (showDirectory_) {
        std::vector<std::string> lines;
        lines.push_back("Galactic Directory  (" + keyName(settings_.key[int(Action::Directory)]) + " to close)");
        if (netClient_ && netClient_->state() == net::ConnectionState::Connected) {
            if (directoryEntries_.empty()) {
                lines.push_back("No public beacons registered yet");
            } else {
                for (size_t i = 0; i < std::min<size_t>(directoryEntries_.size(), 12); ++i) {
                    const BeaconRecord& b = directoryEntries_[i];
                    std::string pcode;
                    encodePlanetCode(b.planet, frame_.cell, pcode);
                    lines.push_back(fmt("%-10s %-20s %u online  %u visits", pcode.c_str(), b.title.substr(0, 20).c_str(),
                                        unsigned(b.onlineCount), unsigned(b.visits)));
                }
            }
        } else {
            lines.push_back("Offline solo mode - launch with --server HOST:PORT");
            std::string pcode;
            if (inSystem_ && nearPlanet_ >= 0 && planetKnown(nearPlanet_) && encodePlanetCode(currentPlanetKey(), frame_.cell, pcode)) {
                lines.push_back("Current world: " + formatDisplayAddress(planetDisplayName(system_.planets[size_t(nearPlanet_)]), pcode));
            }
        }
        ui.infoPanel(W - ui.px(12), ui.px(90), lines, ui::Align::Right);   // under the bookmarks tab, on the right
    }
}

}  // namespace

int runGame(const Options& options) {
    Game game(options);
    return game.run();
}

}  // namespace wx
