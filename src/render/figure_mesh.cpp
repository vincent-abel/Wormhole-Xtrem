#include "render/figure_mesh.h"

#include <algorithm>
#include <cmath>
#include <functional>

namespace wx {

const dvec3 kFigureJoints[kFigureBones] = {
    {0.0, 0.95, 0.0},                                  // pelvis
    {0.0, 1.06, -0.01},                                // chest: turns about the small of the back
    {0.0, 1.50, 0.0},                                  // head: about the neck
    {0.185, 1.415, 0.0},  {-0.185, 1.415, 0.0},        // upper arms: shoulders
    {0.215, 1.135, -0.005}, {-0.215, 1.135, -0.005},   // forearms: elbows
    {kFigureHipHalfM, 0.92, 0.0}, {-kFigureHipHalfM, 0.92, 0.0},      // thighs: hips
    {kFigureHipHalfM, 0.50, 0.0}, {-kFigureHipHalfM, 0.50, 0.0},      // shins: knees
    {kFigureHipHalfM, kFigureAnkleM, 0.0}, {-kFigureHipHalfM, kFigureAnkleM, 0.0},   // feet: ankles
};
const dvec3 kFigureWristL{0.235, 0.885, 0.02};
const dvec3 kFigureHeadCentre{0.0, 1.640, 0.012};

namespace {

double smooth(double a, double b, double x) { return smoothstep(a, b, x); }
double gauss(double d2, double sigma) { return std::exp(-d2 / (2.0 * sigma * sigma)); }

// A curve through the rows of a table {y, values...}: smooth, and it does not overshoot much.
struct Profile {
    std::vector<std::vector<double>> rows;
    double at(double y, size_t column) const {
        if (y <= rows.front()[0]) return rows.front()[column];
        if (y >= rows.back()[0]) return rows.back()[column];
        size_t i = 1;
        while (rows[i][0] < y) ++i;
        const auto v = [&](long k) { return rows[size_t(std::clamp<long>(k, 0, long(rows.size()) - 1))][column]; };
        const double t = (y - rows[i - 1][0]) / (rows[i][0] - rows[i - 1][0]);
        const double p0 = v(long(i) - 2), p1 = v(long(i) - 1), p2 = v(long(i)), p3 = v(long(i) + 1);
        // Catmull-Rom with the tangents halved, which keeps bulges where the table puts them.
        const double m1 = 0.35 * (p2 - p0), m2 = 0.35 * (p3 - p1);
        const double t2 = t * t, t3 = t2 * t;
        return (2 * t3 - 3 * t2 + 1) * p1 + (t3 - 2 * t2 + t) * m1 + (-2 * t3 + 3 * t2) * p2 + (t3 - t2) * m2;
    }
};

struct Skin {
    int boneA = 0, boneB = 0;
    double weight = 0;
};
struct Point {
    dvec3 p;
    Skin skin;
    int material = kSkin;
    double shade = 1;
    double u = 0, v = 0;
};

class Builder {
public:
    // A sheet of points P(t, a) for t in 0..1 and a round the part (closed) or across it (open),
    // joined into triangles. Normals are measured on the surface itself; `inside(t)` is a point they
    // must point away from.
    void sheet(int nt, int na, bool closed, const std::function<Point(double, double)>& at, const std::function<dvec3(double)>& inside) {
        const size_t base = mesh.vertices.size();
        const int columns = closed ? na : na + 1;
        for (int i = 0; i <= nt; ++i)
            for (int j = 0; j < columns; ++j) {
                const double t = double(i) / nt, a = double(j) / na;
                const Point q = at(t, a);
                const double e = 1e-3;
                const dvec3 dt = at(std::min(t + e, 1.0), a).p - at(std::max(t - e, 0.0), a).p;
                const dvec3 da = closed ? at(t, a + e).p - at(t, a - e).p : at(t, std::min(a + e, 1.0)).p - at(t, std::max(a - e, 0.0)).p;
                dvec3 n = cross(dt, da);
                const dvec3 out = q.p - inside(t);
                if (length(n) < 1e-12) n = out;       // the tip of a closed end
                n = normalize(n);
                if (dot(n, out) < 0) n = -n;
                mesh.vertices.push_back({float(q.p.x), float(q.p.y), float(q.p.z), float(n.x), float(n.y), float(n.z), float(q.skin.boneA),
                                         float(q.skin.boneB), float(q.skin.weight), float(q.material), float(q.shade), float(q.u), float(q.v)});
            }
        for (int i = 0; i < nt; ++i)
            for (int j = 0; j < na; ++j) {
                const uint32_t a = uint32_t(base + size_t(i) * size_t(columns) + size_t(j));
                const uint32_t b = uint32_t(base + size_t(i) * size_t(columns) + size_t((j + 1) % columns));
                const uint32_t c = a + uint32_t(columns), d = b + uint32_t(columns);
                mesh.indices.insert(mesh.indices.end(), {a, b, d, a, d, c});
            }
    }
    FigureMesh mesh;
};

// Position of a point of a superellipse of half axes (a, f in front, b behind), `squareness` 2 for an ellipse.
dvec3 section(double angle, double a, double front, double back, double squareness) {
    const double c = std::cos(angle), s = std::sin(angle);
    const double k = 2.0 / squareness;
    const double x = a * (c < 0 ? -1 : 1) * std::pow(std::fabs(c), k), z = (s > 0 ? front : back) * (s < 0 ? -1 : 1) * std::pow(std::fabs(s), k);
    return {x, 0, z};
}

// An orthonormal pair across an axis: `side` as close to +x as the axis allows, and `fore` across both.
void frame(const dvec3& axis, dvec3& side, dvec3& fore) {
    side = normalize(dvec3(1, 0, 0) - axis * axis.x);
    fore = normalize(cross(side, axis));
    if (fore.z < 0) fore = -fore;
}

}  // namespace

FigureMesh buildFigure(int variant, int lod) {
    const bool woman = variant >= 2, coat = variant == 1, dress = variant == 3, longHair = variant == 2;
    // Detail: columns round a part and rows along it, per level.
    const double detail = lod == 0 ? 1.0 : (lod == 1 ? 0.5 : 0.22);
    auto count = [&](int full, int least) { return std::max(least, int(std::lround(full * detail))); };
    Builder b;
    const double two_pi = 2 * kPi;

    // Trunk: from the crotch to the top of the neck. {height, half width, depth in front, depth behind}.
    const Profile trunk = woman
        ? Profile{{{0.795, 0.015, 0.015, 0.015}, {0.82, 0.100, 0.070, 0.085}, {0.86, 0.156, 0.096, 0.118}, {0.93, 0.172, 0.100, 0.124},
                   {1.00, 0.150, 0.096, 0.104}, {1.06, 0.126, 0.092, 0.088}, {1.15, 0.136, 0.100, 0.090}, {1.25, 0.154, 0.128, 0.098},
                   {1.31, 0.170, 0.124, 0.102}, {1.38, 0.184, 0.098, 0.100}, {1.42, 0.182, 0.086, 0.094}, {1.445, 0.130, 0.070, 0.084},
                   {1.47, 0.070, 0.054, 0.066}, {1.50, 0.049, 0.048, 0.054}, {1.55, 0.046, 0.046, 0.050}}}
        : Profile{{{0.795, 0.015, 0.015, 0.015}, {0.82, 0.100, 0.070, 0.080}, {0.86, 0.150, 0.098, 0.112}, {0.93, 0.165, 0.104, 0.120},
                   {1.00, 0.158, 0.104, 0.108}, {1.07, 0.150, 0.106, 0.098}, {1.16, 0.160, 0.112, 0.100}, {1.26, 0.178, 0.122, 0.108},
                   {1.34, 0.190, 0.118, 0.112}, {1.40, 0.192, 0.100, 0.108}, {1.44, 0.150, 0.080, 0.095}, {1.47, 0.085, 0.062, 0.075},
                   {1.50, 0.056, 0.054, 0.060}, {1.55, 0.052, 0.052, 0.056}}};
    const double beltY = dress ? 0.0 : 0.985, pad = coat ? 0.014 : 0.0;
    b.sheet(count(44, 9), count(40, 10), true,
            [&](double t, double a) {
                // More rows where the shape changes fastest: the shoulders and the neck.
                const double y = 0.795 + (1.55 - 0.795) * (0.75 * t + 0.25 * t * t * (3 - 2 * t));
                const double grow = y > 1.0 && y < 1.44 ? pad : 0.0;
                dvec3 p = section(a * two_pi, trunk.at(y, 1) + grow, trunk.at(y, 2) + grow, trunk.at(y, 3) + grow, y > 1.45 ? 2.0 : 2.5);
                p.y = y;
                // The spine's curve: the loins hollow, the chest forward.
                p.z += -0.012 * gauss((y - 1.08) * (y - 1.08), 0.10) + 0.006 * gauss((y - 1.30) * (y - 1.30), 0.10);
                Point q;
                q.p = p;
                q.skin = y < 1.46 ? Skin{kPelvis, kChest, smooth(0.98, 1.16, y)} : Skin{kChest, kHead, smooth(1.46, 1.55, y)};
                q.material = y > 1.468 ? kSkin : (y < beltY ? kLegwear : kTop);
                q.shade = 1.0 - 0.28 * smooth(0.12, 0.17, std::fabs(p.x)) * smooth(1.40, 1.30, y) * smooth(1.02, 1.12, y) - 0.25 * smooth(1.50, 1.46, y) * smooth(1.42, 1.46, y);
                q.u = y;
                q.v = a * two_pi * 0.15;
                return q;
            },
            [](double t) { return dvec3(0, 0.82 + 0.70 * t, 0); });

    // Head. Directions are measured from its centre: d.z > 0 is the face.
    const double headScale = woman ? 0.955 : 1.0;
    auto headRadius = [&](const dvec3& d) {
        double rx = 0.076, ry = 0.112, rz = 0.094;
        // Jaw: the head narrows below the cheeks, less so for a man; the chin comes forward a little.
        const double low = smooth(0.0, -0.9, d.y);
        rx *= 1.0 - (woman ? 0.36 : 0.28) * low;
        rz *= 1.0 - 0.10 * low * (d.z < 0 ? 1.0 : 0.3);
        if (d.z < 0) rz *= 1.06;                                  // the back of the skull
        const double base = 1.0 / std::sqrt(d.x * d.x / (rx * rx) + d.y * d.y / (ry * ry) + d.z * d.z / (rz * rz));
        double r = base;
        if (d.z > 0) {
            auto bump = [&](double x, double y, double sx, double sy) {
                const double ex = (d.x - x) / sx, ey = (d.y - y) / sy;
                return std::exp(-0.5 * (ex * ex + ey * ey));
            };
            const double face = smooth(0.25, 0.7, d.z);
            r += face * (0.0200 * bump(0, -0.16, 0.10, 0.20) * (woman ? 0.8 : 1.0)      // nose
                         + 0.0055 * bump(0, -0.30, 0.13, 0.07)                           // tip and nostrils
                         + 0.0040 * bump(0, 0.20, 0.55, 0.07) * (woman ? 0.5 : 1.0)     // brow
                         - 0.0060 * (bump(0.33, 0.06, 0.13, 0.09) + bump(-0.33, 0.06, 0.13, 0.09))   // eye sockets
                         + 0.0045 * bump(0, -0.50, 0.20, 0.06)                           // lips
                         - 0.0025 * bump(0, -0.62, 0.22, 0.05)                           // under the lip
                         + 0.0050 * bump(0, -0.80, 0.22, 0.12)                           // chin
                         + 0.0030 * (bump(0.52, -0.12, 0.18, 0.14) + bump(-0.52, -0.12, 0.18, 0.14)));   // cheekbones
        }
        // Ears.
        const double ear = std::exp(-0.5 * (std::pow((std::fabs(d.x) - 0.985) / 0.10, 2) + std::pow((d.y + 0.03) / 0.20, 2) + std::pow((d.z + 0.10) / 0.16, 2)));
        r += 0.016 * ear;
        return r * headScale;
    };
    auto headPoint = [&](double t, double a, double grow) {
        const double lat = -kPi / 2 + kPi * t, lon = a * two_pi;
        const dvec3 d(std::cos(lat) * std::sin(lon), std::sin(lat), std::cos(lat) * std::cos(lon));
        return std::pair<dvec3, dvec3>(kFigureHeadCentre + d * (headRadius(d) + grow), d);
    };
    b.sheet(count(34, 6), count(44, 8), true,
            [&](double t, double a) {
                const auto [p, d] = headPoint(t, a, 0.0);
                Point q;
                q.p = p;
                q.skin = {kHead, kHead, 0};
                q.material = kFace;
                q.shade = 1.0 - 0.30 * smooth(-0.55, -0.95, d.y);
                return q;
            },
            [](double) { return kFigureHeadCentre; });
    // Hair: a shell over the scalp, above a hairline that is high on the forehead, runs over the ears
    // and comes down on the nape; its thickness varies, as locks do.
    auto hairline = [&](const dvec3& d) {
        const double front = smooth(-0.2, 0.6, d.z);
        return 0.02 + 0.50 * front - 0.42 * smooth(0.1, -0.8, d.z) + (longHair || dress ? -0.05 : 0.0);
    };
    if (lod < 2) {
        b.sheet(count(34, 6), count(44, 8), true,
                [&](double t, double a) {
                    auto [p, d] = headPoint(t, a, 0.0);
                    const double in = smooth(hairline(d) - 0.10, hairline(d) + 0.10, d.y);
                    const double locks = 0.5 + 0.5 * std::sin(a * two_pi * 23.0 + std::sin(t * 31.0) * 2.0);
                    const double thick = (woman ? 0.016 : 0.011) + 0.004 * locks;
                    p = kFigureHeadCentre + d * (headRadius(d) + thick * in - 0.006 * (1.0 - in));
                    Point q;
                    q.p = p;
                    q.skin = {kHead, kHead, 0};
                    q.material = kHair;
                    q.u = t;
                    q.v = a;
                    return q;
                },
                [](double) { return kFigureHeadCentre; });
        if (longHair) {
            // Long hair: a curtain from the crown down to the shoulder blades, round the back and the sides.
            b.sheet(count(22, 5), count(34, 8), false,
                    [&](double t, double a) {
                        const double across = (a - 0.5) * 2.0;                         // -1 and 1 at the temples, 0 at the nape
                        const double lon = kPi + across * 1.62;
                        // Longest down the middle of the back, shorter towards the face, where it frames the cheeks.
                        const double fall = (0.25 + 0.13 * (1.0 - across * across)) * t;
                        const double y = 1.715 - fall;
                        const double locks = 0.5 + 0.5 * std::sin(a * 61.0 + t * 3.0);
                        const double wave = 0.004 * std::sin(t * 11.0 + a * 9.0) * smooth(0.2, 0.6, t);
                        const double spread = 0.094 + 0.026 * smooth(0.0, 0.5, t) + 0.004 * locks + wave - 0.020 * smooth(0.72, 1.0, t);
                        dvec3 p(std::sin(lon) * spread * 0.92, y, std::cos(lon) * spread + 0.005);
                        p.z -= 0.035 * smooth(0.45, 1.0, t) * smooth(0.0, 1.0, -std::cos(lon));     // it lies on the back
                        Point q;
                        q.p = p;
                        q.skin = {kHead, kChest, 0.75 * smooth(0.45, 1.0, t)};
                        q.material = kHair;
                        q.shade = 1.0 - 0.2 * t;
                        q.u = t;
                        q.v = a;
                        return q;
                    },
                    [](double t) { return dvec3(0, 1.715 - 0.30 * t, 0.01); });
        }
        if (dress) {
            // A bun at the back of the head.
            b.sheet(count(12, 4), count(16, 6), true,
                    [&](double t, double a) {
                        const double lat = -kPi / 2 + kPi * t, lon = a * two_pi;
                        const dvec3 d(std::cos(lat) * std::sin(lon), std::sin(lat), std::cos(lat) * std::cos(lon));
                        Point q;
                        q.p = dvec3(0, 1.715, -0.088) + d * (0.044 + 0.003 * std::sin(lon * 9.0 + lat * 5.0));
                        q.skin = {kHead, kHead, 0};
                        q.material = kHair;
                        q.u = t;
                        q.v = a;
                        return q;
                    },
                    [](double) { return dvec3(0, 1.715, -0.088); });
        }
    }

    // A limb between joints: a tube whose radii follow a table {position along it 0..1, half width, half depth}.
    auto tube = [&](const dvec3& from, const dvec3& to, const Profile& radii, int rows, int columns, bool closeStart, bool closeEnd,
                    const std::function<void(double, double, const dvec3&, Point&)>& dressPoint) {
        const dvec3 axis = normalize(to - from);
        dvec3 side, fore;
        frame(axis, side, fore);
        const double len = length(to - from);
        b.sheet(rows, columns, true,
                [&](double t, double a) {
                    double s = t, shrink = 1.0;
                    // A closed end is rounded: the last rows shrink like the end of an egg.
                    if (closeStart && t < 0.12) shrink = std::sqrt(std::max(0.0, 1.0 - std::pow(1.0 - t / 0.12, 2)));
                    if (closeEnd && t > 0.88) shrink = std::sqrt(std::max(0.0, 1.0 - std::pow((t - 0.88) / 0.12, 2)));
                    const double angle = a * two_pi;
                    const dvec3 ring = side * (radii.at(s, 1) * std::cos(angle)) + fore * (radii.at(s, 2) * std::sin(angle));
                    Point q;
                    q.p = from + axis * (len * s) + ring * shrink;
                    q.u = len * s;
                    q.v = angle * 0.05;
                    dressPoint(s, angle, ring, q);
                    return q;
                },
                [&](double t) { return from + axis * (len * clampd(t, 0.05, 0.95)); });
    };

    const double sleeve = coat ? 0.013 : 0.005, cuff = woman ? 0.9 : 1.0;
    for (int side = 0; side < 2; ++side) {
        const double sx = side == 0 ? 1.0 : -1.0;
        auto mirror = [&](const dvec3& p) { return dvec3(p.x * sx, p.y, p.z); };
        const int upper = kUpperArmL + side, fore = kForearmL + side, thigh = kThighL + side, shin = kShinL + side, foot = kFootL + side;
        const dvec3 shoulder = mirror(kFigureJoints[kUpperArmL]), elbow = mirror(kFigureJoints[kForearmL]), wrist = mirror(kFigureWristL);
        const dvec3 hip = mirror(kFigureJoints[kThighL]), knee = mirror(kFigureJoints[kShinL]), ankle = mirror(kFigureJoints[kFootL]);

        // Upper arm, from the top of the shoulder to a little past the elbow.
        const dvec3 armAxis = normalize(elbow - shoulder);
        const dvec3 armTop = shoulder - armAxis * 0.040 - dvec3(sx * 0.012, 0, 0), armEnd = elbow + armAxis * 0.03;
        const double armLen = length(armEnd - armTop);
        tube(armTop, armEnd, Profile{{{0.0, 0.040 * cuff + sleeve, 0.046 * cuff + sleeve}, {0.22, 0.047 * cuff + sleeve, 0.052 * cuff + sleeve},
                                      {0.50, 0.045 * cuff + sleeve, 0.049 * cuff + sleeve}, {0.85, 0.038 * cuff + sleeve, 0.040 * cuff + sleeve},
                                      {1.0, 0.037 * cuff + sleeve, 0.038 * cuff + sleeve}}},
             count(16, 4), count(22, 6), true, false, [&](double s, double, const dvec3& ring, Point& q) {
                 const double along = s * armLen - 0.050;                        // metres below the shoulder joint
                 const double toElbow = length(elbow - shoulder) - along;
                 q.skin = toElbow < 0.05 ? Skin{upper, fore, smooth(0.05, -0.05, toElbow)} : Skin{kChest, upper, smooth(-0.05, 0.06, along)};
                 q.material = kUpperSleeve;
                 q.shade = 1.0 - 0.30 * smooth(0.0, 0.03, -ring.x * sx) * smooth(0.28, 0.0, along);
             });
        // Forearm.
        const dvec3 foreAxis = normalize(wrist - elbow);
        tube(elbow - foreAxis * 0.035, wrist + foreAxis * 0.012,
             Profile{{{0.0, 0.037 * cuff + sleeve, 0.039 * cuff + sleeve}, {0.25, 0.040 * cuff + sleeve, 0.043 * cuff + sleeve},
                      {0.65, 0.032 * cuff + sleeve, 0.036 * cuff + sleeve}, {0.92, 0.024 * cuff + sleeve * 0.8, 0.029 * cuff + sleeve * 0.8},
                      {1.0, 0.023 * cuff, 0.028 * cuff}}},
             count(16, 4), count(22, 6), false, false, [&](double s, double, const dvec3& ring, Point& q) {
                 const double along = s * (length(wrist - elbow) + 0.047) - 0.035;
                 q.skin = Skin{upper, fore, smooth(-0.05, 0.05, along)};
                 q.material = kForearmSleeve;
                 q.shade = 1.0 - 0.18 * smooth(0.0, 0.03, -ring.x * sx);
             });
        // Hand: the palm faces the thigh; four fingers a little curled, and the thumb in front.
        if (lod < 2) {
            const dvec3 down = foreAxis, palm(-sx, 0, 0), width = normalize(cross(palm, down) * sx);   // width points forward
            auto ellipsoid = [&](const dvec3& centre, double thick, double wide, double longR, int rows, int columns) {
                b.sheet(rows, columns, true,
                        [&](double t, double a) {
                            const double lat = -kPi / 2 + kPi * t, lon = a * two_pi;
                            Point q;
                            q.p = centre + down * (-longR * std::sin(lat)) + palm * (thick * std::cos(lat) * std::cos(lon)) + width * (wide * std::cos(lat) * std::sin(lon));
                            q.skin = {fore, fore, 0};
                            q.material = kSkin;
                            return q;
                        },
                        [&](double) { return centre; });
            };
            auto finger = [&](const dvec3& from, const dvec3& to, double r0, double r1, int rows, int columns) {
                tube(from, to, Profile{{{0.0, r0, r0}, {0.8, r1, r1}, {1.0, r1 * 0.9, r1 * 0.9}}}, rows, columns, false, true,
                     [&](double, double, const dvec3&, Point& q) { q.skin = {fore, fore, 0}; q.material = kSkin; });
            };
            if (lod == 0) {
                ellipsoid(wrist + down * 0.048, 0.0125 * cuff, 0.040 * cuff, 0.050, 10, 16);
                const double offsets[4] = {0.028, 0.0095, -0.009, -0.0265}, lengths[4] = {0.058, 0.068, 0.064, 0.050};
                for (int f = 0; f < 4; ++f) {
                    const dvec3 knuckle = wrist + down * 0.088 + width * (offsets[f] * cuff);
                    const dvec3 middle = knuckle + normalize(down + palm * 0.22) * (lengths[f] * 0.55);
                    const dvec3 tip = middle + normalize(down + palm * 0.75) * (lengths[f] * 0.50);
                    finger(knuckle - down * 0.006, middle, 0.0090 * cuff, 0.0082 * cuff, 5, 10);
                    finger(middle - down * 0.003, tip, 0.0084 * cuff, 0.0072 * cuff, 6, 10);
                }
                const dvec3 thumb = wrist + down * 0.030 + width * 0.030 + palm * 0.004;
                finger(thumb, thumb + normalize(down * 0.75 + width * 0.55 + palm * 0.35) * 0.056, 0.0115 * cuff, 0.0090 * cuff, 8, 10);
            } else {
                ellipsoid(wrist + down * 0.075, 0.014, 0.040, 0.082, 6, 8);     // seen from afar: a mitten
            }
        }

        // Thigh and shin. Trousers hang straighter than the leg inside them; a dress leaves the legs bare.
        const bool bare = dress;
        const double cloth = bare ? 0.0 : (woman ? 0.006 : 0.011);
        tube(hip + dvec3(0, 0.03, 0), knee - dvec3(0, 0.03, 0),
             Profile{{{0.0, 0.086 + cloth, 0.094 + cloth}, {0.30, 0.083 + cloth, 0.090 + cloth}, {0.65, 0.066 + cloth, 0.072 + cloth},
                      {1.0, 0.053 + cloth * 1.3, 0.057 + cloth * 1.3}}},
             count(20, 4), count(26, 6), false, false, [&](double s, double, const dvec3& ring, Point& q) {
                 const double y = q.p.y;
                 q.skin = y < 0.55 ? Skin{thigh, shin, smooth(0.55, 0.45, y)} : Skin{thigh, kPelvis, 0.55 * smooth(0.84, 0.96, y)};
                 q.material = bare ? kSkin : kLegwear;
                 q.shade = 1.0 - 0.32 * smooth(0.0, 0.03, -ring.x * sx) * smooth(0.50, 0.80, y) - (bare ? 0.25 * smooth(0.55, 0.75, y) : 0.0);
                 (void)s;
             });
        tube(knee + dvec3(0, 0.035, 0), ankle + dvec3(0, bare ? -0.02 : 0.005, 0),
             Profile{{{0.0, 0.053 + cloth * 1.3, 0.057 + cloth * 1.3}, {0.28, 0.054 + cloth, 0.060 + cloth}, {0.70, 0.040 + cloth * 1.6, 0.044 + cloth * 1.6},
                      {1.0, 0.033 + cloth * 2.2, 0.038 + cloth * 2.2}}},
             count(20, 4), count(26, 6), false, false, [&](double s, double angle, const dvec3&, Point& q) {
                 // The calf swells behind the leg.
                 q.p.z -= 0.012 * gauss((s - 0.3) * (s - 0.3), 0.18) * (bare ? 1.0 : 0.5) * std::max(0.0, -std::sin(angle));
                 const double y = q.p.y;
                 q.skin = y > 0.45 ? Skin{thigh, shin, smooth(0.55, 0.45, y)} : Skin{shin, foot, bare ? smooth(0.13, 0.06, y) : 0.0};
                 q.material = bare ? kSkin : kLegwear;
             });
        // Shoe: a flat sole, a rounded toe, and a collar round the ankle.
        b.sheet(count(18, 4), count(22, 6), true,
                [&](double t, double a) {
                    const double z = -0.072 + 0.265 * t;                               // heel to toe
                    const double ends = std::sqrt(std::max(0.0, 1.0 - std::pow(2.0 * t - 1.0, 6)));
                    const double halfW = (0.036 + 0.013 * smooth(0.0, 0.62, t) - 0.008 * smooth(0.7, 1.0, t)) * ends * (woman ? 0.9 : 1.0);
                    const double top = (0.112 * smooth(0.50, 0.18, t) + 0.052 * smooth(0.25, 0.45, t) * smooth(1.25, 0.5, t) + 0.026) * (0.35 + 0.65 * ends);
                    const double c = std::cos(a * two_pi), s = std::sin(a * two_pi);
                    Point q;
                    q.p = dvec3(ankle.x + halfW * (c < 0 ? -1 : 1) * std::pow(std::fabs(c), 0.8), s > 0 ? top * std::pow(s, 0.75) : 0.0, ankle.z + z);
                    q.skin = {foot, foot, 0};
                    q.material = kShoe;
                    q.shade = s > 0 ? 1.0 : 0.5;
                    q.u = z;
                    q.v = a;
                    return q;
                },
                [&](double t) { return dvec3(ankle.x, 0.03, ankle.z - 0.072 + 0.265 * clampd(t, 0.1, 0.9)); });
    }

    // What hangs from the waist: the skirt of a dress, or the tails of a coat. It follows the pelvis,
    // and in front and behind a little of each leg, so a stride pushes it out instead of going through it.
    if (dress || coat) {
        const double top = dress ? 1.03 : 1.04, hem = dress ? 0.50 : 0.70;
        b.sheet(count(22, 5), count(48, 10), true,
                [&](double t, double a) {
                    const double y = top + (hem - top) * t, angle = a * two_pi;
                    const double flare = dress ? smooth(0.0, 1.0, t) : 0.25 * t;
                    const double folds = dress ? 1.0 + 0.055 * t * std::sin(angle * 9.0) + 0.025 * t * std::sin(angle * 17.0 + 1.0) : 1.0 + 0.015 * t * std::sin(angle * 7.0);
                    const double grow = coat ? 0.016 : 0.004;
                    const double halfW = (trunk.at(std::max(y, 0.90), 1) + grow + 0.085 * flare * (dress ? 1.0 : 0.3)) * folds;
                    const double front = (trunk.at(std::max(y, 0.90), 2) + grow + 0.095 * flare * (dress ? 1.0 : 0.25)) * folds;
                    const double back = (trunk.at(std::max(y, 0.90), 3) + grow + 0.085 * flare * (dress ? 1.0 : 0.25)) * folds;
                    dvec3 p = section(angle, halfW, front, back, 2.3);
                    p.y = y;
                    Point q;
                    q.p = p;
                    const int leg = p.x > 0 ? kThighL : kThighR;
                    q.skin = {kPelvis, leg, (dress ? 0.60 : 0.50) * t * t * smooth(0.02, 0.10, std::fabs(p.x)) * (0.35 + 0.65 * std::fabs(std::sin(angle)))};
                    q.material = kSkirt;
                    q.shade = 1.0 - 0.12 * t;
                    q.u = y;
                    q.v = angle * 0.2;
                    return q;
                },
                [&](double t) { return dvec3(0, top + (hem - top) * t, 0); });
    }
    return b.mesh;
}

}  // namespace wx
