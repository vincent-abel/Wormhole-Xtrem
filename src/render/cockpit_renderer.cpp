#include "render/cockpit_renderer.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <unordered_map>
#include <utility>
#include <vector>

#include "core/hash.h"
#include "render/gl_util.h"
#include "render/ground_textures.h"
#include "render/pbr_glsl.h"
#include "render/site_common.h"
#include "render/text.h"

namespace wx {

namespace {

// What a vertex is made of; the shader treats each differently.
constexpr float kPlatePart = 0.0f, kPanelPart = 1.0f, kSteelPart = 2.0f, kScreenPart = 3.0f, kKeysPart = 4.0f, kSeatPart = 5.0f,
                kGlassPart = 6.0f, kLampPart = 7.0f, kFloorPart = 8.0f, kLeverPart = 9.0f, kStickPart = 10.0f, kStripePart = 11.0f;

// The room, in metres from the pilot's eyes at rest: x right, y up, the bow towards -z.
constexpr double kFloorY = -1.15, kSillY = canopy::kSillY, kTopY = canopy::kTopY, kBackZ = 1.05, kWallX = canopy::kWallX, kConsoleY = -0.45;
// Where the throttle and the stick are hinged (the vertex shader turns them about these points).
constexpr double kLeverX = -0.95, kLeverY = -0.47, kLeverZ = 0.00, kStickX = 0.95, kStickY = -0.45, kStickZ = -0.02;

// The canopy: the feet and heads of its pillars (render/ship_renderer.h), shared with the hull's glass.
using canopy::footA, canopy::headA, canopy::footB, canopy::headB, canopy::footC, canopy::headC;

using Pane = std::array<dvec3, 4>;
// The panes of glass: the windscreen, a quarter pane and a side window on either side, two in the roof.
std::vector<Pane> canopyPanes() {
    const dvec3 roofFront = headA(0), roofBack = headB(0);
    return {{footA(-1), footA(1), headA(1), headA(-1)},
            {footA(1), footB(1), headB(1), headA(1)},
            {footA(-1), footB(-1), headB(-1), headA(-1)},
            {footB(1), footC(1), headC(1), headB(1)},
            {footB(-1), footC(-1), headC(-1), headB(-1)},
            {headA(-1), roofFront, roofBack, headB(-1)},
            {roofFront, headA(1), headB(1), roofBack}};
}
constexpr int kPaneCount = 7;

// The dashboard follows this line round the pilot (x, z of the edge of its glare shield, left to
// right); the glare shield runs down from it to the sill, at the points of the second table (x, z).
constexpr int kLipPoints = 6;
constexpr double kLip[kLipPoints][2] = {{-0.88, -0.30}, {-0.74, -0.72}, {-0.30, -0.92}, {0.30, -0.92}, {0.74, -0.72}, {0.88, -0.30}};
constexpr double kLipSill[kLipPoints][2] = {{-kWallX, canopy::kPillarBZ0}, {-canopy::kScreenFootX, canopy::kScreenFootZ}, {-0.30, canopy::kScreenFootZ},
                                            {0.30, canopy::kScreenFootZ},    {canopy::kScreenFootX, canopy::kScreenFootZ}, {kWallX, canopy::kPillarBZ0}};
dvec3 lipSill(int i) { return {kLipSill[i][0], canopy::sillAt(kLipSill[i][1]), kLipSill[i][1]}; }
// Low enough for the eyes to see the nose over it, as over the windscreen's sill.
constexpr double kLipY = -0.300;
// The dashboard's section: {metres towards the pilot from that line, height}. The face that carries
// the instruments runs from the fourth point to the fifth.
constexpr int kProfilePoints = 7;
constexpr double kProfile[kProfilePoints][2] = {{0.000, kLipY}, {0.014, -0.311}, {0.014, -0.333}, {-0.030, -0.343},
                                                {0.120, -0.715}, {0.120, -0.755}, {-0.150, kFloorY}};
constexpr int kFaceFrom = 3, kFaceTo = 4;

// The texture the screens are drawn into, and the part of it each screen shows (pixels, from the top left).
constexpr int kAtlasW = 512, kAtlasH = 256;
constexpr float kScreenTextScale = 0.62f;   // the text of the screens: about 14 pixels a line in the atlas
struct Rect {
    float x, y, w, h;
};
constexpr Rect kSpeedRect{4, 4, 240, 102}, kNavRect{260, 4, 240, 102}, kAttitudeRect{4, 136, 300, 80};

struct CockpitVertex {
    float px, py, pz;
    float nx, ny, nz;
    float r, g, b;        // tint of the material; for glass, r and g are its own metres across the pane
    float part;
    float u, v;           // screens: place in their texture; keys: metres; glass: 0..1 across the pane
    float open;           // 1 in the open room .. 0 in a recess no light reaches
};

struct Color {
    float r, g, b;
};
constexpr Color kFrame{0.78f, 0.79f, 0.82f}, kWall{0.95f, 0.96f, 0.98f}, kWallDark{0.55f, 0.56f, 0.60f}, kVisor{0.030f, 0.031f, 0.034f},
    kFace{0.060f, 0.063f, 0.070f}, kConsole{0.085f, 0.088f, 0.095f}, kTrim{0.30f, 0.31f, 0.33f}, kDarkTrim{0.12f, 0.12f, 0.13f},
    kCloth{0.050f, 0.056f, 0.070f}, kClothLight{0.085f, 0.090f, 0.105f}, kDeck{0.40f, 0.41f, 0.44f}, kLampWarm{1.0f, 0.88f, 0.70f},
    kLampGreen{0.10f, 1.0f, 0.30f}, kRedPaint{0.45f, 0.03f, 0.02f}, kBlack{0.0f, 0.0f, 0.0f}, kDoor{0.36f, 0.38f, 0.42f};

struct Frame {
    dvec3 o{0, 0, 0}, ax{1, 0, 0}, ay{0, 1, 0}, az{0, 0, 1};
    dvec3 at(double x, double y, double z) const { return o + ax * x + ay * y + az * z; }
};

dvec3 lerp3(const dvec3& a, const dvec3& b, double t) { return a + (b - a) * t; }
// A frame at `a` whose z axis runs to `b`, for a tube between the two.
Frame tubeFrame(const dvec3& a, const dvec3& b) {
    Frame f;
    f.o = a;
    f.az = normalize(b - a);
    f.ax = normalize(cross(std::fabs(f.az.y) < 0.9 ? dvec3(0, 1, 0) : dvec3(1, 0, 0), f.az));
    f.ay = cross(f.az, f.ax);
    return f;
}

class MeshBuilder {
public:
    std::vector<CockpitVertex> verts;
    float open = 1.0f;      // given to everything added from now on

    // A flat triangle whose normal agrees with `facing`.
    void tri(const dvec3& a, const dvec3& b, const dvec3& c, Color col, float part, const dvec3& facing, const double (*uv)[2] = nullptr) {
        const dvec3 cr = cross(b - a, c - a);
        const double area = 0.5 * length(cr);
        if (area < 1e-10) return;
        dvec3 n = cr / (2.0 * area);
        if (dot(n, facing) < 0) n = -n;
        const dvec3 corners[3] = {a, b, c};
        for (int i = 0; i < 3; ++i) {
            const dvec3& p = corners[i];
            verts.push_back({float(p.x), float(p.y), float(p.z), float(n.x), float(n.y), float(n.z), col.r, col.g, col.b, part,
                             uv ? float(uv[i][0]) : 0.0f, uv ? float(uv[i][1]) : 0.0f, open});
            flat_.push_back(n);
            area_.push_back(area);
        }
    }
    void quad(const dvec3& a, const dvec3& b, const dvec3& c, const dvec3& d, Color col, float part, const dvec3& facing) {
        tri(a, b, c, col, part, facing);
        tri(a, c, d, col, part, facing);
    }
    // The same with a place in a picture: `a` at (u0, v0), `b` at (u1, v0), `c` at (u1, v1), `d` at (u0, v1).
    void picture(const dvec3& a, const dvec3& b, const dvec3& c, const dvec3& d, Color col, float part, const dvec3& facing, double u0, double v0,
                 double u1, double v1) {
        const double first[3][2] = {{u0, v0}, {u1, v0}, {u1, v1}}, second[3][2] = {{u0, v0}, {u1, v1}, {u0, v1}};
        tri(a, b, c, col, part, facing, first);
        tri(a, c, d, col, part, facing, second);
    }
    // A flat shape given by its corners in order, facing `facing`.
    void fan(const std::vector<dvec3>& corners, Color col, float part, const dvec3& facing) {
        for (size_t i = 1; i + 1 < corners.size(); ++i) tri(corners[0], corners[i], corners[i + 1], col, part, facing);
    }
    // A box with chamfered edges, which the smoothing then rounds.
    void box(const Frame& f, const dvec3& half, double bevel, Color col, float part) {
        const double b = std::min(bevel, 0.45 * std::min(half.x, std::min(half.y, half.z)));
        auto ring = [&](double z, double hx, double hy, double ch) {
            const double pts[8][2] = {{hx - ch, hy}, {-hx + ch, hy}, {-hx, hy - ch}, {-hx, -hy + ch}, {-hx + ch, -hy}, {hx - ch, -hy}, {hx, -hy + ch}, {hx, hy - ch}};
            std::array<dvec3, 8> r;
            for (int i = 0; i < 8; ++i) r[size_t(i)] = f.at(pts[i][0], pts[i][1], z);
            return r;
        };
        std::vector<std::array<dvec3, 8>> rings;
        if (b > 0) rings = {ring(-half.z, half.x - b, half.y - b, 0.4 * b), ring(-half.z + b, half.x, half.y, b), ring(half.z - b, half.x, half.y, b),
                            ring(half.z, half.x - b, half.y - b, 0.4 * b)};
        else rings = {ring(-half.z, half.x, half.y, 0), ring(half.z, half.x, half.y, 0)};
        for (size_t s = 0; s + 1 < rings.size(); ++s)
            for (size_t i = 0; i < 8; ++i) {
                const dvec3 &a = rings[s][i], &b2 = rings[s][(i + 1) % 8], &c = rings[s + 1][(i + 1) % 8], &d = rings[s + 1][i];
                const dvec3 out = (a + b2 + c + d) * 0.25 - f.at(0, 0, 0.5 * (dot(a - f.o, f.az) + dot(d - f.o, f.az)));
                tri(a, b2, c, col, part, out);
                tri(a, c, d, col, part, out);
            }
        for (int end = 0; end < 2; ++end) {
            const std::array<dvec3, 8>& r = end == 0 ? rings.front() : rings.back();
            for (size_t i = 1; i + 1 < 8; ++i) tri(r[0], r[i], r[i + 1], col, part, f.az * (end == 0 ? -1.0 : 1.0));
        }
    }
    void box(const dvec3& lo, const dvec3& hi, double bevel, Color col, float part) {
        Frame f;
        f.o = (lo + hi) * 0.5;
        box(f, (hi - lo) * 0.5, bevel, col, part);
    }
    // A bar from a to b: `width` across, `depth` towards `inward`, into which it is shifted by `sink`.
    void beam(const dvec3& a, const dvec3& b, const dvec3& inward, double width, double depth, double sink, double bevel, Color col, float part) {
        Frame f;
        f.az = normalize(b - a);
        f.ay = normalize(inward - f.az * dot(inward, f.az));
        f.ax = cross(f.ay, f.az);
        f.o = (a + b) * 0.5 + f.ay * sink;
        box(f, {0.5 * width, 0.5 * depth, 0.5 * length(b - a)}, bevel, col, part);
    }
    // A round body along the frame's z axis through {z, radius} stations.
    void tube(const Frame& f, const std::vector<std::array<double, 2>>& stations, Color col, float part, bool capFirst, bool capLast, int sides = 16) {
        auto point = [&](size_t s, int i) {
            const double a = 2.0 * kPi * i / sides;
            return f.at(stations[s][1] * std::cos(a), stations[s][1] * std::sin(a), stations[s][0]);
        };
        for (size_t s = 0; s + 1 < stations.size(); ++s)
            for (int i = 0; i < sides; ++i) {
                const dvec3 a = point(s, i), b = point(s, i + 1), c = point(s + 1, i + 1), d = point(s + 1, i);
                const dvec3 mid = (a + b + c + d) * 0.25;
                dvec3 out = mid - f.at(0, 0, dot(mid - f.o, f.az));
                if (length(out) < 1e-9) out = f.az * (stations[s + 1][0] > stations[s][0] ? 1.0 : -1.0);
                tri(a, b, c, col, part, out);
                tri(a, c, d, col, part, out);
            }
        for (int end = 0; end < 2; ++end) {
            if (!(end == 0 ? capFirst : capLast)) continue;
            const size_t s = end == 0 ? 0 : stations.size() - 1;
            for (int i = 1; i + 1 < sides; ++i) tri(point(s, 0), point(s, i), point(s, i + 1), col, part, f.az * (end == 0 ? -1.0 : 1.0));
        }
    }
    // Rounds the shading: every vertex takes the average, weighted by area, of the faces that meet at
    // its position and face within 50 degrees of its own face. Chamfers turn into rounded edges, flat
    // faces stay flat.
    void smooth() {
        struct Key {
            int x, y, z;
            bool operator==(const Key& o) const { return x == o.x && y == o.y && z == o.z; }
        };
        struct KeyHash {
            size_t operator()(const Key& k) const { return size_t(hashCombine(uint64_t(uint32_t(k.x)), uint64_t(uint32_t(k.y)), uint64_t(uint32_t(k.z)))); }
        };
        std::unordered_map<Key, std::vector<uint32_t>, KeyHash> at;
        auto key = [&](size_t i) { return Key{int(std::lround(verts[i].px * 5000)), int(std::lround(verts[i].py * 5000)), int(std::lround(verts[i].pz * 5000))}; };
        for (size_t i = 0; i < verts.size(); ++i) at[key(i)].push_back(uint32_t(i));
        const double crease = std::cos(50.0 * kPi / 180.0);
        for (size_t i = 0; i < verts.size(); ++i) {
            dvec3 sum;
            for (uint32_t j : at[key(i)])
                if (dot(flat_[j], flat_[i]) > crease) sum += flat_[j] * area_[j];
            const dvec3 n = normalize(sum);
            verts[i].nx = float(n.x); verts[i].ny = float(n.y); verts[i].nz = float(n.z);
        }
    }

private:
    std::vector<dvec3> flat_;
    std::vector<double> area_;
};

// The dashboard's line round the pilot: at each of its points, the direction along which its section
// is laid (towards the pilot, lengthened at the corners so that the faces meet), and for each stretch
// between two points, the direction it runs along and the one it faces.
struct DashLine {
    dvec3 point[kLipPoints], mitre[kLipPoints];
    dvec3 along[kLipPoints - 1], facing[kLipPoints - 1];
    double length[kLipPoints - 1];
};
DashLine dashLine() {
    DashLine d;
    for (int i = 0; i < kLipPoints; ++i) d.point[i] = {kLip[i][0], 0.0, kLip[i][1]};
    for (int i = 0; i + 1 < kLipPoints; ++i) {
        const dvec3 step = d.point[i + 1] - d.point[i];
        d.length[i] = length(step);
        d.along[i] = step / d.length[i];
        dvec3 n(-d.along[i].z, 0.0, d.along[i].x);
        if (dot(n, (d.point[i] + d.point[i + 1]) * -0.5) < 0) n = -n;      // the pilot sits at x = z = 0
        d.facing[i] = n;
    }
    for (int i = 0; i < kLipPoints; ++i) {
        const dvec3 before = d.facing[std::max(i - 1, 0)], after = d.facing[std::min(i, kLipPoints - 2)];
        d.mitre[i] = (before + after) / (1.0 + dot(before, after));
    }
    return d;
}
// A point of the dashboard: `i` along its line, `j` round its section.
dvec3 dashPoint(const DashLine& d, int i, int j) { return d.point[i] + d.mitre[i] * kProfile[j][0] + dvec3(0, kProfile[j][1], 0); }
// The way the face that carries the instruments looks, on a stretch of the line.
dvec3 faceNormal(const DashLine& d, int stretch) {
    const double dd = kProfile[kFaceTo][0] - kProfile[kFaceFrom][0], dy = kProfile[kFaceTo][1] - kProfile[kFaceFrom][1];
    return normalize(d.facing[stretch] * -dy + dvec3(0, dd, 0));
}
// A point on that face: `along` metres from the start of the stretch, `down` from 0 (top) to 1
// (bottom), `lift` metres off the face.
dvec3 facePoint(const DashLine& d, int stretch, double along, double down, double lift) {
    return d.point[stretch] + d.along[stretch] * along + d.facing[stretch] * lerp(kProfile[kFaceFrom][0], kProfile[kFaceTo][0], down) +
           dvec3(0, lerp(kProfile[kFaceFrom][1], kProfile[kFaceTo][1], down), 0) + faceNormal(d, stretch) * lift;
}
// Where the three screens are on it: the corners (top left, top right, bottom right, bottom left).
struct ScreenPlace {
    int stretch;
    double from, to, top, bottom;
    Rect rect;
};
constexpr ScreenPlace kScreens[3] = {{1, 0.163, 0.423, 0.04, 0.313, kSpeedRect}, {3, 0.060, 0.320, 0.04, 0.313, kNavRect}, {2, 0.10, 0.50, 0.04, 0.30, kAttitudeRect}};
std::array<dvec3, 4> screenCorners(const DashLine& d, const ScreenPlace& s, double lift) {
    return {facePoint(d, s.stretch, s.from, s.top, lift), facePoint(d, s.stretch, s.to, s.top, lift), facePoint(d, s.stretch, s.to, s.bottom, lift),
            facePoint(d, s.stretch, s.from, s.bottom, lift)};
}

// Builds the cockpit: what is solid first, then the glass; `glassStart` receives the index of the
// first vertex of glass.
std::vector<CockpitVertex> buildCockpit(size_t& glassStart) {
    MeshBuilder m;
    const dvec3 up(0, 1, 0), down(0, -1, 0), aft(0, 0, 1), fore(0, 0, -1);
    const dvec3 middle(0, 0.05, -0.35);      // of the room: what the frame's bars sink towards

    // ---- The shell: floor, walls under the sills, the wall behind, the ceiling aft of the roof panes.
    auto onFloor = [](dvec3 p) { return dvec3(p.x, kFloorY, p.z); };
    m.fan({{-kWallX, kFloorY, kBackZ}, {kWallX, kFloorY, kBackZ}, onFloor(footB(1)), onFloor(footA(1)), onFloor(footA(-1)), onFloor(footB(-1))}, kDeck, kFloorPart, up);
    m.quad(onFloor(footA(-1)), onFloor(footA(1)), footA(1), footA(-1), kWallDark, kPlatePart, aft);
    for (double s : {-1.0, 1.0}) {
        const dvec3 in(-s, 0, 0);
        m.quad(onFloor(footA(s)), onFloor(footB(s)), footB(s), footA(s), kWallDark, kPlatePart, in);
        m.quad(onFloor(footB(s)), {s * kWallX, kFloorY, kBackZ}, {s * kWallX, kSillY, kBackZ}, footB(s), kWall, kPlatePart, in);
        m.quad(footC(s), {s * kWallX, kSillY, kBackZ}, {s * canopy::kHeadBX, kTopY, kBackZ}, headC(s), kWall, kPlatePart, in);
    }
    m.fan({{-kWallX, kFloorY, kBackZ}, {kWallX, kFloorY, kBackZ}, {kWallX, kSillY, kBackZ}, {canopy::kHeadBX, kTopY, kBackZ}, {-canopy::kHeadBX, kTopY, kBackZ}, {-kWallX, kSillY, kBackZ}},
          kWall, kPlatePart, fore);
    m.quad(headB(-1), headB(1), {canopy::kHeadBX, kTopY, kBackZ}, {-canopy::kHeadBX, kTopY, kBackZ}, kWall, kPlatePart, down);

    // ---- The frame of the canopy: pillars, sills, the header over the windscreen, the roof's bars.
    for (double s : {-1.0, 1.0}) {
        auto bar = [&](const dvec3& a, const dvec3& b, double width, double depth) {
            m.beam(a, b, middle - (a + b) * 0.5, width, depth, 0.30 * depth, 0.012, kFrame, kPlatePart);
        };
        bar(footA(s), headA(s), 0.075, 0.10);
        bar(footB(s), headB(s), 0.085, 0.10);
        bar(footC(s), headC(s), 0.10, 0.10);
        bar(footA(s), footB(s), 0.07, 0.07);
        bar(footB(s), footC(s), 0.07, 0.07);
        bar(headA(s), headB(s), 0.07, 0.08);
        bar(headB(s), headC(s), 0.07, 0.08);
        // A grab handle on the first pillar.
        const dvec3 foot = lerp3(footA(s), headA(s), 0.50), head = lerp3(footA(s), headA(s), 0.68), into = normalize(middle - foot) * 0.085;
        m.tube(tubeFrame(foot + into, head + into), {{0.0, 0.011}, {length(head - foot), 0.011}}, kDarkTrim, kSteelPart, true, true, 10);
        for (const dvec3& end : {foot, head}) m.tube(tubeFrame(end + into * 0.35, end + into), {{0.0, 0.009}, {length(into) * 0.65, 0.009}}, kDarkTrim, kSteelPart, false, false, 8);
    }
    m.beam(footA(-1), footA(1), middle - footA(0), 0.07, 0.07, 0.02, 0.012, kFrame, kPlatePart);
    m.beam(headA(-1), headA(1), dvec3(0, -1, 0.6), 0.09, 0.10, 0.03, 0.012, kFrame, kPlatePart);
    m.beam(headB(-1), headB(1), dvec3(0, -1, 0), 0.10, 0.09, 0.03, 0.012, kFrame, kPlatePart);
    m.beam(headA(0), headB(0), dvec3(0, -1, 0), 0.05, 0.06, 0.018, 0.010, kFrame, kPlatePart);

    // ---- The dashboard: its section carried along its line, and the glare shield up to the windscreen.
    const DashLine dash = dashLine();
    {
        const Color colours[kProfilePoints - 1] = {kVisor, kVisor, kVisor, kFace, kTrim, kVisor};
        const float parts[kProfilePoints - 1] = {kPanelPart, kPanelPart, kPanelPart, kPanelPart, kSteelPart, kPanelPart};
        const float openness[kProfilePoints - 1] = {1.0f, 1.0f, 0.55f, 0.85f, 0.6f, 0.3f};
        for (int i = 0; i + 1 < kLipPoints; ++i) {
            for (int j = 0; j + 1 < kProfilePoints; ++j) {
                const double dd = kProfile[j + 1][0] - kProfile[j][0], dy = kProfile[j + 1][1] - kProfile[j][1];
                m.open = openness[j];
                m.quad(dashPoint(dash, i, j), dashPoint(dash, i + 1, j), dashPoint(dash, i + 1, j + 1), dashPoint(dash, i, j + 1), colours[j], parts[j],
                       dash.facing[i] * -dy + dvec3(0, dd, 0));
            }
            m.open = 1.0f;
            const dvec3 a = dashPoint(dash, i, 0), b = dashPoint(dash, i + 1, 0);
            m.quad(a, b, lipSill(i + 1), lipSill(i), kVisor, kPanelPart, up);
        }
        // Where it ends against the side consoles.
        for (int end : {0, kLipPoints - 1}) {
            const double s = end == 0 ? -1.0 : 1.0;
            const dvec3 lip = dashPoint(dash, end, 0);
            m.tri(lip, {s * kWallX, kSillY, -0.55}, {s * kWallX, kSillY, lip.z}, kVisor, kPanelPart, up);
            std::vector<dvec3> upper, lower;
            for (int j = 0; j <= kFaceFrom; ++j) upper.push_back(dashPoint(dash, end, j));
            upper.push_back({s * kWallX, kProfile[kFaceFrom][1], lip.z});
            upper.push_back({s * kWallX, kSillY, lip.z});
            for (int j = kFaceFrom; j < kProfilePoints; ++j) lower.push_back(dashPoint(dash, end, j));
            lower.push_back({s * kWallX, kFloorY, lip.z});
            lower.push_back({s * kWallX, kProfile[kFaceFrom][1], lip.z});
            m.fan(upper, kVisor, kPanelPart, aft);
            m.open = 0.5f;
            m.fan(lower, kVisor, kPanelPart, aft);
            m.open = 1.0f;
        }
    }
    // The three screens, each in a frame, with a row of keys under it.
    for (const ScreenPlace& s : kScreens) {
        const dvec3 n = faceNormal(dash, s.stretch);
        const std::array<dvec3, 4> c = screenCorners(dash, s, 0.004);
        const double u0 = s.rect.x / kAtlasW, u1 = (s.rect.x + s.rect.w) / kAtlasW, v0 = 1.0 - s.rect.y / kAtlasH, v1 = 1.0 - (s.rect.y + s.rect.h) / kAtlasH;
        m.picture(c[0], c[1], c[2], c[3], kBlack, kScreenPart, n, u0, v0, u1, v1);
        for (int e = 0; e < 4; ++e) {
            const dvec3 a = c[size_t(e)], b = c[size_t((e + 1) % 4)], out = normalize(cross(n, b - a));     // away from the picture
            m.beam(a + out * 0.009 - normalize(b - a) * 0.016, b + out * 0.009 + normalize(b - a) * 0.016, n, 0.018, 0.014, 0.0, 0.004, kDarkTrim, kSteelPart);
        }
        const double width = s.to - s.from, keysTop = s.bottom + 0.075, keysBottom = keysTop + 0.105;
        m.picture(facePoint(dash, s.stretch, s.from, keysTop, 0.002), facePoint(dash, s.stretch, s.to, keysTop, 0.002),
                  facePoint(dash, s.stretch, s.to, keysBottom, 0.002), facePoint(dash, s.stretch, s.from, keysBottom, 0.002), kFace, kKeysPart, n, 0.0, 0.0, width, 0.042);
    }
    // Keys on either side of the middle screen and on the outer faces, and two knobs.
    {
        auto keys = [&](int stretch, double from, double to, double top, double bottom) {
            const double faceLength = std::hypot(kProfile[kFaceTo][0] - kProfile[kFaceFrom][0], kProfile[kFaceTo][1] - kProfile[kFaceFrom][1]);
            m.picture(facePoint(dash, stretch, from, top, 0.002), facePoint(dash, stretch, to, top, 0.002), facePoint(dash, stretch, to, bottom, 0.002),
                      facePoint(dash, stretch, from, bottom, 0.002), kFace, kKeysPart, faceNormal(dash, stretch), 0.0, 0.0, to - from, (bottom - top) * faceLength);
        };
        keys(2, 0.012, 0.085, 0.05, 0.42);
        keys(2, 0.515, 0.588, 0.05, 0.42);
        keys(0, 0.06, 0.38, 0.06, 0.46);
        keys(4, 0.06, 0.38, 0.06, 0.46);
        for (int stretch : {1, 3}) {
            const double at = stretch == 1 ? 0.458 : 0.025;
            for (double downAt : {0.12, 0.30}) {
                Frame f;
                f.o = facePoint(dash, stretch, at, downAt, 0.0);
                f.az = faceNormal(dash, stretch);
                f.ax = dash.along[stretch];
                f.ay = cross(f.az, f.ax);
                m.tube(f, {{0.0, 0.017}, {0.004, 0.017}, {0.006, 0.013}, {0.024, 0.012}}, kDarkTrim, kSteelPart, false, true, 14);
            }
        }
    }
    // On the glare shield: a low housing in the middle and the slots that blow air on the windscreen.
    // The shield slopes down from the lip to the windscreen's sill.
    auto shieldY = [](double z) { return kLipY + (z - kLip[2][1]) * (canopy::kScreenFootY - kLipY) / (canopy::kScreenFootZ - kLip[2][1]); };
    m.box({-0.07, shieldY(-1.24) - 0.035, -1.36}, {0.07, shieldY(-1.24) + 0.012, -1.24}, 0.010, kVisor, kPanelPart);
    for (double x : {-0.40, 0.40}) m.box({x - 0.14, shieldY(-1.70) - 0.02, -1.72}, {x + 0.14, shieldY(-1.70) + 0.005, -1.68}, 0.003, kDarkTrim, kSteelPart);

    // ---- The side consoles, level with the sills, from the dashboard to behind the seat.
    for (double s : {-1.0, 1.0}) {
        auto span = [&](double a, double b) { return std::array<double, 2>{std::min(s * a, s * b), std::max(s * a, s * b)}; };
        const auto body = span(0.80, kWallX);
        m.box({body[0], kFloorY, -0.26}, {body[1], kConsoleY, 0.82}, 0.025, kConsole, kPanelPart);
        // Keys forward and along the wall, a pad for the forearm.
        auto keys = [&](double x0, double x1, double z0, double z1) {
            const auto x = span(x0, x1);
            m.picture({x[0], kConsoleY + 0.002, z0}, {x[1], kConsoleY + 0.002, z0}, {x[1], kConsoleY + 0.002, z1}, {x[0], kConsoleY + 0.002, z1}, kFace, kKeysPart, up, 0.0, 0.0,
                      x[1] - x[0], z1 - z0);
        };
        keys(0.84, 1.26, -0.23, -0.13);
        keys(1.12, 1.26, 0.20, 0.76);
        const auto pad = span(0.83, 1.08);
        m.box({pad[0], kConsoleY - 0.01, 0.20}, {pad[1], kConsoleY + 0.035, 0.76}, 0.018, kClothLight, kSeatPart);
        const auto plate = span(0.85, 1.05);
        m.box({plate[0], kConsoleY - 0.01, -0.10}, {plate[1], kConsoleY + 0.012, 0.13}, 0.006, kTrim, kSteelPart);
    }
    // The throttle, to the left: a lever with a bar across its head.
    m.tube(Frame{{kLeverX, kLeverY, kLeverZ}, {1, 0, 0}, {0, 0, 1}, {0, 1, 0}}, {{0.0, 0.011}, {0.17, 0.011}}, kTrim, kLeverPart, false, false, 10);
    m.tube(Frame{{kLeverX - 0.055, kLeverY + 0.175, kLeverZ}, {0, 0, 1}, {0, 1, 0}, {1, 0, 0}}, {{0.0, 0.012}, {0.004, 0.019}, {0.106, 0.019}, {0.11, 0.012}}, kDarkTrim, kLeverPart,
           true, true, 12);
    // The stick, to the right: a boot, the stick, a grip with a head.
    m.tube(Frame{{kStickX, kConsoleY + 0.01, kStickZ}, {1, 0, 0}, {0, 0, 1}, {0, 1, 0}}, {{0.0, 0.050}, {0.02, 0.040}, {0.045, 0.018}}, kDarkTrim, kPanelPart, false, false, 14);
    m.tube(Frame{{kStickX, kStickY, kStickZ}, {1, 0, 0}, {0, 0, 1}, {0, 1, 0}}, {{0.0, 0.010}, {0.10, 0.010}, {0.105, 0.021}, {0.21, 0.023}, {0.225, 0.016}}, kDarkTrim, kStickPart, false,
           true, 12);
    m.box({kStickX - 0.022, kStickY + 0.20, kStickZ - 0.040}, {kStickX + 0.022, kStickY + 0.245, kStickZ + 0.016}, 0.008, kDarkTrim, kStickPart);

    // ---- The seat: cushion, bolsters, the back up to the shoulders, on a pedestal.
    m.box({-0.24, -0.87, -0.34}, {0.24, -0.77, 0.20}, 0.035, kCloth, kSeatPart);
    for (double s : {-1.0, 1.0}) {
        m.box({s * 0.27 - 0.045, -0.86, -0.32}, {s * 0.27 + 0.045, -0.72, 0.20}, 0.03, kCloth, kSeatPart);
        m.box({s * 0.26 - 0.045, -0.74, 0.16}, {s * 0.26 + 0.045, -0.26, 0.31}, 0.03, kCloth, kSeatPart);
    }
    m.box({-0.24, -0.80, 0.20}, {0.24, -0.24, 0.31}, 0.04, kCloth, kSeatPart);
    m.open = 0.6f;
    m.box({-0.16, kFloorY, -0.22}, {0.16, -0.87, 0.16}, 0.02, kDarkTrim, kSteelPart);
    for (double x : {-0.20, 0.20}) m.box({x - 0.025, kFloorY, -0.45}, {x + 0.025, kFloorY + 0.03, 0.45}, 0.008, kTrim, kSteelPart);
    // Two pedals in the footwell.
    m.open = 0.4f;
    for (double x : {-0.16, 0.16}) m.box(Frame{{x, -0.98, -0.88}, {1, 0, 0}, {0, 0.80, -0.60}, {0, 0.60, 0.80}}, {0.055, 0.085, 0.008}, 0.004, kTrim, kSteelPart);
    m.open = 1.0f;

    // ---- Overhead: a panel of switches aft of the roof panes, two strips of lamps, two conduits.
    m.box({-0.30, kTopY - 0.065, -0.34}, {0.30, kTopY, 0.14}, 0.015, kConsole, kPanelPart);
    m.picture({-0.27, kTopY - 0.067, -0.31}, {0.27, kTopY - 0.067, -0.31}, {0.27, kTopY - 0.067, 0.11}, {-0.27, kTopY - 0.067, 0.11}, kFace, kKeysPart, down, 0.0, 0.0, 0.54, 0.42);
    for (double s : {-1.0, 1.0}) {
        m.box({s * 0.50 - 0.022, kTopY - 0.022, -0.25}, {s * 0.50 + 0.022, kTopY - 0.004, 0.95}, 0.004, kLampWarm, kLampPart);
        m.box({s * 0.50 - 0.032, kTopY - 0.012, -0.27}, {s * 0.50 + 0.032, kTopY, 0.97}, 0.004, kDarkTrim, kSteelPart);
        m.tube(Frame{{s * 0.40, kTopY - 0.016, -0.34}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}}, {{0.0, 0.013}, {kBackZ + 0.34, 0.013}}, kTrim, kSteelPart, false, false, 10);
    }

    // ---- Behind: the door to the rest of the ship in its frame, a lamp over it, two racks, an extinguisher.
    m.box({-0.40, kFloorY, kBackZ - 0.02}, {0.40, 0.44, kBackZ + 0.02}, 0.012, kDoor, kPlatePart);
    for (double x : {-0.44, 0.44}) m.box({x - 0.04, kFloorY, kBackZ - 0.05}, {x + 0.04, 0.52, kBackZ}, 0.012, kTrim, kSteelPart);
    m.box({-0.48, 0.44, kBackZ - 0.05}, {0.48, 0.52, kBackZ}, 0.012, kFrame, kStripePart);
    m.box({-0.40, -0.47, kBackZ - 0.026}, {0.40, -0.44, kBackZ - 0.018}, 0.004, kTrim, kSteelPart);     // a rail across it
    m.box({-0.13, 0.04, kBackZ - 0.028}, {0.13, 0.22, kBackZ - 0.018}, 0.004, kBlack, kScreenPart);     // its dark window
    m.box({0.25, -0.38, kBackZ - 0.040}, {0.29, -0.22, kBackZ - 0.018}, 0.006, kTrim, kSteelPart);      // its handle
    m.box({-0.05, 0.535, kBackZ - 0.03}, {0.05, 0.565, kBackZ - 0.005}, 0.006, kLampGreen, kLampPart);
    for (double s : {-1.0, 1.0}) {
        const double x0 = std::min(s * 0.56, s * 1.24), x1 = std::max(s * 0.56, s * 1.24);
        m.box({x0, kFloorY, 0.84}, {x1, -0.52, kBackZ}, 0.02, kConsole, kPanelPart);
        m.picture({x0 + 0.04, -0.58, 0.838}, {x1 - 0.04, -0.58, 0.838}, {x1 - 0.04, -0.98, 0.838}, {x0 + 0.04, -0.98, 0.838}, kFace, kKeysPart, fore, 0.0, 0.0, x1 - x0 - 0.08, 0.40);
    }
    m.tube(Frame{{0.62, -0.28, kBackZ - 0.07}, {1, 0, 0}, {0, 0, 1}, {0, 1, 0}}, {{0.0, 0.055}, {0.30, 0.055}, {0.34, 0.030}, {0.38, 0.022}}, kRedPaint, kPanelPart, true, true, 16);

    m.smooth();

    // ---- The glass, drawn after everything else.
    glassStart = m.verts.size();
    for (const Pane& p : canopyPanes()) {
        const dvec3 centre = (p[0] + p[1] + p[2] + p[3]) * 0.25, n = normalize(cross(p[1] - p[0], p[3] - p[0]));
        const dvec3 across = normalize(p[1] - p[0]), rise = cross(n, across);
        const dvec3 inward = dot(n, middle - centre) > 0 ? n : -n;
        const double corner[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
        for (int i : {0, 1, 2, 0, 2, 3}) {
            const dvec3& q = p[size_t(i)];
            m.verts.push_back({float(q.x), float(q.y), float(q.z), float(inward.x), float(inward.y), float(inward.z), float(dot(q, across)), float(dot(q, rise)), 0.0f, kGlassPart,
                               float(corner[i][0]), float(corner[i][1]), 1.0f});
        }
    }
    return m.verts;
}

// What the shader needs to know of the panes to let the sun through them: for each, its plane and the
// four planes through its edges, which look into it.
std::vector<float> paneUniforms() {
    std::vector<float> out;
    for (const Pane& p : canopyPanes()) {
        const dvec3 centre = (p[0] + p[1] + p[2] + p[3]) * 0.25, n = normalize(cross(p[1] - p[0], p[3] - p[0]));
        auto put = [&](const dvec3& normal, const dvec3& through) {
            out.insert(out.end(), {float(normal.x), float(normal.y), float(normal.z), float(-dot(normal, through))});
        };
        put(n, p[0]);
        for (size_t k = 0; k < 4; ++k) {
            dvec3 e = normalize(cross(n, p[(k + 1) % 4] - p[k]));
            if (dot(e, centre - p[k]) < 0) e = -e;
            put(e, p[k]);
        }
    }
    return out;
}

// The grime of the glass, 512 pixels across and tileable: R = a haze of smudges, G = specks and fine
// scratches, B = streaks left by what ran down it.
std::vector<uint8_t> dirtPixels(int size) {
    auto lattice = [](int x, int y, int period, uint64_t seed) {
        x = ((x % period) + period) % period;
        y = ((y % period) + period) % period;
        return float(hashCombine(seed, uint64_t(x), uint64_t(y)) >> 40) * (1.0f / 16777216.0f);
    };
    auto noise = [&](float u, float v, int periodX, int periodY, uint64_t seed) {
        const float x = u * float(periodX), y = v * float(periodY);
        const int ix = int(std::floor(x)), iy = int(std::floor(y));
        float fx = x - float(ix), fy = y - float(iy);
        fx = fx * fx * (3.0f - 2.0f * fx);
        fy = fy * fy * (3.0f - 2.0f * fy);
        auto at = [&](int dx, int dy) {
            int px = ((ix + dx) % periodX + periodX) % periodX, py = ((iy + dy) % periodY + periodY) % periodY;
            return lattice(px, py, 4096, seed);
        };
        return (at(0, 0) * (1 - fx) + at(1, 0) * fx) * (1 - fy) + (at(0, 1) * (1 - fx) + at(1, 1) * fx) * fy;
    };
    auto fbm = [&](float u, float v, int periodX, int periodY, int octaves, uint64_t seed) {
        float sum = 0, weight = 0, gain = 1;
        for (int o = 0; o < octaves; ++o) {
            sum += gain * noise(u, v, periodX << o, periodY << o, seed + uint64_t(o));
            weight += gain;
            gain *= 0.5f;
        }
        return sum / weight;
    };
    std::vector<uint8_t> px(size_t(size) * size_t(size) * 4);
    for (int y = 0; y < size; ++y)
        for (int x = 0; x < size; ++x) {
            const float u = (float(x) + 0.5f) / float(size), v = (float(y) + 0.5f) / float(size);
            const float haze = std::clamp((fbm(u, v, 5, 5, 5, 11) - 0.42f) * 3.0f, 0.0f, 1.0f) * (0.6f + 0.4f * fbm(u, v, 40, 40, 2, 12));
            const float speck = std::clamp((noise(u, v, 170, 170, 13) - 0.93f) * 14.0f, 0.0f, 1.0f) * fbm(u, v, 9, 9, 3, 14);
            const float scratch = std::clamp((fbm(u + 0.35f * fbm(u, v, 3, 3, 2, 15), v, 260, 6, 2, 16) - 0.78f) * 7.0f, 0.0f, 1.0f);
            const float streak = std::clamp((fbm(u, v, 96, 3, 3, 17) - 0.52f) * 3.2f, 0.0f, 1.0f) * std::clamp((fbm(u, v, 6, 4, 3, 18) - 0.35f) * 2.5f, 0.0f, 1.0f);
            uint8_t* out = &px[(size_t(y) * size_t(size) + size_t(x)) * 4];
            out[0] = uint8_t(haze * 255.0f);
            out[1] = uint8_t(std::min(1.0f, speck + scratch) * 255.0f);
            out[2] = uint8_t(streak * 255.0f);
            out[3] = 255;
        }
    return px;
}

// The towers of a city may stand between the cockpit and the sun. One answer does for the whole room:
// it is worked out once a frame, at a point above the roof, into a texture of a single pixel.
const char* kTowersVs = R"(#version 450 core
void main() {
    gl_Position = vec4(0.0, 0.0, 0.0, 1.0);
    gl_PointSize = 1.0;
})";
const char* kTowersFsHead = "#version 450 core\n";
const char* kTowersFs = R"(
uniform vec3 uShadowAt;    // km from the camera
uniform vec3 uSiteOrigin;
uniform mat3 uSiteAxes;
out vec4 oCol;
void main() { oCol = vec4(cityShadow(transpose(uSiteAxes) * (uShadowAt - uSiteOrigin) * 1000.0)); })";

const char* kVs = R"(#version 450 core
layout(location=0) in vec3 aPos; layout(location=1) in vec3 aNormal; layout(location=2) in vec3 aCol; layout(location=3) in float aPart;
layout(location=4) in vec2 aUv; layout(location=5) in float aOpen;
uniform mat4 uViewProj;
uniform mat3 uShip;        // the cockpit's axes -> world axes
uniform vec3 uEye;         // the eyes, in the cockpit's metres
uniform vec3 uLever;       // where the throttle is hinged
uniform vec3 uStickAt;     // where the stick is hinged
uniform float uThrottle;   // radians, forward
uniform vec2 uStick;       // radians: to the right, forward
uniform sampler2D uTowers; // one pixel: the share of the sun the towers of a city let through
out vec3 vModel; out vec3 vModelN; out vec3 vCol; out float vPart; out vec2 vUv; out float vOpen; flat out float vTowers;
void turnAbout(inout vec3 p, inout vec3 n, vec3 hinge, float forward, float right) {
    vec3 d = p - hinge;
    float c = cos(forward), s = sin(forward);
    d.yz = vec2(d.y * c + d.z * s, -d.y * s + d.z * c);
    n.yz = vec2(n.y * c + n.z * s, -n.y * s + n.z * c);
    c = cos(right); s = sin(right);
    d.xy = vec2(d.x * c + d.y * s, -d.x * s + d.y * c);
    n.xy = vec2(n.x * c + n.y * s, -n.x * s + n.y * c);
    p = hinge + d;
}
void main() {
    vec3 p = aPos, n = aNormal;
    if (aPart > 8.5 && aPart < 9.5) turnAbout(p, n, uLever, uThrottle, 0.0);
    if (aPart > 9.5 && aPart < 10.5) turnAbout(p, n, uStickAt, uStick.y, uStick.x);
    vModel = p;
    vModelN = n;
    vCol = aCol;
    vPart = aPart;
    vUv = aUv;
    vOpen = aOpen;
    vTowers = texelFetch(uTowers, ivec2(0), 0).r;
    gl_Position = uViewProj * vec4(uShip * ((p - uEye) * 0.001), 1.0);
})";

const char* kFsHead = R"(#version 450 core
in vec3 vModel; in vec3 vModelN; in vec3 vCol; in float vPart; in vec2 vUv; in float vOpen; flat in float vTowers;
uniform mat3 uShip;
uniform vec3 uEye;
uniform vec3 uSunDir, uSunModel, uSunColor, uSkyUp, uSkyAbove, uSkyBelow;
uniform vec3 uBounce;          // sunlight thrown about the room by what it falls on
uniform vec3 uCabin;           // the strips of lamps under the roof
uniform float uTime, uTowersShare, uScreenGain, uKeysGain;
uniform vec4 uPane[35];        // per pane: its plane, then the planes through its four edges
uniform vec3 uGlowAt[3];       // the screens as lamps: where, and what they send
uniform vec3 uGlowColor[3];
uniform sampler2DArray uAlbedo, uNormalMap;
uniform sampler2D uInstruments, uDirt;
out vec4 oCol;
float hash21(vec2 p) {
    p = fract(p * vec2(123.34, 456.21));
    p += dot(p, p + 45.32);
    return fract(p.x * p.y);
}
float vnoise(vec2 p) {
    vec2 i = floor(p), f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(hash21(i), hash21(i + vec2(1, 0)), f.x), mix(hash21(i + vec2(0, 1)), hash21(i + vec2(1, 1)), f.x), f.y);
}
// Share of the sun that reaches a point of the room: what comes through a pane, with the soft edge of
// the shadow of the bars round it, wider further from the glass.
float sunThrough(vec3 p) {
    float lit = 0.0;
    for (int i = 0; i < 7; ++i) {
        vec4 plane = uPane[i * 5];
        float toward = dot(plane.xyz, uSunModel);
        if (abs(toward) < 1e-4) continue;
        float t = -(dot(plane.xyz, p) + plane.w) / toward;
        if (t <= 0.0) continue;
        vec3 h = p + uSunModel * t;
        float inside = min(min(dot(uPane[i * 5 + 1].xyz, h) + uPane[i * 5 + 1].w, dot(uPane[i * 5 + 2].xyz, h) + uPane[i * 5 + 2].w),
                           min(dot(uPane[i * 5 + 3].xyz, h) + uPane[i * 5 + 3].w, dot(uPane[i * 5 + 4].xyz, h) + uPane[i * 5 + 4].w));
        lit = max(lit, smoothstep(0.0, 0.012 + 0.02 * t, inside - 0.036));
    }
    return lit;
}
vec3 toDisplay(vec3 col) { return pow(1.0 - exp(-col * 1.15), vec3(1.0 / 2.2)); }
)";

const char* kFsSolid = R"(
// A material laid on the model along its three axes, as on the hull: colour (height in alpha) and the
// bump of its normal map, in the model's axes.
void material(float layer, vec3 p, vec3 w, out vec4 colour, out vec3 bump) {
    colour = texture(uAlbedo, vec3(p.zy, layer)) * w.x + texture(uAlbedo, vec3(p.zx, layer)) * w.y + texture(uAlbedo, vec3(p.xy, layer)) * w.z;
    vec2 tx = texture(uNormalMap, vec3(p.zy, layer)).xy * 2.0 - 1.0;
    vec2 ty = texture(uNormalMap, vec3(p.zx, layer)).xy * 2.0 - 1.0;
    vec2 tz = texture(uNormalMap, vec3(p.xy, layer)).xy * 2.0 - 1.0;
    bump = w.x * vec3(0.0, tx.y, tx.x) + w.y * vec3(ty.y, 0.0, ty.x) + w.z * vec3(tz.x, tz.y, 0.0);
}
void main() {
    vec3 nModel = normalize(vModelN);
    vec3 view = uShip * normalize(uEye - vModel);
    vec3 w = pow(abs(nModel), vec3(6.0));
    w /= w.x + w.y + w.z;
    vec3 albedo = vCol, glow = vec3(0.0), bump = vec3(0.0);
    float metal = 0.0, rough = 0.6;
    // Less of the sky's light low in the room and in its recesses.
    float ao = vOpen * (0.60 + 0.40 * smoothstep(-1.15, -0.30, vModel.y));
    if (vPart < 0.5 || vPart > 10.5) {
        // The hull's own painted plating, in smaller plates, with the grime of a room that is lived in.
        vec4 fine; vec3 fineBump;
        material(0.0, vModel / 2.6 + 0.21, w, fine, fineBump);
        vec3 paint = mix(vec3(1.0), fine.rgb / 0.34, 0.7);      // kept cleaner than outside
        paint *= 0.95 + 0.10 * hash21(floor(vec2(vModel.z / 0.9 + 0.3, vModel.y / 0.6 + step(0.0, vModel.x))));
        float grime = vnoise(vModel.zy * vec2(1.3, 5.0) + vModel.x) * 0.6 + vnoise(vModel.zx * vec2(4.0, 9.0)) * 0.4;
        albedo = 0.40 * vCol * paint * (0.86 + 0.20 * grime);
        bump = fineBump * 1.2;
        rough = clamp(0.62 - 0.35 * (fine.a - 0.5) - 0.18 * grime, 0.28, 0.85);
        metal = 0.25 * smoothstep(0.26, 0.14, dot(fine.rgb, vec3(0.333)));
        ao *= 0.55 + 0.45 * smoothstep(0.25, 0.55, fine.a);
        if (vPart > 10.5) {
            // Over the door: the slanted black and yellow stripes of the hangar bays.
            float stripe = step(0.5, fract((vModel.x + vModel.y) * 9.0));
            albedo = mix(vec3(0.02), vec3(0.62, 0.42, 0.02), stripe) * (0.6 + 0.5 * grime);
            rough = 0.6;
        }
    } else if ((vPart > 1.5 && vPart < 2.5) || (vPart > 8.5 && vPart < 10.5)) {
        // Bare metal, brushed.
        vec4 tex; vec3 texBump;
        material(6.0, vModel / 0.55, w, tex, texBump);
        albedo = vCol * tex.rgb / 0.42 * (0.8 + 0.3 * vnoise(vModel.zy * 60.0));
        bump = texBump * 0.4;
        metal = 1.0;
        rough = 0.36 + 0.2 * vnoise(vModel.xz * 90.0 + vModel.y * 40.0);
    } else if (vPart > 0.5 && vPart < 1.5) {
        // The dashboard and the consoles: a dull grained coating that mirrors nothing.
        float grain = vnoise(vModel.xz * 260.0 + vModel.y * 190.0);
        albedo = vCol * (0.82 + 0.36 * grain);
        rough = 0.72 + 0.12 * grain;
    } else if (vPart > 4.5 && vPart < 5.5) {
        // The seat: a woven cloth with its seams.
        vec2 q = (abs(nModel.y) > 0.6 ? vModel.xz : (abs(nModel.x) > 0.6 ? vModel.zy : vModel.xy)) * 420.0;
        float weave = 0.5 + 0.25 * sin(q.x) * sin(q.y) + 0.25 * vnoise(q * 0.07);
        float seam = smoothstep(0.004, 0.0, abs(fract(vModel.z * 7.0 + 0.5) - 0.5) / 7.0) * step(0.5, abs(nModel.y) + abs(nModel.z));
        albedo = vCol * (0.70 + 0.55 * weave) * (1.0 - 0.5 * seam);
        rough = 0.92;
    } else if (vPart > 7.5 && vPart < 8.5) {
        // The floor: tread plate, worn where the pilot walks.
        vec2 q = vModel.xz * 38.0;
        vec2 cell = floor(q), f = fract(q) - 0.5;
        float turned = mod(cell.x + cell.y, 2.0);
        vec2 g = turned > 0.5 ? f.yx : f;
        float stud = smoothstep(0.42, 0.30, abs(g.x) * 2.4 + abs(g.y) * 0.55 + 0.18);
        float worn = vnoise(vModel.xz * 5.0) * smoothstep(0.75, 0.1, abs(vModel.x));
        albedo = 0.36 * vCol * (0.75 + 0.35 * stud + 0.3 * worn) * (0.85 + 0.3 * vnoise(vModel.xz * 21.0));
        bump = vec3(g.x, 0.0, g.y) * stud * -0.9;
        metal = 0.55 + 0.3 * worn;
        rough = 0.50 - 0.15 * worn;
    } else if (vPart > 3.5 && vPart < 4.5) {
        // A field of keys, each with a lit legend: most blue-white, some amber, a few green or red.
        vec2 g = vUv / 0.021;
        vec2 id = floor(g), f = fract(g);
        float fine = clamp(1.3 - 1.6 * (fwidth(g.x) + fwidth(g.y)), 0.0, 1.0);      // 0 where the keys are too small to tell apart
        float cap = smoothstep(0.07, 0.15, min(min(f.x, 1.0 - f.x), min(f.y, 1.0 - f.y)));
        float h1 = hash21(id + floor(vModel.xy * 3.0)), h2 = hash21(id + 7.3);
        albedo = mix(vec3(0.012), vec3(0.050, 0.052, 0.058), mix(0.75, cap, fine));
        float legend = cap * step(abs(f.y - 0.5), 0.09) * step(abs(f.x - 0.5), 0.14 + 0.18 * h2);
        vec3 tint = h1 < 0.62 ? vec3(0.50, 0.82, 1.0) : (h1 < 0.84 ? vec3(1.0, 0.70, 0.22) : (h1 < 0.93 ? vec3(0.25, 1.0, 0.40) : vec3(1.0, 0.18, 0.10)));
        float on = step(0.42, h2) * (h1 > 0.93 ? 0.35 + 0.65 * step(0.5, fract(uTime * 0.6 + h2 * 5.0)) : 1.0);
        glow = tint * on * uKeysGain * mix(0.10, legend, fine);
        rough = 0.45;
    } else if (vPart > 2.5 && vPart < 3.5) {
        // A screen: its picture behind glass, the dots of the panel just showing from close.
        vec3 picture = texture(uInstruments, vUv).rgb;
        vec2 dots = vUv * vec2(512.0, 256.0);
        float mesh = 0.88 + 0.12 * clamp(sin(dots.x * 6.2832) * sin(dots.y * 6.2832) + 0.7, 0.0, 1.0) * clamp(1.5 - 2.0 * fwidth(dots.x), 0.0, 1.0);
        glow = picture * mesh * uScreenGain;
        albedo = vec3(0.012);
        rough = 0.16;
    } else if (vPart > 6.5 && vPart < 7.5) {
        glow = vCol * (vCol.g > 0.95 && vCol.r < 0.5 ? vec3(0.5) : uCabin * 38.0);
        albedo = vec3(0.2);
    }
    vec3 n = normalize(uShip * (nModel + (bump - nModel * dot(bump, nModel)) * 0.9));
    // The sun through the panes, the light of the sky through them, what the sunlit parts throw back,
    // the lamps under the roof, and the glow of the screens.
    float sun = dot(uSunColor, vec3(1.0)) > 1e-4 ? sunThrough(vModel) * mix(1.0, vTowers, uTowersShare) * smoothstep(0.35, 0.8, vOpen) : 0.0;
    vec3 col = pbrLight(albedo, metal, rough, n, view, uSunDir, uSunColor * (0.88 * sun));
    col += pbrAmbient(albedo, metal, rough, n, view, ao, uSkyUp, uSkyAbove, uSkyBelow) * 0.7;
    col += albedo * ao * (uBounce + uCabin * (0.45 + 0.55 * max(nModel.y * -0.6 + 0.4, 0.0)));
    for (int i = 0; i < 3; ++i) {
        vec3 l = uGlowAt[i] - vModel;
        float d2 = dot(l, l);
        col += albedo * (1.0 - 0.6 * metal) * uGlowColor[i] * (0.25 + 0.75 * max(dot(nModel, l) * inversesqrt(d2), 0.0)) / (0.05 + d2);
    }
    oCol = vec4(toDisplay(col + glow), 1.0);
})";

const char* kFsGlass = R"(
uniform float uOutside;        // 0 with the night outside .. 1 with a bright sky: reflections show less
uniform vec3 uRoomGlow;        // what the room sends to the glass
void main() {
    vec3 n = normalize(vModelN);                    // into the room
    vec3 ray = normalize(vModel - uEye);            // from the eye to the glass
    float facing = max(dot(-ray, n), 0.0);
    float fresnel = 0.035 + 0.965 * pow(1.0 - facing, 5.0);
    // Grime: smudges, specks and scratches, streaks, and what gathers along the frame.
    vec3 dirt = texture(uDirt, vCol.xy * 0.55).rgb;
    float edge = min(min(vUv.x, 1.0 - vUv.x), min(vUv.y, 1.0 - vUv.y));
    float rim = (1.0 - smoothstep(0.0, 0.07, edge)) * (0.4 + 0.6 * dirt.r + 0.4 * dirt.b);
    float grime = 0.40 * dirt.r + 0.12 * dirt.b + 0.55 * rim;
    float scratches = dirt.g;
    // Seen against the sun, the grime lights up round it and the scratches glint.
    float sunShare = mix(1.0, vTowers, uTowersShare);
    float toSun = max(dot(ray, uSunModel), 0.0);
    float through = step(0.0, dot(-n, uSunModel));              // the sun is on the far side of this pane
    float halo = through * (0.012 * pow(toSun, 10.0) + 0.20 * pow(toSun, 90.0));
    vec3 light = uSunColor * sunShare * (halo * (0.10 + grime - 0.35 * rim + 0.4 * scratches) + through * max(dot(-n, uSunModel), 0.0) * 0.012 * (grime + 0.5 * scratches));
    // The sky lights the grime too, faintly.
    light += (uSkyAbove + uSkyBelow) * 0.05 * grime;
    // The room mirrored in the glass: its lamps and screens, more where the eye glances along the pane.
    vec3 mirrored = reflect(ray, n);
    float low = smoothstep(0.5, -0.7, mirrored.y);
    light += uRoomGlow * (0.4 + 0.6 * low) * fresnel * (1.0 + 2.0 * grime) * mix(1.0, 0.25, uOutside);
    float veil = clamp(0.035 + 0.16 * grime + 0.10 * scratches + 0.55 * (fresnel - 0.035), 0.0, 0.85);
    oCol = vec4(toDisplay(light) * (1.0 - 0.5 * uOutside * (1.0 - through * toSun)), veil);
})";

}  // namespace

CockpitRenderer::CockpitRenderer() {
    program_ = makeProgram("cockpit", kVs, (std::string(kFsHead) + kPbrGlsl + kFsSolid).c_str());
    glassProgram_ = makeProgram("cockpit glass", kVs, (std::string(kFsHead) + kFsGlass).c_str());
    towersProgram_ = makeProgram("cockpit towers", kTowersVs, (std::string(kTowersFsHead) + kSunShadowGlsl + kCityShadowGlsl + kTowersFs).c_str());
    glGenTextures(1, &towersTex_);
    glBindTexture(GL_TEXTURE_2D, towersTex_);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_R8, 1, 1);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glGenFramebuffers(1, &towersFbo_);
    glBindFramebuffer(GL_FRAMEBUFFER, towersFbo_);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, towersTex_, 0);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);

    size_t glassStart = 0;
    const std::vector<CockpitVertex> verts = buildCockpit(glassStart);
    solidCount_ = GLsizei(glassStart);
    glassCount_ = GLsizei(verts.size() - glassStart);
    glGenVertexArrays(1, &vao_);
    glGenBuffers(1, &vbo_);
    glBindVertexArray(vao_);
    glBindBuffer(GL_ARRAY_BUFFER, vbo_);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(verts.size() * sizeof(CockpitVertex)), verts.data(), GL_STATIC_DRAW);
    const struct {
        GLint size;
        size_t offset;
    } attributes[] = {{3, offsetof(CockpitVertex, px)}, {3, offsetof(CockpitVertex, nx)}, {3, offsetof(CockpitVertex, r)},
                      {1, offsetof(CockpitVertex, part)}, {2, offsetof(CockpitVertex, u)},  {1, offsetof(CockpitVertex, open)}};
    for (GLuint i = 0; i < 6; ++i) {
        glEnableVertexAttribArray(i);
        glVertexAttribPointer(i, attributes[i].size, GL_FLOAT, GL_FALSE, sizeof(CockpitVertex), reinterpret_cast<void*>(attributes[i].offset));
    }
    glBindVertexArray(0);

    // The screens' texture, with mipmaps so that it stays clean when seen small.
    glGenTextures(1, &instrumentTex_);
    glBindTexture(GL_TEXTURE_2D, instrumentTex_);
    int levels = 1;
    while ((kAtlasW >> levels) > 0 && (kAtlasH >> levels) > 0) ++levels;
    glTexStorage2D(GL_TEXTURE_2D, levels, GL_RGBA8, kAtlasW, kAtlasH);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glGenFramebuffers(1, &instrumentFbo_);
    glBindFramebuffer(GL_FRAMEBUFFER, instrumentFbo_);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, instrumentTex_, 0);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glGenerateMipmap(GL_TEXTURE_2D);

    const int dirtSize = 512;
    const std::vector<uint8_t> dirt = dirtPixels(dirtSize);
    glGenTextures(1, &dirtTex_);
    glBindTexture(GL_TEXTURE_2D, dirtTex_);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, dirtSize, dirtSize, 0, GL_RGBA, GL_UNSIGNED_BYTE, dirt.data());
    glGenerateMipmap(GL_TEXTURE_2D);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    glBindTexture(GL_TEXTURE_2D, 0);
}

CockpitRenderer::~CockpitRenderer() {
    glDeleteFramebuffers(1, &instrumentFbo_);
    glDeleteFramebuffers(1, &towersFbo_);
    glDeleteTextures(1, &towersTex_);
    glDeleteProgram(towersProgram_);
    glDeleteTextures(1, &instrumentTex_);
    glDeleteTextures(1, &dirtTex_);
    glDeleteBuffers(1, &vbo_);
    glDeleteVertexArrays(1, &vao_);
    glDeleteProgram(program_);
    glDeleteProgram(glassProgram_);
}

void CockpitRenderer::drawInstruments(TextRenderer& t, const CockpitInstruments& d) {
    // The screens are a texture of their own: their text has one size whatever the window's (the HUD
    // sets the renderer's scale from the window), and the HUD sets it again for its own frame.
    const float hudScale = t.scale();
    t.setScale(kScreenTextScale);
    const Rgba cyan{0.45f, 0.92f, 1.0f, 1.0f}, faint{0.45f, 0.92f, 1.0f, 0.45f}, label{0.62f, 0.90f, 1.0f, 0.85f}, amber{1.0f, 0.80f, 0.35f, 1.0f},
        track{0.30f, 0.50f, 0.60f, 0.40f}, green{0.35f, 1.0f, 0.50f, 1.0f}, red{1.0f, 0.30f, 0.22f, 1.0f};
    const float cw = float(t.charWidth()), lh = float(t.lineHeight());
    auto fit = [&](const std::string& s, float width) { return s.size() * cw <= width ? s : s.substr(0, size_t(std::max(1.0f, width / cw - 1.0f))) + "~"; };
    auto frame = [&](const Rect& r) {
        t.rect(r.x, r.y, r.w, r.h, {0.010f, 0.035f, 0.055f, 1.0f});
        t.rect(r.x, r.y, r.w, 1, faint);
        t.rect(r.x, r.y + r.h - 1, r.w, 1, faint);
        t.rect(r.x, r.y, 1, r.h, faint);
        t.rect(r.x + r.w - 1, r.y, 1, r.h, faint);
    };
    // A bar from left to right with marks along it.
    auto bar = [&](float x, float y, float w, double fraction, Rgba color, const std::vector<std::pair<double, const char*>>& marks) {
        t.rect(x, y, w, 7, track);
        t.rect(x, y, w * float(saturate(fraction)), 7, color);
        t.rect(x + w * float(saturate(fraction)) - 1, y - 3, 3, 13, color);
        for (const auto& [at, name] : marks) {
            const float mx = x + w * float(at);
            t.rect(mx, y + 8, 1, 5, faint);
            const float tw = float(t.textWidth(name));
            t.text(std::clamp(mx - tw / 2, x - 4, x + w + 4 - tw), y + 14, name, label);
        }
    };
    glBindFramebuffer(GL_FRAMEBUFFER, instrumentFbo_);
    glViewport(0, 0, kAtlasW, kAtlasH);
    glDisable(GL_SCISSOR_TEST);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);

    // Left: the speed, the throttle and the push of the engines.
    {
        const Rect& r = kSpeedRect;
        frame(r);
        const Rgba color = d.speedAlert ? amber : cyan;
        t.text(r.x + 8, r.y + 4, "SPEED", label);
        t.text(r.x + r.w - 8 - float(t.textWidth(d.speedText)), r.y + 4, d.speedText, color);
        bar(r.x + 12, r.y + 26, r.w - 24, d.speedFraction, color, {{0.0, "m/s"}, {0.354, "km/s"}, {0.708, "1000"}, {1.0, "c"}});
        const std::string throttle = "THR x" + std::to_string(d.throttle).substr(0, d.throttle >= 10.0 ? 5 : 4);
        t.text(r.x + 8, r.y + 60, throttle, label);
        t.rect(r.x + 100, r.y + 66, r.w - 112, 6, track);
        t.rect(r.x + 100, r.y + 66, (r.w - 112) * float(saturate(std::log(d.throttle / 0.02) / std::log(2500.0))), 6, cyan);
        t.text(r.x + 8, r.y + 60 + lh, "PWR", label);
        t.rect(r.x + 100, r.y + 66 + lh, r.w - 112, 6, track);
        t.rect(r.x + 100, r.y + 66 + lh, (r.w - 112) * float(saturate(d.thrust)), 6, amber);
    }
    // Right: the distance to what is near, the target and the hyperdrive.
    {
        const Rect& r = kNavRect;
        frame(r);
        const Rgba color = d.rangeAlert ? amber : cyan;
        t.text(r.x + 8, r.y + 4, d.rangeTitle, label);
        t.text(r.x + r.w - 8 - float(t.textWidth(d.rangeText)), r.y + 4, d.rangeText, color);
        const float barY = r.y + lh + 8, rows = barY + 14 + lh + 2;     // under the bar's marks
        bar(r.x + 12, barY, r.w - 24, d.rangeFraction, color, {{0.0, "1m"}, {0.188, "km"}, {0.375, "1000"}, {0.699, "AU"}, {1.0, "ly"}});
        t.text(r.x + 8, rows, fit(d.targetText, r.w - 16), d.hasTarget ? amber : faint);
        t.text(r.x + 8, rows + lh, fit(d.driveText, r.w - 16), d.driveBusy ? amber : cyan);
        t.text(r.x + 8, rows + 2 * lh, fit(d.driveHint, r.w - 16), label);
        t.rect(r.x + 8, r.y + r.h - 5, r.w - 16, 2, track);
        if (d.driveProgress >= 0) t.rect(r.x + 8, r.y + r.h - 5, (r.w - 16) * float(saturate(d.driveProgress)), 2, amber);
    }
    // Middle: the heading on a tape, the horizon, four lamps.
    const Rect& r = kAttitudeRect;
    const float ballX = r.x + 96, ballW = 108, cx = ballX + ballW / 2, cy = r.y + r.h / 2;
    {
        frame(r);
        const double degrees = std::fmod(d.heading * 180.0 / kPi + 720.0, 360.0);
        char text[16];
        std::snprintf(text, sizeof text, "HDG %03d", int(degrees + 0.5) % 360);
        t.text(r.x + 14, r.y + 8, text, cyan);
        const float tapeX = r.x + 48, tapeY = r.y + 40;
        t.rect(r.x + 8, tapeY + 12, 80, 1, faint);
        t.shape(tapeX - 5, tapeY - 6, tapeX + 5, tapeY - 6, tapeX, tapeY, tapeX, tapeY, amber);
        for (int mark = 0; mark < 360; mark += 10) {
            const double away = std::remainder(double(mark) - degrees, 360.0);
            if (std::fabs(away) > 36.0) continue;
            const float x = tapeX + float(away);
            t.rect(x, tapeY + (mark % 30 == 0 ? 2.0f : 7.0f), 1, mark % 30 == 0 ? 10.0f : 5.0f, label);
            if (mark % 90 == 0 && std::fabs(away) < 30.0) t.text(x - cw / 2, tapeY + 15, std::string(1, "NESW"[mark / 90]), cyan);
        }
        const struct {
            const char* name;
            bool on;
            Rgba color;
        } lamps[4] = {{"GEAR", d.gearDown, green}, {"LAND", d.landed, green}, {"HYPR", d.driveBusy, amber}, {"WARN", d.warning, red}};
        for (int i = 0; i < 4; ++i) {
            const float x = r.x + 212 + float(i % 2) * 43, y = r.y + 9 + float(i / 2) * 33, w = 40, h = 28;
            const Rgba c = lamps[i].color;
            t.rect(x, y, w, h, lamps[i].on ? c : Rgba{c.r, c.g, c.b, 0.06f});
            t.text(x + (w - float(t.textWidth(lamps[i].name))) / 2, y + (h - lh) / 2, lamps[i].name, lamps[i].on ? Rgba{0.0f, 0.02f, 0.03f, 1.0f} : Rgba{c.r, c.g, c.b, 0.40f});
        }
    }
    t.flush(kAtlasW, kAtlasH);
    // The horizon, cut to its window: the sky and the ground turn and slide behind a fixed pair of wings.
    {
        glEnable(GL_SCISSOR_TEST);
        glScissor(int(ballX), kAtlasH - int(r.y + r.h - 2), int(ballW), int(r.h - 4));
        const float perRadian = 115.0f;
        const float upX = float(std::sin(d.roll)), upY = float(-std::cos(d.roll)), alongX = -upY, alongY = upX;
        const float hx = cx - upX * float(d.pitch) * perRadian, hy = cy - upY * float(d.pitch) * perRadian, reach = 400.0f;
        t.shape(hx - alongX * reach, hy - alongY * reach, hx + alongX * reach, hy + alongY * reach, hx + alongX * reach + upX * reach, hy + alongY * reach + upY * reach,
                hx - alongX * reach + upX * reach, hy - alongY * reach + upY * reach, d.ground ? Rgba{0.08f, 0.30f, 0.52f, 1.0f} : Rgba{0.03f, 0.13f, 0.24f, 1.0f});
        t.shape(hx - alongX * reach, hy - alongY * reach, hx + alongX * reach, hy + alongY * reach, hx + alongX * reach - upX * reach, hy + alongY * reach - upY * reach,
                hx - alongX * reach - upX * reach, hy - alongY * reach - upY * reach, d.ground ? Rgba{0.30f, 0.19f, 0.09f, 1.0f} : Rgba{0.02f, 0.06f, 0.11f, 1.0f});
        t.line(hx - alongX * reach, hy - alongY * reach, hx + alongX * reach, hy + alongY * reach, 1.5f, {0.9f, 0.95f, 1.0f, 1.0f});
        for (int mark = -80; mark <= 80; mark += 10) {
            if (mark == 0) continue;
            const float offset = float(mark * kPi / 180.0) * perRadian, half = mark % 20 == 0 ? 16.0f : 8.0f;
            const float mx = hx + upX * offset, my = hy + upY * offset;
            t.line(mx - alongX * half, my - alongY * half, mx + alongX * half, my + alongY * half, 1.0f, {0.9f, 0.95f, 1.0f, 0.7f});
        }
        t.flush(kAtlasW, kAtlasH);
        glDisable(GL_SCISSOR_TEST);
        t.line(cx - 34, cy, cx - 12, cy, 2.0f, amber);
        t.line(cx + 12, cy, cx + 34, cy, 2.0f, amber);
        t.rect(cx - 2, cy - 2, 4, 4, amber);
        t.rect(ballX, r.y + 2, 1, r.h - 4, faint);
        t.rect(ballX + ballW, r.y + 2, 1, r.h - 4, faint);
        t.flush(kAtlasW, kAtlasH);
    }
    t.setScale(hudScale);
    glBindTexture(GL_TEXTURE_2D, instrumentTex_);
    glGenerateMipmap(GL_TEXTURE_2D);
    glBindTexture(GL_TEXTURE_2D, 0);
}

void CockpitRenderer::draw(const CockpitView& view) {
    const ShipView& ship = view.ship;
    const Basis& b = ship.ship;
    // In hyperspace the light is the tunnel's: it comes from the bright end ahead. It takes a moment
    // to take over from the star's and to give way to it again.
    const double dt = lastTime_ < 0 ? 0.0 : clampd(ship.time - lastTime_, 0.0, 0.1);
    lastTime_ = ship.time;
    hyper_ += ((ship.hyperspace ? 1.0 : 0.0) - hyper_) * std::min(1.0, 2.5 * dt);
    const double flicker = 0.85 + 0.15 * std::sin(ship.time * 23.0) * std::sin(ship.time * 7.1);
    auto toModel = [&](const dvec3& v) { return dvec3(dot(v, b.right), dot(v, b.up), -dot(v, b.fwd)); };
    auto toWorld = [&](const dvec3& v) { return b.right * v.x + b.up * v.y - b.fwd * v.z; };
    const dvec3 sunModel = normalize(toModel(ship.sunDir) * (1.0 - hyper_) + dvec3(0.0, 0.08, -1.0) * hyper_);
    const dvec3 sunWorld = toWorld(sunModel);
    const float tunnel[3] = {0.50f, 0.72f, 1.0f};
    float sunColor[3], skyAbove[3], skyBelow[3], bounce[3], cabin[3], roomGlow[3];
    // How much of the sun finds its way in: all of it from ahead or above, little from behind.
    const double sunIn = saturate(0.55 + 0.75 * dot(sunModel, normalize(dvec3(0, 0.55, -0.8))));
    double sunLuma = 0, skyLuma = 0;
    for (int i = 0; i < 3; ++i) {
        sunColor[i] = float(lerp(ship.sunColor[i] * view.sunVisible, tunnel[i] * 0.9 * flicker, hyper_));
        skyAbove[i] = float(lerp(ship.skyAbove[i], tunnel[i] * 0.16 * flicker, hyper_));
        skyBelow[i] = float(lerp(ship.skyBelow[i], tunnel[i] * 0.10 * flicker, hyper_));
        bounce[i] = float(0.055 * sunColor[i] * sunIn);
        sunLuma += sunColor[i] / 3.0;
        skyLuma += (skyAbove[i] + skyBelow[i]) / 6.0;
    }
    // The lamps under the roof are turned down by day; the screens and the keys keep their brightness.
    const double bright = saturate(2.2 * skyLuma + 0.25 * sunLuma * sunIn);
    const float lampTint[3] = {1.0f, 0.88f, 0.70f};
    for (int i = 0; i < 3; ++i) {
        cabin[i] = float((0.022 - 0.008 * bright) * lampTint[i]);
        roomGlow[i] = float(0.25 * cabin[i] + 0.35 * bounce[i] + (i == 0 ? 0.010 : i == 1 ? 0.022 : 0.028));
    }

    auto toWorldKm = [&](const dvec3& metres) { return toWorld(metres - view.headM) / 1000.0; };
    const float siteAxes[9] = {float(ship.siteEast.x), float(ship.siteEast.y), float(ship.siteEast.z), float(ship.siteUp.x),    float(ship.siteUp.y),
                               float(ship.siteUp.z),   float(ship.siteNorth.x), float(ship.siteNorth.y), float(ship.siteNorth.z)};
    // The city's shadow, read once above the roof.
    glBindFramebuffer(GL_FRAMEBUFFER, towersFbo_);
    glViewport(0, 0, 1, 1);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glUseProgram(towersProgram_);
    setVec3(towersProgram_, "uShadowAt", toWorldKm(dvec3(0.0, 1.3, -0.4)));
    glUniformMatrix3fv(glGetUniformLocation(towersProgram_, "uSiteAxes"), 1, GL_FALSE, siteAxes);
    setVec3(towersProgram_, "uSiteOrigin", ship.siteOriginKm);
    bindSunShadows(towersProgram_, ship.siteOriginKm, ship.siteEast, ship.siteUp, ship.siteNorth);
    setVec3(towersProgram_, "uSunSite", ship.cityHeightTex ? dvec3(dot(ship.sunDir, ship.siteEast), dot(ship.sunDir, ship.siteUp), dot(ship.sunDir, ship.siteNorth)) : dvec3(0, 1, 0));
    setFloat(towersProgram_, "uCityMap", ship.cityHeightTex ? 1.0 : 0.0);
    glActiveTexture(GL_TEXTURE5);
    glBindTexture(GL_TEXTURE_2D, ship.cityHeightTex);
    setInt(towersProgram_, "uCityHeight", 5);
    glBindVertexArray(vao_);
    glDrawArrays(GL_POINTS, 0, 1);

    glBindFramebuffer(GL_FRAMEBUFFER, view.pictureFbo);
    glViewport(0, 0, view.width, view.height);
    // What is already in the picture is outside: the cockpit is drawn over it with a depth buffer of
    // its own, from a few centimetres in front of the eyes.
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_GREATER);
    glDepthMask(GL_TRUE);
    glClear(GL_DEPTH_BUFFER_BIT);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);

    const Mat4 viewProj = viewProjection(view.camera, view.fovY, view.aspect, 0.00004);
    const float axes[9] = {float(b.right.x), float(b.right.y), float(b.right.z), float(b.up.x), float(b.up.y), float(b.up.z), float(-b.fwd.x), float(-b.fwd.y), float(-b.fwd.z)};
    static const std::vector<float> panes = paneUniforms();
    static const DashLine dash = dashLine();
    const GroundTextures& built = builtTextures();
    for (GLuint program : {program_, glassProgram_}) {
        glUseProgram(program);
        setMat4(program, "uViewProj", viewProj);
        glUniformMatrix3fv(glGetUniformLocation(program, "uShip"), 1, GL_FALSE, axes);
        setVec3(program, "uEye", view.headM);
        setVec3(program, "uLever", dvec3(kLeverX, kLeverY, kLeverZ));
        setVec3(program, "uStickAt", dvec3(kStickX, kStickY, kStickZ));
        setFloat(program, "uThrottle", lerp(-0.38, 0.38, saturate(ship.hyperspace ? 1.0 : ship.thrust)));
        glUniform2f(glGetUniformLocation(program, "uStick"), float(0.22 * clampd(view.stickRoll, -1.0, 1.0)), float(0.18 * clampd(view.stickPitch, -1.0, 1.0)));
        setVec3(program, "uSunDir", sunWorld);
        setVec3(program, "uSunModel", sunModel);
        glUniform3fv(glGetUniformLocation(program, "uSunColor"), 1, sunColor);
        setVec3(program, "uSkyUp", ship.skyUp);
        glUniform3fv(glGetUniformLocation(program, "uSkyAbove"), 1, skyAbove);
        glUniform3fv(glGetUniformLocation(program, "uSkyBelow"), 1, skyBelow);
        glUniform3fv(glGetUniformLocation(program, "uBounce"), 1, bounce);
        glUniform3fv(glGetUniformLocation(program, "uCabin"), 1, cabin);
        glUniform3fv(glGetUniformLocation(program, "uRoomGlow"), 1, roomGlow);
        setFloat(program, "uOutside", saturate(2.5 * skyLuma));
        setFloat(program, "uTime", std::fmod(ship.time, 3600.0));
        setFloat(program, "uTowersShare", 1.0 - hyper_);
        setFloat(program, "uScreenGain", 1.25);
        setFloat(program, "uKeysGain", 0.45);
        glUniform4fv(glGetUniformLocation(program, "uPane"), kPaneCount * 5, panes.data());
        for (int i = 0; i < 3; ++i) {
            const std::array<dvec3, 4> c = screenCorners(dash, kScreens[i], 0.03);
            const std::string index = "[" + std::to_string(i) + "]";
            setVec3(program, ("uGlowAt" + index).c_str(), (c[0] + c[1] + c[2] + c[3]) * 0.25);
            glUniform3f(glGetUniformLocation(program, ("uGlowColor" + index).c_str()), 0.0036f, 0.0085f, 0.0100f);
        }
        glActiveTexture(GL_TEXTURE4);
        glBindTexture(GL_TEXTURE_2D, towersTex_);
        setInt(program, "uTowers", 4);
        glActiveTexture(GL_TEXTURE3);
        glBindTexture(GL_TEXTURE_2D, dirtTex_);
        setInt(program, "uDirt", 3);
        glActiveTexture(GL_TEXTURE2);
        glBindTexture(GL_TEXTURE_2D, instrumentTex_);
        setInt(program, "uInstruments", 2);
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D_ARRAY, built.normal);
        setInt(program, "uNormalMap", 1);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D_ARRAY, built.albedo);
        setInt(program, "uAlbedo", 0);
    }
    glBindVertexArray(vao_);
    glUseProgram(program_);
    glDrawArrays(GL_TRIANGLES, 0, solidCount_);
    // The glass: it adds its own light and takes a little of what is behind it.
    glUseProgram(glassProgram_);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glDepthMask(GL_FALSE);
    glDrawArrays(GL_TRIANGLES, solidCount_, glassCount_);
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
    glBindVertexArray(0);
    glDisable(GL_DEPTH_TEST);
}

}  // namespace wx
