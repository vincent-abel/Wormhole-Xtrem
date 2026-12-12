#include "render/cockpit_mesh.h"

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "core/hash.h"
#include "render/ship_mesh.h"

namespace wx::cockpit {

std::vector<Pane> canopyPanes() {
    using canopy::footA, canopy::headA, canopy::footB, canopy::headB, canopy::footC, canopy::headC;
    const dvec3 roofFront = headA(0), roofBack = headB(0);
    return {{footA(-1), footA(1), headA(1), headA(-1)},
            {footA(1), footB(1), headB(1), headA(1)},
            {footA(-1), footB(-1), headB(-1), headA(-1)},
            {footB(1), footC(1), headC(1), headB(1)},
            {footB(-1), footC(-1), headC(-1), headB(-1)},
            {headA(-1), roofFront, roofBack, headB(-1)},
            {roofFront, headA(1), headB(1), roofBack}};
}

namespace {

using canopy::footA, canopy::headA, canopy::footB, canopy::headB, canopy::footC, canopy::headC;

struct Color {
    float r, g, b;
};
// The livery inside: white satin paint on the frame, graphite on what the hands touch, brushed metal
// for the trims, the ship's orange for a few accents.
constexpr Color kWhite{0.80f, 0.81f, 0.83f}, kLightGrey{0.46f, 0.47f, 0.50f}, kGraphite{0.050f, 0.053f, 0.060f}, kPanel{0.064f, 0.067f, 0.075f},
    kDeepPanel{0.028f, 0.030f, 0.034f}, kPadding{0.044f, 0.046f, 0.052f}, kSeatLeather{0.040f, 0.042f, 0.047f}, kKeyCap{0.050f, 0.052f, 0.058f},
    kSteel{0.62f, 0.63f, 0.65f}, kDarkSteel{0.20f, 0.21f, 0.23f}, kAnodised{0.11f, 0.115f, 0.125f}, kOrange{0.74f, 0.17f, 0.02f},
    kRubber{0.030f, 0.031f, 0.034f}, kFloorMat{0.050f, 0.052f, 0.056f}, kAccentLight{0.45f, 0.82f, 1.0f}, kLampWarm{1.0f, 0.88f, 0.70f},
    kLampGreen{0.10f, 1.0f, 0.30f}, kRedPaint{0.45f, 0.03f, 0.02f}, kBlack{0.0f, 0.0f, 0.0f}, kPlacard{0.030f, 0.032f, 0.036f};

struct Frame {
    dvec3 o{0, 0, 0}, ax{1, 0, 0}, ay{0, 1, 0}, az{0, 0, 1};
    dvec3 at(double x, double y, double z) const { return o + ax * x + ay * y + az * z; }
    // The same frame moved to a point of its own.
    Frame moved(double x, double y, double z) const {
        Frame f = *this;
        f.o = at(x, y, z);
        return f;
    }
};
// A frame at `o` whose z axis looks along `z` and whose y axis is as near `y` as it can be.
Frame frameAt(const dvec3& o, const dvec3& z, const dvec3& y) {
    Frame f;
    f.o = o;
    f.az = normalize(z);
    f.ay = normalize(y - f.az * dot(y, f.az));
    f.ax = cross(f.ay, f.az);
    return f;
}
dvec3 lerp3(const dvec3& a, const dvec3& b, double t) { return a + (b - a) * t; }

// The outline of a rectangle with rounded corners, anticlockwise from the right: each point with the
// way the outline faces there. Every corner has `segments` + 1 points, even when it is sharp, so that
// outlines of one count can be joined.
struct OutlinePoint {
    double x, y, nx, ny;
};
std::vector<OutlinePoint> roundedRect(double hw, double hh, double r, int segments) {
    r = std::clamp(r, 0.0, std::min(hw, hh));
    const double cx[4] = {1, -1, -1, 1}, cy[4] = {1, 1, -1, -1};
    std::vector<OutlinePoint> out;
    for (int c = 0; c < 4; ++c)
        for (int k = 0; k <= segments; ++k) {
            const double a = (c + double(k) / segments) * kPi / 2;
            out.push_back({cx[c] * (hw - r) + r * std::cos(a), cy[c] * (hh - r) + r * std::sin(a), std::cos(a), std::sin(a)});
        }
    return out;
}

// One cross-section of a lofted body: a rounded rectangle centred at (x, y) of the frame, at z.
struct Section {
    double z, x, y, hw, hh, r;
};
using Step = std::array<double, 2>;     // of a profile swept round an outline: {how far outside it, height}

class Builder {
public:
    std::vector<Vertex> verts;
    float open = 1.0f;                     // given to everything added from now on
    std::array<double, 2> uv{-1.0, -1.0};  // and this place in a picture, when a face has none of its own

    // A flat triangle whose normal agrees with `facing`.
    void tri(const dvec3& a, const dvec3& b, const dvec3& c, Color col, float part, const dvec3& facing, const double (*uvs)[2] = nullptr) {
        const dvec3 cr = cross(b - a, c - a);
        const double area = 0.5 * length(cr);
        if (area < 1e-12) return;
        dvec3 n = cr / (2.0 * area);
        if (dot(n, facing) < 0) n = -n;
        const dvec3 corners[3] = {a, b, c};
        for (int i = 0; i < 3; ++i) {
            const dvec3& p = corners[i];
            verts.push_back({float(p.x), float(p.y), float(p.z), float(n.x), float(n.y), float(n.z), col.r, col.g, col.b, part,
                             float(uvs ? uvs[i][0] : uv[0]), float(uvs ? uvs[i][1] : uv[1]), open});
            flat_.push_back(n);
            area_.push_back(area);
        }
    }
    void quad(const dvec3& a, const dvec3& b, const dvec3& c, const dvec3& d, Color col, float part, const dvec3& facing, const double (*uvs)[2] = nullptr) {
        if (uvs) {
            const double first[3][2] = {{uvs[0][0], uvs[0][1]}, {uvs[1][0], uvs[1][1]}, {uvs[2][0], uvs[2][1]}};
            const double second[3][2] = {{uvs[0][0], uvs[0][1]}, {uvs[2][0], uvs[2][1]}, {uvs[3][0], uvs[3][1]}};
            tri(a, b, c, col, part, facing, first);
            tri(a, c, d, col, part, facing, second);
            return;
        }
        tri(a, b, c, col, part, facing);
        tri(a, c, d, col, part, facing);
    }
    // The same with a place in a picture: `a` at (u0, v0), `b` at (u1, v0), `c` at (u1, v1), `d` at (u0, v1).
    void picture(const dvec3& a, const dvec3& b, const dvec3& c, const dvec3& d, Color col, float part, const dvec3& facing, double u0, double v0,
                 double u1, double v1) {
        const double uvs[4][2] = {{u0, v0}, {u1, v0}, {u1, v1}, {u0, v1}};
        quad(a, b, c, d, col, part, facing, uvs);
    }
    // A flat shape given by its corners in order, facing `facing`.
    void fan(const std::vector<dvec3>& corners, Color col, float part, const dvec3& facing) {
        for (size_t i = 1; i + 1 < corners.size(); ++i) tri(corners[0], corners[i], corners[i + 1], col, part, facing);
    }
    // A body through rounded rectangles along the frame's z axis, closed at either end if asked.
    void loft(const Frame& f, const std::vector<Section>& sections, Color col, float part, bool capFirst = true, bool capLast = true, int segments = 4) {
        std::vector<std::vector<dvec3>> rows;
        for (const Section& s : sections) {
            std::vector<dvec3> row;
            for (const OutlinePoint& p : roundedRect(s.hw, s.hh, s.r, segments)) row.push_back(f.at(s.x + p.x, s.y + p.y, s.z));
            rows.push_back(std::move(row));
        }
        for (size_t s = 0; s + 1 < rows.size(); ++s) {
            const Section &s0 = sections[s], &s1 = sections[s + 1];
            const dvec3 axis = f.at(0.5 * (s0.x + s1.x), 0.5 * (s0.y + s1.y), 0.5 * (s0.z + s1.z));
            const size_t n = rows[s].size();
            for (size_t i = 0; i < n; ++i) {
                const dvec3 &a = rows[s][i], &b = rows[s][(i + 1) % n], &c = rows[s + 1][(i + 1) % n], &d = rows[s + 1][i];
                dvec3 out = (a + b + c + d) * 0.25 - axis;
                const dvec3 along = f.az * dot(out, f.az);
                out -= along;
                if (length(out) < 1e-9) out = f.az * (s1.z > s0.z ? 1.0 : -1.0);
                quad(a, b, c, d, col, part, out);
            }
        }
        const double ahead = sections.back().z > sections.front().z ? 1.0 : -1.0;
        if (capFirst) fan(rows.front(), col, part, f.az * -ahead);
        if (capLast) fan(rows.back(), col, part, f.az * ahead);
    }
    // A body swept round one rounded rectangle of the frame's x-y plane: each step of the profile lies
    // `grow` outside it, at a height along z. Walked from outside in, a profile that climbs faces out,
    // one that runs in faces up, one that drops faces in.
    void ring(const Frame& f, double hw, double hh, double r, const std::vector<Step>& profile, Color col, float part, int segments = 4) {
        std::vector<std::vector<OutlinePoint>> outlines;
        for (const Step& s : profile) outlines.push_back(roundedRect(hw + s[0], hh + s[0], std::max(r + s[0], 0.0), segments));
        for (size_t k = 0; k + 1 < profile.size(); ++k) {
            const double dg = profile[k + 1][0] - profile[k][0], dz = profile[k + 1][1] - profile[k][1];
            const double len = std::hypot(dg, dz);
            if (len < 1e-9) continue;
            const double nr = dz / len, nz = -dg / len;
            const size_t n = outlines[k].size();
            for (size_t i = 0; i < n; ++i) {
                const OutlinePoint &p0 = outlines[k][i], &p1 = outlines[k][(i + 1) % n], &q0 = outlines[k + 1][i], &q1 = outlines[k + 1][(i + 1) % n];
                const dvec3 radial = f.ax * (p0.nx + p1.nx) + f.ay * (p0.ny + p1.ny);
                const dvec3 facing = (length(radial) > 1e-9 ? normalize(radial) : dvec3(0, 0, 0)) * nr + f.az * nz;
                quad(f.at(p0.x, p0.y, profile[k][1]), f.at(p1.x, p1.y, profile[k][1]), f.at(q1.x, q1.y, profile[k + 1][1]), f.at(q0.x, q0.y, profile[k + 1][1]), col, part,
                     facing);
            }
        }
    }
    // The flat top of such a body at height z, facing along z; with a cell of the atlas laid on it if given.
    void lid(const Frame& f, double hw, double hh, double r, double z, Color col, float part, const Rect* cell = nullptr, int segments = 4) {
        const std::vector<OutlinePoint> o = roundedRect(hw, hh, r, segments);
        auto place = [&](double x, double y, double* uvOut) {
            uvOut[0] = (cell->x + (0.5 + 0.5 * x / hw) * cell->w) / kAtlasW;
            uvOut[1] = 1.0 - (cell->y + (0.5 - 0.5 * y / hh) * cell->h) / kAtlasH;
        };
        const dvec3 centre = f.at(0, 0, z);
        for (size_t i = 0; i < o.size(); ++i) {
            const OutlinePoint &a = o[i], &b = o[(i + 1) % o.size()];
            if (cell) {
                double uvs[3][2];
                place(0, 0, uvs[0]);
                place(a.x, a.y, uvs[1]);
                place(b.x, b.y, uvs[2]);
                tri(centre, f.at(a.x, a.y, z), f.at(b.x, b.y, z), col, part, f.az, uvs);
            } else {
                tri(centre, f.at(a.x, a.y, z), f.at(b.x, b.y, z), col, part, f.az);
            }
        }
    }
    // A round rod from a to b.
    void rod(const dvec3& a, const dvec3& b, double radius, Color col, float part, bool caps = true, int segments = 3) {
        const Frame f = frameAt(a, b - a, std::fabs(normalize(b - a).y) < 0.9 ? dvec3(0, 1, 0) : dvec3(1, 0, 0));
        loft(f, {{0.0, 0, 0, radius, radius, radius}, {length(b - a), 0, 0, radius, radius, radius}}, col, part, caps, caps, segments);
    }
    // Rounds the shading: every vertex takes the average, weighted by area, of the faces that meet at
    // its position and face within 50 degrees of its own face. Rounded outlines lose their facets,
    // flat faces stay flat, sharp edges stay sharp.
    void smooth() {
        struct Key {
            int x, y, z;
            bool operator==(const Key& o) const { return x == o.x && y == o.y && z == o.z; }
        };
        struct KeyHash {
            size_t operator()(const Key& k) const { return size_t(hashCombine(uint64_t(uint32_t(k.x)), uint64_t(uint32_t(k.y)), uint64_t(uint32_t(k.z)))); }
        };
        std::unordered_map<Key, std::vector<uint32_t>, KeyHash> at;
        auto key = [&](size_t i) { return Key{int(std::lround(verts[i].px * 10000)), int(std::lround(verts[i].py * 10000)), int(std::lround(verts[i].pz * 10000))}; };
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

// ---- Small parts, each built in a frame whose z axis looks out of the panel it sits on.

Section circle(double z, double r) { return {z, 0, 0, r, r, r}; }

// A key: a cap with a softened top edge, its legend (an index in kLegends, or -1 for none) lit in its top.
void key(Builder& m, const Frame& f, double hw, double hh, int legend, Color cap = kKeyCap, double height = 0.0075) {
    const double b = 0.0015, r = std::min(0.0028, 0.5 * std::min(hw, hh));
    m.ring(f, hw, hh, r, {{0.0, 0.0}, {0.0, height - b}, {-0.35 * b, height - 0.25 * b}, {-b, height}}, cap, kKeyPart, 3);
    const Rect cell = legend >= 0 ? legendCell(legend) : Rect{};
    m.lid(f, hw - b, hh - b, std::max(r - b, 0.0), height, cap, kKeyPart, legend >= 0 ? &cell : nullptr, 3);
}
// A raised plate with a softened edge, which the keys and switches stand on. Returns the height of its top.
double plate(Builder& m, const Frame& f, double hw, double hh, Color col = kDeepPanel, double height = 0.004) {
    m.ring(f, hw, hh, 0.006, {{0.0, -0.002}, {0.0, height - 0.0015}, {-0.0015, height}}, col, kCompositePart, 3);
    m.lid(f, hw - 0.0015, hh - 0.0015, 0.0045, height, col, kCompositePart, nullptr, 3);
    return height;
}
// A screw head, flush with a bevel.
void screw(Builder& m, const Frame& f, double r = 0.0022) {
    m.ring(f, r, r, r, {{0.0, -0.0005}, {0.0, 0.0004}, {-0.3 * r, 0.0010}}, kDarkSteel, kBrushedPart, 3);
    m.lid(f, 0.7 * r, 0.7 * r, 0.7 * r, 0.0010, kDarkSteel, kBrushedPart, nullptr, 3);
}
// A printed placard (an index in kPlacards) on a dark plate, `hw` by `hh`.
void placard(Builder& m, const Frame& f, double hw, double hh, int index) {
    m.ring(f, hw, hh, 0.0015, {{0.0, -0.001}, {0.0, 0.0008}}, kPlacard, kCompositePart, 2);
    const Rect cell = placardCell(index);
    m.lid(f, hw, hh, 0.0015, 0.0008, kPlacard, kPrintPart, &cell, 2);
}
// A bank of keys: `columns` by `rows` of them, `w` by `h` metres each at the given pitch, on a plate,
// with their legends in reading order (-1 for a key without one).
void keyBank(Builder& m, const Frame& f, int columns, int rows, double w, double h, double pitchX, double pitchY, const std::vector<int>& legends,
             bool withPlate = true) {
    double top = 0.0;
    if (withPlate) top = plate(m, f, 0.5 * ((columns - 1) * pitchX + w) + 0.007, 0.5 * ((rows - 1) * pitchY + h) + 0.007);
    for (int row = 0; row < rows; ++row)
        for (int col = 0; col < columns; ++col) {
            const size_t i = size_t(row * columns + col);
            key(m, f.moved((col - 0.5 * (columns - 1)) * pitchX, (0.5 * (rows - 1) - row) * pitchY, top), 0.5 * w, 0.5 * h, i < legends.size() ? legends[i] : -1);
        }
}
// A toggle switch: a collar, a nut and a bat lever thrown towards +y or -y of the frame; with a guard
// either side painted in the ship's orange if asked.
void toggle(Builder& m, const Frame& f, bool up, bool guard) {
    m.ring(f, 0.0070, 0.0070, 0.0070, {{0.0, -0.001}, {0.0, 0.0015}, {-0.0012, 0.0025}}, kDarkSteel, kBrushedPart, 4);
    m.lid(f, 0.0058, 0.0058, 0.0058, 0.0025, kDarkSteel, kBrushedPart, nullptr, 4);
    m.loft(f, {circle(0.0025, 0.0045), circle(0.0060, 0.0045)}, kSteel, kBrushedPart, false, true, 1);
    const Frame lever = frameAt(f.at(0, 0, 0.0055), f.az + f.ay * (up ? 0.42 : -0.42), f.ay);
    m.loft(lever, {circle(0.0, 0.0022), circle(0.015, 0.0016), circle(0.0165, 0.0026), circle(0.0205, 0.0026), circle(0.0222, 0.0010)}, kSteel, kBrushedPart, true,
           true, 3);
    if (guard)
        for (double s : {-1.0, 1.0})
            m.loft(f.moved(s * 0.0105, 0, 0), {{-0.001, 0, 0, 0.0016, 0.0075, 0.0015}, {0.019, 0, 0.001, 0.0016, 0.0060, 0.0015}, {0.022, 0, 0.001, 0.0010, 0.0045, 0.0009}},
                   kOrange, kPaintPart, false, true, 2);
}
// A row of toggle switches along the frame's x axis.
void toggles(Builder& m, const Frame& f, int count, double pitch, int guarded) {
    for (int i = 0; i < count; ++i) toggle(m, f.moved((i - 0.5 * (count - 1)) * pitch, 0, 0), (i * 7 + 3) % 5 < 3, i < guarded);
}
// A rotary knob: a brushed skirt, a fluted body, a pointer lit on its top.
void knob(Builder& m, const Frame& f, double radius, double height, double turn) {
    m.ring(f, radius + 0.004, radius + 0.004, radius + 0.004, {{0.0, -0.001}, {0.0, 0.0015}, {-0.0025, 0.0028}}, kSteel, kBrushedPart, 5);
    m.ring(f, radius, radius, radius, {{0.0, 0.0028}, {0.0, height - 0.0025}, {-0.0012, height - 0.0005}, {-0.0025, height}}, kAnodised, kBrushedPart, 7);
    m.lid(f, radius - 0.0025, radius - 0.0025, radius - 0.0025, height, kAnodised, kBrushedPart, nullptr, 7);
    const Frame p = f.moved(0, 0, height);
    const dvec3 a = p.at(0.0, 0.0, 0.0), b = p.at(std::sin(turn) * (radius - 0.004), std::cos(turn) * (radius - 0.004), 0.0);
    const dvec3 side = normalize(cross(f.az, b - a)) * 0.0009, lift = f.az * 0.0004;
    const std::array<double, 2> before = m.uv;
    m.uv = {kStatusLamp, 0.0};
    m.quad(a - side + lift, b - side + lift, b + side + lift, a + side + lift, {0.55f, 0.85f, 1.0f}, kLampPart, f.az);
    m.uv = before;
}
// A grille: a dark recess with slats across it.
void vent(Builder& m, const Frame& f, double hw, double hh, int slats) {
    m.ring(f, hw, hh, 0.004, {{0.004, -0.001}, {0.004, 0.002}, {0.0025, 0.0035}, {0.0, 0.0035}, {0.0, -0.012}}, kGraphite, kCompositePart, 3);
    const float was = m.open;
    m.open = 0.25f;
    m.lid(f, hw, hh, 0.004, -0.012, kDeepPanel, kCompositePart, nullptr, 3);
    for (int i = 0; i < slats; ++i) {
        const double y = -hh + (i + 0.5) * 2.0 * hh / slats;
        m.loft(frameAt(f.at(0, y, -0.004), f.ax, f.az), {{-hw, 0, 0, 0.0012, 0.0045, 0.001}, {hw, 0, 0, 0.0012, 0.0045, 0.001}}, kGraphite, kCompositePart, false, false, 1);
    }
    m.open = was;
}
// A slim strip of accent light from a to b, `width` across, facing `facing`.
void accentStrip(Builder& m, const dvec3& a, const dvec3& b, const dvec3& facing, double width) {
    const std::array<double, 2> before = m.uv;
    m.uv = {kAccentLamp, 0.0};
    const Frame f = frameAt(a, b - a, facing);
    m.loft(f, {{0.0, 0, 0, 0.5 * width, 0.0015, 0.0012}, {length(b - a), 0, 0, 0.5 * width, 0.0015, 0.0012}}, kAccentLight, kLampPart, true, true, 2);
    m.uv = before;
}

// ---- The dashboard

// The dashboard follows this line round the pilot: {x, z, height} of the top of its padded roll, left
// to right. Low in the middle, where the eyes look over it at the nose, it steps up at the shoulders
// to carry the side displays turned towards the pilot, and its wings sweep back along the sills.
constexpr int kLipPoints = 8;
constexpr double kLip[kLipPoints][3] = {{-0.98, -0.30, -0.150}, {-0.66, -0.66, -0.150}, {-0.40, -0.85, -0.150}, {-0.34, -0.87, -0.240},
                                        {0.34, -0.87, -0.240},  {0.40, -0.85, -0.150},  {0.66, -0.66, -0.150},  {0.98, -0.30, -0.150}};
// The stretches of that line: the wings, the side displays', the shoulders and the middle.
constexpr int kLeftWing = 0, kLeftSide = 1, kLeftShoulder = 2, kMiddle = 3, kRightShoulder = 4, kRightSide = 5, kRightWing = 6;
// Where the glare shield in front of the line meets the foot of the glass (x, z).
constexpr double kLipSill[kLipPoints][2] = {{-kWallX, -0.30}, {-canopy::kScreenFootX, canopy::kScreenFootZ}, {-0.55, canopy::kScreenFootZ}, {-0.30, canopy::kScreenFootZ},
                                            {0.30, canopy::kScreenFootZ}, {0.55, canopy::kScreenFootZ}, {canopy::kScreenFootX, canopy::kScreenFootZ}, {kWallX, -0.30}};
dvec3 lipSill(int i) { return {kLipSill[i][0], canopy::sillAt(kLipSill[i][1]), kLipSill[i][1]}; }
// The dashboard's section: {metres towards the pilot from that line, height under it}. A padded roll
// along the top whose hood shades the displays, the face that carries them, leaning back to look at
// the eyes, a padded roll at the knees, the panel down to the floor (its last point is on the floor).
constexpr int kProfilePoints = 15;
constexpr double kProfile[kProfilePoints][2] = {
    {0.000, 0.000},   {0.010, -0.003},  {0.017, -0.010},  {0.020, -0.019}, {0.017, -0.028},  {0.010, -0.034}, {0.000, -0.037},  {-0.026, -0.037},
    {-0.028, -0.041}, {0.050, -0.225},  {0.064, -0.233},  {0.072, -0.247}, {0.068, -0.261},  {0.052, -0.270}, {-0.150, 0.0}};
constexpr int kFaceFrom = 8, kFaceTo = 9, kHoodPoint = 7, kKneePoint = 13;
// What each stretch of the section is: padded (with its seams at either end), a hard panel, or painted.
constexpr bool kPadded[kProfilePoints - 1] = {true, true, true, true, true, true, false, false, false, true, true, true, false, false};
constexpr float kSectionPart[kProfilePoints - 1] = {kPaddedPart,    kPaddedPart,    kPaddedPart, kPaddedPart, kPaddedPart, kPaddedPart,    kCompositePart,
                                                    kBrushedPart,   kCompositePart, kPaddedPart, kPaddedPart, kPaddedPart, kCompositePart, kPaintPart};
constexpr Color kSectionColour[kProfilePoints - 1] = {kPadding, kPadding, kPadding,   kPadding, kPadding, kPadding,  kDeepPanel,
                                                      kDarkSteel, kPanel, kPadding, kPadding, kPadding, kGraphite, kWhite};
constexpr float kSectionOpen[kProfilePoints - 1] = {1.0f, 1.0f, 1.0f, 0.9f, 0.8f, 0.7f, 0.35f, 0.45f, 0.9f, 0.8f, 0.7f, 0.6f, 0.45f, 0.35f};

// The dashboard's line round the pilot: at each of its points, the direction along which its section
// is laid (towards the pilot, lengthened at the corners so that the faces meet), and for each stretch
// between two points, the direction it runs along and the one it faces.
struct DashLine {
    dvec3 point[kLipPoints], mitre[kLipPoints];
    dvec3 along[kLipPoints - 1], facing[kLipPoints - 1];
    double length[kLipPoints - 1], start[kLipPoints];
};
DashLine dashLine() {
    DashLine d;
    for (int i = 0; i < kLipPoints; ++i) d.point[i] = {kLip[i][0], kLip[i][2], kLip[i][1]};
    d.start[0] = 0.0;
    for (int i = 0; i + 1 < kLipPoints; ++i) {
        const dvec3 step = d.point[i + 1] - d.point[i];
        d.length[i] = length(step);
        d.start[i + 1] = d.start[i] + d.length[i];
        d.along[i] = step / d.length[i];
        dvec3 n(-step.z, 0.0, step.x);
        n = normalize(n);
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
dvec3 dashPoint(const DashLine& d, int i, int j) {
    const dvec3 p = d.point[i] + d.mitre[i] * kProfile[j][0];
    return {p.x, j == kProfilePoints - 1 ? kFloorY : d.point[i].y + kProfile[j][1], p.z};
}
// The way the face that carries the instruments looks, on a stretch of the line.
dvec3 faceNormal(const DashLine& d, int stretch) {
    const double dd = kProfile[kFaceTo][0] - kProfile[kFaceFrom][0], dy = kProfile[kFaceTo][1] - kProfile[kFaceFrom][1];
    return normalize(d.facing[stretch] * -dy + dvec3(0, dd, 0));
}
// The face's own axes on a stretch: along it (level), and up it.
dvec3 faceAlong(const DashLine& d, int stretch) { return normalize(dvec3(d.along[stretch].x, 0.0, d.along[stretch].z)); }
// A point on that face: `along` metres from the start of the stretch, `down` from 0 (top) to 1
// (bottom), `lift` metres off the face.
dvec3 facePoint(const DashLine& d, int stretch, double along, double down, double lift) {
    const dvec3 start = d.point[stretch] + faceAlong(d, stretch) * along;
    return start + d.facing[stretch] * lerp(kProfile[kFaceFrom][0], kProfile[kFaceTo][0], down) + dvec3(0, lerp(kProfile[kFaceFrom][1], kProfile[kFaceTo][1], down), 0) +
           faceNormal(d, stretch) * lift;
}
// A frame on the face: x along the stretch, y up the face, z out of it.
Frame faceFrame(const DashLine& d, int stretch, double along, double down, double lift = 0.0) {
    Frame f;
    f.o = facePoint(d, stretch, along, down, lift);
    f.az = faceNormal(d, stretch);
    f.ax = faceAlong(d, stretch);
    f.ay = cross(f.az, f.ax);
    return f;
}
// Where the three displays are on the face: the stretch, from and to along it, top and bottom down it.
struct ScreenPlace {
    int stretch;
    double from, to, top;
    Rect rect;
};
constexpr double kFaceLength = 0.19882;      // of the face, from kFaceFrom to kFaceTo
// Each display is as tall as its part of the atlas makes it.
double screenBottom(const ScreenPlace& s) { return s.top + (s.to - s.from) * s.rect.h / s.rect.w / kFaceLength; }
constexpr ScreenPlace kScreens[3] = {{kMiddle, 0.040, 0.640, 0.060, kMainRect}, {kLeftSide, 0.040, 0.280, 0.075, kFlightRect}, {kRightSide, 0.050, 0.290, 0.075, kNavRect}};

// A display: the picture behind its glass, sunk in a graphite bezel with a brushed rim and an orange
// line along its foot, screws at its corners, soft keys under it if asked.
void display(Builder& m, const DashLine& dash, const ScreenPlace& s, const std::vector<int>& softKeys) {
    const double bottom = screenBottom(s);
    const double hw = 0.5 * (s.to - s.from), hh = 0.5 * (bottom - s.top) * kFaceLength;
    const Frame f = faceFrame(dash, s.stretch, 0.5 * (s.from + s.to), 0.5 * (s.top + bottom));
    // The housing stands out of the face; the rim, the bezel round the glass, and the glass a little sunk in it.
    m.open = 0.8f;
    m.ring(f, hw + 0.022, hh + 0.020, 0.016, {{0.006, -0.004}, {0.006, 0.006}, {0.004, 0.010}, {0.0, 0.0115}}, kGraphite, kCompositePart, 5);
    m.ring(f, hw + 0.006, hh + 0.006, 0.008, {{0.016, 0.0115}, {0.0135, 0.0125}, {0.0035, 0.0125}, {0.0008, 0.0105}, {0.0, 0.0075}}, kDarkSteel, kBrushedPart, 4);
    m.ring(f, hw, hh, 0.004, {{0.006, 0.0075}, {0.0, 0.0060}}, kDeepPanel, kCompositePart, 4);
    m.open = 1.0f;
    const double u0 = s.rect.x / kAtlasW, u1 = (s.rect.x + s.rect.w) / kAtlasW, v0 = 1.0 - s.rect.y / kAtlasH, v1 = 1.0 - (s.rect.y + s.rect.h) / kAtlasH;
    m.picture(f.at(-hw, hh, 0.006), f.at(hw, hh, 0.006), f.at(hw, -hh, 0.006), f.at(-hw, -hh, 0.006), kBlack, kScreenPart, f.az, u0, v0, u1, v1);
    for (double sx : {-1.0, 1.0})
        for (double sy : {-1.0, 1.0}) screw(m, f.moved(sx * (hw + 0.0135), sy * (hh + 0.0125), 0.0115), 0.0017);
    m.loft(frameAt(f.at(-hw + 0.04, -hh - 0.0145, 0.0118), f.ax, f.az), {{0.0, 0, 0, 0.0011, 0.0006, 0.0005}, {2.0 * hw - 0.08, 0, 0, 0.0011, 0.0006, 0.0005}}, kOrange, kPaintPart,
           true, true, 1);
    // The soft keys, on the face under the housing.
    const int n = int(softKeys.size());
    if (n == 0) return;
    const double pitch = std::min(0.060, (2.0 * hw - 0.02) / n);
    keyBank(m, f.moved(0, -hh - 0.038, 0), n, 1, pitch - 0.012, 0.016, pitch, 0.0, softKeys);
}

// A legend's index by its text.
int legend(const char* text) {
    for (int i = 0; i < kLegendCount; ++i)
        if (std::string_view(kLegends[i].text) == text) return i;
    return -1;
}
std::vector<int> legends(std::initializer_list<const char*> texts) {
    std::vector<int> out;
    for (const char* t : texts) out.push_back(t ? legend(t) : -1);
    return out;
}

void buildDashboard(Builder& m, std::array<dvec3, 3>& screenCentres, std::vector<RoomLight>& lights) {
    const DashLine dash = dashLine();
    const dvec3 up(0, 1, 0), aft(0, 0, 1);
    // The section carried along the line: padded where it is soft, with its seams in the uv.
    double seamFrom[kProfilePoints];      // metres from the nearest seam, at each point of the section
    {
        int runStart = 0;
        for (int j = 0; j < kProfilePoints; ++j) seamFrom[j] = 0.0;
        for (int j = 0; j + 1 < kProfilePoints; ++j) {
            if (!kPadded[j]) {
                runStart = j + 1;
                continue;
            }
            const bool runEnds = j + 2 >= kProfilePoints || !kPadded[j + 1];
            if (!runEnds) continue;
            std::vector<double> along{0.0};
            for (int k = runStart; k <= j; ++k) along.push_back(along.back() + std::hypot(kProfile[k + 1][0] - kProfile[k][0], kProfile[k + 1][1] - kProfile[k][1]));
            for (int k = runStart; k <= j + 1; ++k) seamFrom[k] = std::min(along[size_t(k - runStart)], along.back() - along[size_t(k - runStart)]);
        }
    }
    for (int i = 0; i + 1 < kLipPoints; ++i) {
        for (int j = 0; j + 1 < kProfilePoints; ++j) {
            const dvec3 a = dashPoint(dash, i, j), b = dashPoint(dash, i + 1, j), c = dashPoint(dash, i + 1, j + 1), d = dashPoint(dash, i, j + 1);
            const dvec3 facing = normalize(cross(b - a, d - a) + cross(c - b, d - b));
            const dvec3 out = dot(facing, dash.facing[i] * -(kProfile[j + 1][1] - kProfile[j][1]) + dvec3(0, kProfile[j + 1][0] - kProfile[j][0], 0)) >= 0 ? facing : -facing;
            m.open = kSectionOpen[j];
            // Over the side displays and the wings the roll is a cowl of white satin, like the frame;
            // in the middle and on the shoulders between them it stays dark and padded.
            const bool shoulder = i == kLeftShoulder || i == kRightShoulder, cowl = !shoulder && i != kMiddle && j < kHoodPoint - 1;
            const bool white = cowl;
            const float part = white ? kPaintPart : kSectionPart[j];
            const Color colour = white ? kWhite : kSectionColour[j];
            if (kPadded[j] && part == kPaddedPart) {
                const double uvs[4][2] = {{dash.start[i], seamFrom[j]}, {dash.start[i + 1], seamFrom[j]}, {dash.start[i + 1], seamFrom[j + 1]}, {dash.start[i], seamFrom[j + 1]}};
                m.quad(a, b, c, d, colour, kPaddedPart, out, uvs);
            } else {
                m.quad(a, b, c, d, colour, part, out);
            }
        }
        // The glare shield, from the roll to the foot of the glass: padded too, its seam along the roll.
        m.open = 1.0f;
        const dvec3 a = dashPoint(dash, i, 0), b = dashPoint(dash, i + 1, 0), c = lipSill(i + 1), d = lipSill(i);
        const double uvs[4][2] = {{dash.start[i], 0.0}, {dash.start[i + 1], 0.0}, {dash.start[i + 1], length(c - b)}, {dash.start[i], length(d - a)}};
        m.quad(a, b, c, d, kDeepPanel, kPaddedPart, up, uvs);
    }
    // Where it ends against the side consoles: white satin caps.
    for (int end : {0, kLipPoints - 1}) {
        const double s = end == 0 ? -1.0 : 1.0;
        const dvec3 lip = dashPoint(dash, end, 0);
        m.tri(lip, {s * kWallX, kSillY, lip.z - 0.25}, {s * kWallX, kSillY, lip.z}, kGraphite, kCompositePart, up);
        std::vector<dvec3> upper, lower;
        for (int j = 0; j <= kFaceTo; ++j) upper.push_back(dashPoint(dash, end, j));
        upper.push_back({s * kWallX, dashPoint(dash, end, kFaceTo).y, lip.z});
        upper.push_back({s * kWallX, kSillY, lip.z});
        for (int j = kFaceTo; j < kProfilePoints; ++j) lower.push_back(dashPoint(dash, end, j));
        lower.push_back({s * kWallX, kFloorY, lip.z});
        lower.push_back({s * kWallX, dashPoint(dash, end, kFaceTo).y, lip.z});
        m.fan(upper, kWhite, kPaintPart, aft);
        m.open = 0.5f;
        m.fan(lower, kLightGrey, kPaintPart, aft);
        m.open = 1.0f;
    }
    // A brushed trim along the foot of the face, a strip of light under the hood over the displays and
    // one under the knee roll, into the footwell.
    for (int i = 0; i + 1 < kLipPoints; ++i) {
        const dvec3 shift(0, 0.0018, 0);
        m.loft(frameAt(dashPoint(dash, i, kFaceTo) + dash.facing[i] * 0.004, dashPoint(dash, i + 1, kFaceTo) - dashPoint(dash, i, kFaceTo), faceNormal(dash, i)),
               {{0.0, 0, 0, 0.004, 0.003, 0.002}, {length(dashPoint(dash, i + 1, kFaceTo) - dashPoint(dash, i, kFaceTo)), 0, 0, 0.004, 0.003, 0.002}}, kSteel, kBrushedPart, true, true,
               2);
        // An orange line along the edge of the white cowl.
        if (i != kMiddle && i != kLeftShoulder && i != kRightShoulder) {
            const dvec3 a = dashPoint(dash, i, kHoodPoint - 1) + dash.mitre[i] * 0.003, b = dashPoint(dash, i + 1, kHoodPoint - 1) + dash.mitre[i + 1] * 0.003;
            m.loft(frameAt(a, b - a, dvec3(0, -1, 0)), {{0.0, 0, 0, 0.0016, 0.0016, 0.0012}, {length(b - a), 0, 0, 0.0016, 0.0016, 0.0012}}, kOrange, kPaintPart, true, true, 2);
        }
        if (i == kLeftWing || i == kRightWing) continue;
        accentStrip(m, dashPoint(dash, i, kHoodPoint) + dash.mitre[i] * 0.010 - shift, dashPoint(dash, i + 1, kHoodPoint) + dash.mitre[i + 1] * 0.010 - shift, -up, 0.004);
        accentStrip(m, dashPoint(dash, i, kKneePoint) - dash.mitre[i] * 0.01 - shift, dashPoint(dash, i + 1, kKneePoint) - dash.mitre[i + 1] * 0.01 - shift, -up, 0.006);
    }
    lights.push_back({{0.0, -0.75, -0.62}, 0.55f, 0.85f, 1.0f});
    lights.push_back({{0.0, -0.30, -0.80}, 0.22f, 0.34f, 0.40f});
    lights.push_back({{-0.52, -0.21, -0.70}, 0.16f, 0.26f, 0.32f});
    lights.push_back({{0.52, -0.21, -0.70}, 0.16f, 0.26f, 0.32f});

    // The three displays: the wide one in the middle, the flight's on the left, the navigation's on the right.
    display(m, dash, kScreens[0], {});
    display(m, dash, kScreens[1], {});
    display(m, dash, kScreens[2], {});
    for (int i = 0; i < 3; ++i) {
        const ScreenPlace& s = kScreens[i];
        screenCentres[size_t(i)] = facePoint(dash, s.stretch, 0.5 * (s.from + s.to), 0.5 * (s.top + screenBottom(s)), 0.05);
    }
    // Beside the middle display: lit keys for the gear, the landing and the brakes on the left, the
    // drive, the warning and the master arm on the right.
    const double middleDown = 0.5 * (kScreens[0].top + screenBottom(kScreens[0]));
    const double middleLength = dash.length[kMiddle];
    keyBank(m, faceFrame(dash, kMiddle, 0.0, middleDown), 1, 3, 0.036, 0.020, 0.0, 0.028, legends({"GEAR", "LAND", "BRK"}), true);
    keyBank(m, faceFrame(dash, kMiddle, middleLength - 0.0, middleDown), 1, 3, 0.036, 0.020, 0.0, 0.028, legends({"HYPR", "WARN", "MSTR"}), true);
    // On the shoulders: a graphite inset with a column of lit keys and a knob, under a vent.
    for (int stretch : {kLeftShoulder, kRightShoulder}) {
        const double l = dash.length[stretch];
        const Frame inset = faceFrame(dash, stretch, 0.5 * l, 0.55);
        m.ring(inset, 0.020, 0.072, 0.008, {{0.003, -0.002}, {0.003, 0.0015}, {0.0, 0.0015}, {0.0, -0.002}}, kGraphite, kCompositePart, 3);
        m.lid(inset, 0.020, 0.072, 0.008, -0.002, kDeepPanel, kCompositePart, nullptr, 3);
        keyBank(m, inset.moved(0, 0.022, -0.002), 1, 3, 0.026, 0.014, 0.0, 0.022, stretch == kLeftShoulder ? legends({"ALT", "HDG", "SPD"}) : legends({"COM", "IFF", "ECM"}), false);
        knob(m, inset.moved(0, -0.052, -0.002), 0.009, 0.012, stretch == kLeftShoulder ? -0.5 : 0.5);
    }
    // On the wings: cabin keys, guarded switches, placards.
    for (int stretch : {kLeftWing, kRightWing}) {
        const double l = dash.length[stretch], mid = 0.5 * l;
        placard(m, faceFrame(dash, stretch, mid, 0.10, 0.0), 0.085, 0.0075, stretch == kLeftWing ? 4 : 5);
        if (stretch == kLeftWing) keyBank(m, faceFrame(dash, stretch, mid, 0.33), 3, 2, 0.050, 0.022, 0.064, 0.032, legends({"LGT", "EXT", "INT", "CAB", "DIM", "TEST"}));
        else keyBank(m, faceFrame(dash, stretch, mid, 0.33), 3, 2, 0.050, 0.022, 0.064, 0.032, legends({"O2", "HEAT", "FAN", "DEFG", "SHLD", "FUEL"}));
        const Frame row = faceFrame(dash, stretch, mid, 0.70);
        plate(m, row, 0.105, 0.022);
        toggles(m, row.moved(0, 0, 0.004), 5, 0.040, stretch == kLeftWing ? 0 : 2);
        placard(m, faceFrame(dash, stretch, mid, 0.86, 0.0), 0.085, 0.0075, stretch == kLeftWing ? 2 : 7);
    }
    // Screws along the joints of the face panels.
    for (int stretch : {kLeftWing, kLeftSide, kRightSide, kRightWing})
        for (double a : {0.018, dash.length[stretch] - 0.018})
            for (double down : {0.06, 0.94}) screw(m, faceFrame(dash, stretch, a, down));

    // On the glare shield: a slim sensor pod in the middle and the slots that blow air on the windscreen.
    // The shield slopes down from the lip to the windscreen's sill.
    const double lipY = kLip[kMiddle][2], lipZ = kLip[kMiddle][1];
    auto shieldY = [&](double z) { return lipY + (z - lipZ) * (canopy::kScreenFootY - lipY) / (canopy::kScreenFootZ - lipZ); };
    const dvec3 shieldDown = normalize(dvec3(0, canopy::kScreenFootY - lipY, canopy::kScreenFootZ - lipZ));
    {
        const Frame pod = frameAt({0.0, shieldY(-1.18), -1.18}, shieldDown, normalize(cross(dvec3(1, 0, 0), shieldDown)));
        m.loft(pod, {{-0.02, 0, -0.012, 0.050, 0.012, 0.010}, {0.0, 0, 0.004, 0.060, 0.018, 0.016}, {0.10, 0, 0.004, 0.064, 0.018, 0.016}, {0.14, 0, -0.008, 0.050, 0.010, 0.008}},
               kGraphite, kCompositePart);
        m.loft(pod.moved(0, 0.022, 0.05), {{-0.012, 0, 0, 0.040, 0.0012, 0.001}, {0.012, 0, 0, 0.040, 0.0012, 0.001}}, kDeepPanel, kKeyPart, true, true, 1);
    }
    for (double x : {-0.42, 0.42}) {
        const double z = -1.72;
        const Frame slot = frameAt({x, shieldY(z), z}, normalize(cross(shieldDown, dvec3(1, 0, 0))) * -1.0, shieldDown);
        vent(m, slot, 0.15, 0.012, 2);
    }
}

// ---- The canopy's frame: rounded members, white satin outside, a graphite inlay towards the room.

// A member from a to b, `width` across and `depth` towards `inward`, three quarters of it inside
// the line a-b (on which the panes meet). With an orange pin line along its inlay if asked.
void member(Builder& m, const dvec3& a, const dvec3& b, const dvec3& inward, double width, double depth, bool pin) {
    const Frame f = frameAt(a, b - a, inward);
    const double l = length(b - a), over = 0.45 * width, r = 0.30 * std::min(width, depth), y = 0.30 * depth;
    m.loft(f, {{-over, 0, y, 0.5 * width - 0.006, 0.5 * depth - 0.006, r - 0.004},
               {-over + 0.006, 0, y, 0.5 * width, 0.5 * depth, r},
               {l + over - 0.006, 0, y, 0.5 * width, 0.5 * depth, r},
               {l + over, 0, y, 0.5 * width - 0.006, 0.5 * depth - 0.006, r - 0.004}},
           kWhite, kPaintPart, true, true, 4);
    const double face = y + 0.5 * depth, inlayFrom = 0.8 * width, inlayTo = l - 0.8 * width;
    if (inlayTo <= inlayFrom) return;
    const double iw = 0.5 * width - r - 0.002;
    m.loft(f, {{inlayFrom, 0, face - 0.001, iw - 0.003, 0.0022, 0.002}, {inlayFrom + 0.004, 0, face, iw, 0.0022, 0.002}, {inlayTo - 0.004, 0, face, iw, 0.0022, 0.002},
               {inlayTo, 0, face - 0.001, iw - 0.003, 0.0022, 0.002}},
           kGraphite, kCompositePart, true, true, 2);
    if (pin)
        m.loft(f, {{inlayFrom + 0.03, 0, face + 0.0022, 0.0018, 0.0010, 0.0009}, {inlayTo - 0.03, 0, face + 0.0022, 0.0018, 0.0010, 0.0009}}, kOrange, kPaintPart, true, true,
               2);
}

// The framed canopy of the classic design: three pillars on either side, sills, bars over the
// windscreen and across the roof.
void buildFrame(Builder& m) {
    const dvec3 middle(0, 0.05, -0.35);      // of the room: what the frame's members face
    for (double s : {-1.0, 1.0}) {
        auto bar = [&](const dvec3& a, const dvec3& b, double width, double depth, bool pin) { member(m, a, b, middle - (a + b) * 0.5, width, depth, pin); };
        bar(footA(s), headA(s), 0.075, 0.10, true);
        bar(footB(s), headB(s), 0.085, 0.10, false);
        bar(footC(s), headC(s), 0.10, 0.10, false);
        bar(footA(s), footB(s), 0.07, 0.07, false);
        bar(footB(s), footC(s), 0.07, 0.07, false);
        bar(headA(s), headB(s), 0.07, 0.08, false);
        bar(headB(s), headC(s), 0.07, 0.08, false);
        // A grab handle on the first pillar: a brushed bar on two graphite posts.
        const dvec3 foot = lerp3(footA(s), headA(s), 0.50), head = lerp3(footA(s), headA(s), 0.68), into = normalize(middle - foot);
        const dvec3 face = into * (0.30 * 0.10 + 0.05);
        m.rod(foot + face + into * 0.032, head + face + into * 0.032, 0.0105, kSteel, kBrushedPart, true, 4);
        for (const dvec3& end : {foot, head}) m.rod(end + face, end + face + into * 0.036, 0.0085, kGraphite, kCompositePart, true, 3);
    }
    member(m, footA(-1), footA(1), middle - footA(0), 0.07, 0.07, false);
    member(m, headA(-1), headA(1), dvec3(0, -1, 0.6), 0.09, 0.10, true);
    member(m, headB(-1), headB(1), dvec3(0, -1, 0.0), 0.10, 0.09, false);
    member(m, headA(0), headB(0), dvec3(0, -1, 0), 0.05, 0.06, false);
}

// Which way is into the room from a point of a bubble canopy's glass: towards the canopy's axis, a
// little under the sill.
dvec3 intoRoom(const dvec3& p) { return normalize(dvec3(0.0, -0.40, p.z) - p); }

// A member along a line of points on a bubble canopy's glass: a rounded section `width` across and
// `depth` deep, three quarters of it inside the glass; white satin with a graphite inlay along its
// face towards the room, and an orange pin line on it if asked.
void curvedMember(Builder& m, const shipmesh::CanopyMember& member) {
    const std::vector<dvec3>& p = member.points;
    const size_t n = p.size();
    if (n < 2) return;
    struct Station {
        dvec3 at, along, in, across;
    };
    std::vector<Station> st;
    for (size_t i = 0; i < n; ++i) {
        const dvec3 along = normalize(p[std::min(i + 1, n - 1)] - p[i == 0 ? 0 : i - 1]);
        dvec3 in = intoRoom(p[i]);
        in = normalize(in - along * dot(in, along));
        st.push_back({p[i], along, in, cross(along, in)});
    }
    // A tube through the stations of one rounded section, `lift` metres into the room from the glass.
    auto tube = [&](double hw, double hh, double r, double lift, Color col, float part, double trim, int segments) {
        const std::vector<OutlinePoint> outline = roundedRect(hw, hh, r, segments);
        std::vector<std::vector<dvec3>> rows;
        for (size_t i = 0; i < n; ++i) {
            const Station& s = st[i];
            // Trimmed at the ends, so that the inlay stops short of them.
            dvec3 o = s.at + s.in * lift;
            if (i == 0) o += s.along * trim;
            if (i == n - 1) o -= s.along * trim;
            std::vector<dvec3> row;
            for (const OutlinePoint& q : outline) row.push_back(o + s.across * q.x + s.in * q.y);
            rows.push_back(std::move(row));
        }
        for (size_t i = 0; i + 1 < n; ++i) {
            const dvec3 axis = (st[i].at + st[i].in * lift + st[i + 1].at + st[i + 1].in * lift) * 0.5;
            for (size_t k = 0; k < outline.size(); ++k) {
                const dvec3 &a = rows[i][k], &b = rows[i][(k + 1) % outline.size()], &c = rows[i + 1][(k + 1) % outline.size()], &d = rows[i + 1][k];
                m.quad(a, b, c, d, col, part, (a + b + c + d) * 0.25 - axis);
            }
        }
        m.fan(rows.front(), col, part, -st.front().along);
        m.fan(rows.back(), col, part, st.back().along);
    };
    const double w = member.width, d = member.depth, r = 0.35 * std::min(w, d);
    tube(0.5 * w, 0.5 * d, r, 0.25 * d, kWhite, kPaintPart, 0.0, 4);
    m.open = 0.9f;
    tube(0.30 * w, 0.0024, 0.002, 0.75 * d + 0.0004, kGraphite, kCompositePart, 0.5 * w, 2);
    if (member.pin) tube(0.0018, 0.0012, 0.001, 0.75 * d + 0.0030, kOrange, kPaintPart, 0.8 * w, 2);
    m.open = 1.0f;
}

// The bubble canopy of the modern design: its glass rises from the sills over the whole room, held by
// a slim bow round the windscreen, a hoop over the shoulders, one where it ends, and a spine; a
// bulkhead closes the room aft of it.
void buildBubble(Builder& m, const ShipMeasures& measures) {
    for (const shipmesh::CanopyMember& member : shipmesh::canopyMembers(measures)) curvedMember(m, member);
    // The coaming the glass stands on: a broad graphite rail inside the sill, with a strip of accent
    // light along its inner edge, and the walls under it.
    const double back = measures.bubble[measures.bubbleCount - 1].z;
    for (double s : {-1.0, 1.0}) {
        std::vector<dvec3> rail;
        for (int i = 0; i <= 20; ++i) rail.push_back(shipmesh::canopyGlassPoint(measures, lerp(-1.75, back - 0.02, i / 20.0), s));
        for (size_t i = 0; i + 1 < rail.size(); ++i) {
            const dvec3 a = rail[i], b = rail[i + 1];
            const dvec3 ai(s * (std::fabs(a.x) - 0.11), a.y - 0.01, a.z), bi(s * (std::fabs(b.x) - 0.11), b.y - 0.01, b.z);
            m.quad(a, b, bi, ai, kGraphite, kCompositePart, {0, 1, 0});
            m.quad(ai, bi, {bi.x, kFloorY, bi.z}, {ai.x, kFloorY, ai.z}, kLightGrey, kCompositePart, {-s, 0, 0});
        }
        for (size_t i = 0; i + 1 < rail.size(); i += 2) {
            const dvec3 a = rail[i], b = rail[std::min(i + 2, rail.size() - 1)];
            accentStrip(m, {s * (std::fabs(a.x) - 0.112), a.y - 0.016, a.z}, {s * (std::fabs(b.x) - 0.112), b.y - 0.016, b.z}, {-s, 0, 0}, 0.004);
        }
    }
    // The bulkhead aft: the outline of the glass's end, closed down to the floor, and a ceiling from
    // there to the wall behind the seat.
    std::vector<dvec3> outline;
    for (int i = 0; i <= 32; ++i) outline.push_back(shipmesh::canopyGlassPoint(measures, back, -1.0 + 2.0 * i / 32.0));
    for (size_t i = 0; i + 1 < outline.size(); ++i) {
        const dvec3 a = outline[i], b = outline[i + 1], c(b.x, b.y, kBackZ), d(a.x, a.y, kBackZ);
        m.quad(a, b, c, d, kWhite, kPaintPart, dvec3(-0.5 * (a.x + b.x), -0.4 - 0.5 * (a.y + b.y), 0.0));
    }
    std::vector<dvec3> wall{{-kWallX, kFloorY, kBackZ}, {kWallX, kFloorY, kBackZ}};
    for (size_t i = outline.size(); i-- > 0;) wall.push_back({outline[i].x, outline[i].y, kBackZ});
    m.fan(wall, kLightGrey, kPaintPart, {0, 0, -1});
    // Lamps under that ceiling, in brushed housings, warm.
    for (double s : {-1.0, 1.0}) {
        const dvec3 at = shipmesh::canopyGlassPoint(measures, back, 0.45 * s);
        const Frame roof = frameAt({0, 0, 0}, {0, 0, 1}, {0, 1, 0});
        const double x = at.x - s * 0.03, y = at.y - 0.05;
        const std::array<double, 2> before = m.uv;
        m.uv = {kCabinLamp, 0.0};
        m.loft(roof, {{back + 0.04, x, y - 0.006, 0.016, 0.004, 0.003}, {kBackZ - 0.04, x, y - 0.006, 0.016, 0.004, 0.003}}, kLampWarm, kLampPart, true, true, 2);
        m.uv = before;
        m.loft(roof, {{back + 0.02, x, y, 0.028, 0.008, 0.006}, {kBackZ - 0.02, x, y, 0.028, 0.008, 0.006}}, kDarkSteel, kBrushedPart, true, true, 3);
    }
}

// ---- The side consoles, with the throttle on the left and the stick on the right.

void buildConsoles(Builder& m, std::vector<RoomLight>& lights) {
    const dvec3 up(0, 1, 0);
    for (double s : {-1.0, 1.0}) {
        // The body: a long rounded block from the dashboard to behind the seat, a softer edge towards the pilot.
        const double inner = 0.79, cx = s * 0.5 * (inner + kWallX + 0.04), hw = 0.5 * (kWallX + 0.04 - inner);
        const Frame body = frameAt({0, 0, 0}, {0, 0, 1}, up);
        const double hh = 0.5 * (kConsoleY - kFloorY), cy = 0.5 * (kConsoleY + kFloorY);
        m.loft(body, {{-0.30, cx, cy - 0.01, hw - 0.012, hh - 0.012, 0.024}, {-0.288, cx, cy, hw, hh, 0.034}, {0.83, cx, cy, hw, hh, 0.034}, {0.842, cx, cy - 0.01, hw - 0.012, hh - 0.012, 0.024}},
               kWhite, kPaintPart, true, true, 4);
        // A padded panel on its side, where the knee rests, perforated, in a graphite surround.
        const Frame side = frameAt({s * inner, -0.80, 0.25}, {-s, 0, 0}, up);
        m.ring(side, 0.42, 0.26, 0.05, {{0.010, -0.002}, {0.010, 0.004}, {0.006, 0.007}, {0.0, 0.007}}, kGraphite, kCompositePart, 4);
        m.uv = {0.0, -2.0};
        m.ring(side, 0.405, 0.245, 0.04, {{0.0, 0.006}, {0.0, 0.012}, {-0.008, 0.020}}, kPadding, kPaddedPart, 5);
        m.lid(side, 0.397, 0.237, 0.032, 0.020, kPadding, kPaddedPart, nullptr, 5);
        m.uv = {-1.0, -1.0};
        // Its top: a panel of a lighter graphite, sunk a little in a brushed rim.
        const Frame top = frameAt({s * 1.035, kConsoleY, 0.27}, up, {0, 0, -1});
        m.ring(top, 0.205, 0.53, 0.02, {{0.010, -0.002}, {0.010, 0.002}, {0.006, 0.004}, {0.0, 0.0015}}, kDarkSteel, kBrushedPart, 4);
        m.lid(top, 0.205, 0.53, 0.02, 0.0015, kPanel, kCompositePart, nullptr, 4);
        // A strip of light along its edge, towards the seat.
        accentStrip(m, {s * (inner - 0.0015), kConsoleY - 0.030, -0.26}, {s * (inner - 0.0015), kConsoleY - 0.030, 0.80}, {-s, 0, 0}, 0.005);
        lights.push_back({{s * 0.66, -0.56, 0.25}, 0.30f, 0.50f, 0.62f});
        // The legends read from the seat, the pilot's head turned towards the console: their top
        // towards the wall.
        const dvec3 outboard(s, 0, 0);
        // Forward: a bank of keys and its placard.
        const Frame fwd = frameAt({s * 1.04, kConsoleY + 0.0015, -0.165}, up, outboard);
        if (s < 0) keyBank(m, fwd, 2, 3, 0.050, 0.022, 0.066, 0.034, legends({"RCS", "ENG", "FUEL", "PWR", "RST", "AUX"}));
        else keyBank(m, fwd, 2, 3, 0.050, 0.022, 0.066, 0.034, legends({"AP", "NAV", "ENT", "TGT", "SEL", "CLR"}));
        placard(m, frameAt({s * 1.155, kConsoleY + 0.0015, -0.165}, up, outboard), 0.07, 0.0065, s < 0 ? 3 : 0);
        // Outboard along the wall: guarded switches and a column of keys.
        const Frame wall = frameAt({s * 1.19, kConsoleY + 0.0015, 0.30}, up, {0, 0, -1});
        plate(m, wall, 0.030, 0.13);
        for (int i = 0; i < 5; ++i) toggle(m, frameAt({s * 1.19, kConsoleY + 0.0055, 0.20 + 0.05 * i}, up, {s, 0, 0}), i % 2 == 0, i < 2);
        keyBank(m, frameAt({s * 1.19, kConsoleY + 0.0015, 0.62}, up, outboard), 4, 1, 0.042, 0.020, 0.052, 0.0,
                s < 0 ? legends({"HEAT", "O2", "CAB", "LGT"}) : legends({"COM", "IFF", "CAM", "DOCK"}));
        // Aft: a grille, and screws at the rim's corners.
        vent(m, frameAt({s * 1.04, kConsoleY + 0.0015, 0.76}, up, {0, 0, -1}), 0.16, 0.028, 4);
        for (double z : {-0.245, 0.785})
            for (double x : {0.85, 1.24}) screw(m, frameAt({s * x, kConsoleY + 0.0015, z}, up, {0, 0, -1}));
        // A padded rest for the forearm, with its stitched seam.
        const Frame rest = frameAt({0, 0, 0}, {0, 0, 1}, up);
        const double rx = s * 0.94;
        m.uv = {0.0, -2.0};
        m.loft(rest, {{0.22, rx, kConsoleY + 0.012, 0.072, 0.010, 0.010}, {0.25, rx, kConsoleY + 0.026, 0.085, 0.026, 0.024}, {0.70, rx, kConsoleY + 0.026, 0.085, 0.026, 0.024},
                      {0.73, rx, kConsoleY + 0.012, 0.072, 0.010, 0.010}},
               kPadding, kPaddedPart, true, true, 5);
        m.uv = {-1.0, -1.0};
    }

    // The throttle: a quadrant with a slot and its scale, a brushed stem, and a grip the hand closes
    // round: a white shell at its root, the rubber of the grip, its top slanted towards the thumb
    // with the keys and the hat on it.
    {
        const dvec3 up3(0, 1, 0);
        const Frame q = frameAt({kLeverX, kConsoleY, kLeverZ}, up3, {0, 0, -1});
        m.ring(q, 0.050, 0.110, 0.022, {{0.0, 0.0}, {0.0, 0.024}, {-0.006, 0.030}}, kGraphite, kCompositePart, 4);
        m.lid(q, 0.044, 0.104, 0.016, 0.030, kGraphite, kCompositePart, nullptr, 4);
        m.ring(q.moved(0, 0, 0.030), 0.006, 0.090, 0.006, {{0.004, 0.0002}, {0.0, 0.0002}, {0.0, -0.016}}, kDarkSteel, kBrushedPart, 3);
        const float was = m.open;
        m.open = 0.2f;
        m.lid(q, 0.006, 0.090, 0.006, 0.014, kDeepPanel, kCompositePart, nullptr, 3);
        m.open = was;
        for (int i = -4; i <= 4; ++i)
            m.loft(q.moved(-0.026, i * 0.02, 0.0302), {{0.0, 0, 0, 0.0055 + (i % 2 == 0 ? 0.003 : 0.0), 0.0007, 0.0005}, {0.0004, 0, 0, 0.0055 + (i % 2 == 0 ? 0.003 : 0.0), 0.0007, 0.0005}},
                   {0.55f, 0.57f, 0.60f}, kPaintPart, false, true, 1);
        const float lever = kBrushedPart + kLeverMotion, shell = kPaintPart + kLeverMotion, grip = kRubberPart + kLeverMotion, keys = kKeyPart + kLeverMotion;
        const Frame stem = frameAt({kLeverX, kLeverY, kLeverZ}, up3, {0, 0, -1});
        m.loft(stem, {circle(0.0, 0.0085), circle(0.10, 0.0085), circle(0.11, 0.012)}, kSteel, lever, true, true, 3);
        // The grip stands on the stem, leaning inboard; x across it (outboard to inboard), y forward.
        const dvec3 lean = normalize(dvec3(0.28, 1.0, -0.10));
        const Frame g = frameAt({kLeverX, kLeverY + 0.105, kLeverZ}, lean, {0, 0, -1});
        m.loft(g, {{0.000, 0.0, 0.000, 0.016, 0.022, 0.012}, {0.006, 0.0, 0.000, 0.021, 0.030, 0.016}, {0.040, 0.0, 0.002, 0.022, 0.032, 0.017}, {0.046, 0.0, 0.002, 0.020, 0.030, 0.015}},
               kWhite, shell, true, true, 5);
        m.loft(g, {{0.044, 0.0, 0.002, 0.0195, 0.029, 0.014}, {0.070, 0.0, 0.004, 0.0185, 0.027, 0.013}, {0.100, -0.002, 0.008, 0.022, 0.033, 0.016},
                   {0.125, -0.004, 0.010, 0.024, 0.036, 0.018}, {0.136, -0.004, 0.010, 0.020, 0.032, 0.015}},
               kRubber, grip, false, false, 5);
        // Finger ridges on its front, an orange line down its outer side, a brushed band at the waist.
        for (int i = 0; i < 3; ++i)
            m.loft(g, {{0.062 + 0.018 * i, 0.0, 0.0, 0.0175, 0.0285 + 0.0015, 0.013}, {0.066 + 0.018 * i, 0.0, 0.0, 0.0175, 0.0285 + 0.0015, 0.013}}, kGraphite, grip, false, false, 5);
        m.loft(g, {{0.043, 0, 0.002, 0.0200, 0.0300, 0.0150}, {0.049, 0, 0.002, 0.0200, 0.0300, 0.0150}}, kSteel, lever, false, false, 5);
        m.loft(frameAt(g.at(-0.0235, 0.0, 0.050), lean, {0, 0, -1}), {{0.0, 0, 0, 0.0012, 0.004, 0.001}, {0.070, 0, 0, 0.0012, 0.004, 0.001}}, kOrange, shell, true, true, 1);
        // The top, slanted towards the pilot's thumb: a brushed cap, the hat and two keys.
        const dvec3 topN = normalize(lean + dvec3(0.45, 0.0, 0.25));
        const Frame top = frameAt(g.at(0.004, -0.004, 0.136), topN, {0, 0, -1});
        m.ring(top, 0.017, 0.028, 0.014, {{0.004, -0.004}, {0.002, 0.001}, {0.0, 0.002}}, kDarkSteel, lever, 5);
        m.lid(top, 0.017, 0.028, 0.014, 0.002, kDarkSteel, lever, nullptr, 5);
        m.loft(top.moved(0.0, 0.010, 0.0), {circle(0.0, 0.0055), circle(0.008, 0.0055), circle(0.010, 0.0075), circle(0.013, 0.0075), circle(0.0145, 0.0040)}, kAnodised, lever, false,
               true, 4);
        for (int i = 0; i < 2; ++i) {
            const Frame k = top.moved(0.0, -0.008 - 0.014 * i, 0.002);
            const Color c = i == 0 ? Color{0.55f, 0.10f, 0.02f} : kKeyCap;
            m.ring(k, 0.0070, 0.0045, 0.003, {{0.0, -0.002}, {0.0, 0.003}, {-0.0012, 0.0042}}, c, keys, 3);
            m.lid(k, 0.0058, 0.0033, 0.002, 0.0042, c, keys, nullptr, 3);
        }
    }

    // The stick: a brushed ring and a ribbed rubber boot, the shaft, a sculpted grip with a trigger,
    // a hat and a red key.
    {
        const dvec3 up3(0, 1, 0);
        const Frame base = frameAt({kStickX, kConsoleY + 0.0015, kStickZ}, up3, {0, 0, -1});
        m.ring(base, 0.052, 0.052, 0.052, {{0.0, -0.002}, {0.0, 0.006}, {-0.004, 0.010}, {-0.010, 0.010}}, kSteel, kBrushedPart, 8);
        std::vector<Section> boot;
        for (int i = 0; i <= 8; ++i) {
            const double t = i / 8.0, r = lerp(0.042, 0.016, t) + (i % 2 == 1 ? 0.004 : 0.0);
            boot.push_back(circle(0.008 + 0.050 * t, r));
        }
        m.open = 0.8f;
        m.loft(base, boot, kRubber, kRubberPart, false, false, 6);
        m.open = 1.0f;
        const float stick = kBrushedPart + kStickMotion, grip = kRubberPart + kStickMotion, keys = kKeyPart + kStickMotion;
        const Frame shaft = frameAt({kStickX, kStickY, kStickZ}, up3, {0, 0, -1});
        m.loft(shaft, {circle(0.0, 0.010), circle(0.095, 0.010), circle(0.102, 0.016)}, kSteel, stick, false, true, 3);
        // The grip leans a little forward and swells where the palm closes on it.
        m.loft(shaft, {{0.098, 0, 0.000, 0.016, 0.019, 0.014}, {0.115, 0, 0.002, 0.019, 0.023, 0.017}, {0.150, 0, 0.006, 0.022, 0.027, 0.019},
                       {0.190, 0, 0.010, 0.021, 0.026, 0.018}, {0.222, 0, 0.014, 0.020, 0.027, 0.017}, {0.236, 0, 0.016, 0.016, 0.022, 0.013},
                       {0.242, 0, 0.017, 0.009, 0.013, 0.007}},
               kRubber, grip, true, true, 5);
        // The head: a brushed cap, the hat switch and a red key on it, the trigger in front.
        m.loft(shaft, {{0.226, 0, 0.015, 0.0205, 0.0275, 0.0175}, {0.232, 0, 0.016, 0.0195, 0.0265, 0.0165}}, kDarkSteel, stick, false, false, 5);
        const Frame head = frameAt({kStickX, kStickY + 0.241, kStickZ - 0.017}, up3, {0, 0, -1});
        m.loft(head.moved(-0.004, -0.004, 0), {circle(-0.002, 0.0045), circle(0.006, 0.0045), circle(0.008, 0.0060), circle(0.011, 0.0060), circle(0.012, 0.0030)}, kDarkSteel,
               stick, false, true, 3);
        m.ring(head.moved(0.008, 0.006, -0.001), 0.0055, 0.0055, 0.0055, {{0.0, -0.002}, {0.0, 0.003}, {-0.0012, 0.0042}}, {0.45f, 0.04f, 0.02f}, keys, 3);
        m.lid(head.moved(0.008, 0.006, -0.001), 0.0043, 0.0043, 0.0043, 0.0042, {0.45f, 0.04f, 0.02f}, keys, nullptr, 3);
        const Frame trigger = frameAt({kStickX, kStickY + 0.200, kStickZ - 0.041}, {0, 0, -1}, up3);
        m.loft(trigger, {{-0.004, 0, 0.004, 0.009, 0.014, 0.005}, {0.006, 0, 0.000, 0.008, 0.012, 0.004}, {0.010, 0, -0.006, 0.006, 0.006, 0.003}}, kDarkSteel, stick, true, true, 3);
    }
}

// ---- The seat, the floor, the pedestal between the knees, the roof's panel and the door behind.

// The shell of the framed canopy's room: the walls under the sills, the wall behind, the ceiling aft
// of the roof panes, and its overhead panel.
void buildFramedShell(Builder& m) {
    const dvec3 up(0, 1, 0), down(0, -1, 0), fore(0, 0, -1);
    auto onFloor = [](dvec3 p) { return dvec3(p.x, kFloorY, p.z); };
    for (double s : {-1.0, 1.0}) {
        const dvec3 in(-s, 0, 0);
        m.quad(onFloor(footA(s)), onFloor(footB(s)), footB(s), footA(s), kGraphite, kCompositePart, in);
        m.quad(onFloor(footB(s)), {s * kWallX, kFloorY, kBackZ}, {s * kWallX, kSillY, kBackZ}, footB(s), kLightGrey, kCompositePart, in);
        m.quad(footC(s), {s * kWallX, kSillY, kBackZ}, {s * canopy::kHeadBX, kTopY, kBackZ}, headC(s), kWhite, kPaintPart, in);
    }
    m.fan({{-kWallX, kFloorY, kBackZ}, {kWallX, kFloorY, kBackZ}, {kWallX, kSillY, kBackZ}, {canopy::kHeadBX, kTopY, kBackZ}, {-canopy::kHeadBX, kTopY, kBackZ}, {-kWallX, kSillY, kBackZ}},
          kLightGrey, kPaintPart, fore);
    m.quad(headB(-1), headB(1), {canopy::kHeadBX, kTopY, kBackZ}, {-canopy::kHeadBX, kTopY, kBackZ}, kWhite, kPaintPart, down);
    // Overhead, aft of the roof panes: a panel of switches and keys, two strips of lamps in brushed housings.
    const Frame roof = frameAt({0, 0, 0}, {0, 0, 1}, up);
    m.loft(roof, {{-0.35, 0, kTopY - 0.030, 0.29, 0.024, 0.016}, {-0.34, 0, kTopY - 0.036, 0.30, 0.036, 0.022}, {0.14, 0, kTopY - 0.036, 0.30, 0.036, 0.022},
                  {0.15, 0, kTopY - 0.030, 0.29, 0.024, 0.016}},
           kGraphite, kCompositePart, true, true, 4);
    // Its legends read with the head tipped back: their top aft.
    const Frame under = frameAt({0, kTopY - 0.072, -0.10}, down, {0, 0, 1});
    m.lid(under, 0.27, 0.22, 0.012, 0.0, kPanel, kCompositePart, nullptr, 3);
    keyBank(m, under.moved(-0.12, -0.10, 0), 3, 2, 0.044, 0.020, 0.058, 0.030, legends({"EXT", "INT", "DIM", "CAB", "FAN", "TEST"}));
    keyBank(m, under.moved(0.12, -0.10, 0), 3, 2, 0.044, 0.020, 0.058, 0.030, legends({"COM", "IFF", "ECM", "SHLD", "ARM", "SAFE"}));
    plate(m, under.moved(0, 0.03, 0), 0.24, 0.024);
    toggles(m, under.moved(0, 0.03, 0.004), 9, 0.050, 3);
    placard(m, under.moved(-0.12, 0.13, 0), 0.07, 0.0065, 4);
    placard(m, under.moved(0.12, 0.13, 0), 0.07, 0.0065, 7);
    for (double sx : {-0.26, 0.26})
        for (double sy : {-0.20, 0.20}) screw(m, under.moved(sx, sy, 0));
    for (double s : {-1.0, 1.0}) {
        const std::array<double, 2> before = m.uv;
        m.uv = {kCabinLamp, 0.0};
        m.loft(roof, {{-0.25, s * 0.50, kTopY - 0.016, 0.016, 0.004, 0.003}, {0.95, s * 0.50, kTopY - 0.016, 0.016, 0.004, 0.003}}, kLampWarm, kLampPart, true, true, 2);
        m.uv = before;
        m.loft(roof, {{-0.27, s * 0.50, kTopY - 0.008, 0.028, 0.008, 0.006}, {0.97, s * 0.50, kTopY - 0.008, 0.028, 0.008, 0.006}}, kDarkSteel, kBrushedPart, true, true, 3);
        m.rod({s * 0.40, kTopY - 0.016, -0.34}, {s * 0.40, kTopY - 0.016, kBackZ}, 0.012, kLightGrey, kPaintPart, false, 3);
    }
}

void buildRoom(Builder& m) {
    const dvec3 up(0, 1, 0), aft(0, 0, 1), fore(0, 0, -1);
    // The floor, and the wall under the windscreen's foot.
    auto onFloor = [](dvec3 p) { return dvec3(p.x, kFloorY, p.z); };
    m.fan({{-kWallX, kFloorY, kBackZ}, {kWallX, kFloorY, kBackZ}, onFloor(footB(1)), onFloor(footA(1)), onFloor(footA(-1)), onFloor(footB(-1))}, kFloorMat, kFloorPart, up);
    m.quad(onFloor(footA(-1)), onFloor(footA(1)), footA(1), footA(-1), kGraphite, kCompositePart, aft);

    // The floor: a ribbed mat in the footwell on a brushed sill plate, the seat's rails.
    const Frame flat = frameAt({0, 0, 0}, {0, 0, 1}, up);
    m.open = 0.7f;
    m.loft(flat, {{-0.92, 0, kFloorY + 0.004, 0.40, 0.006, 0.005}, {-0.40, 0, kFloorY + 0.004, 0.40, 0.006, 0.005}}, kGraphite, kCompositePart, true, true, 2);
    m.loft(flat, {{-0.91, 0, kFloorY + 0.010, 0.385, 0.004, 0.004}, {-0.41, 0, kFloorY + 0.010, 0.385, 0.004, 0.004}}, kFloorMat, kRubberPart, true, true, 2);
    for (double x : {-0.20, 0.20}) m.loft(flat, {{-0.45, x, kFloorY + 0.015, 0.022, 0.015, 0.006}, {0.45, x, kFloorY + 0.015, 0.022, 0.015, 0.006}}, kGraphite, kCompositePart, true, true, 2);
    // Two pedals in the footwell, on brushed arms.
    m.open = 0.45f;
    for (double x : {-0.16, 0.16}) {
        const Frame pedal = frameAt({x, -0.98, -0.88}, {0, 0.80, -0.60}, {0, 0.60, 0.80});
        m.loft(pedal, {{-0.006, 0, 0, 0.050, 0.080, 0.018}, {0.006, 0, 0, 0.050, 0.080, 0.018}}, kRubber, kRubberPart, true, true, 4);
        m.loft(pedal, {{-0.012, 0, 0, 0.044, 0.074, 0.016}, {-0.006, 0, 0, 0.046, 0.076, 0.017}}, kDarkSteel, kBrushedPart, true, false, 4);
        m.rod(pedal.at(0, -0.05, -0.012), {x, kFloorY + 0.01, -0.80}, 0.010, kDarkSteel, kBrushedPart);
    }
    m.open = 1.0f;

    // Between the knees, a slim pedestal that runs down from the dashboard: keys and a selector on its slope.
    {
        auto topAt = [](double z) { return lerp(-0.62, -0.80, (z + 0.84) / 0.26); };
        std::vector<Section> sections;
        for (double z : {-0.86, -0.72, -0.60, -0.585}) {
            const double t = z > -0.59 ? 0.012 : 0.0, top = topAt(std::min(z, -0.60)) - t;
            sections.push_back({z, 0.0, 0.5 * (top + kFloorY), 0.085 - t, 0.5 * (top - kFloorY), 0.022});
        }
        m.open = 0.7f;
        m.loft(flat, sections, kGraphite, kCompositePart, false, true, 4);
        const dvec3 slope = normalize(dvec3(0, 0.26, 0.18));
        const Frame pad = frameAt({0, topAt(-0.72) + 0.0015, -0.72}, slope, {0, 0.18, -0.26});
        keyBank(m, pad.moved(0, 0.035, 0), 2, 2, 0.050, 0.020, 0.064, 0.030, legends({"PG", "SEL", "ENT", "CLR"}));
        knob(m, pad.moved(0, -0.040, 0.0), 0.016, 0.018, 0.6);
        m.open = 1.0f;
    }

    // The seat: a quilted cushion and back between bolsters piped in orange, on a pedestal.
    {
        m.uv = {0.0, -2.0};
        m.loft(flat, {{-0.37, 0, -0.825, 0.20, 0.030, 0.026}, {-0.35, 0, -0.820, 0.22, 0.048, 0.040}, {0.16, 0, -0.820, 0.22, 0.048, 0.040}, {0.20, 0, -0.825, 0.20, 0.040, 0.030}},
               kSeatLeather, kSeatPart, true, true, 5);
        const Frame back = frameAt({0, -0.80, 0.27}, {0, 1, 0.12}, {0, -0.12, 1});
        m.loft(back, {{0.0, 0, 0, 0.20, 0.040, 0.030}, {0.03, 0, -0.005, 0.22, 0.055, 0.045}, {0.52, 0, -0.005, 0.22, 0.055, 0.045}, {0.56, 0, 0, 0.19, 0.040, 0.030}},
               kSeatLeather, kSeatPart, true, true, 5);
        m.uv = {-1.0, -1.0};
        for (double s : {-1.0, 1.0}) {
            m.loft(flat, {{-0.34, s * 0.265, -0.80, 0.030, 0.050, 0.028}, {-0.31, s * 0.265, -0.79, 0.046, 0.075, 0.040}, {0.16, s * 0.265, -0.79, 0.046, 0.075, 0.040},
                          {0.19, s * 0.265, -0.80, 0.030, 0.050, 0.028}},
                   kSeatLeather, kSeatPart, true, true, 5);
            m.loft(back, {{0.0, s * 0.255, 0.02, 0.030, 0.045, 0.026}, {0.03, s * 0.255, 0.025, 0.045, 0.070, 0.040}, {0.48, s * 0.255, 0.025, 0.045, 0.070, 0.040},
                          {0.52, s * 0.255, 0.02, 0.030, 0.045, 0.026}},
                   kSeatLeather, kSeatPart, true, true, 5);
            m.loft(flat, {{-0.30, s * 0.222, -0.732, 0.0035, 0.0035, 0.0035}, {0.15, s * 0.222, -0.732, 0.0035, 0.0035, 0.0035}}, kOrange, kPaintPart, true, true, 2);
        }
        m.open = 0.6f;
        m.loft(flat, {{-0.22, 0, -1.01, 0.16, 0.14, 0.02}, {0.16, 0, -1.01, 0.16, 0.14, 0.02}}, kGraphite, kCompositePart, true, true, 3);
        m.open = 1.0f;
    }

    // Behind: the door to the rest of the ship in its frame, a lamp over it, two racks, an extinguisher.
    {
        const Frame wall = frameAt({0, 0, kBackZ}, fore, up);
        m.loft(wall, {{0.0, 0, -0.355, 0.40, 0.795, 0.03}, {0.02, 0, -0.355, 0.40, 0.795, 0.03}}, kWhite, kPaintPart, false, true, 3);
        m.loft(wall, {{0.0, 0, -0.355, 0.44, 0.835, 0.05}, {0.012, 0, -0.355, 0.44, 0.835, 0.05}}, kGraphite, kCompositePart, false, true, 3);
        m.loft(wall, {{0.0, 0, 0.13, 0.13, 0.09, 0.02}, {0.022, 0, 0.13, 0.13, 0.09, 0.02}}, kDeepPanel, kKeyPart, false, true, 3);
        m.loft(wall, {{0.0, 0.0, -0.45, 0.40, 0.014, 0.008}, {0.03, 0.0, -0.45, 0.40, 0.014, 0.008}}, kGraphite, kCompositePart, false, true, 2);
        m.loft(wall, {{0.02, 0.27, -0.30, 0.016, 0.08, 0.012}, {0.045, 0.27, -0.30, 0.016, 0.08, 0.012}}, kSteel, kBrushedPart, false, true, 3);
        m.loft(wall, {{0.0, 0, 0.48, 0.48, 0.04, 0.008}, {0.05, 0, 0.48, 0.48, 0.04, 0.008}}, kWhite, kStripePart, false, true, 2);
        const std::array<double, 2> before = m.uv;
        m.uv = {kStatusLamp, 0.0};
        m.loft(wall, {{0.0, 0, 0.55, 0.05, 0.015, 0.006}, {0.03, 0, 0.55, 0.05, 0.015, 0.006}}, kLampGreen, kLampPart, false, true, 2);
        m.uv = before;
        for (double s : {-1.0, 1.0}) {
            const double x0 = std::min(s * 0.56, s * 1.24), x1 = std::max(s * 0.56, s * 1.24);
            m.loft(wall, {{0.0, 0.5 * (x0 + x1), 0.5 * (kFloorY - 0.52), 0.5 * (x1 - x0), 0.5 * (-0.52 - kFloorY), 0.02},
                          {kBackZ - 0.84, 0.5 * (x0 + x1), 0.5 * (kFloorY - 0.52), 0.5 * (x1 - x0), 0.5 * (-0.52 - kFloorY), 0.02}},
                   kGraphite, kCompositePart, false, true, 3);
            keyBank(m, frameAt({0.5 * (x0 + x1), -0.70, 0.84}, fore, up), 4, 3, 0.050, 0.022, 0.07, 0.034, {});
            vent(m, frameAt({0.5 * (x0 + x1), -0.93, 0.84}, fore, up), 0.24, 0.05, 6);
        }
        m.loft(frameAt({0.62, -0.28, kBackZ - 0.07}, {1, 0, 0}, up), {circle(0.0, 0.050), circle(0.006, 0.055), circle(0.30, 0.055), circle(0.34, 0.030), circle(0.38, 0.022)}, kRedPaint,
               kPaintPart, true, true, 5);
    }
}

// The glass of a bubble canopy, from inside: a grid over it from its foot on the left to its foot on
// the right, from the windscreen to its end.
void bubbleGlass(std::vector<Vertex>& out, const ShipMeasures& measures) {
    constexpr int kAlong = 36, kAround = 48;
    const double front = measures.bubble[0].z + 0.02, back = measures.bubble[measures.bubbleCount - 1].z;
    std::vector<std::vector<dvec3>> grid;
    for (int i = 0; i <= kAlong; ++i) {
        const double t = double(i) / kAlong, z = lerp(front, back, 1.0 - (1.0 - t) * (1.0 - t));
        std::vector<dvec3> row;
        for (int k = 0; k <= kAround; ++k) row.push_back(shipmesh::canopyGlassPoint(measures, z, -1.0 + 2.0 * k / kAround));
        grid.push_back(std::move(row));
    }
    for (int i = 0; i < kAlong; ++i)
        for (int k = 0; k < kAround; ++k) {
            const dvec3* corner[4] = {&grid[size_t(i)][size_t(k)], &grid[size_t(i)][size_t(k + 1)], &grid[size_t(i + 1)][size_t(k + 1)], &grid[size_t(i + 1)][size_t(k)]};
            const double uv[4][2] = {{double(k) / kAround, double(i) / kAlong}, {double(k + 1) / kAround, double(i) / kAlong}, {double(k + 1) / kAround, double(i + 1) / kAlong},
                                     {double(k) / kAround, double(i + 1) / kAlong}};
            for (int c : {0, 1, 2, 0, 2, 3}) {
                const dvec3& q = *corner[c];
                // The glass's own normal there, from the grid round it, into the room.
                const size_t gi = size_t(i + (c >= 2 ? 1 : 0)), gk = size_t(k + (c == 1 || c == 2 ? 1 : 0));
                const dvec3 du = grid[gi][std::min(gk + 1, size_t(kAround))] - grid[gi][gk == 0 ? 0 : gk - 1];
                const dvec3 dz = grid[std::min(gi + 1, size_t(kAlong))][gk] - grid[gi == 0 ? 0 : gi - 1][gk];
                dvec3 in = normalize(cross(du, dz));
                if (dot(in, intoRoom(q)) < 0) in = -in;
                // The grime gathers at the foot only: elsewhere the edge of the grid is no edge of the glass.
                const double footEdge = std::min(uv[c][0], 1.0 - uv[c][0]);
                out.push_back({float(q.x), float(q.y), float(q.z), float(in.x), float(in.y), float(in.z), float(q.x + 0.4 * q.z), float(q.y - 0.6 * q.z), 0.0f, kGlassPart,
                               float(0.5 + 0.5 * std::min(footEdge * 8.0, 1.0)), 0.5f, 1.0f});
            }
        }
}

}  // namespace

Mesh buildMesh(ShipDesign design) {
    Mesh mesh;
    Builder m;
    const ShipMeasures& measures = shipMeasures(design);
    const bool bubble = measures.bubble != nullptr;
    if (bubble) buildBubble(m, measures);
    else {
        buildFrame(m);
        buildFramedShell(m);
    }
    buildDashboard(m, mesh.screens, mesh.accents);
    buildConsoles(m, mesh.accents);
    buildRoom(m);
    m.smooth();

    // The glass, drawn after everything else.
    mesh.glassStart = m.verts.size();
    if (bubble) {
        bubbleGlass(m.verts, measures);
        // The members' shadows: every other piece of each.
        for (const shipmesh::CanopyMember& member : shipmesh::canopyMembers(measures))
            for (size_t i = 0; i + 1 < member.points.size(); i += 2) {
                const dvec3 a = member.points[i], b = member.points[std::min(i + 2, member.points.size() - 1)];
                mesh.struts.push_back({float(a.x), float(a.y), float(a.z), float(0.5 * member.width)});
                mesh.struts.push_back({float(b.x), float(b.y), float(b.z), 0.0f});
            }
    } else {
        const dvec3 middle(0, 0.05, -0.35);
        for (const Pane& p : canopyPanes()) {
            const dvec3 centre = (p[0] + p[1] + p[2] + p[3]) * 0.25, n = normalize(cross(p[1] - p[0], p[3] - p[0]));
            const dvec3 across = normalize(p[1] - p[0]), rise = cross(n, across);
            const dvec3 inward = dot(n, middle - centre) > 0 ? n : -n;
            const double corner[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
            for (int i : {0, 1, 2, 0, 2, 3}) {
                const dvec3& q = p[size_t(i)];
                m.verts.push_back({float(q.x), float(q.y), float(q.z), float(inward.x), float(inward.y), float(inward.z), float(dot(q, across)), float(dot(q, rise)), 0.0f,
                                   kGlassPart, float(corner[i][0]), float(corner[i][1]), 1.0f});
            }
        }
    }
    mesh.verts = std::move(m.verts);
    return mesh;
}

}  // namespace wx::cockpit
