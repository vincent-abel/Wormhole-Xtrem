// The cockpit of the runic design: one skin of brushed alloy flows round the pilot, from the foot of
// the glass over the brow of the dashboard, down its face and over the knees to the floor, and along
// either side as a console. Dark crystals with the displays stand in it on low islands, stones that
// carry a lit sign lie in rows and rings, channels of blue light run its whole length, a braid is cut
// along the flanks between ribs like a ship's frames. The hands rest on two stones on domes, which are
// the throttle and the stick. Built round the same eyes, sills and hinges as the other rooms
// (render/cockpit_mesh.h).
#include <algorithm>
#include <cmath>
#include <vector>

#include "render/cockpit_builder.h"
#include "render/ship_mesh.h"

namespace wx::cockpit {

namespace {

using shipmesh::Curve;

constexpr Color kAlloy{0.50f, 0.53f, 0.58f}, kAlloyDark{0.17f, 0.185f, 0.215f}, kBasalt{0.030f, 0.033f, 0.040f}, kHide{0.030f, 0.042f, 0.062f}, kNone{0.0f, 0.0f, 0.0f},
    kIce{0.30f, 0.66f, 1.0f}, kPale{0.62f, 0.86f, 1.0f}, kCabinIce{0.62f, 0.84f, 1.0f};

// ---- The skin of the console

// The line the knees face, round the pilot: places along it are numbered from 0 in the middle ahead to
// 7 at the wall behind, negative on the left. Its x and z, and how high the brow stands over it.
constexpr double kEnd = 7.0;
double lineX(double q) {
    static const Curve c({{0, 0}, {1, 0.25}, {2, 0.48}, {3, 0.665}, {4, 0.765}, {5, 0.798}, {6, 0.80}, {7, 0.80}});
    return std::copysign(c(std::fabs(q)), q);
}
double lineZ(double q) {
    static const Curve c({{0, -0.880}, {1, -0.868}, {2, -0.745}, {3, -0.535}, {4, -0.27}, {5, 0.02}, {6, 0.48}, {7, 1.06}});
    return c(std::fabs(q));
}
double browY(double q) {
    static const Curve c({{0, -0.238}, {1, -0.228}, {1.8, -0.172}, {2.8, -0.160}, {3.8, -0.225}, {5, -0.32}, {7, -0.34}});
    return c(std::fabs(q));
}
// 0 where the skin is a dashboard .. 1 where it is a side console.
double sideness(double q) { return smoothstep(3.1, 4.9, std::fabs(q)); }
// Where the skin starts, at the foot of the glass.
dvec3 skinFoot(const ShipMeasures& measures, double q) {
    const double a = std::fabs(q), s = q < 0 ? -1.0 : 1.0, front = measures.bubble[0].z + 0.06;
    static const Curve z({{0, 0}, {1.6, 0}, {3.0, 0.55}, {4.0, 0.93}, {4.6, 1.0}, {7, 1.0}});
    const double t = z(a), zAt = lerp(front, std::max(lineZ(q), -0.30), t);
    const dvec3 edge = shipmesh::canopyGlassPoint(measures, std::min(zAt, measures.bubble[measures.bubbleCount - 1].z - 0.01), s);
    const double across = smoothstep(0.0, 1.6, a);
    return {edge.x * (a < 1.6 ? std::sin(0.5 * kPi * across) : 1.0), edge.y - 0.004, std::max(zAt, edge.z)};
}

// The skin's section, from the foot of the glass to the floor: metres towards the pilot from the line,
// and the height, over the brow's or over the room's. The dashboard's and the side console's have as
// many points, so that one turns into the other.
struct Knot {
    double in, y;
};
constexpr int kKnots = 18;
constexpr Knot kDash[kKnots] = {{0, 0},           {0, 0},           {0, 0},           {-0.105, 0.004},  {-0.080, 0.004},  {-0.062, -0.006}, {-0.060, -0.020}, {-0.074, -0.032}, {-0.092, -0.046},
                                {-0.066, -0.120}, {-0.034, -0.200}, {-0.008, -0.262}, {0.002, -0.290},  {-0.010, -0.318}, {-0.060, -0.350}, {-0.130, -0.470}, {-0.170, -0.720}, {-0.120, -1.0}};
constexpr Knot kSide[kKnots] = {{0, 0},           {0, 0},           {-0.36, -0.449},  {-0.27, -0.452},  {-0.19, -0.452},  {-0.12, -0.450},  {-0.070, -0.448}, {-0.036, -0.449}, {-0.014, -0.456},
                                {-0.002, -0.472}, {0.000, -0.492},  {-0.008, -0.512}, {-0.030, -0.532}, {-0.062, -0.570}, {-0.088, -0.650}, {-0.100, -0.780}, {-0.092, -0.960}, {-0.060, -1.15}};
// Where things are on it: places round the section, by knot.
constexpr double kBrowV = 5.0, kFaceTop = 8.0, kFaceFoot = 11.0, kKnee = 12.0, kFlank = 14.0;

class Skin {
public:
    explicit Skin(const ShipMeasures& measures) {
        for (int i = 0; i <= kAlong; ++i) {
            const double q = qAt(i);
            const dvec3 p(lineX(q), 0, lineZ(q)), ahead(lineX(q + 0.02), 0, lineZ(q + 0.02)), behind(lineX(q - 0.02), 0, lineZ(q - 0.02));
            dvec3 t = std::fabs(q) > kEnd - 0.03 ? dvec3(0, 0, q > 0 ? 1.0 : -1.0) : normalize(ahead - behind);
            const dvec3 in = normalize(dvec3(-t.z, 0, t.x));      // towards the pilot
            const dvec3 foot = skinFoot(measures, q);
            const double w = sideness(q), brow = browY(q);
            std::vector<dvec3> knots;
            for (int k = 0; k < kKnots; ++k) {
                dvec3 dash = p + in * kDash[k].in + dvec3(0, k == kKnots - 1 ? kFloorY - 0.01 : brow + kDash[k].y, 0);
                dvec3 side = p + in * kSide[k].in + dvec3(0, k == kKnots - 1 ? kFloorY - 0.01 : kSide[k].y, 0);
                // From the glass to the brow: a shield that rises in a long curve.
                if (k < 3) {
                    const dvec3 browPoint = p + in * kDash[3].in + dvec3(0, brow + kDash[3].y, 0);
                    const double s = k / 3.0;
                    dash = lerp3(foot, browPoint, s) + dvec3(0, 0.05 * std::sin(kPi * s) * smoothstep(0.0, 0.8, length(browPoint - foot)), 0);
                }
                if (k < 2) side = lerp3(foot, p + in * kSide[2].in + dvec3(0, kSide[2].y, 0), k / 2.0) - dvec3(0, 0.006 * k, 0);
                knots.push_back(lerp3(dash, side, w));
            }
            std::vector<shipmesh::Point> x, y, z;
            for (int k = 0; k < kKnots; ++k) {
                x.push_back({double(k), knots[size_t(k)].x});
                y.push_back({double(k), knots[size_t(k)].y});
                z.push_back({double(k), knots[size_t(k)].z});
            }
            const Curve cx(x), cy(y), cz(z);
            std::vector<dvec3> row;
            for (int j = 0; j <= kRound; ++j) {
                const double v = vAt(j);
                row.push_back({cx(v), cy(v), cz(v)});
            }
            rows_.push_back(std::move(row));
        }
        // Metres along it (at the knees) and round it.
        s_.assign(rows_.size(), 0.0);
        const size_t knee = size_t(std::lround(kKnee * kPerKnot));
        for (size_t i = 1; i < rows_.size(); ++i) s_[i] = s_[i - 1] + length(rows_[i][knee] - rows_[i - 1][knee]);
        const double middle = s_[s_.size() / 2];
        for (double& s : s_) s -= middle;
        for (const auto& row : rows_) {
            std::vector<double> r{0.0};
            for (size_t j = 1; j < row.size(); ++j) r.push_back(r.back() + length(row[j] - row[j - 1]));
            const double zero = r[knee];
            for (double& v : r) v -= zero;
            round_.push_back(std::move(r));
        }
    }
    // A point of the skin: the place along the line, and the place round its section in knots.
    dvec3 at(double q, double v) const {
        const double i = std::clamp((q + kEnd) / (2 * kEnd) * kAlong, 0.0, double(kAlong)), j = std::clamp(v * kPerKnot, 0.0, double(kRound));
        const size_t i0 = std::min(size_t(i), size_t(kAlong - 1)), j0 = std::min(size_t(j), size_t(kRound - 1));
        const double fi = i - double(i0), fj = j - double(j0);
        return lerp3(lerp3(rows_[i0][j0], rows_[i0 + 1][j0], fi), lerp3(rows_[i0][j0 + 1], rows_[i0 + 1][j0 + 1], fi), fj);
    }
    dvec3 normal(double q, double v) const {
        const dvec3 du = at(q + 0.05, v) - at(q - 0.05, v), dv = at(q, v + 0.12) - at(q, v - 0.12);
        dvec3 n = normalize(cross(du, dv));
        const dvec3 p = at(q, v);
        return dot(n, dvec3(0, 0.1, 0.1) - p) < 0 ? -n : n;
    }
    // A frame on the skin: x along it to the pilot's right hand as he faces it, y up it, z out of it.
    Frame frame(double q, double v, double lift = 0.0) const {
        Frame f;
        f.az = normal(q, v);
        const dvec3 along = at(q + 0.05, v) - at(q - 0.05, v);
        f.ax = normalize(along - f.az * dot(along, f.az));
        f.ay = cross(f.az, f.ax);
        f.o = at(q, v) + f.az * lift;
        return f;
    }
    double metres(double q) const {
        const double i = std::clamp((q + kEnd) / (2 * kEnd) * kAlong, 0.0, double(kAlong));
        const size_t i0 = std::min(size_t(i), size_t(kAlong - 1));
        return lerp(s_[i0], s_[i0 + 1], i - double(i0));
    }
    void build(Builder& m) const {
        for (int i = 0; i < kAlong; ++i)
            for (int j = 0; j < kRound; ++j) {
                const dvec3 &a = rows_[size_t(i)][size_t(j)], &b = rows_[size_t(i + 1)][size_t(j)], &c = rows_[size_t(i + 1)][size_t(j + 1)], &d = rows_[size_t(i)][size_t(j + 1)];
                const double v = vAt(j), q = qAt(i);
                // The shield ahead of the brow is dark, so that nothing shines in the pilot's eyes; so are
                // the fields between the ribs of the flanks, and the dashboard's face a little.
                const double w = sideness(q), shield = (1.0 - smoothstep(3.0, 4.2, v)) * (1.0 - smoothstep(2.8, 4.4, std::fabs(q))), field = smoothstep(14.5, 14.7, v) * (1.0 - smoothstep(16.4, 16.8, v)),
                             face = smoothstep(7.9, 8.3, v) * (1.0 - smoothstep(10.9, 11.4, v)) * (1.0 - w);
                const float tone = float((1.0 - 0.93 * shield) * (1.0 - 0.72 * field) * (1.0 - 0.45 * face));
                const Color tint{kAlloy.r * tone, kAlloy.g * tone, kAlloy.b * tone};
                m.open = float(1.0 - 0.45 * smoothstep(6.0, 7.5, v) * (1.0 - smoothstep(8.0, 9.5, v)) * (1.0 - sideness(q)) - 0.45 * smoothstep(13.0, 16.5, v));
                const double uv[4][2] = {{kSkinU + s_[size_t(i)], round_[size_t(i)][size_t(j)]}, {kSkinU + s_[size_t(i + 1)], round_[size_t(i + 1)][size_t(j)]},
                                         {kSkinU + s_[size_t(i + 1)], round_[size_t(i + 1)][size_t(j + 1)]}, {kSkinU + s_[size_t(i)], round_[size_t(i)][size_t(j + 1)]}};
                m.quad(a, b, c, d, tint, kAlloyPart, normal(q, v), uv);
            }
        m.open = 1.0f;
    }

private:
    static constexpr int kAlong = 224, kPerKnot = 5, kRound = (kKnots - 1) * kPerKnot;
    static double qAt(int i) { return -kEnd + 2 * kEnd * i / kAlong; }
    static double vAt(int j) { return double(j) / kPerKnot; }
    std::vector<std::vector<dvec3>> rows_;
    std::vector<double> s_;
    std::vector<std::vector<double>> round_;
};

// ---- What lies on it

// A strip that follows the skin from q0 to q1 at a place round its section, `half` metres either side,
// `lift` over it; its uv goes along in units of `unit` metres and across from -1 to 1.
void ribbon(Builder& m, const Skin& skin, double q0, double q1, double v, double half, double lift, Color col, float part, double unit, double from = 0.0) {
    const int n = std::max(4, int(std::fabs(q1 - q0) * 16));
    dvec3 a0, b0;
    double u0 = 0;
    for (int i = 0; i <= n; ++i) {
        const double q = lerp(q0, q1, double(i) / n), u = from + (skin.metres(q) - skin.metres(q0)) / unit;
        const Frame f = skin.frame(q, v, lift);
        const dvec3 a = f.at(0, half, 0), b = f.at(0, -half, 0);
        if (i > 0) {
            const double uv[4][2] = {{u0, 1}, {u, 1}, {u, -1}, {u0, -1}};
            m.quad(a0, a, b, b0, col, part, f.az, uv);
        }
        a0 = a;
        b0 = b;
        u0 = u;
    }
}
// A channel of light let into the skin: a dark groove with the light along its floor.
void channel(Builder& m, const Skin& skin, double q0, double q1, double v, double half) {
    ribbon(m, skin, q0, q1, v, half * 2.3, 0.0006, kAlloyDark, kBrushedPart, 1.0);
    const std::array<double, 2> before = m.uv;
    const int n = std::max(4, int(std::fabs(q1 - q0) * 16));
    m.uv = {kAccentLamp, 0.0};
    for (int i = 0; i < n; ++i) {
        const Frame f = skin.frame(lerp(q0, q1, double(i) / n), v, 0.0013), g = skin.frame(lerp(q0, q1, double(i + 1) / n), v, 0.0013);
        m.quad(f.at(0, half, 0), g.at(0, half, 0), g.at(0, -half, 0), f.at(0, -half, 0), kIce, kLampPart, f.az);
    }
    m.uv = before;
}
// A stone with a lit sign in it: a pebble of dark crystal in a thin alloy setting.
void stone(Builder& m, const Frame& f, double hw, double hh, double height, int sign, Color light, float motion = 0.0f) {
    const double r = std::min(hw, hh) * 0.92;
    if (motion == 0.0f) m.ring(f, hw, hh, r, {{0.0045, -0.003}, {0.0045, 0.0012}, {0.003, 0.0026}, {0.0008, 0.0022}, {0.0, 0.0008}}, kAlloy, kAlloyPart, 7);
    // The dome, in rings that close in; each carries its place in the sign.
    constexpr int kRings = 7, kSegments = 7;
    auto place = [&](const dvec3& p, double* uv) {
        const dvec3 d = p - f.o;
        uv[0] = 0.5 + sign + 0.42 * dot(d, f.ax) / (0.62 * std::min(hw, hh));
        uv[1] = dot(d, f.ay) / (0.62 * std::min(hw, hh));
        // One sign to a stone: its neighbours stay out of sight.
        uv[0] = std::clamp(uv[0], sign + 0.02, sign + 0.98);
    };
    std::vector<std::vector<dvec3>> rows;
    for (int k = 0; k <= kRings; ++k) {
        const double a = 0.5 * kPi * k / kRings, grow = std::cos(a), z = height * std::sin(a);
        std::vector<dvec3> row;
        for (const OutlinePoint& p : roundedRect(hw, hh, r, kSegments)) row.push_back(f.at(p.x * grow, p.y * grow, z));
        rows.push_back(std::move(row));
    }
    for (int k = 0; k < kRings; ++k)
        for (size_t i = 0; i < rows[0].size(); ++i) {
            const dvec3 &a = rows[size_t(k)][i], &b = rows[size_t(k)][(i + 1) % rows[0].size()], &c = rows[size_t(k + 1)][(i + 1) % rows[0].size()], &d = rows[size_t(k + 1)][i];
            double uv[4][2];
            place(a, uv[0]); place(b, uv[1]); place(c, uv[2]); place(d, uv[3]);
            m.quad(a, b, c, d, light, kRunePart + motion, (a + b + c + d) * 0.25 - f.at(0, 0, -height), uv);
        }
}
// A band cut with the braid round a rounded outline, at height z of the frame.
void braidRing(Builder& m, const Frame& f, double hw, double hh, double r, double inner, double outer, double z, double unit, int segments) {
    const std::vector<OutlinePoint> a = roundedRect(hw + inner, hh + inner, r + inner, segments), b = roundedRect(hw + outer, hh + outer, r + outer, segments);
    double total = 0;
    for (size_t i = 0; i < a.size(); ++i) total += std::hypot(a[(i + 1) % a.size()].x - a[i].x, a[(i + 1) % a.size()].y - a[i].y);
    // A whole number of turns of the braid, so that it closes.
    const double turns = std::max(1.0, std::round(total / unit * 2.2 / (2 * kPi))) * 2 * kPi / 2.2;
    double along = 0;
    for (size_t i = 0; i < a.size(); ++i) {
        const size_t n = (i + 1) % a.size();
        const double next = along + std::hypot(a[n].x - a[i].x, a[n].y - a[i].y), u0 = along / total * turns, u1 = next / total * turns;
        // Straight stretches in short pieces, so that the pattern does not skew.
        const double uv[4][2] = {{u0, -1}, {u1, -1}, {u1, 1}, {u0, 1}};
        m.quad(f.at(a[i].x, a[i].y, z), f.at(a[n].x, a[n].y, z), f.at(b[n].x, b[n].y, z), f.at(b[i].x, b[i].y, z), kAlloy, kBraidPart, f.az, uv);
        along = next;
    }
}
void lightRing(Builder& m, const Frame& f, double hw, double hh, double r, double z, double width, int segments, Color col = kIce) {
    const std::array<double, 2> before = m.uv;
    m.uv = {kAccentLamp, 0.0};
    m.ring(f, hw, hh, r, {{width, z - 0.0006}, {0.75 * width, z}, {0.25 * width, z}, {0.0, z - 0.0006}}, col, kLampPart, segments);
    m.uv = before;
}

// A display: a slab of dark crystal sunk in an island that swells out of the skin, a line of light
// round it.
void crystal(Builder& m, const Frame& f, double hw, double hh, const Rect& r, double foot) {
    constexpr int kRound = 8;
    m.open = 0.95f;
    m.ring(f, hw, hh, 0.012, {{0.050, -foot}, {0.044, -0.45 * foot}, {0.036, 0.000}, {0.029, 0.0080}, {0.020, 0.0120}, {0.0135, 0.0125}}, kAlloy, kAlloyPart, kRound);
    m.ring(f, hw, hh, 0.012, {{0.0085, 0.0125}, {0.0050, 0.0120}, {0.0015, 0.0095}, {0.0, 0.0062}}, kAlloyDark, kAlloyPart, kRound);
    m.ring(f, hw, hh, 0.012, {{0.0135, 0.0125}, {0.0130, 0.0112}, {0.0090, 0.0112}, {0.0085, 0.0125}}, kBasalt, kCompositePart, kRound);
    m.open = 1.0f;
    lightRing(m, f, hw + 0.0095, hh + 0.0095, 0.0215, 0.0121, 0.0030, kRound);
    // The glass, its corners rounded with the setting's.
    const double u0 = r.x / kAtlasW, u1 = (r.x + r.w) / kAtlasW, v0 = 1.0 - r.y / kAtlasH, v1 = 1.0 - (r.y + r.h) / kAtlasH;
    const std::vector<OutlinePoint> o = roundedRect(hw, hh, 0.012, kRound);
    auto uvOf = [&](double x, double y, double* uv) {
        uv[0] = lerp(u0, u1, 0.5 + 0.5 * x / hw);
        uv[1] = lerp(v1, v0, 0.5 + 0.5 * y / hh);
    };
    for (size_t i = 0; i < o.size(); ++i) {
        const OutlinePoint &a = o[i], &b = o[(i + 1) % o.size()];
        double uv[3][2];
        uvOf(0, 0, uv[0]); uvOf(a.x, a.y, uv[1]); uvOf(b.x, b.y, uv[2]);
        m.tri(f.at(0, 0, 0.0062), f.at(a.x, a.y, 0.0062), f.at(b.x, b.y, 0.0062), kNone, kScreenPart, f.az, uv);
    }
}

// A tube of alloy along points, `width` across and `depth` towards `into` there; `lift` moves it that way.
template <class Into>
void limb(Builder& m, const std::vector<dvec3>& p, Into into, double width, double depth, double lift, Color col, float part, double endScale = 1.0, int segments = 6) {
    const size_t n = p.size();
    const std::vector<OutlinePoint> outline = roundedRect(0.5 * width, 0.5 * depth, 0.49 * std::min(width, depth), segments);
    std::vector<std::vector<dvec3>> rows;
    std::vector<dvec3> axis;
    for (size_t i = 0; i < n; ++i) {
        const dvec3 along = normalize(p[std::min(i + 1, n - 1)] - p[i == 0 ? 0 : i - 1]);
        dvec3 in = into(p[i], i);
        in = normalize(in - along * dot(in, along));
        const dvec3 across = cross(along, in);
        const double t = double(i) / double(n - 1), scale = lerp(endScale, 1.0, smoothstep(0.0, 0.18, std::min(t, 1.0 - t)));
        axis.push_back(p[i] + in * lift);
        std::vector<dvec3> row;
        for (const OutlinePoint& q : outline) row.push_back(axis.back() + (across * q.x + in * q.y) * scale);
        rows.push_back(std::move(row));
    }
    for (size_t i = 0; i + 1 < n; ++i)
        for (size_t k = 0; k < outline.size(); ++k) {
            const dvec3 &a = rows[i][k], &b = rows[i][(k + 1) % outline.size()], &c = rows[i + 1][(k + 1) % outline.size()], &d = rows[i + 1][k];
            m.quad(a, b, c, d, col, part, (a + b + c + d) * 0.25 - (axis[i] + axis[i + 1]) * 0.5);
        }
    m.fan(rows.front(), col, part, p[0] - p[1]);
    m.fan(rows.back(), col, part, p[n - 1] - p[n - 2]);
}

// ---- The canopy's ribs, the bulkhead and the door

void buildCanopy(Builder& m, const ShipMeasures& measures) {
    auto in = [](const dvec3& p, size_t) { return intoRoom(p); };
    for (const shipmesh::CanopyMember& member : shipmesh::canopyMembers(measures)) {
        limb(m, member.points, in, member.width, member.depth, 0.22 * member.depth, kAlloy, kAlloyPart, 1.0, 7);
        if (!member.pin) continue;
        // A line of light along the face it turns to the room, in a dark groove.
        const std::array<double, 2> before = m.uv;
        limb(m, member.points, in, 0.30 * member.width, 0.004, 0.72 * member.depth - 0.0010, kAlloyDark, kBrushedPart, 0.6, 2);
        m.uv = {kAccentLamp, 0.0};
        limb(m, member.points, in, 0.12 * member.width, 0.004, 0.72 * member.depth - 0.0002, kIce, kLampPart, 0.6, 2);
        m.uv = before;
    }
    // Aft of the glass: a vault to the bulkhead, in three steps with light between them.
    const double back = measures.bubble[measures.bubbleCount - 1].z;
    std::vector<dvec3> outline;
    constexpr int n = 48;
    for (int i = 0; i <= n; ++i) outline.push_back(shipmesh::canopyGlassPoint(measures, back, -1.0 + 2.0 * i / n));
    // Its feet go down behind the consoles' tops.
    for (double drop : {0.04, 0.08}) {
        outline.insert(outline.begin(), outline.front() - dvec3(0, drop, 0));
        outline.push_back(outline.back() - dvec3(0, drop, 0));
    }
    auto sunk = [&](size_t i, double by, double z) {
        const dvec3 p = outline[i], d = normalize(dvec3(-p.x, std::min(-0.35 - p.y, 0.0), 0));
        return dvec3(p.x + d.x * by, p.y + d.y * by, z);
    };
    const double steps[][2] = {{0.00, back - 0.01}, {0.00, back + 0.10}, {0.035, back + 0.11}, {0.035, back + 0.25}, {0.070, back + 0.26}, {0.070, kBackZ}};
    for (size_t i = 0; i + 1 < outline.size(); ++i) {
        for (size_t k = 0; k + 1 < std::size(steps); ++k) {
            const dvec3 a = sunk(i, steps[k][0], steps[k][1]), b = sunk(i + 1, steps[k][0], steps[k][1]), c = sunk(i + 1, steps[k + 1][0], steps[k + 1][1]), d = sunk(i, steps[k + 1][0], steps[k + 1][1]);
            m.quad(a, b, c, d, kAlloy, kAlloyPart, k % 2 == 0 ? dvec3(0, -0.35, 0) - dvec3(a.x, a.y, 0) : dvec3(0, 0, -1));
        }
        const std::array<double, 2> before = m.uv;
        for (double z : {back + 0.092, back + 0.242}) {
            const double by = z < back + 0.2 ? 0.002 : 0.037;
            m.uv = {kAccentLamp, 0.0};
            m.quad(sunk(i, by, z), sunk(i + 1, by, z), sunk(i + 1, by, z + 0.008), sunk(i, by, z + 0.008), kIce, kLampPart, dvec3(0, -0.35, 0) - dvec3(outline[i].x, outline[i].y, 0));
        }
        m.uv = {kCabinLamp, 0.0};
        // The cabin's lamps, two slits in the vault.
        if ((i >= 15 && i < 20) || (i >= 32 && i < 37)) m.quad(sunk(i, 0.072, back + 0.31), sunk(i + 1, 0.072, back + 0.31), sunk(i + 1, 0.072, back + 0.335), sunk(i, 0.072, back + 0.335), kCabinIce, kLampPart, {0, -1, 0});
        m.uv = before;
    }
    std::vector<dvec3> wall{{-kWallX - 0.05, kFloorY, kBackZ}, {kWallX + 0.05, kFloorY, kBackZ}};
    for (size_t i = outline.size(); i-- > 0;) wall.push_back(sunk(i, 0.0, kBackZ));
    m.fan(wall, kAlloyDark, kAlloyPart, {0, 0, -1});
    // The door: round-headed, under an arch cut with the braid between two lines of light.
    const Frame f = frameAt({0, -0.62, kBackZ}, {0, 0, -1}, {0, 1, 0});
    constexpr double hw = 0.36, hh = 0.92, r = 0.36;
    m.ring(f, hw, hh, r, {{0.135, -0.01}, {0.130, 0.030}, {0.118, 0.036}, {0.110, 0.036}}, kAlloy, kAlloyPart, 20);
    braidRing(m, f, hw, hh, r, 0.028, 0.110, 0.036, 0.055, 20);
    m.ring(f, hw, hh, r, {{0.028, 0.036}, {0.018, 0.036}, {0.004, 0.028}, {0.0, 0.004}}, kAlloy, kAlloyPart, 20);
    lightRing(m, f, hw + 0.020, hh + 0.020, r + 0.020, 0.0372, 0.005, 20);
    m.lid(f, hw, hh, r, 0.004, kAlloyDark, kAlloyPart, nullptr, 20);
    m.loft(f, {{0.004, 0, 0, 0.004, hh, 0.003}, {0.0055, 0, 0, 0.004, hh, 0.003}}, kBasalt, kCompositePart, false, true, 2);
    for (double s : {-1.0, 1.0}) stone(m, f.moved(s * 0.10, 0.10, 0.004), 0.030, 0.045, 0.014, s < 0 ? 5 : 11, kIce);
}

// ---- The floor, the seat

// A disc or a ring on the floor, in the braid, in light or in alloy.
Frame floorFrame(double z, double y) { return frameAt({0, y, z}, {0, 1, 0}, {0, 0, -1}); }
void buildFloor(Builder& m) {
    m.open = 0.8f;
    m.quad({-1.2, kFloorY, -1.3}, {1.2, kFloorY, -1.3}, {1.2, kFloorY, kBackZ}, {-1.2, kFloorY, kBackZ}, {0.085f, 0.095f, 0.115f}, kAlloyPart, {0, 1, 0});
    const Frame f = floorFrame(-0.02, kFloorY);
    // Round the seat, a low step with the braid on it and light under its edge.
    m.ring(f, 0.50, 0.50, 0.50, {{0.075, 0.0}, {0.075, 0.010}, {0.066, 0.016}}, kAlloy, kAlloyPart, 28);
    braidRing(m, f, 0.50, 0.50, 0.50, 0.006, 0.066, 0.016, 0.040, 28);
    m.lid(f, 0.506, 0.506, 0.506, 0.016, {0.12f, 0.13f, 0.155f}, kAlloyPart, nullptr, 28);
    lightRing(m, f, 0.580, 0.580, 0.580, 0.0022, 0.010, 28);
    // Two rests for the feet, wedges that grow out of the floor.
    for (double s : {-1.0, 1.0}) {
        const Frame rest = frameAt({s * 0.17, -1.045, -0.80}, {0, 0.82, 0.57}, {0, 0.57, -0.82});
        m.loft(rest, {{-0.10, 0, -0.03, 0.085, 0.160, 0.05}, {-0.02, 0, 0, 0.075, 0.135, 0.06}, {0.0, 0, 0, 0.066, 0.126, 0.055}}, kAlloyDark, kAlloyPart, false, true, 8);
        for (int k = -2; k <= 2; ++k) m.loft(frameAt(rest.at(-0.045, 0.040 * k, 0.001), rest.ax, rest.az), {{0.0, 0, 0, 0.007, 0.004, 0.003}, {0.09, 0, 0, 0.007, 0.004, 0.003}}, {0.030f, 0.031f, 0.034f}, kRubberPart, true, true, 3);
        lightRing(m, rest, 0.066, 0.126, 0.055, 0.0005, 0.003, 8);
    }
    m.open = 1.0f;
}

// The seat: a shell of alloy like a high-backed chair, a braid round its rim, dark blue hide in it.
void buildSeat(Builder& m) {
    const dvec3 up(0, 1, 0);
    const Frame flat = frameAt({0, 0, 0}, {0, 0, 1}, up), back = frameAt({0, -0.84, 0.30}, {0, 1, 0.14}, {0, -0.14, 1});
    // Its foot, a waisted column.
    std::vector<Section> foot;
    for (int i = 0; i <= 10; ++i) {
        const double t = i / 10.0, w = 0.13 + 0.16 * std::pow(std::fabs(2 * t - 0.9), 2.4);
        foot.push_back({t * 0.22, 0, 0, w, w, w});
    }
    m.open = 0.6f;
    m.loft(floorFrame(-0.02, kFloorY + 0.015), foot, kAlloy, kAlloyPart, false, true, 12);
    m.open = 1.0f;
    // The shells of the seat and the back, swelling to their rims.
    m.loft(flat, {{-0.40, 0, -0.885, 0.20, 0.030, 0.028}, {-0.385, 0, -0.880, 0.245, 0.044, 0.040}, {-0.30, 0, -0.880, 0.275, 0.052, 0.048}, {0.16, 0, -0.880, 0.275, 0.052, 0.048}, {0.30, 0, -0.870, 0.22, 0.040, 0.036}},
           kAlloy, kAlloyPart, true, true, 9);
    std::vector<Section> shell;
    for (int i = 0; i <= 40; ++i) {
        // Round-headed, like the door.
        const double t = i / 40.0, head = std::max(t - 0.80, 0.0) / 0.20, w = lerp(0.285, 0.185, smoothstep(0.30, 0.85, t)) * std::sqrt(std::max(1.0 - head * head, 0.004));
        const double thick = 0.036 * (1.0 - 0.30 * t) * (1.0 - 0.6 * std::pow(head, 6.0));
        shell.push_back({0.84 * t, 0, 0.045, w, std::min(thick, w), 0.95 * std::min(thick, w)});
    }
    m.loft(back, shell, kAlloy, kAlloyPart, true, true, 8);
    // The hide, in three pads on the back and two on the seat.
    m.uv = {0.0, -2.0};
    auto pad = [&](const Frame& f, double z0, double z1, double w0, double w1, double y, double thick) {
        m.loft(f, {{z0, 0, y, w0 - 0.025, 0.4 * thick, 0.35 * thick}, {z0 + 0.02, 0, y, w0, thick, 0.9 * thick}, {z1 - 0.02, 0, y, w1, thick, 0.9 * thick}, {z1, 0, y, w1 - 0.025, 0.4 * thick, 0.35 * thick}}, kHide, kPaddedPart,
               true, true, 8);
    };
    pad(flat, -0.37, -0.12, 0.215, 0.235, -0.822, 0.036);
    pad(flat, -0.11, 0.22, 0.235, 0.235, -0.822, 0.036);
    pad(back, 0.06, 0.27, 0.235, 0.235, 0.0, 0.036);
    pad(back, 0.28, 0.49, 0.235, 0.205, 0.0, 0.036);
    pad(back, 0.50, 0.70, 0.195, 0.135, 0.0, 0.034);
    m.uv = {-1.0, -1.0};
}

// ---- The stones under the hands

// A dome about a hinge, which the stone turns over, in a socket ringed with light; a neck, and the
// stone itself: long under the palm, a sign lit in its crown. `grip` is taller, for the stick.
void handStone(Builder& m, const dvec3& hinge, float motion, double lean, bool grip, int sign) {
    const Frame f = frameAt(hinge, {0, 1, 0}, {0, 0, -1});
    const double top = kConsoleY - hinge.y;
    constexpr double dome = 0.062;
    m.ring(f, dome, dome, dome, {{0.042, top - 0.010}, {0.040, top + 0.004}, {0.030, top + 0.0095}, {0.014, top + 0.0105}, {0.004, top + 0.007}, {0.001, top - 0.004}}, kAlloy, kAlloyPart, 12);
    lightRing(m, f, dome + 0.018, dome + 0.018, dome + 0.018, top + 0.0112, 0.0035, 12);
    std::vector<Section> ball;
    for (int i = 0; i <= 12; ++i) {
        const double a = lerp(-0.15, 0.44, i / 12.0) * kPi;
        ball.push_back({dome * std::sin(a), 0, 0, dome * std::cos(a), dome * std::cos(a), dome * std::cos(a)});
    }
    m.loft(f, ball, kAlloyDark, kAlloyPart + motion, false, true, 12);
    // The neck and the body under the palm: rings of a smooth outline, leaning inboard.
    const dvec3 up = normalize(dvec3(lean, 1.0, grip ? -0.06 : -0.16));
    const Frame g = frameAt(hinge, up, {0, 0, -1});
    const double k = grip ? 1.0 : 0.78;
    const Curve along({{0.050, 0.020}, {0.075, 0.016}, {0.100, 0.024}, {0.130, 0.036}, {0.165, 0.041}, {0.195, 0.039}, {0.215, 0.030}, {0.222, 0.016}});
    const Curve across({{0.050, 0.020}, {0.075, 0.015}, {0.100, 0.019}, {0.130, 0.024}, {0.165, 0.027}, {0.195, 0.026}, {0.215, 0.020}, {0.222, 0.010}});
    std::vector<Section> body;
    for (int i = 0; i <= 30; ++i) {
        const double z = lerp(0.050, 0.222, i / 30.0), hx = across(z) * (grip ? 1.0 : 1.22), hy = along(z) * (grip ? 0.86 : 1.22);
        // Hollows for the fingers along its front.
        const double hollow = grip ? 0.0011 * std::sin((z - 0.10) / 0.022 * 2 * kPi) * smoothstep(0.10, 0.12, z) * (1.0 - smoothstep(0.18, 0.20, z)) : 0.0;
        body.push_back({z * k, 0, -hollow + 0.10 * (z - 0.05) * (grip ? 1.0 : 0.3), hx, hy - std::fabs(hollow), std::min(hx, hy)});
    }
    // Its foot is a cup of alloy, the rest one polished dark crystal, no sign in its sides.
    const size_t cup = 13;
    const std::array<double, 2> before = m.uv;
    m.loft(g, {body.begin(), body.begin() + cup}, kAlloy, kAlloyPart + motion, false, false, 9);
    Section lip = body[cup - 1];
    m.loft(g, {{lip.z - 0.003, lip.x, lip.y, lip.hw + 0.0002, lip.hh + 0.0002, lip.r}, {lip.z, lip.x, lip.y, lip.hw + 0.0022, lip.hh + 0.0022, lip.r + 0.0022}, {lip.z + 0.004, lip.x, lip.y, lip.hw + 0.0022, lip.hh + 0.0022, lip.r + 0.0022},
               {lip.z + 0.0065, lip.x, lip.y, lip.hw, lip.hh, lip.r}}, kAlloy, kAlloyPart + motion, false, false, 9);
    m.uv = {0.5, 30.0};
    m.loft(g, {body.begin() + cup - 1, body.end()}, kIce, kRunePart + motion, false, true, 9);
    // A collar of light at the neck, and one where the crystal leaves the cup.
    m.uv = {kAccentLamp, 0.0};
    const double neck = 0.076 * k;
    m.loft(g, {circle(neck - 0.0016, 0.0172), circle(neck + 0.0016, 0.0172)}, kIce, kLampPart + motion, false, false, 9);
    m.loft(g, {{lip.z + 0.0066, lip.x, lip.y, lip.hw + 0.0006, lip.hh + 0.0006, lip.r}, {lip.z + 0.0088, lip.x, lip.y, lip.hw + 0.0006, lip.hh + 0.0006, lip.r}}, kIce, kLampPart + motion, false, false, 9);
    m.uv = before;
    const double crown = 0.2205 * k, cy = 0.10 * 0.17 * (grip ? 1.0 : 0.3);
    stone(m, g.moved(0, cy, crown - 0.0035), grip ? 0.0125 : 0.0165, grip ? 0.0165 : 0.0235, 0.0065, sign, kPale, motion);
    if (grip) {
        // The trigger, a sliver of crystal under the forefinger.
        const Frame t = frameAt(g.at(0, along(0.185) * 0.86 + 0.016, 0.183), g.ay, g.az);
        stone(m, t, 0.008, 0.015, 0.006, sign + 3, kPale, motion);
    }
}

}  // namespace

void buildRunicRoom(Builder& m, const ShipMeasures& measures, Mesh& mesh) {
    const Skin skin(measures);
    skin.build(m);
    buildCanopy(m, measures);
    buildFloor(m);
    buildSeat(m);

    // The three displays, on the face.
    const struct {
        double q, hw;
        Rect rect;
    } displays[3] = {{0.0, 0.258, kMainRect}, {-2.16, 0.121, kFlightRect}, {2.16, 0.121, kNavRect}};
    for (int i = 0; i < 3; ++i) {
        const double hw = displays[i].hw, hh = hw * displays[i].rect.h / displays[i].rect.w;
        const Frame f = skin.frame(displays[i].q, 9.55, i == 0 ? 0.034 : 0.016);
        crystal(m, f, hw, hh, displays[i].rect, i == 0 ? 0.062 : 0.040);
        mesh.screens[size_t(i)] = f.at(0, 0, 0.05);
    }
    // Between them, on the shoulders, stones in a column; beyond them, on the turn to the consoles, a
    // ring of stones round a larger one.
    for (double s : {-1.0, 1.0}) {
        for (int k = 0; k < 4; ++k) {
            const Color c = k == 0 && s > 0 ? Color{1.0f, 0.62f, 0.22f} : k == 3 ? kPale : kIce;
            stone(m, skin.frame(s * 1.36, 8.65 + 0.66 * k, 0.0005), 0.0150, 0.0150, 0.0075, int(3 + 5 * k + (s > 0 ? 2 : 0)), c);
        }
        const Frame hub = skin.frame(s * 3.35, 9.4, 0.0015);
        m.ring(hub, 0.046, 0.046, 0.046, {{0.012, -0.010}, {0.010, 0.002}, {0.004, 0.0055}, {0.0, 0.0050}}, kAlloy, kAlloyPart, 12);
        lightRing(m, hub, 0.0285, 0.0285, 0.0285, 0.0052, 0.0030, 12);
        m.lid(hub, 0.046, 0.046, 0.046, 0.0048, kAlloyDark, kAlloyPart, nullptr, 12);
        stone(m, hub.moved(0, 0, 0.0048), 0.0200, 0.0200, 0.0100, s < 0 ? 7 : 19, kPale);
        for (int k = 0; k < 7; ++k) {
            const double a = kPi * (0.5 + 2.0 * k / 7.0);
            stone(m, skin.frame(s * 3.35 + s * 0.0 + 0.0, 9.4, 0.001).moved(0.074 * std::cos(a), 0.074 * std::sin(a), 0.0), 0.0095, 0.0095, 0.0050, 20 + 3 * k + (s < 0 ? 1 : 0), k == 2 && s < 0 ? Color{0.30f, 1.0f, 0.62f} : kIce);
        }
        mesh.accents.push_back({hub.at(0, 0, 0.10), 0.16f, 0.30f, 0.46f});
        // Over the consoles: the hand's stone, a half ring of stones about it, the small displays
        // outboard, a rest for the forearm, rows of stones aft.
        const double hingeX = s * 0.95;
        const Frame deck = frameAt({hingeX, kConsoleY, 0.0}, {0, 1, 0}, {0, 0, -1});
        for (int k = 0; k < 6; ++k) {
            const double a = kPi * (0.5 - s * (k - 0.4) * 0.145);
            const dvec3 at = deck.at(0.152 * std::cos(a), 0.152 * std::sin(a), 0.0);
            stone(m, frameAt({at.x, kConsoleY + 0.0005, at.z}, {0, 1, 0}, {s, 0, 0}), 0.0125, 0.0125, 0.0065, 31 + 2 * k + (s < 0 ? 1 : 0), k == 4 && s > 0 ? Color{1.0f, 0.62f, 0.22f} : kIce);
        }
        for (int k = 0; k < 2; ++k) {
            const Rect r = smallDisplayRect(s < 0 ? (k == 0 ? kPowerDisplay : kSystemsDisplay) : (k == 0 ? kCommsDisplay : kRadarDisplay));
            const Frame f = frameAt({s * 1.135, kConsoleY + 0.036, k == 0 ? 0.135 : 0.420}, {-0.46 * s, 1.0, 0.0}, {s, 0.46, 0});
            crystal(m, f, 0.088, 0.088 * r.h / r.w, r, 0.070);
            mesh.accents.push_back({f.at(0, 0, 0.07), 0.12f, 0.24f, 0.34f});
        }
        // The rest, in a setting of alloy.
        const Frame rest = frameAt({s * 0.915, kConsoleY, 0.43}, {0, 1, 0}, {0, 0, -1});
        m.ring(rest, 0.062, 0.215, 0.060, {{0.013, -0.006}, {0.012, 0.006}, {0.006, 0.011}, {0.0, 0.009}}, kAlloy, kAlloyPart, 10);
        m.uv = {0.0, -2.0};
        m.ring(rest, 0.062, 0.215, 0.060, {{0.0, 0.004}, {-0.001, 0.016}, {-0.006, 0.024}, {-0.016, 0.029}, {-0.030, 0.031}}, kHide, kPaddedPart, 10);
        m.lid(rest, 0.032, 0.185, 0.030, 0.031, kHide, kPaddedPart, nullptr, 10);
        m.uv = {-1.0, -1.0};
        for (int row = 0; row < 2; ++row)
            for (int k = 0; k < 4; ++k)
                stone(m, frameAt({s * (0.90 + 0.052 * k), kConsoleY + 0.0005, 0.735 + 0.056 * row}, {0, 1, 0}, {s, 0, 0}), 0.0150, 0.0150, 0.0070, 43 + 4 * row + k + (s < 0 ? 9 : 0), row == 1 && k == 1 ? Color{0.30f, 1.0f, 0.62f} : kIce);
        handStone(m, s < 0 ? dvec3(kLeverX, kLeverY, kLeverZ) : dvec3(kStickX, kStickY, kStickZ), s < 0 ? kLeverMotion : kStickMotion, -0.14 * s, s > 0, s < 0 ? 2 : 13);
    }

    // Channels of light: under the brow over the displays, along the knees, and along the foot of the
    // flanks; signs cut under the displays; the braid along the flanks.
    channel(m, skin, -3.0, 3.0, 7.35, 0.0014);
    channel(m, skin, -kEnd, kEnd, kKnee - 0.1, 0.0016);
    channel(m, skin, -kEnd, kEnd, 16.1, 0.0035);
    ribbon(m, skin, -kEnd, kEnd, kFlank + 0.15, 0.026, 0.0007, kAlloy, kBraidPart, 0.034);
    ribbon(m, skin, -2.05, 2.05, kBrowV + 0.45, 0.0062, 0.0006, kIce, kRunePart, 0.016, kEngravedU);
    for (double s : {-1.0, 1.0}) ribbon(m, skin, s < 0 ? -6.6 : 4.25, s < 0 ? -4.25 : 6.6, 9.4, 0.0080, 0.0006, kIce, kRunePart, 0.020, kEngravedU + 80.0);
    // Ribs on the flanks, like a ship's frames.
    for (double q : {-6.35, -5.6, -4.85, -4.0, -3.1, -2.1, -1.0, 0.0, 1.0, 2.1, 3.1, 4.0, 4.85, 5.6, 6.35}) {
        std::vector<dvec3> p;
        for (int i = 0; i <= 18; ++i) p.push_back(skin.at(q, lerp(kFlank + 0.75, 16.95, i / 18.0)));
        m.open = 0.6f;
        limb(m, p, [&](const dvec3&, size_t i) { return skin.normal(q, lerp(kFlank + 0.75, 16.95, double(i) / 18.0)); }, 0.034, 0.030, 0.004, kAlloy, kAlloyPart, 0.75, 6);
        m.open = 1.0f;
    }
    // What the channels send into the room.
    mesh.accents.push_back({{0.0, -0.80, -0.62}, 0.45f, 0.80f, 1.15f});
    mesh.accents.push_back({{0.0, -0.31, -0.78}, 0.16f, 0.30f, 0.42f});
    for (double s : {-1.0, 1.0}) {
        mesh.accents.push_back({{s * 0.55, -0.78, 0.20}, 0.30f, 0.55f, 0.80f});
        mesh.accents.push_back({{s * 0.98, -0.28, 0.02}, 0.16f, 0.28f, 0.40f});
    }
    mesh.accents.push_back({{0.0, 0.30, 0.85}, 0.20f, 0.34f, 0.46f});
}

}  // namespace wx::cockpit
