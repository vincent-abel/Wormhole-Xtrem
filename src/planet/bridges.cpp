#include "planet/bridges.h"

#include <algorithm>
#include <cmath>
#include <vector>

#include "core/hash.h"

namespace wx {

Bridge::Frame Bridge::frame(double radiusKm) const {
    Frame f;
    f.y = normalize(a + b);
    f.x = b - a;
    f.x = normalize(f.x - f.y * dot(f.x, f.y));
    f.z = cross(f.x, f.y);
    f.origin = f.y * (radiusKm + waterKm);
    return f;
}

bool findBridge(const dvec3& from, const dvec3& to, double radiusKm, double asideKm, const RiverAt& river, const GroundAndWater& ground, double halfWidthM, Bridge& out) {
    // Where the straight line meets the river: once, or the road would need several bridges.
    const double km = length(to - from) * radiusKm;
    const int steps = std::max(2, int(std::ceil(km / 0.1)));
    dvec3 before = from, meets;
    int side = 0, first = 0, crossings = 0;
    for (int k = 0; k <= steps; ++k) {
        const dvec3 d = normalize(from + (to - from) * (double(k) / steps));
        const RiverSpot s = river(d);
        if (!s.near) {
            side = 0;
            continue;
        }
        const int here = s.sideKm < 0 ? -1 : 1;
        if (side != 0 && here != side) {
            ++crossings;
            first = side;
            dvec3 lo = before, hi = d;
            for (int i = 0; i < 12; ++i) {
                const dvec3 middle = normalize(lo + hi);
                ((river(middle).sideKm < 0 ? -1 : 1) == side ? lo : hi) = middle;
            }
            meets = lo;
        }
        side = here;
        before = d;
    }
    if (crossings != 1) return false;

    // Along the river from there, both ways.
    struct Place {
        dvec3 dir, over;       // over: across the river, from the first side to the other
        double score;
    };
    std::vector<Place> places;
    const double probe = 0.03 / radiusKm;
    for (double way : {-1.0, 1.0}) {
        dvec3 at = meets, heading;
        for (double gone = 0; gone < asideKm; gone += 0.07) {
            const RiverSpot s = river(at);
            if (!s.near) break;
            const dvec3 east = normalize(cross(std::fabs(at.y) < 0.9 ? dvec3(0, 1, 0) : dvec3(1, 0, 0), at)), north = cross(at, east);
            const RiverSpot e = river(normalize(at + east * probe)), n = river(normalize(at + north * probe));
            if (!e.near || !n.near) break;
            const dvec3 slope = (east * (e.sideKm - s.sideKm) + north * (n.sideKm - s.sideKm)) / 0.03;
            const double steep = length(slope);
            if (steep < 0.15) break;
            const dvec3 uphill = slope / steep;
            at = normalize(at - uphill * (s.sideKm / steep / radiusKm));
            const double wide = 2.0 * s.halfKm / steep * 1000.0;
            if (s.halfKm > 0.015 && s.lakeKm < 0.02 && wide < kLongestBridgeM) places.push_back({at, uphill * double(-first), wide + 0.06 * gone * 1000.0});
            dvec3 along = cross(at, uphill);
            if (gone == 0) along = along * way;
            else if (dot(along, heading) < 0) along = along * -1.0;
            heading = along;
            at = normalize(at + along * (0.07 / radiusKm));
        }
    }
    std::sort(places.begin(), places.end(), [](const Place& p, const Place& q) { return p.score < q.score; });
    const double metre = 1e-3 / radiusKm;
    int tried = 0;
    for (const Place& p : places) {
        if (++tried > 24) break;
        // From the middle of the water to the bank on each side.
        auto at = [&](double along, double aside = 0.0) { return normalize(p.dir + (p.over * along + cross(p.over, p.dir) * aside) * metre); };
        double level;
        if (ground(p.dir, level) >= level) continue;
        auto bank = [&](double way) {
            for (double m = 3.0; m < kLongestBridgeM; m += 3.0) {
                double water;
                if (ground(at(way * m), water) > water + 0.0003) return m;
            }
            return 1e9;
        };
        const double back = bank(-1.0), ahead = bank(1.0);
        if (back + ahead > kLongestBridgeM) continue;
        Bridge c;
        c.waterKm = level;
        c.a = at(-back - kBridgeRampM);
        c.b = at(ahead + kBridgeRampM);
        c.bankA = kBridgeRampM;
        c.bankB = c.bankA + back + ahead;
        c.length = c.bankB + kBridgeRampM;
        c.halfWidth = halfWidthM;
        // The ground at each end and along the way up to it: dry, low, and nowhere above the deck.
        bool fits = true;
        auto foot = [&](double along, double& highest) {
            for (double aside : {-halfWidthM, 0.0, halfWidthM}) {
                double water;
                const double h = ground(at(along, aside), water);
                fits = fits && h > water + 0.0003;
                highest = std::max(highest, (h - level) * 1000.0);
            }
        };
        c.groundA = c.groundB = -1e9;
        foot(-back - kBridgeRampM, c.groundA);
        foot(ahead + kBridgeRampM, c.groundB);
        c.deck = std::max(std::max(c.groundA, c.groundB) + 0.6, 4.5);
        fits = fits && std::min(c.groundA, c.groundB) > 0.3 && c.deck < 9.0;
        for (double m = 4.0; fits && m < kBridgeRampM; m += 4.0)
            for (double end : {0.0, 1.0}) {
                const double along = end > 0 ? c.length - m : m;
                double highest = -1e9;
                foot(along - kBridgeRampM - back, highest);
                fits = fits && highest < c.deckAt(along) + 0.05;
            }
        // No shoal in the middle, which would show as an island under the deck.
        for (double m = -back + 6.0; fits && m < ahead - 6.0; m += 6.0) {
            double water;
            fits = ground(at(m), water) < water && std::fabs(water - level) < 0.001;
        }
        if (!fits) continue;
        c.seed = uint32_t(mix64(uint64_t(std::llround(p.dir.x * 1e7)) * 73856093ull ^ uint64_t(std::llround(p.dir.y * 1e7)) * 19349663ull ^ uint64_t(std::llround(p.dir.z * 1e7))));
        out = c;
        return true;
    }
    return false;
}

}  // namespace wx
