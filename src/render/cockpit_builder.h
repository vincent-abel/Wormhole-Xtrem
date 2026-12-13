// What the rooms of the cockpit are built with: frames, rounded outlines and the builder that lofts,
// sweeps and smooths their bodies. render/cockpit_mesh.cpp builds the modern and the classic room with
// it, render/cockpit_runic.cpp the runic one. No graphics here.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <unordered_map>
#include <vector>

#include "core/hash.h"
#include "core/math.h"
#include "render/cockpit_mesh.h"

namespace wx::cockpit {

struct Color {
    float r, g, b;
};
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
inline Frame frameAt(const dvec3& o, const dvec3& z, const dvec3& y) {
    Frame f;
    f.o = o;
    f.az = normalize(z);
    f.ay = normalize(y - f.az * dot(y, f.az));
    f.ax = cross(f.ay, f.az);
    return f;
}
inline dvec3 lerp3(const dvec3& a, const dvec3& b, double t) { return a + (b - a) * t; }

// The outline of a rectangle with rounded corners, anticlockwise from the right: each point with the
// way the outline faces there. Every corner has `segments` + 1 points, even when it is sharp, so that
// outlines of one count can be joined.
struct OutlinePoint {
    double x, y, nx, ny;
};
inline std::vector<OutlinePoint> roundedRect(double hw, double hh, double r, int segments) {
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

inline Section circle(double z, double r) { return {z, 0, 0, r, r, r}; }

// Which way is into the room from a point of a bubble canopy's glass: towards the canopy's axis, a
// little under the sill.
inline dvec3 intoRoom(const dvec3& p) { return normalize(dvec3(0.0, -0.40, p.z) - p); }

// The runic room (render/cockpit_runic.cpp), everything in it but the glass: the room, the middles of
// its displays and its lamps.
void buildRunicRoom(Builder& m, const ShipMeasures& measures, Mesh& mesh);

}  // namespace wx::cockpit
