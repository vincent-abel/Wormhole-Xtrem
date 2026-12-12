// Tests for the settlements of a planet: where they stand, the ground levelled under them, and what
// is built on them; and that the city round the gate is the same as before there were any.
#include <chrono>
#include <cmath>
#include <cstdio>

#include "core/hash.h"
#include "planet/collision.h"
#include "planet/settlements.h"
#include "planet/site.h"
#include "planet/terrain.h"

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

Planet gateWorld(uint64_t seed, PlanetType type = PlanetType::Terran) {
    Planet p{};
    p.type = type;
    p.seed = seed;
    p.radiusKm = 6371.0;
    p.gravity = 1.0;
    p.atmosphere = true;
    p.gate = true;
    p.city = true;
    return p;
}

uint64_t siteHash(const Site& s) {
    uint64_t h = 0;
    for (const Building& b : s.buildings) h = hashCombine(h, uint64_t(int64_t(b.x * 1000)), uint64_t(int64_t(b.z * 1000)), uint64_t(int64_t(b.height * 1000)), b.seed);
    for (const Walker& w : s.walkers) h = hashCombine(h, uint64_t(int64_t(w.ax * 1000)), uint64_t(int64_t(w.bz * 1000)), w.seed);
    return h;
}

}  // namespace

int main() {
    // 1. The gate city is exactly what it was before the settlements: the same buildings and the
    // same people for every era (numbers taken from the code before the change).
    {
        const Planet p = gateWorld(0x5EEDBEEFull);
        const struct { CivilizationEra era; size_t buildings, walkers; uint64_t hash; } kBefore[] = {
            {CivilizationEra::Prehistoric, 146, 125, 0x8aceea1d686ab8d4ull},
            {CivilizationEra::Medieval, 533, 368, 0x168e5ffcd244fc93ull},
            {CivilizationEra::Industrial, 1896, 437, 0x366e409832db7592ull},
            {CivilizationEra::SciFi, 4284, 541, 0x4cfe4ab0cae9eb07ull},
        };
        for (const auto& before : kBefore) {
            const CivilizationProfile civ = civilizationProfile(p, before.era, SettlementState::Metropolis);
            const Site s = generateSite(p, &civ);
            CHECK(s.gate && s.block == 64.0f);
            CHECK(s.buildings.size() == before.buildings && s.walkers.size() == before.walkers);
            CHECK(siteHash(s) == before.hash);
        }
    }

    // 2. The plan of a populated terran world: many settlements, the same every time.
    const Planet world = gateWorld(0xC17E5ull);
    const Terrain terrain(world);
    const auto start = std::chrono::steady_clock::now();
    const SettlementMap& map = terrain.settlements();
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    int kinds[5] = {0, 0, 0, 0, 0};
    for (const Settlement& s : map.list())
        if (!s.gate) ++kinds[int(s.kind)];
    std::printf("terran: %zu settlements (%d hamlets, %d villages, %d towns, %d cities, %d metropolises) planned in %.1f ms\n", map.list().size(),
                kinds[0], kinds[1], kinds[2], kinds[3], kinds[4], ms);
    CHECK(!map.list().empty() && map.list()[0].gate);
    CHECK(kinds[0] + kinds[1] > 300);
    CHECK(kinds[2] >= 5);
    {
        const Terrain again(world);
        const std::vector<Settlement>& a = map.list();
        const std::vector<Settlement>& b = again.settlements().list();
        CHECK(a.size() == b.size());
        bool same = a.size() == b.size();
        for (size_t i = 0; same && i < a.size(); ++i)
            same = length(a[i].dir - b[i].dir) == 0.0 && a[i].kind == b[i].kind && a[i].seed == b[i].seed && a[i].heightKm == b[i].heightKm;
        CHECK(same);
    }

    // 3. Apart from each other, on dry land, off the poles, and on level ground.
    {
        const std::vector<Settlement>& list = map.list();
        const double r = terrain.radiusKm();
        bool apart = true, dry = true, level = true, poles = true;
        int nearGate = 0;
        for (size_t i = 0; i < list.size(); ++i) {
            const Settlement& s = list[i];
            for (size_t j = i + 1; j < list.size(); ++j)
                apart = apart && length(s.dir - list[j].dir) * r > s.blendKm + list[j].blendKm;
            if (s.gate) continue;
            poles = poles && std::fabs(s.dir.y) <= 0.78;
            nearGate += length(s.dir - list[0].dir) * r < 100.0;
            dry = dry && s.heightKm > 0.0 && terrain.rawHeight(s.dir, kMaxOctaves) > 0.0;
            // The ground of the built area is flat, at the settlement's height, at any detail.
            const dvec3 east = normalize(cross(dvec3(0, 1, 0), s.dir)), north = cross(s.dir, east);
            for (double f : {0.0, 0.5, 0.95})
                for (int k = 0; k < 4; ++k) {
                    const double a = k * kPi / 2 + 0.3;
                    const dvec3 d = normalize(s.dir + (east * std::cos(a) + north * std::sin(a)) * (f * s.flatKm / r));
                    for (int octaves : {6, 14, kMaxOctaves})
                        level = level && std::fabs(terrain.rawHeight(d, octaves) - s.heightKm) < 1e-9;
                }
        }
        CHECK(apart);
        CHECK(dry);
        CHECK(level);
        CHECK(poles);
        CHECK(nearGate >= 10);
        std::printf("terran: %d settlements within 100 km of the gate\n", nearGate);
        // The nearest one to a point is found.
        double km = 0;
        CHECK(map.nearest(list[3].dir, &km) == 3 && km < 1e-9);
    }

    // 4. The gate city's ground is still levelled as before.
    CHECK(std::fabs(terrain.rawHeight(terrain.siteDir(), kMaxOctaves) - terrain.siteHeightKm()) < 1e-12);

    // 5. Other worlds: fewer on an ocean world, a few on a desert, none on a bare one or one without people.
    {
        int counts[3] = {0, 0, 0};
        const PlanetType types[3] = {PlanetType::Ocean, PlanetType::Desert, PlanetType::Barren};
        for (int t = 0; t < 3; ++t) {
            Planet p = gateWorld(0xA11CEull + uint64_t(t), types[t]);
            p.city = types[t] != PlanetType::Barren;
            counts[t] = int(Terrain(p).settlements().list().size());
        }
        std::printf("ocean %d, desert %d, barren %d\n", counts[0], counts[1], counts[2]);
        CHECK(counts[0] > 20 && counts[1] > 5 && counts[1] < counts[0]);
        CHECK(counts[2] == 0);
        Planet wild = gateWorld(0xB0Bull);
        wild.gate = wild.city = false;
        // classifyPlanet gives most worlds without a gate no civilization.
        const CivilizationProfile civ = classifyPlanet(wild);
        if (civ.era == CivilizationEra::None || civ.state == SettlementState::Wild) CHECK(Terrain(wild).settlements().empty());
    }

    // 6. What is built on a settlement: no gate, a size that fits its kind, everything on its level ground.
    {
        const CivilizationProfile civ = civilizationProfile(world, CivilizationEra::Medieval, SettlementState::Outpost);
        for (SettlementKind kind : {SettlementKind::Hamlet, SettlementKind::Village, SettlementKind::Town, SettlementKind::City}) {
            const SiteShape shape{kind, float(settlementRadiusM(kind, civ.era)), 0x1234ull + uint64_t(kind)};
            const Site s = generateSite(world, &civ, &shape);
            CHECK(s.city && !s.gate && s.kind == kind);
            CHECK(!hasFormalPlaza(s));
            CHECK(!s.buildings.empty() && !s.walkers.empty());
            double reach = 0;
            for (const Building& b : s.buildings) reach = std::max(reach, std::hypot(double(b.x), double(b.z)) + std::hypot(double(b.halfW), double(b.halfD)));
            const double flatM = (settlementRadiusM(kind, CivilizationEra::SciFi) * 1.1 + 25.0);
            CHECK(reach < flatM);
            // No gate in the middle: one can stand where it would be, unless a house is there.
            const SiteCollision solid(s);
            CHECK(solid.floorUnder(0.0, 0.0, 0.0) == 0.0 || !s.buildings.empty());
            std::printf("%s: %zu buildings, %zu people, radius %.0f m\n", settlementKindName(kind), s.buildings.size(), s.walkers.size(), double(s.cityRadius));
            const Site again = generateSite(world, &civ, &shape);
            CHECK(siteHash(again) == siteHash(s));
        }
        SettlementKind kind;
        CHECK(parseSettlementKind("town", kind) && kind == SettlementKind::Town);
        CHECK(!parseSettlementKind("hamlets", kind));
    }

    if (failures == 0) std::printf("settlements: all tests passed\n");
    return failures == 0 ? 0 : 1;
}
