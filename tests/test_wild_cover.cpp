// The rocks and plants of the open ground: the same for everyone, by kind of world, and never on a
// gate's ground or in the sea.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

#include "galaxy/system.h"
#include "planet/drawn_ground.h"
#include "planet/terrain.h"
#include "planet/wild_cover.h"

using namespace wx;

static int failures = 0;
#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);          \
            ++failures;                                                          \
        }                                                                        \
    } while (0)

namespace {

Planet world(PlanetType type, bool gate = false) {
    Planet p;
    p.type = type;
    p.radiusKm = 3000;
    p.seed = 0xC0FFEEull + uint64_t(type);
    p.gate = gate;
    return p;
}

struct Count {
    int rocks = 0, shrubs = 0, trees = 0;
};

Count fill(WildCover& cover, const dvec3& dir) {
    while (!cover.update(dir, 2000)) {}
    Count c;
    cover.visit([&](const WildThing& t) {
        if (t.kind == WildKind::Rock) ++c.rocks;
        if (t.kind == WildKind::Shrub) ++c.shrubs;
        if (t.kind == WildKind::Tree) ++c.trees;
    });
    return c;
}

}  // namespace

int main() {
    const dvec3 here = normalize(dvec3(0.31, 0.22, 0.9));

    // A barren world: rocks only, many of them, and the same places twice over.
    {
        const Planet p = world(PlanetType::Barren);
        Terrain t(p);
        WildCover a(t, p.seed), b(t, p.seed);
        const Count ca = fill(a, here), cb = fill(b, here);
        CHECK(ca.rocks > 200);
        CHECK(ca.shrubs == 0 && ca.trees == 0);
        CHECK(ca.rocks == cb.rocks);
        std::vector<const WildThing*> na, nb;
        const dvec3 ground = here * (t.radiusKm() + t.surfaceHeight(here));
        a.near(ground, 50.0, na);
        b.near(ground, 50.0, nb);
        CHECK(!na.empty() && na.size() == nb.size());
        // A walker cannot stand inside a large rock, and keeps clear of it once pushed.
        const WildThing* big = nullptr;
        a.visit([&](const WildThing& w) { if (!big && w.solidRadiusM() > 0.5) big = &w; });
        CHECK(big != nullptr);
        if (big) {
            const dvec3 in = big->posKm + big->up * 0.0003;
            const dvec3 out = a.pushWalkerOut(in, 0.4);
            CHECK(length(out - in) * 1000.0 > 0.5);
            CHECK(length(a.pushWalkerOut(out, 0.4) - out) * 1000.0 < 0.05);
        }
        // Each stands on the ground, a little sunk into it.
        for (const WildThing* w : na) {
            const double groundKm = t.radiusKm() + t.surfaceHeight(w->up);
            CHECK(std::fabs(length(w->posKm) - groundKm) * 1000.0 < 0.2 * w->sizeM + 0.01);
        }
    }

    // A green world grows plants; a desert few; nothing on a world of gas.
    {
        const Planet p = world(PlanetType::Terran);
        Terrain t(p);
        WildCover c(t, p.seed);
        // Somewhere on its land below the bare heights of the mountains, and somewhere on those.
        auto find = [&](auto good) {
            dvec3 d = here;
            for (int k = 0; k < 2000 && !good(d); ++k) d = normalize(dvec3(std::sin(k * 1.7), std::cos(k * 2.3) * 0.5, std::cos(k * 1.1)));
            return d;
        };
        const dvec3 land = find([&](const dvec3& d) {
            const double h = t.rawHeight(d, kMaxOctaves);
            return h > 0.3 && t.cover(d, h).bare < 0.1;
        });
        const Count n = fill(c, land);
        CHECK(n.trees + n.shrubs > 100);
        c.visit([&](const WildThing& w) { CHECK(t.rawHeight(w.up, kMaxOctaves) >= 0.004); });
        // Nothing grows on the bare rock of the heights.
        const dvec3 heights = find([&](const dvec3& d) {
            const double h = t.rawHeight(d, kMaxOctaves);
            return h > 3.0 && t.cover(d, h).bare > 0.99;
        });
        WildCover high(t, p.seed);
        fill(high, heights);
        high.visit([&](const WildThing& w) {
            const double h = t.rawHeight(w.up, kMaxOctaves);
            if (t.cover(w.up, h).bare > 0.99) CHECK(w.kind == WildKind::Rock);
        });

        // The far forest: trees alone, set a few at a time on the ground as the terrain's mesh draws it
        // from afar (DrawnGround), at the levels of detail it is drawn at from its reach, each change counted.
        WildCover far(t, p.seed, WildCover::Reach::Far);
        const uint64_t before = far.revision();
        for (int i = 0; i < 12; ++i) far.update(land, 300);
        CHECK(far.revision() > before);
        DrawnGround drawn(t);
        int trees = 0, set = 0;
        far.visit([&](const WildThing& w) {
            ++trees;
            CHECK(w.kind == WildKind::Tree && w.tier == kFarTreeTier);
            bool any = false;
            for (float m : w.drawnM) any = any || m != 0.0f;
            if (!any || ++set > 20) return;
            const double coarsest = drawn.coarsestKm(w.up);
            auto levelAt = [&](double km) { return std::clamp(int(std::floor(std::log2(coarsest / km) + 0.5)), 0, kDrawnLevels - 1); };
            const int from = levelAt(wildTier(kFarTreeTier).rangeM / 1000.0), to = std::min(levelAt(0.3) + 1, kDrawnLevels - 1);
            double offsets[kDrawnLevels] = {};
            drawn.offsets(w.up, offsets);
            for (int k = from; k <= to; ++k) CHECK(std::fabs(w.drawnM[k] - offsets[k] * 1000.0) < 0.01 && std::fabs(w.drawnM[k]) < 60.0f);
        });
        CHECK(trees > 50 && set > 20);
    }
    {
        const Planet p = world(PlanetType::GasGiant);
        Terrain t(p);
        WildCover c(t, p.seed);
        const Count n = fill(c, here);
        CHECK(n.rocks + n.shrubs + n.trees == 0);
    }

    // The levelled ground of a gate stays clear.
    {
        const Planet p = world(PlanetType::Desert, true);
        Terrain t(p);
        CHECK(t.hasSite());
        WildCover c(t, p.seed);
        const Count n = fill(c, t.siteDir());
        CHECK(n.rocks > 0);
        c.visit([&](const WildThing& w) { CHECK(length(w.up - t.siteDir()) * t.radiusKm() >= t.siteFlatKm()); });
    }

    // Moving on forgets what is far behind, and finds new ground ahead.
    {
        const Planet p = world(PlanetType::Lava);
        Terrain t(p);
        WildCover c(t, p.seed);
        fill(c, here);
        const size_t before = c.places();
        const dvec3 far = normalize(here + dvec3(1, 0, 0) * (5.0 / t.radiusKm()));
        fill(c, far);
        CHECK(c.places() < before * 2);
        std::vector<const WildThing*> old;
        c.near(here * (t.radiusKm() + t.surfaceHeight(here)), 100.0, old);
        CHECK(old.empty());
    }

    if (failures == 0) std::printf("wild_cover: all checks passed\n");
    return failures == 0 ? 0 : 1;
}
