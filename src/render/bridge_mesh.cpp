#include "render/bridge_mesh.h"

#include <algorithm>
#include <cmath>

#include "core/hash.h"

namespace wx {

namespace {

using Mat = BridgeMaterial;

struct Builder {
    std::vector<BridgeVertex> out;
    const Bridge& b;
    double mid;
    Rng rng;

    explicit Builder(const Bridge& bridge) : b(bridge), mid(bridge.length * 0.5), rng(bridge.seed) {}

    // Height of the deck at x (the middle of the bridge is 0).
    double top(double x) const { return b.deckAt(x + mid); }
    // Whether x is over the bank, where the bridge stands on the ground.
    bool ashore(double x) const { return x + mid < b.bankA || x + mid > b.bankB; }

    void quad(const dvec3& p, const dvec3& q, const dvec3& r, const dvec3& s, const dvec3& n, Mat m, double tone) {
        for (const dvec3* v : {&p, &q, &r, &p, &r, &s}) out.push_back({float(v->x), float(v->y), float(v->z), float(n.x), float(n.y), float(n.z), float(int(m)), float(tone)});
    }
    // A bar from one point to another, `wide` across and `high` the other way.
    void bar(const dvec3& p, const dvec3& q, double wide, double high, Mat m) {
        const dvec3 along = q - p;
        if (length(along) < 1e-6) return;
        const dvec3 d = normalize(along), side = normalize(std::fabs(d.y) > 0.95 ? cross(d, dvec3(1, 0, 0)) : cross(d, dvec3(0, 1, 0))), up = cross(side, d);
        const dvec3 u = side * (wide * 0.5), v = up * (high * 0.5);
        const double tone = rng.uniform();
        quad(p + u - v, q + u - v, q + u + v, p + u + v, side, m, tone);
        quad(p - u - v, p - u + v, q - u + v, q - u - v, side * -1.0, m, tone);
        quad(p - u + v, p + u + v, q + u + v, q - u + v, up, m, tone);
        quad(p - u - v, q - u - v, q + u - v, p + u - v, up * -1.0, m, tone);
        quad(p - u - v, p + u - v, p + u + v, p - u + v, d * -1.0, m, tone);
        quad(q - u - v, q - u + v, q + u + v, q + u - v, d, m, tone);
    }
    // A log: six sides.
    void log(const dvec3& p, const dvec3& q, double radius) {
        const dvec3 d = normalize(q - p), side = normalize(std::fabs(d.y) > 0.95 ? cross(d, dvec3(1, 0, 0)) : cross(d, dvec3(0, 1, 0))), up = cross(side, d);
        const double tone = rng.uniform(), turn = rng.uniform();
        for (int k = 0; k < 6; ++k) {
            const double a0 = (k + turn) * kPi / 3, a1 = (k + 1 + turn) * kPi / 3;
            const dvec3 u = side * std::cos(a0) + up * std::sin(a0), v = side * std::cos(a1) + up * std::sin(a1);
            quad(p + u * radius, q + u * radius, q + v * radius, p + v * radius, normalize(u + v), Mat::Log, tone);
            for (const dvec3* end : {&p, &q}) {
                const dvec3 n = end == &p ? d * -1.0 : d;
                quad(*end, *end + u * radius, *end + v * radius, *end, n, Mat::Planks, tone);
            }
        }
    }
    // An upright block on the ground or in the water: its middle (x, z), half sizes, from y0 to y1.
    void block(double x, double z, double hx, double hz, double y0, double y1, Mat m, double taper = 1.0) {
        const double tone = rng.uniform();
        const dvec3 low[4] = {{x - hx, y0, z - hz}, {x + hx, y0, z - hz}, {x + hx, y0, z + hz}, {x - hx, y0, z + hz}};
        const dvec3 high[4] = {{x - hx * taper, y1, z - hz * taper}, {x + hx * taper, y1, z - hz * taper}, {x + hx * taper, y1, z + hz * taper}, {x - hx * taper, y1, z + hz * taper}};
        const dvec3 n[4] = {{0, 0, -1}, {1, 0, 0}, {0, 0, 1}, {-1, 0, 0}};
        for (int k = 0; k < 4; ++k) quad(low[k], low[(k + 1) % 4], high[(k + 1) % 4], high[k], n[k], m, tone);
        quad(high[0], high[1], high[2], high[3], {0, 1, 0}, m, tone);
    }
    // A ribbon of the deck, between two offsets above it: the top, the underside and both edges.
    void slab(double half, double above, double below, Mat m, Mat edge, double step = 3.0, double z = 0.0) {
        const int n = std::max(2, int(std::ceil(b.length / step)));
        for (int k = 0; k < n; ++k) {
            const double x0 = -mid + b.length * k / n, x1 = -mid + b.length * (k + 1) / n;
            const double t0 = top(x0) + above, t1 = top(x1) + above, u0 = top(x0) - below, u1 = top(x1) - below;
            const dvec3 up = normalize(dvec3(t0 - t1, x1 - x0, 0));
            quad({x0, t0, z - half}, {x1, t1, z - half}, {x1, t1, z + half}, {x0, t0, z + half}, up, m, 0.5);
            quad({x0, u0, z - half}, {x0, u0, z + half}, {x1, u1, z + half}, {x1, u1, z - half}, up * -1.0, edge, 0.5);
            quad({x0, u0, z + half}, {x0, t0, z + half}, {x1, t1, z + half}, {x1, u1, z + half}, {0, 0, 1}, edge, 0.5);
            quad({x0, u0, z - half}, {x1, u1, z - half}, {x1, t1, z - half}, {x0, t0, z - half}, {0, 0, -1}, edge, 0.5);
        }
        for (double end : {-1.0, 1.0}) {
            const double x = end * mid, t = top(x) + above, u = top(x) - below;
            quad({x, u, z - half}, {x, u, z + half}, {x, t, z + half}, {x, t, z - half}, {end, 0, 0}, edge, 0.5);
        }
    }
    // A wall of fill under the ramps, from the deck into the ground.
    void abutments(double half, Mat m) {
        for (double end : {-1.0, 1.0}) {
            const double from = end < 0 ? -mid : b.bankB - mid, to = end < 0 ? b.bankA - mid : mid;
            const int n = 10;
            for (int k = 0; k < n; ++k) {
                const double x0 = lerp(from, to, double(k) / n), x1 = lerp(from, to, double(k + 1) / n);
                for (double s : {-1.0, 1.0}) quad({x0, -3.0, s * half}, {x1, -3.0, s * half}, {x1, top(x1), s * half}, {x0, top(x0), s * half}, {0, 0, s}, m, 0.5);
            }
            const double x = end < 0 ? to : from;
            quad({x, -3.0, -half}, {x, -3.0, half}, {x, top(x), half}, {x, top(x), -half}, {-end, 0, 0}, m, 0.5);
        }
    }
    // Where the piers stand: at even steps over the water, at most `span` apart.
    std::vector<double> piers(double span) const {
        const double from = b.bankA - mid, to = b.bankB - mid;
        const int n = std::max(1, int(std::ceil((to - from) / span)));
        std::vector<double> x;
        for (int k = 0; k <= n; ++k) x.push_back(lerp(from, to, double(k) / n));
        return x;
    }
};

// The lamps: a post of the bridge's own material, and the light on top.
void lampPosts(Builder& s, CivilizationEra era) {
    const BridgeLamps lamps = bridgeLamps(s.b, era);
    for (int k = 0; k < lamps.count; ++k)
        for (double side : {-1.0, 1.0}) {
            const double x = -s.mid + s.b.length * k / (lamps.count - 1), z = side * lamps.sideM, y = s.top(x), high = y + lamps.highM;
            if (era == CivilizationEra::Industrial) {
                s.bar({x, y, z}, {x, high - 0.2, z}, 0.12, 0.12, Mat::Steel);
                s.block(x, z, 0.24, 0.24, high - 0.25, high + 0.2, Mat::Glow);
            } else if (era == CivilizationEra::Medieval) {
                s.bar({x, y + 0.9, z}, {x, high - 0.2, z}, 0.1, 0.1, Mat::Log);
                s.block(x, z, 0.13, 0.13, high - 0.2, high + 0.16, Mat::Glow);
                s.block(x, z, 0.2, 0.2, high + 0.16, high + 0.34, Mat::Log, 0.2);
            } else {
                s.log({x, y - 0.4, z}, {x, high - 0.1, z}, 0.07);
                s.block(x, z, 0.09, 0.09, high - 0.1, high + 0.3, Mat::Glow, 0.25);
            }
        }
}

// Bents of logs every few metres with a brace across each, beams along them, planks over those.
void trestle(Builder& s, bool ruins) {
    const double w = s.b.halfWidth, step = 6.0;
    const int n = int(std::ceil(s.b.length / step));
    for (int k = 0; k <= n; ++k) {
        const double x = -s.mid + s.b.length * k / n, y = s.top(x) - 0.55;
        for (double z : {-1.0, 1.0}) s.log({x, -4.0, z * (w + 0.5)}, {x, y + 0.1, z * (w - 0.25)}, 0.19);
        s.log({x, y, -w - 0.35}, {x, y, w + 0.35}, 0.17);
        if (y > 1.2) {
            s.log({x + 0.15, 0.4, -w - 0.2}, {x + 0.15, y - 0.2, w - 0.1}, 0.1);
            s.log({x - 0.15, 0.4, w + 0.2}, {x - 0.15, y - 0.2, -w + 0.1}, 0.1);
        }
        if (k == n) break;
        const double next = -s.mid + s.b.length * (k + 1) / n;
        for (double z : {-0.8, 0.0, 0.8}) s.log({x, s.top(x) - 0.28, z * w}, {next, s.top(next) - 0.28, z * w}, 0.14);
        // The railing: a post at each bent and one rail, lost here and there.
        for (double z : {-1.0, 1.0}) {
            s.log({x, s.top(x) - 0.5, z * (w + 0.12)}, {x, s.top(x) + 1.1, z * (w + 0.12)}, 0.08);
            if (!ruins || s.rng.uniform() < 0.5) s.log({x - 0.2, s.top(x) + 1.0, z * (w + 0.12)}, {next + 0.2, s.top(next) + 1.0, z * (w + 0.12)}, 0.065);
            if (!ruins || s.rng.uniform() < 0.4) s.log({x - 0.1, s.top(x) + 0.5, z * (w + 0.12)}, {next + 0.1, s.top(next) + 0.5, z * (w + 0.12)}, 0.05);
        }
    }
    if (!ruins) lampPosts(s, CivilizationEra::Prehistoric);
    const int planks = int(s.b.length / 0.42);
    for (int k = 0; k < planks; ++k) {
        const double x = -s.mid + (k + 0.5) * s.b.length / planks, y = s.top(x) - 0.05, out = s.rng.range(0.0, 0.25);
        s.bar({x, y, -w - out}, {x, y, w + s.rng.range(0.0, 0.25)}, 0.38, 0.1, Mat::Planks);
    }
}

// Round arches between piers with pointed feet against the current, walls filled over them, and parapets.
void arches(Builder& s, bool ruins) {
    const double w = s.b.halfWidth + 0.35;
    const std::vector<double> piers = s.piers(15.0);
    const double pier = 1.5;
    for (size_t k = 0; k + 1 < piers.size(); ++k) {
        const double from = piers[k] + pier, to = piers[k + 1] - pier, half = 0.5 * (to - from), middle = 0.5 * (from + to);
        // The soffit: half an ellipse, whose top stays under the deck.
        const double crown = std::min(s.top(middle) - 0.9, half);
        constexpr int kSteps = 14;
        const double ends[2] = {piers[k], piers[k + 1]};
        auto wall = [&](double x0, double y0, double x1, double y1) {
            for (double z : {-1.0, 1.0}) s.quad({x0, y0, z * w}, {x1, y1, z * w}, {x1, s.top(x1), z * w}, {x0, s.top(x0), z * w}, {0, 0, z}, Mat::Stone, 0.5);
        };
        wall(ends[0], -4.0, from, -4.0);
        wall(to, -4.0, ends[1], -4.0);
        double xa = from, ya = -0.4;
        for (int i = 1; i <= kSteps; ++i) {
            const double a = kPi * (1.0 - double(i) / kSteps), x = middle + half * std::cos(a), y = -0.4 + (crown + 0.4) * std::sin(a);
            wall(xa, ya, x, y);
            const dvec3 n = normalize(dvec3(middle - 0.5 * (x + xa), -0.5 * (y + ya) - 0.4, 0));
            s.quad({xa, ya, -w}, {x, y, -w}, {x, y, w}, {xa, ya, w}, n, Mat::Stone, 0.35);
            // The ring of larger stones round the arch, standing out of the wall.
            for (double z : {-1.0, 1.0}) {
                const dvec3 p(xa, ya, z * w), q(x, y, z * w), up0 = normalize(dvec3(xa - middle, (ya + 0.4) * half / (crown + 0.4), 0)) * 0.55, up1 = normalize(dvec3(x - middle, (y + 0.4) * half / (crown + 0.4), 0)) * 0.55;
                const dvec3 out(0, 0, z * 0.07);
                s.quad(p + out, q + out, q + up1 + out, p + up0 + out, {0, 0, z}, Mat::Stone, i % 2 ? 0.15 : 0.95);
            }
            xa = x;
            ya = y;
        }
        for (double z : {-4.0}) {
            s.quad({from, z, -w}, {from, -0.4, -w}, {from, -0.4, w}, {from, z, w}, {1, 0, 0}, Mat::Stone, 0.35);
            s.quad({to, z, -w}, {to, z, w}, {to, -0.4, w}, {to, -0.4, -w}, {-1, 0, 0}, Mat::Stone, 0.35);
        }
        if (k > 0) {
            // The cutwaters.
            const double x = piers[k], high = 1.6;
            for (double z : {-1.0, 1.0}) {
                const dvec3 tip(x, 0, z * (w + 1.9));
                const dvec3 p(x - pier, 0, z * w), q(x + pier, 0, z * w), down(0, -4.0, 0), up(0, high, 0), cap(x, high + 1.3, z * w);
                s.quad(p + down, tip + down, tip + up, p + up, normalize(dvec3(-1.9, 0, z * pier)), Mat::Stone, 0.6);
                s.quad(q + down, q + up, tip + up, tip + down, normalize(dvec3(1.9, 0, z * pier)), Mat::Stone, 0.6);
                s.quad(p + up, tip + up, cap, p + up, normalize(dvec3(-1.2, 1.6, z)), Mat::Stone, 0.4);
                s.quad(q + up, cap, tip + up, q + up, normalize(dvec3(1.2, 1.6, z)), Mat::Stone, 0.4);
            }
        }
    }
    s.abutments(w, Mat::Stone);
    s.slab(s.b.halfWidth, 0.0, 0.35, Mat::Cobbles, Mat::Stone);
    if (!ruins) lampPosts(s, CivilizationEra::Medieval);
    // The string course, and the parapets: in lengths, some fallen from a ruin.
    const int lengths = int(std::ceil(s.b.length / 3.0));
    for (int k = 0; k < lengths; ++k) {
        const double x0 = -s.mid + s.b.length * k / lengths, x1 = -s.mid + s.b.length * (k + 1) / lengths;
        for (double z : {-1.0, 1.0}) {
            s.bar({x0, s.top(x0) - 0.12, z * (w + 0.08)}, {x1, s.top(x1) - 0.12, z * (w + 0.08)}, 0.3, 0.24, Mat::Stone);
            if (ruins && s.rng.uniform() < 0.45) continue;
            s.bar({x0, s.top(x0) + 0.45, z * (w - 0.17)}, {x1, s.top(x1) + 0.45, z * (w - 0.17)}, 0.36, 0.95, Mat::Stone);
            s.bar({x0, s.top(x0) + 0.98, z * (w - 0.17)}, {x1, s.top(x1) + 0.98, z * (w - 0.17)}, 0.5, 0.14, Mat::Stone);
        }
    }
}

// Two trusses of riveted steel on concrete piers, with the road between them.
void truss(Builder& s, bool ruins) {
    const double w = s.b.halfWidth + 0.7, high = 6.2;
    s.slab(s.b.halfWidth + 0.3, 0.0, 0.45, Mat::Asphalt, Mat::Steel);
    s.abutments(s.b.halfWidth + 0.8, Mat::Concrete);
    const std::vector<double> piers = s.piers(52.0);
    for (size_t k = 0; k < piers.size(); ++k) {
        const double x = piers[k], y = s.top(x) - 1.0;
        s.block(x, 0, 1.5, w + 1.0, -5.0, y - 0.8, Mat::Concrete, 0.85);
        s.block(x, 0, 1.6, w + 1.1, y - 0.8, y, Mat::Concrete);
        if (k + 1 == piers.size()) break;
        // One span: panels with a leaning post at each end and crossing diagonals between.
        const double next = piers[k + 1], span = next - x;
        const int panels = std::max(4, int(std::lround(span / 6.5)));
        for (double z : {-w, w}) {
            auto low = [&](int i) { const double at = x + span * i / panels; return dvec3(at, s.top(at) - 0.35, z); };
            auto peak = [&](int i) { const double at = x + span * i / panels; return dvec3(at, s.top(at) + high, z); };
            s.bar(low(0), low(panels), 0.34, 0.75, Mat::Steel);
            s.bar(peak(1), peak(panels - 1), 0.36, 0.42, Mat::Steel);
            s.bar(low(0), peak(1), 0.36, 0.4, Mat::Steel);
            s.bar(low(panels), peak(panels - 1), 0.36, 0.4, Mat::Steel);
            for (int i = 1; i < panels; ++i) {
                s.bar(low(i), peak(i), 0.24, 0.26, Mat::Steel);
                if (i + 1 == panels) break;
                if (!ruins || s.rng.uniform() < 0.8) s.bar(low(i), peak(i + 1), 0.12, 0.2, Mat::Steel);
                if (!ruins || s.rng.uniform() < 0.8) s.bar(peak(i), low(i + 1), 0.12, 0.2, Mat::Steel);
            }
        }
        for (int i = 1; i < panels; ++i) {
            const double at = x + span * i / panels, y1 = s.top(at) + high, y0 = s.top(at) - 0.6;
            s.bar({at, y1, -w}, {at, y1, w}, 0.2, 0.3, Mat::Steel);
            s.bar({at, y0, -w}, {at, y0, w}, 0.25, 0.4, Mat::Steel);
            if (i + 1 == panels) break;
            const double to = x + span * (i + 1) / panels;
            s.bar({at, y1, i % 2 ? -w : w}, {to, s.top(to) + high, i % 2 ? w : -w}, 0.12, 0.12, Mat::Steel);
        }
    }
    // The railings and the lamps.
    const int posts = int(std::ceil(s.b.length / 2.5));
    for (int k = 0; k < posts; ++k) {
        const double x0 = -s.mid + s.b.length * k / posts, x1 = -s.mid + s.b.length * (k + 1) / posts;
        for (double z : {-1.0, 1.0}) {
            const double at = z * (s.b.halfWidth + 0.2);
            s.bar({x0, s.top(x0), at}, {x0, s.top(x0) + 1.05, at}, 0.07, 0.07, Mat::Steel);
            for (double h : {0.55, 1.05}) s.bar({x0, s.top(x0) + h, at}, {x1, s.top(x1) + h, at}, 0.06, 0.06, Mat::Steel);
        }
    }
    if (!ruins) lampPosts(s, CivilizationEra::Industrial);
}

// The arch of a newer bridge: one of its two ribs at `t`, 0 to 1 along it.
struct Rib {
    double from, to, rise, w;
    explicit Rib(const Bridge& b) : from(b.bankA - b.length * 0.5 - 6.0), to(b.bankB - b.length * 0.5 + 6.0), rise(std::clamp((to - from) * 0.17, 12.0, 46.0)), w(b.halfWidth) {}
    dvec3 operator()(double t, double side) const {
        const double up = 4.0 * t * (1.0 - t);
        return {lerp(from, to, t), up * rise - 1.5, side * (w + 1.1) * (1.0 - 0.88 * up)};
    }
};

// A thin white deck, hung by cables from one arch that leaps the whole river over it.
void arc(Builder& s, bool ruins) {
    const double w = s.b.halfWidth;
    s.slab(w + 0.5, 0.0, 0.3, Mat::Shell, Mat::Shell, 2.0);
    s.slab(w * 0.55, 0.0, 0.95, Mat::Shell, Mat::Shell, 2.0);
    s.abutments(w + 0.3, Mat::Shell);
    s.slab(0.07, 0.02, 0.0, Mat::Glow, Mat::Glow, 2.0, -w - 0.1);
    s.slab(0.07, 0.02, 0.0, Mat::Glow, Mat::Glow, 2.0, w + 0.1);
    const Rib rib(s.b);
    const int n = std::max(16, int((rib.to - rib.from) / 6.0));
    for (double side : {-1.0, 1.0}) {
        for (int k = 0; k < n; ++k) {
            const double t0 = double(k) / n, t1 = double(k + 1) / n, thick = lerp(1.5, 0.75, 4.0 * t0 * (1.0 - t0));
            s.bar(rib(t0, side), rib(t1, side), thick * 0.7, thick, Mat::Shell);
        }
        for (int k = 2; k < n - 1; ++k) {
            const dvec3 p = rib(double(k) / n, side);
            const double y = s.top(p.x);
            if (p.y > y + 2.0 && (!ruins || s.rng.uniform() < 0.5)) s.bar(p, {p.x, y, side * (w + 0.35)}, 0.07, 0.07, Mat::Steel);
        }
        // A low rail of glass and light.
        const int posts = int(std::ceil(s.b.length / 4.0));
        for (int k = 0; k < posts; ++k) {
            const double x0 = -s.mid + s.b.length * k / posts, x1 = -s.mid + s.b.length * (k + 1) / posts, z = side * (w + 0.3);
            s.bar({x0, s.top(x0), z}, {x0, s.top(x0) + 1.0, z}, 0.08, 0.14, Mat::Shell);
            s.bar({x0, s.top(x0) + 1.0, z}, {x1, s.top(x1) + 1.0, z}, 0.1, 0.07, Mat::Shell);
        }
    }
    for (int k = 4; k < n - 3; k += 2) s.bar(rib(double(k) / n, -1.0), rib(double(k) / n, 1.0), 0.3, 0.3, Mat::Shell);
}

}  // namespace

dvec3 bridgeArchAt(const Bridge& b, double t, double side) { return Rib(b)(t, side); }

BridgeLamps bridgeLamps(const Bridge& b, CivilizationEra era) {
    const auto every = [&](double metres) { return 1 + std::max(1, int(std::lround(b.length / metres))); };
    switch (era) {
        case CivilizationEra::Medieval: return {every(24.0), b.halfWidth + 0.18, 2.5};
        case CivilizationEra::Industrial: return {every(26.0), b.halfWidth + 0.35, 5.2};
        case CivilizationEra::SciFi: return {0, b.halfWidth + 0.1, 0.1};
        default: return {every(30.0), b.halfWidth + 0.12, 2.0};
    }
}

std::vector<SolidBox> bridgeSolids(const Bridge& b, CivilizationEra era) {
    std::vector<SolidBox> out;
    const double mid = b.length * 0.5, side = era == CivilizationEra::Industrial ? 6.4 : 1.0, edge = b.halfWidth + 0.5;
    const int n = int(std::ceil(b.length / 4.0));
    for (int k = 0; k < n; ++k) {
        const double along = (k + 0.5) * b.length / n, top = b.deckAt(along), half = 0.5 * b.length / n;
        const double bottom = along < b.bankA || along > b.bankB ? 0.0 : std::max(top - 1.0, 0.0);
        out.push_back({along - mid, 0.0, half, edge, top, bottom});
        for (double z : {-1.0, 1.0}) out.push_back({along - mid, z * edge, half, 0.25, top + side, top});
        // The braces over a truss carry a ship.
        if (era == CivilizationEra::Industrial && along > b.bankA && along < b.bankB) out.push_back({along - mid, 0.0, half, edge, top + side, top + side - 0.4});
    }
    if (era == CivilizationEra::SciFi) {
        const Rib rib(b);
        constexpr int kParts = 40;
        for (int k = 0; k < kParts; ++k)
            for (double z : {-1.0, 1.0}) {
                const dvec3 p = rib((k + 0.0) / kParts, z), q = rib((k + 1.0) / kParts, z);
                const double high = std::max(p.y, q.y) + 0.6, low = std::min(p.y, q.y) - 0.6;
                if (high > 0.5) out.push_back({0.5 * (p.x + q.x), 0.5 * (p.z + q.z), 0.5 * (q.x - p.x), 0.8, high, std::max(low, 0.0)});
            }
    }
    return out;
}

std::vector<BridgeVertex> buildBridge(const Bridge& b, CivilizationEra era, bool ruins) {
    Builder s(b);
    switch (era) {
        case CivilizationEra::Medieval: arches(s, ruins); break;
        case CivilizationEra::Industrial: truss(s, ruins); break;
        case CivilizationEra::SciFi: arc(s, ruins); break;
        default: trestle(s, ruins); break;
    }
    return std::move(s.out);
}

}  // namespace wx
