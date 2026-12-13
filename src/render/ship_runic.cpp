// The runic design of the player's ship (render/ship_design.h): a broad hammer of a head whose arms
// sweep back, carried on a slender neck before a long sculpted body with a crest along its back, the
// whole one seamless skin of brushed silver alloy. The skin is cut by recessed channels with blue
// light in their floors, laid in great plates that overlap like scales above and in strakes like the
// planks of a longship below; knotwork and signs are engraved on its bands. Three drives glow in rings
// at the stern, and it stands on four folding pylons.
//
// The hull is given as a field: at every point, about how far the skin is (negative inside). The field
// is turned into triangles by a net over a grid, then cut finer where the skin bends or is carved, and
// every vertex is laid on the skin itself with the field's own normal.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <unordered_map>

#include "render/runic_glsl.h"
#include "render/ship_mesh.h"

namespace wx::shipmesh {

namespace {

constexpr const ShipMeasures& kShip = kRunicShip;
// The zones of this design's livery after the shared ones (render/ship_mesh.h): the head, and the drives.
constexpr float kHeadZone = 4.0f, kDriveZone = 5.0f;
constexpr Color kAlloy{0.60f, 0.63f, 0.68f}, kAlloyDark{0.30f, 0.32f, 0.36f}, kIce{0.35f, 0.70f, 1.0f};

// ---- The measures of the hull ----

// A curve read from a table, so that the field can ask for it often.
class Table {
public:
    Table(std::vector<Point> points) : from_(points.front()[0]) {
        const double to = points.back()[0];
        const Curve curve(std::move(points));
        const int n = int((to - from_) / kStep) + 2;
        for (int i = 0; i <= n; ++i) v_.push_back(curve(from_ + i * kStep));
    }
    double operator()(double x) const {
        const double t = std::clamp((x - from_) / kStep, 0.0, double(v_.size()) - 1.001);
        const size_t i = size_t(t);
        return v_[i] + (v_[i + 1] - v_[i]) * (t - double(i));
    }

private:
    static constexpr double kStep = 0.02;
    double from_;
    std::vector<double> v_;
};

// The head, in sections across its arms: where its leading and trailing edges are, the height of its
// middle, and how thick it is above and below that. The arms sweep back and droop a little, and
// swell again towards their ends, whose faces are those of the hammer.
constexpr double kHeadTip = 9.42;
double headFront(double ax) {
    static const Table t({{0.0, -23.15}, {1.5, -23.02}, {3.5, -22.40}, {5.5, -21.45}, {7.5, -20.45}, {9.0, -19.85}, {10.0, -19.6}});
    return t(ax);
}
double headBack(double ax) {
    static const Table t({{0.0, -11.60}, {1.5, -12.10}, {3.2, -13.10}, {5.0, -13.45}, {7.0, -12.60}, {8.6, -11.35}, {10.0, -10.7}});
    return t(ax);
}
double headMiddle(double ax) {
    static const Table t({{0.0, 1.32}, {3.0, 1.26}, {6.0, 1.10}, {10.0, 0.92}});
    return t(ax);
}
double headAbove(double ax) {
    static const Table t({{0.0, 1.06}, {2.5, 1.10}, {5.0, 1.10}, {7.0, 1.26}, {8.6, 1.46}, {10.0, 1.52}});
    return t(ax);
}
double headBelow(double ax) {
    static const Table t({{0.0, 1.50}, {2.5, 1.38}, {5.0, 1.12}, {7.0, 1.24}, {8.6, 1.50}, {10.0, 1.58}});
    return t(ax);
}
// The body and the neck before it, along the ship: the height of the middle, the half width, the
// height above the middle and the depth under it.
struct Section {
    double middle, half, above, below;
};
constexpr double kBodyZ0 = -15.0, kTransomZ = 19.4;
Section bodyAt(double z) {
    static const Table middle({{-15.0, 1.36}, {-8.0, 1.40}, {0.0, 1.36}, {20.0, 1.45}});
    static const Table half({{-15.0, 2.10}, {-12.0, 1.72}, {-9.0, 1.28}, {-6.5, 1.20}, {-4.2, 1.50}, {-1.8, 2.45}, {1.2, 3.20}, {5.0, 3.60}, {9.0, 3.55}, {13.0, 3.15}, {17.0, 2.60}, {20.0, 2.15}});
    static const Table above({{-15.0, 1.10}, {-12.0, 1.20}, {-8.0, 1.38}, {-5.0, 1.62}, {-2.0, 2.10}, {1.5, 2.62}, {6.0, 3.05}, {11.0, 3.20}, {16.0, 3.10}, {20.0, 2.75}});
    static const Table below({{-15.0, 1.30}, {-11.0, 1.32}, {-8.0, 1.22}, {-5.0, 1.30}, {-2.0, 1.62}, {2.0, 1.84}, {8.0, 1.95}, {14.0, 1.85}, {20.0, 1.50}});
    return {middle(z), half(z), above(z), below(z)};
}
// The crest: a ridge that runs from the canopy's glass down the neck and up along the back to the
// stern, where it stands highest and is cut back like a stern post.
constexpr double kCrestZ1 = 22.6;
double crestTop(double z) {
    static const Table t({{-14.6, 4.04}, {-13.4, 3.92}, {-11.0, 3.38}, {-8.5, 3.06}, {-6.0, 3.12}, {-3.0, 3.60}, {1.0, 4.26}, {6.0, 4.82}, {11.0, 5.20}, {16.0, 5.62}, {20.0, 6.12}, {22.6, 6.50}});
    return t(z);
}
double crestHalf(double z) {
    static const Table t({{-14.6, 1.30}, {-13.4, 1.12}, {-11.5, 0.74}, {-9.0, 0.50}, {-4.0, 0.46}, {4.0, 0.50}, {14.0, 0.52}, {20.0, 0.50}, {22.6, 0.46}});
    return t(z);
}
// The haunches, round the two main drives: swellings that grow out of the body's flanks.
constexpr double kHaunchX = kShip.engines[1].x, kHaunchY = kShip.engines[1].y, kHaunchZ1 = 20.75;
double haunchR(double z) {
    static const Table t({{2.0, 0.30}, {5.0, 0.95}, {9.0, 1.46}, {13.0, 1.72}, {17.0, 1.74}, {21.0, 1.52}});
    return t(z);
}
double haunchX(double z) {
    static const Table t({{2.0, 2.30}, {9.0, 2.55}, {15.0, 2.45}, {20.0, kHaunchX}, {21.0, kHaunchX}});
    return t(z);
}

// The canopy over the pilot: kRunicCanopy's glass, standing on a flat-topped rise of the head; aft of
// it the crest takes over its line.
constexpr size_t kCanopyCount = std::size(kRunicCanopy);
constexpr double kGlassZ0 = kCockpitEyeZ + kRunicCanopy[0].z, kGlassZ1 = kCockpitEyeZ + kRunicCanopy[kCanopyCount - 1].z;
constexpr double kRiseZ0 = kCockpitEyeZ - 4.4, kRiseZ1 = kGlassZ1 + 3.4;
double glassFoot(double z) { return canopy::sillAt(z) - 0.02; }
double glassHalf(double z) {
    static const Table t([] {
        std::vector<Point> p;
        for (const CanopySection& c : kRunicCanopy) p.push_back({c.z, c.halfWidth});
        return p;
    }());
    return t(z);
}
double sillAt(double z) { return kCockpitEyeY + glassFoot(z - kCockpitEyeZ) + 0.02; }

// ---- The field ----

double superellipse(double x, double y, double w, double h, double n) {
    if (w < 1e-4 || h < 1e-4) return std::hypot(x, y) + 0.5;
    const double u = std::fabs(x) / w + 1e-12, v = std::fabs(y) / h + 1e-12;
    const double su = std::pow(u, n), sv = std::pow(v, n), r = std::pow(su + sv, 1.0 / n);
    const double k = r / (su + sv), gx = k * su / u / w, gy = k * sv / v / h;
    return (r - 1.0) / std::max(std::hypot(gx, gy), 1e-6);
}
// The union and the cut of two fields with a fillet `k` metres wide where they meet.
double blend(double a, double b, double k) {
    const double h = std::max(k - std::fabs(a - b), 0.0) / k;
    return std::min(a, b) - h * h * k * 0.25;
}
double carve(double a, double b, double k) { return -blend(-a, -b, k); }
double roundBox2(double x, double y, double hx, double hy, double r) {
    const double qx = std::fabs(x) - hx + r, qy = std::fabs(y) - hy + r;
    return std::hypot(std::max(qx, 0.0), std::max(qy, 0.0)) + std::min(std::max(qx, qy), 0.0) - r;
}

double headField(double ax, double y, double z) {
    const double u = std::min(ax, 9.9), z0 = headFront(u), z1 = headBack(u), mid = lerp(z0, z1, 0.56);
    const double dz = z - mid, dy = y - headMiddle(u), half = dz < 0 ? mid - z0 : z1 - mid, h = dy > 0 ? headAbove(u) : headBelow(u);
    const double n = dz < 0 ? 2.05 : 2.7;
    const double body = superellipse(dz, dy, half, h, n);
    // The faces at the ends of the arms, a little proud in their middle.
    const double face = ax - (kHeadTip - 0.010 * dz * dz - 0.05 * dy * dy);
    return carve(body, face, 1.15);
}
// The gallery in either side of the neck: a long recess in which the light of the core is seen
// between ribs.
constexpr double kGalleryZ = -7.1, kGalleryHalf = 3.0, kGalleryY = 1.36, kGalleryHigh = 0.56, kGalleryFloor = 0.62;
double galleryEdge(double y, double z) { return roundBox2(z - kGalleryZ, y - kGalleryY, kGalleryHalf, kGalleryHigh, 0.55); }

struct Field {
    double head, body, haunch, hull;
};
// `carved`: with the gallery's recess and the drives' openings.
Field fieldAt(double x, double y, double z, bool carved = true) {
    const double ax = std::fabs(x);
    Field f{1e3, 1e3, 1e3, 1e3};
    if (z < -5.5) f.head = headField(ax, y, z);
    if (z > kBodyZ0) {
        const Section s = bodyAt(z);
        const double dy = y - s.middle;
        double b = superellipse(ax, dy, s.half, dy > 0 ? s.above : s.below, dy > 0 ? 2.15 : 2.5);
        b = carve(b, z - (kTransomZ + 0.05 * dy), 1.1);
        // It fades out inside the head, so that the fillet between them ends softly.
        f.body = b + 2.6 * smoothstep(-10.8, kBodyZ0, z);
    }
    // The rise under the glass, flat at its sill, and what leads up to it.
    if (z >= kRiseZ0 && z <= kRiseZ1) {
        double top, half;
        if (z < kGlassZ0) {
            const double t = std::sin(0.5 * kPi * (z - kRiseZ0) / (kGlassZ0 - kRiseZ0));
            top = lerp(1.00, sillAt(kGlassZ0), t);
            half = lerp(0.25, glassHalf(kRunicCanopy[0].z) + 0.16, std::sqrt(t));
        } else if (z <= kGlassZ1) {
            top = sillAt(z);
            half = glassHalf(z - kCockpitEyeZ) + 0.16;
        } else {
            const double t = (z - kGlassZ1) / (kRiseZ1 - kGlassZ1), fall = t * t * (3 - 2 * t);
            top = lerp(sillAt(kGlassZ1), 1.2, fall);
            half = lerp(glassHalf(kRunicCanopy[kCanopyCount - 1].z) + 0.16, 0.5, fall);
        }
        const double qx = ax - (half - 0.12), qy = y - (top - 0.12);
        const double plinth = std::hypot(std::max(qx, 0.0), std::max(qy, 0.0)) + std::min(std::max(qx, qy), 0.0) - 0.12;
        // It fades in and out at its ends, so that no ledge is left there.
        const double fade = 2.5 * (1.0 - smoothstep(kRiseZ0, kRiseZ0 + 0.9, z)) + 2.5 * smoothstep(kRiseZ1 - 1.2, kRiseZ1, z);
        f.head = blend(f.head, std::max(plinth, 0.6 - y) + fade, 0.65);
    }
    double hull = blend(f.head, f.body, 2.0);
    if (z > 1.0) {
        const double r = haunchR(z);
        f.haunch = carve(superellipse(std::sqrt(ax * ax + 0.12) - haunchX(z), y - kHaunchY, r, r, 2.15), z - kHaunchZ1, 0.5);
        hull = blend(hull, f.haunch, 1.0);
    }
    // The crest, from just inside the glass's open end.
    if (z >= kGlassZ1 - 0.6) {
        const double top = crestTop(z), half = crestHalf(z), base = z < -10.0 ? lerp(sillAt(kGlassZ1) - 0.05, 1.9, smoothstep(kGlassZ1, -10.0, z)) : 1.9;
        double crest = superellipse(ax, y - base, half, std::max(top - base, 0.2), lerp(2.0, 1.75, smoothstep(-12.0, 4.0, z)));
        crest = std::max(crest, base - 0.4 - y);
        // Cut back at the stern on a slant.
        crest = carve(crest, (z - (17.9 + 0.95 * (y - 1.9))) * 0.72, 0.35);
        crest = carve(crest, kGlassZ1 - 0.02 - z, 0.10);
        hull = blend(hull, crest, lerp(0.12, 1.5, smoothstep(kGlassZ1 + 0.3, -9.0, z)));
    }
    if (carved) {
        const double edge = galleryEdge(y, z);
        if (edge < 0.4) {
            hull = carve(hull, -carve(edge, kGalleryFloor - ax, 0.22), 0.16);
        }
    }
    if (carved && z > 17.5) {
        // The openings in which the drives stand.
        const double r = std::hypot(ax - kHaunchX, y - kHaunchY) - 1.28;
        hull = carve(hull, -std::max(r, kHaunchZ1 - 1.25 - z), 0.14);
        const double r3 = std::hypot(ax, y - kShip.engines[2].y) - 0.80;
        hull = carve(hull, -std::max(r3, kTransomZ - 1.0 - z), 0.14);
    }
    f.hull = hull;
    return f;
}

// ---- What is carved in the skin ----

// The channels: how far (metres) a point of the skin is from the edge of the nearest one, negative in
// it. They are laid by their lines along the head and the body, and their floors glow.
constexpr double kWaistY = 1.30, kCrownX = 1.22;
constexpr double kPlateZ0 = -1.9, kPlateStep = 3.7, kPlateSweep = 0.62, kPlateThick = 0.085, kStrake = 0.50, kStrakeThick = 0.045;
// Under the hull: the ladder of light along the keel, from the neck to the stern, its two lines
// closer together along the slender neck; and the ring round the foot of each pylon.
constexpr double kKeelZ0 = -12.6, kKeelZ1 = 16.0, kCollarR = 0.85;
double keelX(double z);
double lineBox(double across, double halfWidth, double along0, double along1, double at) {      // a stretch of line with round ends
    const double beyond = std::max({along0 - at, at - along1, 0.0});
    return std::hypot(across, beyond) - halfWidth;
}
double channelAt(const dvec3& p, bool head) {
    const double ax = std::fabs(p.x);
    double d = 1.0;
    if (head) {
        const double u = std::min(ax, 9.9), fromFront = p.z - headFront(u), toBack = headBack(u) - p.z, dy = p.y - headMiddle(u);
        if (ax > kHeadTip - 0.55 && std::fabs(dy) < 1.3) {
            // On the faces of the hammer: a long ring.
            const double mid = lerp(headFront(9.4), headBack(9.4), 0.56);
            d = std::min(d, std::fabs(roundBox2(p.z - mid, dy, 2.75, 0.72, 0.70)) - 0.085);
        } else {
            // Above and below: one line along the leading edge, one along the trailing edge.
            if (std::fabs(dy) > 0.35) {
                // Measured square to the edge, which slants, so that they keep their width.
                const double slantFront = std::hypot(1.0, (headFront(u + 0.05) - headFront(u - 0.05)) / 0.1), slantBack = std::hypot(1.0, (headBack(u + 0.05) - headBack(u - 0.05)) / 0.1);
                d = std::min(d, lineBox((fromFront - 2.15) / slantFront, 0.10, 2.55, 8.3, ax));
                d = std::min(d, lineBox((toBack - 1.25) / slantBack, 0.10, 3.9, 8.3, ax));
            }
        }
        // Slit windows along the brow, in the upper part of the leading edge.
        if (fromFront < 2.0 && dy > 0) d = std::min(d, lineBox(dy - 0.40, 0.075, 0.9, 5.7, ax));
        // Underneath, a ring round the foot of each pylon.
        if (dy < -0.3) d = std::min(d, std::fabs(std::hypot(ax - kRunicFeet[1].x, p.z - kRunicFeet[1].z) - kCollarR) - 0.065);
        return d;
    }
    const Section s = bodyAt(p.z);
    const double h = p.y - s.middle;
    // Along the waist, where the upper shell meets the planks below it.
    if (ax > 0.45 * s.half) d = std::min(d, lineBox(p.y - kWaistY, 0.10, -2.4, 17.6, p.z));
    // Either side of the crest, from the neck to the stern, and two along the keel.
    if (h > 0.5) d = std::min(d, lineBox(ax - kCrownX, 0.085, -0.2, 17.2, p.z));
    if (h < -0.8) {
        // The keel's ladder: its two lines, and a rung across at each plate's aft edge.
        const double keel = keelX(p.z);
        d = std::min(d, lineBox(ax - keel, 0.085, kKeelZ0, kKeelZ1, p.z));
        const double rung = kPlateZ0 + std::round((p.z - kPlateZ0) / kPlateStep) * kPlateStep;
        if (rung > kKeelZ0 + 0.2 && rung < kKeelZ1 - 0.2) d = std::min(d, lineBox(p.z - rung, 0.07, -keel, keel, p.x));
        d = std::min(d, std::fabs(std::hypot(ax - kRunicFeet[3].x, p.z - kRunicFeet[3].z) - kCollarR) - 0.065);
    }
    return d;
}
double keelX(double z) { return std::min(0.80, 0.42 * bodyAt(z).half); }
// The plates of the upper shell: they overlap towards the stern, their edges swept back from the
// crest in chevrons; and the strakes below the waist. How far the skin stands out (metres).
double plateAlong(const dvec3& p) { return (p.z - kPlateSweep * std::sqrt(p.x * p.x + 0.05) - kPlateZ0) / kPlateStep; }
double stepUp(double t, double drop) {      // rises over 0..1, then falls back within `drop` on a soft bevel
    const double f = t - std::floor(t);
    return f < 1.0 - drop ? smoothstep(0.35, 1.0 - 1.2 * drop, f) : smoothstep(1.0, 1.0 - drop, f);
}
constexpr double kBandX0 = 6.15, kBandX1 = 7.05;      // the binding round each arm of the head
double raisedAt(const dvec3& p, bool head) {
    const double ax = std::fabs(p.x);
    if (head) {
        double out = 0.075 * smoothstep(kBandX0 - 0.04, kBandX0 + 0.12, ax) * (1.0 - smoothstep(kBandX1 - 0.12, kBandX1 + 0.04, ax));
        // Two long plates on either side of the brow, stepping down outwards.
        const double step = ax - (3.2 + 0.10 * (p.z + 17.5));
        out += 0.055 * smoothstep(-2.2, 0.0, step) * (1.0 - smoothstep(0.0, 0.24, step)) * smoothstep(1.6, 2.2, ax);
        return out;
    }
    const Section s = bodyAt(p.z);
    const double h = p.y - kWaistY;
    if (h > 0) {
        const double t = plateAlong(p), in = smoothstep(0.0, 0.25, t) * (1.0 - smoothstep(3.99, 4.0, t)) * smoothstep(0.15, 0.30, h) * smoothstep(kCrownX + 0.10, kCrownX + 0.24, ax);      // not over the crest
        return kPlateThick * stepUp(t, 0.042) * in;
    }
    const double down = -h - 0.14;
    if (down <= 0) return 0.0;
    // Between the keel's lines, plates that overlap towards the stern as those of the back do.
    const double keel = keelX(p.z);
    if (ax < keel && p.y < s.middle - 0.8) {
        const double in = smoothstep(kKeelZ0 + 0.3, kKeelZ0 + 0.9, p.z) * (1.0 - smoothstep(kKeelZ1 - 0.9, kKeelZ1 - 0.3, p.z)) * (1.0 - smoothstep(keel - 0.28, keel - 0.12, ax));
        return 0.06 * stepUp((p.z - kPlateZ0) / kPlateStep, 0.042) * in;
    }
    // The strakes, which leave the collar round the body's pylons bare.
    const double collar = std::hypot(ax - kRunicFeet[3].x, p.z - kRunicFeet[3].z);
    const double in = smoothstep(-2.6, -0.4, p.z) * (1.0 - smoothstep(15.5, 17.5, p.z)) * smoothstep(0.30, 0.46, std::fabs(p.x) / s.half) * smoothstep(0.0, 0.14, down) *
                      smoothstep(kCollarR + 0.35, kCollarR + 0.7, collar);
    return kStrakeThick * (1.0 - stepUp(1.0 - down / kStrake, 0.45)) * in;
}

bool onHead(const Field& f) { return f.head < f.body; }
// How far the skin is cut in (metres) at a point, its plates standing out counted as less.
double carvedAt(const dvec3& p, const Field& f) {
    const bool head = onHead(f);
    // Where head and body flow into each other, nothing is carved.
    const double calm = smoothstep(0.15, 0.8, std::fabs(f.head - f.body));
    const double d = channelAt(p, head);
    double depth = 0.10 * (1.0 - smoothstep(-0.075, 0.025, d));
    if (head && d < 0.05 && p.z - headFront(std::min(std::fabs(p.x), 9.9)) < 2.0) depth *= 0.75;
    return (depth - raisedAt(p, head)) * calm;
}
// The whole skin, carved; or, for the light mesh seen from far, the shape with its galleries and the
// drives' openings but without what is engraved, so that nothing large comes or goes between the two.
double skinField(const dvec3& p, bool fine) {
    const Field f = fieldAt(p.x, p.y, p.z, true);
    return !fine || std::fabs(f.hull) > 0.6 ? f.hull : f.hull + carvedAt(p, f);
}
dvec3 fieldNormal(const dvec3& p, bool fine, double e) {
    return normalize(dvec3(skinField({p.x + e, p.y, p.z}, fine) - skinField({p.x - e, p.y, p.z}, fine), skinField({p.x, p.y + e, p.z}, fine) - skinField({p.x, p.y - e, p.z}, fine),
                           skinField({p.x, p.y, p.z + e}, fine) - skinField({p.x, p.y, p.z - e}, fine)));
}

// ---- From the field to triangles ----

// The skin's right half (x >= 0); the left mirrors it.
struct Net {
    std::vector<dvec3> at, normal;
    std::vector<std::array<uint32_t, 3>> faces;
};
// Lays a point on the skin, and gives the normal there. A point of the middle plane stays in it.
void settle(dvec3& p, dvec3& n, bool fine) {
    const bool middle = p.x < 1e-9;
    const double e = fine ? 0.012 : 0.05;
    for (int k = 0; k < 4; ++k) {
        const double f0 = skinField(p, fine);
        const dvec3 g((skinField({p.x + e, p.y, p.z}, fine) - skinField({p.x - e, p.y, p.z}, fine)) / (2 * e), (skinField({p.x, p.y + e, p.z}, fine) - skinField({p.x, p.y - e, p.z}, fine)) / (2 * e),
                      (skinField({p.x, p.y, p.z + e}, fine) - skinField({p.x, p.y, p.z - e}, fine)) / (2 * e));
        const double g2 = std::max(dot(g, g), 0.25);
        dvec3 step = g * (f0 / g2);
        if (const double l = length(step); l > 0.08) step = step * (0.08 / l);
        p = p - step;
        if (middle) p.x = 0.0;
        if (std::fabs(f0) < 3e-4) break;
    }
    n = fieldNormal(p, fine, fine ? 0.008 : 0.05);
    if (middle) n = normalize(dvec3(0.0, n.y, n.z));
}
// `middle`: the width across of the cells next to the middle plane, finer than the others so that the
// crest's thin ridge is caught whole; they widen to `cell` from there.
Net buildNet(double cell, double middle, bool fine) {
    // The grid's corners: the first column of cells straddles the middle plane.
    constexpr double kY0 = -1.5, kY1 = 7.0, kZ0 = -23.6, kZ1 = 23.2;
    constexpr int kBlock = 6;
    std::vector<double> xs{-0.5 * middle, 0.5 * middle};
    for (double step = middle; xs.back() < 9.9 + cell; step = std::min(cell, step * 1.5)) xs.push_back(xs.back() + step);
    const int nx = int(xs.size()), ny = int((kY1 - kY0) / cell) + 2, nz = int((kZ1 - kZ0) / cell) + 2;
    auto corner = [&](int i, int j, int k) { return dvec3(xs[size_t(i)], kY0 + j * cell, kZ0 + k * cell); };
    auto index = [&](int i, int j, int k) { return (size_t(k) * size_t(ny) + size_t(j)) * size_t(nx) + size_t(i); };
    std::vector<float> value(size_t(nx) * size_t(ny) * size_t(nz));
    for (int k0 = 0; k0 < nz; k0 += kBlock)
        for (int j0 = 0; j0 < ny; j0 += kBlock)
            for (int i0 = 0; i0 < nx; i0 += kBlock) {
                // A block wholly away from the skin is not looked at closer.
                const double middle = skinField(corner(i0, j0, k0) + dvec3(1, 1, 1) * (0.5 * kBlock * cell), fine), reach = 1.9 * kBlock * cell;
                const bool far = std::fabs(middle) > reach;
                for (int k = k0; k < std::min(k0 + kBlock, nz); ++k)
                    for (int j = j0; j < std::min(j0 + kBlock, ny); ++j)
                        for (int i = i0; i < std::min(i0 + kBlock, nx); ++i) value[index(i, j, k)] = float(far ? middle : skinField(corner(i, j, k), fine));
            }
    Net net;
    std::vector<int32_t> vertex(value.size(), -1);
    for (int k = 0; k + 1 < nz; ++k)
        for (int j = 0; j + 1 < ny; ++j)
            for (int i = 0; i + 1 < nx; ++i) {
                float v[8];
                int inside = 0;
                for (int c = 0; c < 8; ++c) inside += (v[c] = value[index(i + (c & 1), j + (c >> 1 & 1), k + (c >> 2))]) < 0;
                if (inside == 0 || inside == 8) continue;
                dvec3 sum;
                int count = 0;
                for (int a = 0; a < 8; ++a)
                    for (int bit : {1, 2, 4}) {
                        const int b = a | bit;
                        if (b == a || (v[a] < 0) == (v[b] < 0)) continue;
                        const dvec3 pa = corner(i + (a & 1), j + (a >> 1 & 1), k + (a >> 2)), pb = corner(i + (b & 1), j + (b >> 1 & 1), k + (b >> 2));
                        sum += pa + (pb - pa) * double(v[a] / (v[a] - v[b]));
                        ++count;
                    }
                dvec3 p = sum / double(count), n;
                if (i == 0) p.x = 0.0;
                settle(p, n, fine);
                if (i > 0) p.x = std::max(p.x, 0.25 * middle);
                vertex[index(i, j, k)] = int32_t(net.at.size());
                net.at.push_back(p);
                net.normal.push_back(n);
            }
    auto quad = [&](std::array<int32_t, 4> q) {
        for (int32_t v : q)
            if (v < 0) return;
        // Cut along the diagonal whose ends face more alike.
        const std::array<uint32_t, 4> u{uint32_t(q[0]), uint32_t(q[1]), uint32_t(q[2]), uint32_t(q[3])};
        if (dot(net.normal[u[0]], net.normal[u[2]]) >= dot(net.normal[u[1]], net.normal[u[3]])) {
            net.faces.push_back({u[0], u[1], u[2]});
            net.faces.push_back({u[0], u[2], u[3]});
        } else {
            net.faces.push_back({u[1], u[2], u[3]});
            net.faces.push_back({u[1], u[3], u[0]});
        }
    };
    for (int k = 1; k + 1 < nz; ++k)
        for (int j = 1; j + 1 < ny; ++j)
            for (int i = 1; i + 1 < nx; ++i) {
                const bool in = value[index(i, j, k)] < 0;
                auto v = [&](int di, int dj, int dk) { return vertex[index(i - di, j - dj, k - dk)]; };
                if (in != (value[index(i + 1, j, k)] < 0)) quad({v(0, 1, 1), v(0, 0, 1), v(0, 0, 0), v(0, 1, 0)});
                if (in != (value[index(i, j + 1, k)] < 0)) quad({v(1, 0, 1), v(0, 0, 1), v(0, 0, 0), v(1, 0, 0)});
                if (in != (value[index(i, j, k + 1)] < 0)) quad({v(1, 1, 0), v(0, 1, 0), v(0, 0, 0), v(1, 0, 0)});
            }
    return net;
}
// Cuts in two the edges that stray from the skin or turn too far from end to end, and the faces with
// them, so that no gap opens: the mesh is fine where the skin is carved and bends, and only there.
void refine(Net& net, double stray, double turn, double shortest) {
    std::unordered_map<uint64_t, int32_t> cut;
    cut.reserve(net.faces.size() * 2);
    const double alike = std::cos(turn);
    auto half = [&](uint32_t a, uint32_t b) -> int32_t {
        const uint64_t key = uint64_t(std::min(a, b)) << 32 | std::max(a, b);
        if (const auto found = cut.find(key); found != cut.end()) return found->second;
        int32_t made = -1;
        const dvec3 pa = net.at[a], pb = net.at[b];
        if (length(pb - pa) > shortest) {
            dvec3 p = (pa + pb) * 0.5, n;
            const dvec3 middle = p;
            bool split = dot(net.normal[a], net.normal[b]) < alike;
            if (!split) {
                // Off the skin, or a step or a channel passes between the ends.
                const auto cutAt = [&](const dvec3& q) { return carvedAt(q, fieldAt(q.x, q.y, q.z, false)); };
                const double ca = cutAt(pa), cb = cutAt(pb);
                for (double t : {0.25, 0.5, 0.75}) split = split || std::fabs(cutAt(pa + (pb - pa) * t) - lerp(ca, cb, t)) > stray;
                split = split || std::fabs(skinField(p, true)) > stray;
            }
            // Or the skin faces another way half way along than its ends say: a highlight would show it.
            const bool asks = !split && length(pb - pa) > 2.0 * shortest;
            if (split || asks) settle(p, n, true);
            if (asks) split = dot(n, normalize(net.normal[a] + net.normal[b])) < 0.9992;
            if (split) {
                if (length(p - middle) > 0.5 * length(pb - pa)) {
                    p = middle;
                    n = normalize(net.normal[a] + net.normal[b]);
                }
                made = int32_t(net.at.size());
                net.at.push_back(p);
                net.normal.push_back(n);
            }
        }
        cut.emplace(key, made);
        return made;
    };
    std::vector<std::array<uint32_t, 3>> out;
    out.reserve(net.faces.size() * 2);
    for (const auto& face : net.faces) {
        std::array<uint32_t, 3> f = face;
        std::array<int32_t, 3> m{half(f[0], f[1]), half(f[1], f[2]), half(f[2], f[0])};
        const int count = (m[0] >= 0) + (m[1] >= 0) + (m[2] >= 0);
        if (count == 0) {
            out.push_back(f);
            continue;
        }
        if (count == 3) {
            const uint32_t a = uint32_t(m[0]), b = uint32_t(m[1]), c = uint32_t(m[2]);
            out.insert(out.end(), {{f[0], a, c}, {a, f[1], b}, {c, b, f[2]}, {a, b, c}});
            continue;
        }
        // Turned so that the first edge is cut, and with two the second as well.
        while (!(m[0] >= 0 && (count == 1 || m[1] >= 0))) {
            f = {f[1], f[2], f[0]};
            m = {m[1], m[2], m[0]};
        }
        const uint32_t a = uint32_t(m[0]);
        if (count == 1) {
            out.insert(out.end(), {{f[0], a, f[2]}, {a, f[1], f[2]}});
        } else {
            const uint32_t b = uint32_t(m[1]);
            out.push_back({a, f[1], b});
            if (length(net.at[f[0]] - net.at[b]) < length(net.at[a] - net.at[f[2]])) out.insert(out.end(), {{f[0], a, b}, {f[0], b, f[2]}});
            else out.insert(out.end(), {{f[0], a, f[2]}, {a, b, f[2]}});
        }
    }
    net.faces = std::move(out);
}

void buildHull(MeshBuilder& m, bool fine) {
    Net net = fine ? buildNet(0.17, 0.17, true) : buildNet(0.40, 0.10, false);
    if (fine) {
        refine(net, 0.008, 0.26, 0.09);
        refine(net, 0.008, 0.34, 0.055);
        refine(net, 0.006, 0.60, 0.034);
    }
    // For the livery: on the head, metres aft of the leading edge, metres over the arms' middle; on the
    // body the girth (0 on top, 1 under the keel) and metres over its middle; then how far the nearest
    // channel's edge is.
    bool head = false;
    m.extraAt = [&](const dvec3& p) {
        const double ax = std::min(std::fabs(p.x), 9.9), d = std::clamp(channelAt(p, head), -0.2, 1.0);
        if (head) return Extra{float(p.z - headFront(ax)), float(p.y - headMiddle(ax)), float(d), kHeadZone};
        const double y0 = bodyAt(p.z).middle;
        return Extra{float(std::atan2(p.x, p.y - y0) / kPi), float(p.y - y0), float(d), kBodyZone};
    };
    for (const auto& f : net.faces) {
        const dvec3 a = net.at[f[0]], b = net.at[f[1]], c = net.at[f[2]], na = net.normal[f[0]], nb = net.normal[f[1]], nc = net.normal[f[2]];
        const dvec3 centre = (a + b + c) / 3.0;
        head = onHead(fieldAt(centre.x, centre.y, centre.z, false));
        auto flip = [](const dvec3& v) { return dvec3(-v.x, v.y, v.z); };
        m.smoothFace(a, b, c, na, nb, nc, kAlloy, kHullPart);
        m.smoothFace(flip(a), flip(b), flip(c), flip(na), flip(nb), flip(nc), kAlloy, kHullPart);
    }
    m.extraAt = nullptr;
    m.extra = {0, 0, 0, kPlainZone};
}

// ---- What stands on the hull ----

// The height of the bare hull's upper or lower skin at (x, z), and the skin out of the flank at (y, z).
double hullEdge(const dvec3& from, const dvec3& dir, double reach) {
    double t = 0.0;
    while (t < reach && fieldAt(from.x + dir.x * t, from.y + dir.y * t, from.z + dir.z * t, false).hull > 0) t += 0.04;
    double lo = std::max(t - 0.04, 0.0), hi = t;
    for (int k = 0; k < 24; ++k) {
        const double mid = 0.5 * (lo + hi);
        (fieldAt(from.x + dir.x * mid, from.y + dir.y * mid, from.z + dir.z * mid, false).hull > 0 ? lo : hi) = mid;
    }
    return 0.5 * (lo + hi);
}
double hullTop(double x, double z) { return 8.0 - hullEdge({x, 8.0, z}, {0, -1, 0}, 10.0); }
double hullBottom(double x, double z) { return -3.0 + hullEdge({x, -3.0, z}, {0, 1, 0}, 10.0); }
double hullSide(double y, double z) { return 11.0 - hullEdge({11.0, y, z}, {-1, 0, 0}, 11.0); }
Frame onSkin(const dvec3& p) {
    Frame f;
    f.o = p;
    f.ay = fieldNormal(p, false, 0.01);
    const dvec3 aft = std::fabs(f.ay.z) < 0.9 ? dvec3(0, 0, 1) : dvec3(0, 1, 0);
    f.az = normalize(aft - f.ay * dot(aft, f.ay));
    f.ax = cross(f.ay, f.az);
    return f;
}

// The door, on the right flank above the waist, and the ramp let down from its sill.
constexpr double kDoorHalf = 0.62, kDoorZ0 = kShip.doorZ - kDoorHalf, kDoorZ1 = kShip.doorZ + kDoorHalf, kDoorSill = 0.16, kDoorHead = 1.72;
constexpr double kRampAngle = 0.60, kRampStow = 2.85, kRampShort = 0.5;
Point rampHinge() {
    const double y = bodyAt(kShip.doorZ).middle + kDoorSill;
    return {hullSide(y, kShip.doorZ) - 0.04, y};
}
// The pylons' feet: two under the arms of the head, two under the body.
constexpr double kPylonHeadX = kRunicFeet[1].x, kPylonHeadZ = kRunicFeet[1].z, kPylonBodyX = kRunicFeet[3].x, kPylonBodyZ = kRunicFeet[3].z;

// A pylon: a blade of alloy that narrows to an ankle and spreads into a round foot, light in a ring
// round the foot and in a slit down its sides. It swings up about its top, forwards or aft.
void buildPylon(MeshBuilder& m, double x, double z, double swing, bool fine) {
    const double topY = hullBottom(x, z) + 0.22, length = topY - kGroundY;
    m.extraAt = nullptr;
    const Extra moves{float(topY), float(z), float(swing), 0.0f}, lit{float(topY), float(z), float(swing), 1.0f};
    m.extra = moves;
    const Frame down{{x, topY, z}, {1, 0, 0}, {0, 0, -1}, {0, -1, 0}};
    const int corners = m.corners, sides = fine ? 56 : 12;
    m.corners = fine ? 10 : 2;
    // The blade: its section an oval, long along the ship; it leans out of the hull in a flare.
    std::vector<Ring> rings;
    const int steps = fine ? 26 : 5;
    for (int k = 0; k <= steps; ++k) {
        const double t = double(k) / steps, d = t * (length - 0.16);
        const double flare = std::pow(1.0 - t, 3.0), ankle = smoothstep(0.70, 1.0, t);
        const double hx = 0.15 + 0.17 * flare + 0.16 * ankle * ankle, hz = 0.30 + 0.34 * flare - 0.07 * smoothstep(0.2, 0.75, t) + 0.20 * ankle * ankle;
        rings.push_back({d, {{hx, hz}, {-hx, hz}, {-hx, -hz}, {hx, -hz}}, 0.98 * std::min(hx, hz)});
    }
    m.loft(rings, kAlloy, down, kGearPart, false, true);
    m.corners = corners;
    // The foot: a low dome with a ring of light let into it and a dark sole.
    const double g = length;
    m.revolve(down, {{g - 0.30, 0.0}, {g - 0.30, 0.30}, {g - 0.27, 0.42}, {g - 0.21, 0.56}, {g - 0.165, 0.64}}, kAlloy, kGearPart, sides);
    m.revolve(down, {{g - 0.165, 0.64}, {g - 0.145, 0.645}}, kAlloyDark, kGearPart, sides);
    m.extra = lit;
    m.revolve(down, {{g - 0.145, 0.645}, {g - 0.130, 0.695}}, {0.10f, 0.26f, 0.42f}, kGearPart, sides);
    m.extra = moves;
    m.revolve(down, {{g - 0.130, 0.695}, {g - 0.155, 0.70}, {g - 0.13, 0.80}, {g - 0.08, 0.87}, {g - 0.035, 0.89}, {g, 0.86}}, kAlloy, kGearPart, sides);
    m.revolve(down, {{g, 0.86}, {g, 0.0}}, kDarkSteel, kGearPart, sides);
    if (!fine) return;
    // Slits of light down the outer and the inner side of the blade.
    for (double side : {-1.0, 1.0}) {
        m.extra = lit;
        m.loft({rectangle(0.42, side * 0.185, 0.0, 0.022, 0.024, 0.016), rectangle(0.62, side * 0.158, 0.0, 0.016, 0.030, 0.014), rectangle(length - 0.62, side * 0.150, 0.0, 0.012, 0.030, 0.012),
                rectangle(length - 0.48, side * 0.160, 0.0, 0.012, 0.018, 0.010)},
               Color{0.10f, 0.26f, 0.42f}, down, kGearPart, true, true);
        m.extra = moves;
    }
    // The collar it stands in: a ring that overlaps the skin.
    m.revolve(down, {{0.10, 0.78}, {0.215, 0.80}, {0.270, 0.76}, {0.285, 0.70}, {0.245, 0.64}, {0.16, 0.60}}, kAlloyDark, kGearPart, sides);
}

// What is seen in the gallery in a side of the neck: the core, a rod of light along its floor with
// collars round it, and before it blades of alloy bent like the side they belong to.
void buildGallery(MeshBuilder& m, double side) {
    const double coreX = kGalleryFloor + 0.13, z0 = kGalleryZ - kGalleryHalf + 0.22, z1 = kGalleryZ + kGalleryHalf - 0.22;
    const Frame axis{{side * coreX, kGalleryY, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    m.extraAt = nullptr;
    m.extra = {0.0f, 0.70f, 1.0f, kDriveZone};      // it burns with the rings of the drives
    m.revolve(axis, {{z0, 0.085}, {z1, 0.085}}, kAlloy, kHullPart, 28);
    m.extra = {0, 0, 0, kPlainZone};
    for (int k = 0; k <= 7; ++k) {
        const double z = lerp(z0, z1, k / 7.0);
        m.revolve(axis, {{z - 0.10, 0.08}, {z - 0.085, 0.135}, {z - 0.05, 0.155}, {z + 0.05, 0.155}, {z + 0.085, 0.135}, {z + 0.10, 0.08}}, kAlloyDark, kHullPart, 28);
    }
    constexpr int kBlades = 6, kUp = 22, kRound = 20;
    for (int b = 0; b < kBlades; ++b) {
        const double z = kGalleryZ + (b - 0.5 * (kBlades - 1)) * 0.86;
        std::vector<std::vector<dvec3>> rows;
        for (int i = 0; i <= kUp; ++i) {
            const double y = kGalleryY + lerp(-kGalleryHigh - 0.12, kGalleryHigh + 0.12, double(i) / kUp);
            // Thin in the middle, spreading into the rim above and below; leaning aft as it goes in.
            const double out = hullSide(y, z) - 0.055, deep = 0.17, e = std::pow(std::fabs(y - kGalleryY) / kGalleryHigh, 3.0), thick = 0.075 + 0.07 * std::min(e, 1.3);
            std::vector<dvec3> row;
            for (int k = 0; k < kRound; ++k) {
                const double a = 2 * kPi * k / kRound, u = std::cos(a), v = std::sin(a);
                const double su = std::copysign(std::pow(std::fabs(u), 0.7), u), sv = std::copysign(std::pow(std::fabs(v), 0.7), v);
                const double x = out - deep + deep * su;
                row.push_back({side * x, y, z + thick * sv + 0.30 * (out - x)});
            }
            rows.push_back(std::move(row));
        }
        m.sweep(rows, kAlloy, kHullPart, true, true);
    }
}

// A drive: a ring of blue light floating in a round recess between a rim and a boss engraved with a
// threefold sign, vanes behind it. For the livery: the second number is how far out from the drive's
// axis (radii), the third what it is (0 alloy, 1 the ring of light, 2 the glowing floor).
void buildDrive(MeshBuilder& m, const ShipEngine& en, double floorZ, bool fine) {
    const Frame f{{en.x, en.y, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    const double r = en.r, mouth = en.z;
    const int sides = fine ? 96 : 20;
    auto mark = [&](float what) {
        m.extraAt = [=](const dvec3& p) {
            return Extra{float(std::atan2(p.y - en.y, p.x - en.x) / (2 * kPi) + 0.5), float(std::hypot(p.x - en.x, p.y - en.y) / r), what, kDriveZone};
        };
    };
    // The liner, stepped, from the mouth in to the floor.
    mark(0.0f);
    m.revolve(f, {{mouth - 0.30 * r, 1.17 * r}, {mouth - 0.06 * r, 1.155 * r}, {mouth, 1.11 * r}, {mouth - 0.02 * r, 1.05 * r}, {mouth - 0.16 * r, 1.01 * r}, {mouth - 0.20 * r, 0.985 * r},
                  {mouth - 0.42 * r, 0.97 * r}, {mouth - 0.46 * r, 0.94 * r}, {floorZ, 0.92 * r}},
              kAlloyDark, kHullPart, sides);
    mark(2.0f);
    m.revolve(f, {{floorZ, 0.92 * r}, {floorZ, 0.40 * r}}, kAlloyDark, kHullPart, sides);
    // The ring of light, a torus.
    mark(1.0f);
    std::vector<Point> torus;
    const int around = fine ? 18 : 6;
    for (int k = 0; k <= around; ++k) {
        const double a = -2 * kPi * k / around;
        torus.push_back({mouth - 0.36 * r + 0.075 * r * std::sin(a), 0.70 * r - 0.075 * r * std::cos(a)});
    }
    m.revolve(f, torus, kAlloy, kHullPart, sides);
    // The boss in the middle, a low dome with a collar.
    mark(0.0f);
    m.revolve(f, {{floorZ, 0.46 * r}, {mouth - 0.34 * r, 0.45 * r}, {mouth - 0.28 * r, 0.43 * r}, {mouth - 0.26 * r, 0.39 * r}, {mouth - 0.29 * r, 0.365 * r}, {mouth - 0.21 * r, 0.30 * r},
                  {mouth - 0.165 * r, 0.20 * r}, {mouth - 0.145 * r, 0.10 * r}, {mouth - 0.14 * r, 0.0}},
              kAlloy, kHullPart, sides);
    if (fine) {
        // Three arms that hold the ring, and thin vanes over the floor.
        for (int k = 0; k < 3; ++k) {
            const double a = kPi / 2 + 2 * kPi * k / 3;
            const dvec3 out(std::cos(a), std::sin(a), 0), across(-std::sin(a), std::cos(a), 0);
            m.box(Frame{f.o + out * (0.69 * r) + dvec3(0, 0, mouth - 0.42 * r), across, {0, 0, 1}, out}, {0.050 * r, 0.12 * r, 0.27 * r}, 0.03 * r, kAlloy, kHullPart);
        }
        for (int k = 0; k < 36; ++k) {
            const double a = 2 * kPi * (k + 0.5) / 36;
            const dvec3 out(std::cos(a), std::sin(a), 0), across(-std::sin(a), std::cos(a), 0), lean = normalize(across * 0.45 + dvec3(0, 0, 1));
            m.box(Frame{f.o + out * (0.69 * r) + dvec3(0, 0, floorZ + 0.07 * r), cross(lean, out), lean, out}, {0.008 * r, 0.07 * r, 0.23 * r}, 0.003 * r, kAlloyDark, kHullPart);
        }
    }
    m.extraAt = nullptr;
    m.extra = {0, 0, 0, kPlainZone};
}

std::vector<ShipVertex> buildShip(bool fine, std::vector<Lamp>* lamps, size_t* canopyStart) {
    MeshBuilder m;
    m.corners = fine ? 5 : 2;
    auto plain = [&] {
        m.extraAt = nullptr;
        m.extra = {0, 0, 0, kPlainZone};
    };
    auto lamp = [&](const dvec3& at, Color c, float mode, double size, double phase = 0.0) {
        if (lamps) lamps->push_back({float(at.x), float(at.y), float(at.z), c.r, c.g, c.b, float(size), mode, float(phase)});
    };
    // A light let into the skin: a long drop of glass in a thin rim, its frame's y out of the hull.
    auto light = [&](const Frame& f, double halfX, double halfZ, Color c, float mode, double size, double phase = 0.0) {
        plain();
        const int corners = m.corners;
        m.corners = fine ? 8 : 2;
        const Frame out{f.o, f.az, f.ax, f.ay};      // x along the light, y across it, z out of the skin
        auto oval = [&](double z, double grow) { return rectangle(z, 0, 0, halfZ + grow, halfX + grow, 0.96 * (halfX + grow)); };
        m.loft({oval(-0.05, 0.035), oval(0.012, 0.030), oval(0.022, 0.014), oval(0.010, 0.0)}, kAlloyDark, out, kMetalPart, false, false);
        m.extra = {mode, float(phase), 0, 0};
        m.loft({oval(-0.02, 0.0), oval(0.012, -0.004), oval(0.024, -0.35 * halfX), oval(0.028, -0.75 * halfX)}, c, out, kLightPart, false, true);
        m.corners = corners;
        lamp(f.o + f.ay * 0.05, c, mode, size, phase);
        plain();
    };

    buildHull(m, fine);
    for (int e = 0; e < kShip.engineCount; ++e) buildDrive(m, kShip.engines[e], e < 2 ? kHaunchZ1 - 1.22 : kTransomZ - 0.97, fine);
    if (fine) for (double side : {-1.0, 1.0}) buildGallery(m, side);
    plain();

    // The position lights at the ends of the arms, red to port, green to starboard; strobes aft on the
    // haunches, a white light on the stern post, landing lights under the arms, beacons above and below.
    for (double side : {-1.0, 1.0}) {
        auto mirror = [&](Frame f) {
            if (side < 0) {
                f.o.x = -f.o.x; f.ay.x = -f.ay.x; f.az.x = -f.az.x;
                f.ax = cross(f.ay, f.az);
            }
            return f;
        };
        const double y = headMiddle(9.3), z = headFront(9.3) + 0.95;
        light(mirror(onSkin({hullSide(y, z), y, z})), 0.07, 0.24, side < 0 ? kRed : kGreen, kSteadyLamp, 0.9);
        const double zb = headBack(9.3) - 0.55;
        light(mirror(onSkin({hullSide(y, zb), y, zb})), 0.06, 0.18, kWhite, kStrobeLamp, 2.0);
        light(mirror(onSkin({hullSide(kHaunchY + 0.5, 18.6), kHaunchY + 0.5, 18.6})), 0.06, 0.20, kWhite, kStrobeLamp, 2.0, 0.0);
        light(mirror(onSkin({7.9, hullBottom(7.9, -18.2), -18.2})), 0.11, 0.26, Color{0.80f, 0.92f, 1.0f}, kLandingLamp, 1.8);
        buildPylon(m, side * kPylonHeadX, kPylonHeadZ, -1.0, fine);
        buildPylon(m, side * kPylonBodyX, kPylonBodyZ, 1.0, fine);
        plain();
    }
    light(onSkin({0, hullTop(0, 9.0), 9.0}), 0.06, 0.20, kRed, kBeaconLamp, 2.2, 0.0);
    const double belly = kPlateZ0 + 1.5 * kPlateStep;      // in the middle of a plate of the keel's ladder
    light(onSkin({0, hullBottom(0, belly), belly}), 0.06, 0.20, kRed, kBeaconLamp, 2.2, 0.5);
    light(onSkin({0, hullTop(0, 20.9), 20.9}), 0.04, 0.16, kWhite, kSteadyLamp, 0.8);

    // The ramp, as it lies let down: one slab of alloy with rounded sides, shallow treads across it and
    // a line of light along either edge, a lip at its foot.
    {
        m.extraAt = nullptr;
        m.extra = {0, 0, 0, 0};
        const Point hinge = rampHinge();
        const dvec3 top(hinge[0], hinge[1], kShip.doorZ), dir(std::cos(kRampAngle), -std::sin(kRampAngle), 0), normal(std::sin(kRampAngle), std::cos(kRampAngle), 0);
        const double length = (hinge[1] - kGroundY) / std::sin(kRampAngle);
        auto at = [&](double along, double up, double across) { return Frame{top + dir * along + normal * up + dvec3(0, 0, across), {0, 0, 1}, normal, dir}; };
        const int corners = m.corners;
        m.corners = fine ? 6 : 2;
        m.box(at(0.5 * length, -0.08, 0), {kDoorHalf - 0.02, 0.07, 0.5 * length}, 0.06, kAlloyDark, kRampPart);
        for (double side : {-1.0, 1.0}) {
            m.box(at(0.5 * length, 0.0, side * (kDoorHalf - 0.05)), {0.045, 0.075, 0.5 * length - 0.02}, 0.04, kAlloy, kRampPart);
            if (fine) m.box(at(0.5 * length, 0.078, side * (kDoorHalf - 0.05)), {0.010, 0.004, 0.5 * length - 0.25}, 0.003, kIce, kRampPart);
        }
        const int treads = fine ? 20 : 0;
        for (int k = 1; k < treads; ++k) {
            // Level steps cut in the slab.
            const dvec3 p = top + dir * (length * k / treads) + normal * 0.015;
            m.box(p - dvec3(0.11, 0.022, kDoorHalf - 0.11), p + dvec3(0.11, 0.022, kDoorHalf - 0.11), 0.014, kAlloy, kRampPart);
        }
        const dvec3 foot = top + dir * length;
        m.box(foot + dvec3(-0.12, 0.0, -kDoorHalf), foot + dvec3(0.50, 0.05, kDoorHalf), 0.024, kAlloyDark, kRampPart);
        m.corners = corners;
        plain();
    }

    // The canopy's glass comes last, to be left out when the ship is seen from the pilot's seat.
    if (canopyStart) *canopyStart = m.verts.size();
    {
        std::vector<Ring> rings;
        // More sections than it is given by, so that the drop is round along the ship too.
        auto column = [](auto pick) {
            std::vector<Point> p;
            for (const CanopySection& c : kRunicCanopy) p.push_back({c.z, pick(c)});
            return Curve(p);
        };
        const Curve half = column([](const CanopySection& c) { return c.halfWidth; }), top = column([](const CanopySection& c) { return c.top; }),
                    halfTop = column([](const CanopySection& c) { return c.halfTop; }), rounding = column([](const CanopySection& c) { return c.rounding; });
        const int steps = fine ? 40 : 6;
        for (int k = 0; k <= steps; ++k) {
            const double z = lerp(kRunicCanopy[0].z, kRunicCanopy[kCanopyCount - 1].z, double(k) / steps), foot = glassFoot(z);
            rings.push_back(trapeze(kCockpitEyeZ + z, kCockpitEyeY + 0.5 * (top(z) + foot), halfTop(z), half(z), 0.5 * (top(z) - foot), rounding(z)));
        }
        const int corners = m.corners;
        m.corners = fine ? 14 : 3;
        m.loft(rings, kGlass, Frame{}, kGlassPart, true, false);
        m.corners = corners;
    }
    m.smooth();
    return std::move(m.verts);
}

// ---- The livery ----

const char* kPlating = R"(
        joint = vec2(1.0, 0.5);
        paint = kRunicAlloy;
        sheen = 0.40;
        float alloy = 1.0, hollow = 1.0, brushed = 1.0;      // how metallic, how deep in a recess, how much of the brushing shows
        float breath = 0.90 + 0.10 * sin(uTime * 0.7 + P.z * 0.22);
        vec3 ice = vec3(0.16, 0.52, 1.0) * breath * (0.75 + 0.55 * uThrust);
        float ax = abs(P.x), engraved = 0.0;                  // how deep an engraving is cut, 0 to 1
        if (zone < 0.5 || (zone > 3.5 && zone < 4.5)) {
            float d = vExtra.z;
            // The channels: dark walls, and the light in their floors.
            float floorLight = 1.0 - smoothstep(-0.066, -0.040, d), wall = 1.0 - smoothstep(-0.02, 0.035, d);
            hollow *= 1.0 - 0.45 * wall;
            paint = mix(paint, kRunicDark, wall * 0.8);
            glow += ice * floorLight * 1.15 + ice * 0.10 * wall;
            glow += ice * 0.035 * exp(-max(d, 0.0) * 9.0);      // what it throws on the skin beside it
            if (zone > 3.5) {
                // The head. s: metres aft of the leading edge; h: metres over the arms' middle.
                float s = vExtra.x, h = vExtra.y, up = step(0.0, h);
                // The slit windows along the brow: a warmer light behind glass, parted by posts.
                float brow = up * step(s, 2.0) * step(d, -0.03);
                glow = mix(glow, vec3(0.62, 0.80, 1.0) * 0.95 * smoothstep(0.02, 0.05, abs(fract(ax / 0.62) - 0.5) * 0.62), brow);
                // The binding round each arm: a braid between two fine lines.
                float band = between(BAND_X0 + 0.09, BAND_X1 - 0.09, ax);
                float across = (ax - 0.5 * (BAND_X0 + BAND_X1)) / 0.30;
                float alongArm = abs(nModel.z) > 0.8 ? P.y : P.z;
                float braid = runicBraid(vec2(alongArm / 0.30, across)) * step(abs(across), 1.0);
                float ground = band * (1.0 - braid);
                paint = mix(paint, kRunicDark * 1.3, ground * 0.75 * smoothstep(0.02, 0.06, d));
                relief += 0.014 * band * braid * near;
                lines = max(lines, stroke(abs(across) - 1.10, 0.008) * band);
                // Signs along the leading edge's plate, above, between its channel and the next plate.
                float row = (s - 2.62) / 0.15;
                float signs = runicSigns(vec2(ax / 0.30, row));
                engraved = max(engraved, (1.0 - smoothstep(0.11, 0.17, signs)) * step(abs(row), 1.0) * step(0.35, h) * between(3.5, 5.9, ax));
                // Seams: the plates' edges, and one along the arms under the brow.
                lines = max(lines, stroke(ax - (3.22 + 0.10 * (P.z + 17.5)), 0.010) * step(0.25, abs(h)));
                lines = max(lines, 0.8 * stroke(s - 4.6, 0.006) * between(3.4, BAND_X0, ax) * step(0.4, abs(h)));
                lines = max(lines, 0.8 * stroke(ax - 8.35, 0.006) * step(0.3, abs(h)));
                // On the hammer's faces, inside the ring: a braid lying along it, and a darker field.
                if (ax > FACE_X && abs(nModel.x) > 0.6) {
                    float field = roundBox(vec2(P.z - FACE_Z, h), vec2(2.20, 0.34), 0.33);
                    float inField = 1.0 - above(0.0, field);
                    float knot = runicBraid(vec2((P.z - FACE_Z) / 0.34, h / 0.30)) * step(abs(h), 0.30) * step(abs(P.z - FACE_Z), 2.0);
                    paint = mix(paint, kRunicDark * 1.3, inField * (1.0 - knot) * 0.75);
                    relief += 0.016 * inField * knot * near;
                    lines = max(lines, stroke(field, 0.010));
                }
                // Underneath: round the foot of each pylon, inside its ring of light, a collar of braid
                // between two fine lines, on a darker ground.
                if (h < -0.25) {
                    vec2 c = vec2(ax - PYLON_HEAD_X, P.z - PYLON_HEAD_Z);
                    float rc = length(c), inRing = between(COLLAR_R + 0.10, COLLAR_R + 0.46, rc);
                    float knot = runicBraid(vec2(atan(c.y, c.x) * (COLLAR_R + 0.28) / 0.20, (rc - COLLAR_R - 0.28) / 0.17));
                    paint = mix(paint, kRunicDark * 1.3, inRing * (1.0 - knot) * 0.75);
                    relief += 0.014 * inRing * knot * near;
                    lines = max(lines, stroke(rc - COLLAR_R - 0.10, 0.007) + stroke(rc - COLLAR_R - 0.46, 0.007));
                    // Signs along the leading edge's plate, as above.
                    engraved = max(engraved, (1.0 - smoothstep(0.11, 0.17, signs)) * step(abs(row), 1.0) * step(h, -0.35) * between(1.2, 3.4, ax));
                }
            } else {
                // The neck and the body. h: metres over the middle.
                float h = vExtra.y, g = abs(vExtra.x);
                float t = (P.z - PLATE_SWEEP * sqrt(P.x * P.x + 0.05) - PLATE_Z0) / PLATE_STEP;      // plates of the upper shell
                float shell = step(WAIST_Y + 0.18, P.y);
                float toEdge = (fract(t) - 1.0) * PLATE_STEP;                  // metres to the plate's aft edge (negative)
                float plated = shell * step(0.0, t) * step(t, 4.02);
                lines = max(lines, plated * stroke(toEdge + 0.004, 0.010) * step(CROWN_X + 0.20, ax));
                lines = max(lines, plated * 0.7 * stroke(toEdge + 0.62, 0.006) * step(CROWN_X + 0.16, ax));
                // Between that fine line and the edge, on every other plate signs, on the others a braid.
                float lane = (toEdge + 0.32) / 0.17, along = g * 3.1416 * 2.7 / 0.30;
                float inLane = plated * step(abs(lane), 1.0) * step(CROWN_X + 0.30, ax) * step(WAIST_Y + 0.42, P.y) * step(0.5, t);
                bool signed_ = mod(floor(t), 2.0) > 0.5;
                if (signed_) engraved = max(engraved, inLane * (1.0 - smoothstep(0.11, 0.17, runicSigns(vec2(along, lane)))));
                else {
                    float braid = runicBraid(vec2(along * 1.0, lane * 1.05));
                    paint = mix(paint, kRunicDark * 1.5, inLane * (1.0 - braid) * 0.6);
                    relief += 0.010 * inLane * braid * near;
                }
                // The galleries in the neck: the core's light on their floor, brightest along its middle.
                float gallery = roundBox(vec2(P.z - GALLERY_Z, P.y - GALLERY_Y), vec2(GALLERY_HALF, GALLERY_HIGH), 0.55);
                float inside_ = (1.0 - smoothstep(-0.10, 0.0, gallery)) * (1.0 - smoothstep(GALLERY_FLOOR + 0.02, GALLERY_FLOOR + 0.36, ax));
                hollow *= 1.0 - 0.6 * inside_;
                paint = mix(paint, kRunicDark, inside_ * 0.8);
                float onFloor = 1.0 - smoothstep(GALLERY_FLOOR + 0.02, GALLERY_FLOOR + 0.09, ax);
                float pulse = 0.75 + 0.25 * sin(P.z * 2.4 - uTime * 1.6);
                glow += ice * inside_ * (0.10 + onFloor * (0.25 + 1.1 * exp(-pow((P.y - GALLERY_Y) / 0.16, 2.0))) * pulse);
                lines = max(lines, stroke(gallery - 0.10, 0.008));
                // Under the keel, between the lines of its ladder: a braid down the middle of each plate,
                // a fine line either side of it, and the collars round the body's pylons.
                if (h < -0.6) {
                    float keel = step(KEEL_Z0 + 0.5, P.z) * step(P.z, KEEL_Z1 - 0.5), lane = P.x / 0.24;
                    float tk = (P.z - PLATE_Z0) / PLATE_STEP, toRung = abs(fract(tk + 0.5) - 0.5) * PLATE_STEP;
                    float strip = keel * step(abs(lane), 1.0) * smoothstep(0.22, 0.34, toRung);
                    float kb = runicBraid(vec2(P.z / 0.24, lane));
                    paint = mix(paint, kRunicDark * 1.5, strip * (1.0 - kb) * 0.6);
                    relief += 0.010 * strip * kb * near;
                    lines = max(lines, keel * smoothstep(0.22, 0.34, toRung) * stroke(abs(P.x) - 0.30, 0.006));
                    vec2 c = vec2(ax - PYLON_BODY_X, P.z - PYLON_BODY_Z);
                    float rc = length(c), inRing = between(COLLAR_R + 0.10, COLLAR_R + 0.46, rc);
                    float knot = runicBraid(vec2(atan(c.y, c.x) * (COLLAR_R + 0.28) / 0.20, (rc - COLLAR_R - 0.28) / 0.17));
                    paint = mix(paint, kRunicDark * 1.3, inRing * (1.0 - knot) * 0.75);
                    relief += 0.014 * inRing * knot * near;
                    lines = max(lines, stroke(rc - COLLAR_R - 0.10, 0.007) + stroke(rc - COLLAR_R - 0.46, 0.007));
                }
                // The strakes under the waist: a dark line under each plank's edge, rows of clench nails.
                float down = WAIST_Y - 0.14 - P.y;
                float planked = step(0.0, down) * smoothstep(-2.2, -0.6, P.z) * (1.0 - smoothstep(15.2, 16.8, P.z)) * step(nModel.y, 0.5);
                float f = fract(down / STRAKE), toPlank = min(f, 1.0 - f) * STRAKE;
                lines = max(lines, planked * 0.7 * stroke(toPlank, 0.008) * step(0.42, ax / 3.4));
                float nail = length(vec2((fract(P.z / 0.42) - 0.5) * 0.42, (f - 0.84) * STRAKE));
                relief += planked * near * 0.006 * (1.0 - smoothstep(0.016, 0.026, nail)) * step(0.42, ax / 3.4);
                // Seams round the neck, either end of the galleries, and down the haunches.
                lines = max(lines, 0.8 * (stroke(P.z + 11.1, 0.007) + stroke(P.z + 3.4, 0.007)));
                lines = max(lines, 0.9 * stroke(P.z - 17.6, 0.010));
                float ringBand = between(17.75, 18.25, P.z);
                float ringBraid = runicBraid(vec2(atan(P.y - DRIVE_Y, ax - DRIVE_X) * 1.6 / 0.23, (P.z - 18.0) / 0.22));
                float aft = ringBand * step(1.0, ax);
                paint = mix(paint, kRunicDark * 1.4, aft * (1.0 - ringBraid) * 0.7);
                relief += 0.012 * aft * ringBraid * near;
                lines = max(lines, 0.9 * stroke(P.z - 18.4, 0.010));
                if (P.x > 0.0 && h > 0.0) {
                    // The door: round-headed, a fine double line, a slit window and a sign under it.
                    vec2 q = vec2(P.z - 0.5 * (DOOR_Z0 + DOOR_Z1), h - 0.5 * (DOOR_SILL + DOOR_HEAD));
                    float door = roundBox(q, vec2(0.5 * (DOOR_Z1 - DOOR_Z0), 0.5 * (DOOR_HEAD - DOOR_SILL)), 0.5);
                    lines = max(lines, max(stroke(door, 0.011), 0.7 * stroke(door - 0.09, 0.005)));
                    float inDoor = 1.0 - above(0.0, door);
                    doorway = inDoor * smoothstep(0.03, 0.15, uRamp);
                    float slit = roundBox(q - vec2(0.0, 0.34), vec2(0.26, 0.035), 0.03);
                    glow += ice * 0.7 * (1.0 - above(0.0, slit));
                }
            }
            // An engraving: cut into the skin, darker, with a breath of light in it.
            engraved *= clamp(1.4 - dist / 160.0, 0.0, 1.0);
            paint = mix(paint, kRunicDark, engraved * 0.65);
            glow += ice * 0.16 * engraved;
            relief -= 0.010 * engraved * near;
        } else if (zone > 4.5) {
            // A drive. r: radii out from its axis; what: 0 alloy, 1 the ring of light, 2 the floor.
            float r = vExtra.y, what = vExtra.z;
            vec3 fire = max(uEngine.r, max(uEngine.g, uEngine.b)) * vec3(0.28, 0.66, 1.0);      // blue whatever its push
            float still = 0.10 + 0.25 * step(0.001, uEngine.b + uEngine.r);      // an ember when shut down, more at idle
            paint = mix(kRunicAlloy, kRunicDark, 0.45);
            if (what > 1.5) {
                paint = kRunicDark;
                hollow = 0.4;
                float swirl = 0.7 + 0.3 * sin(vExtra.x * 6.2832 * 9.0 + r * 9.0 - uTime * 3.0);
                glow += (ice * still + fire * 0.85 * swirl) * smoothstep(0.40, 0.66, r) * (1.0 - smoothstep(0.74, 0.95, r) * 0.6);
            } else if (what > 0.5) {
                glow += ice * (0.5 + 2.2 * still) + fire * 1.5 + vec3(dot(fire, vec3(0.30)));
            } else if (r < 0.44) {
                // The threefold sign on the boss: three arcs that pass through each other's middle.
                vec2 q = vec2(cos((vExtra.x - 0.5) * 6.2832), sin((vExtra.x - 0.5) * 6.2832)) * r;
                float sign_ = 1.0;
                for (int k = 0; k < 3; ++k) {
                    float a = 1.5708 + 2.0944 * float(k);
                    vec2 c = vec2(cos(a), sin(a)) * 0.115;
                    if (length(q) < 0.30) sign_ = min(sign_, abs(length(q - c) - 0.165));
                }
                float cut_ = (1.0 - smoothstep(0.012, 0.020, sign_)) * step(nModel.z * 2.0, 9.0) * step(0.4, nModel.z);
                paint = mix(kRunicAlloy, kRunicDark, cut_ * 0.7);
                glow += (ice * 0.35 + fire * 0.5) * cut_;
                relief -= 0.006 * cut_ * near;
            } else {
                // The liner catches the ring's light.
                glow += (ice * 0.10 * still + fire * 0.16) * smoothstep(1.16, 0.95, r);
            }
        } else {
            paint = vCol;
        }
)";

}  // namespace

ShipModel buildRunicShip() {
    ShipModel s;
    s.fine = buildShip(true, &s.lamps, &s.canopyStart);
    s.light = buildShip(false, nullptr, nullptr);
    const Point hinge = rampHinge();
    s.stairHingeX = hinge[0];
    s.stairHingeY = hinge[1];
    s.stairAngle = kRampAngle;
    s.stairStow = kRampStow;
    s.stairShort = kRampShort;
    s.livery = {{"DOOR_Z0", kDoorZ0}, {"DOOR_Z1", kDoorZ1}, {"DOOR_SILL", kDoorSill}, {"DOOR_HEAD", kDoorHead}, {"BAND_X0", kBandX0}, {"BAND_X1", kBandX1},
                {"FACE_X", kHeadTip - 0.55}, {"FACE_Z", lerp(headFront(9.4), headBack(9.4), 0.56)}, {"PLATE_Z0", kPlateZ0}, {"PLATE_STEP", kPlateStep}, {"PLATE_SWEEP", kPlateSweep},
                {"WAIST_Y", kWaistY}, {"CROWN_X", kCrownX}, {"STRAKE", kStrake}, {"GALLERY_Z", kGalleryZ}, {"GALLERY_HALF", kGalleryHalf}, {"GALLERY_Y", kGalleryY},
                {"GALLERY_HIGH", kGalleryHigh}, {"GALLERY_FLOOR", kGalleryFloor}, {"DRIVE_X", kHaunchX}, {"DRIVE_Y", kHaunchY},
                {"PYLON_HEAD_X", kPylonHeadX}, {"PYLON_HEAD_Z", kPylonHeadZ}, {"PYLON_BODY_X", kPylonBodyX}, {"PYLON_BODY_Z", kPylonBodyZ}, {"COLLAR_R", kCollarR},
                {"KEEL_Z0", kKeelZ0}, {"KEEL_Z1", kKeelZ1},
                // The skin is bare metal, kept clean: next to no wear.
                {"HULL_ALLOY", 0.72}, {"GLASS_FRAME_DARK", 1.0}, {"GROOVE_DEPTH", 0.0}, {"ODD_PANELS", 0.0}, {"BELL_INSIDE_SHADE", 0.32}, {"WEAR", 0.12}, {"BELL_SUN", 0.35}};
    s.vectors = {{"kRunicAlloy", "vec3(0.60, 0.635, 0.69)"}, {"kRunicDark", "vec3(0.11, 0.125, 0.15)"}};
    s.functions = kRunicGlsl;
    s.plating = kPlating;
    return s;
}

}  // namespace wx::shipmesh
