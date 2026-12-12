// Tests for the settlements of a planet: where they stand, the ground levelled under them, and what
// is built on them; and that the city round the gate is the same as before there were any.
#include <chrono>
#include <cmath>
#include <cstdio>

#include "core/hash.h"
#include "planet/collision.h"
#include "planet/drawn_ground.h"
#include "planet/settlements.h"
#include "planet/site.h"
#include "planet/terrain.h"
#include "planet/village_layout.h"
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
            const SiteShape shape{kind, float(settlementRadiusM(kind, civ.era)), 0x1234ull + uint64_t(kind), true, {}};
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

    // 7. The lanes of the small places: they wind, houses line them facing every way, none on a lane or
    // in another; a turned house is as solid as it is drawn.
    for (CivilizationEra era : {CivilizationEra::Prehistoric, CivilizationEra::Medieval, CivilizationEra::Industrial, CivilizationEra::SciFi}) {
        const CivilizationProfile civ = civilizationProfile(world, era, SettlementState::Outpost);
        for (SettlementKind kind : {SettlementKind::Hamlet, SettlementKind::Village, SettlementKind::Town})
            for (uint64_t seed = 1; seed <= 6; ++seed) {
                const SiteShape shape{kind, float(settlementRadiusM(kind, era)), mix64(seed * 77), false, {0.4f, 2.9f}};
                const Site s = generateSite(world, &civ, &shape);
                const size_t least = kind == SettlementKind::Hamlet ? 4 : kind == SettlementKind::Village ? 16 : 60;
                if (s.buildings.size() < least) std::printf("%s of era %d: only %zu buildings\n", settlementKindName(kind), int(era), s.buildings.size());
                CHECK(s.buildings.size() >= least);
                CHECK(!s.lanes.empty());
                bool offLanes = true, apart = true;
                int quarters[4] = {0, 0, 0, 0};
                for (size_t i = 0; i < s.buildings.size(); ++i) {
                    const Building& b = s.buildings[i];
                    for (const Lane& l : s.lanes) offLanes = offLanes && (laneDistance(l, double(b.x), double(b.z)) > 0.5);
                    if (b.yaw != 0.0f) ++quarters[int(std::floor((double(b.yaw) / (2 * kPi) + 2.0) * 4.0)) & 3];
                    for (size_t j = i + 1; j < s.buildings.size(); ++j) apart = apart && !s.buildings[j].contains(b.x, b.z, 0.0f);
                }
                CHECK(offLanes);
                CHECK(apart);
                if (kind >= SettlementKind::Village) CHECK(quarters[0] > 0 && quarters[1] > 0 && quarters[2] > 0 && quarters[3] > 0);
            }
    }
    {
        Building b{};
        b.x = 10.0f; b.z = -4.0f; b.halfW = 8.0f; b.halfD = 2.0f; b.height = 6.0f; b.yaw = float(kPi / 2);
        CHECK(b.contains(10.0f, 3.0f, 0.0f) && !b.contains(17.0f, -4.0f, 0.0f));
        for (const SolidBox& box : buildingTiers(b, CivilizationEra::Medieval)) {
            CHECK(box.reachZ() > box.reachX());
            double u, v, dx, dz;
            box.local(double(b.x) + 1.0, double(b.z) + 2.0, u, v);
            box.outward(u, v, dx, dz);
            CHECK(std::fabs(dx - 1.0) < 1e-6 && std::fabs(dz - 2.0) < 1e-6);
        }
    }

    // 8. Fields, hedges and roads round a settlement, and what grows wild: nothing on the fields, the
    // roads and the built ground, and no rock even in the hedges.
    {
        const std::vector<Settlement>& list = map.list();
        const double radiusM = terrain.radiusKm() * 1000.0;
        int seen = 0, inHedges = 0, outside = 0;
        size_t counts[5] = {0, 0, 0, 0, 0};
        bool clear = true, stones = true, roads = true, same = true;
        for (size_t i = 1; i < list.size() && seen < 12; ++i) {
            const Settlement& s = list[i];
            if (s.kind != SettlementKind::Village && s.kind != SettlementKind::Hamlet) continue;
            ++seen;
            roads = roads && s.exitCount >= 2;
            const double fieldsM = fieldsRadiusM(s.kind);
            dvec3 east, north;
            settlementAxes(s.dir, east, north);
            for (double x = -fieldsM; x <= fieldsM; x += 17.0)
                for (double z = -fieldsM; z <= fieldsM; z += 17.0) {
                    const SettlementGround g = settlementGroundAt(s, x, z);
                    ++counts[int(g)];
                    same = same && (g == SettlementGround::Wild || map.groundAt(normalize(s.dir + (east * x + north * z) / radiusM)) != SettlementGround::Wild);
                }
            // Every place of the two grids of wild things round it.
            WildCover cover(terrain, world.seed);
            for (int step = 0; step < 4000 && !cover.update(s.dir, 4000); ++step) {}
            cover.visit([&](const WildThing& w) {
                const SettlementGround g = map.groundAt(normalize(w.posKm));
                clear = clear && (g == SettlementGround::Wild || g == SettlementGround::Hedge);
                stones = stones && !(g == SettlementGround::Hedge && w.kind == WildKind::Rock);
                (g == SettlementGround::Hedge ? inHedges : outside)++;
            });
        }
        std::printf("round %d small settlements: %zu field, %zu hedge, %zu road samples; wild things: %d in hedges, %d outside\n", seen,
                    counts[int(SettlementGround::Field)], counts[int(SettlementGround::Hedge)], counts[int(SettlementGround::Road)], inHedges, outside);
        CHECK(seen == 12);
        CHECK(roads);
        CHECK(same);
        CHECK(clear);
        CHECK(stones);
        CHECK(outside > 100);
        CHECK(counts[int(SettlementGround::Field)] > 10 * counts[int(SettlementGround::Road)]);
        CHECK(counts[int(SettlementGround::Hedge)] > 0 && counts[int(SettlementGround::Road)] > 0);
        // Hamlets stand about the villages, so that several places are near each other.
        int together = 0;
        for (size_t i = 1; i < list.size(); ++i) {
            int near = 0;
            for (size_t j = 1; j < list.size() && near < 2; ++j) near += j != i && length(list[i].dir - list[j].dir) * terrain.radiusKm() < 7.0;
            together += near >= 2;
        }
        std::printf("%d settlements with two others within 7 km\n", together);
        CHECK(together > 100);
    }

    // 9. The roads between neighbours: they reach both places, over dry and gentle ground, join most
    // places to another, and nothing wild stands on them.
    {
        const std::vector<Settlement>& list = map.list();
        const double radiusM = terrain.radiusKm() * 1000.0;
        size_t joined = 0, alone = 0, toGate = 0;
        for (size_t i = 0; i < list.size(); ++i) {
            const Settlement& s = list[i];
            if (s.gate) {
                toGate = map.roadsOf(i).size();
                continue;
            }
            CHECK(map.roadsOf(i).size() == s.joined && s.joined <= s.exitCount && s.exitCount <= kMaxExits);
            double nearestKm = 1e300;
            for (size_t j = 0; j < list.size(); ++j)
                if (j != i) nearestKm = std::min(nearestKm, length(list[j].dir - s.dir) * terrain.radiusKm());
            if (nearestKm > 9.0) continue;
            ++(s.joined > 0 ? joined : alone);
        }
        std::printf("%zu roads, %zu of them to the gate city; of the places with another within 9 km, %zu are joined and %zu are not\n", map.roads().size(), toGate,
                    joined, alone);
        CHECK(map.roads().size() > 300);
        // Where a road crosses a river it does so on a bridge, from bank to bank and square to the river; there
        // are not too many of them, and none near another.
        {
            CHECK(map.bridges().size() >= 5 && map.bridges().size() <= kMostBridges);
            size_t used = 0;
            double longest = 0;
            for (const RoadLink& link : map.roads()) used += link.bridge >= 0;
            CHECK(used == map.bridges().size());
            const double metre = 1.0 / radiusM;
            for (size_t k = 0; k < map.bridges().size(); ++k) {
                const Bridge& b = map.bridges()[k];
                for (size_t j = 0; j < k; ++j) CHECK(length(map.bridges()[j].a - b.a) * terrain.radiusKm() > kBridgesApartKm);
                longest = std::max(longest, b.bankB - b.bankA);
                CHECK(std::fabs(length(b.b - b.a) * radiusM - b.length) < 0.1 && b.bankB - b.bankA <= kLongestBridgeM);
                double water;
                auto at = [&](double along) { return normalize(b.a + (b.b - b.a) * (along / b.length)); };
                // Dry ground under both ends, at the level of the deck, and water from one bank to the other.
                for (double end : {0.0, b.length}) {
                    const double ground = terrain.rawHeight(at(end), kMaxOctaves, water);
                    CHECK(ground > water);
                    CHECK(std::fabs((ground - b.waterKm) * 1000.0 - b.deckAt(end)) < 1.5);
                }
                for (double along = b.bankA + 6.0; along < b.bankB - 6.0; along += 6.0) {
                    const double ground = terrain.rawHeight(at(along), kMaxOctaves, water);
                    CHECK(ground < water && std::fabs(water - b.waterKm) < 0.0015);
                    CHECK(b.deckAt(along) > 4.0);
                    CHECK(terrain.waterDepth(at(along)) > 0.0);
                }
                for (double along = 0; along < b.length; along += 2.0) CHECK(std::fabs(b.deckAt(along + 2.0) - b.deckAt(along)) < 0.5);
                // Square to the river: along its middle, the distance to it grows straight down the bridge.
                double half, before, after, aside, level;
                const dvec3 middle = at(0.5 * (b.bankA + b.bankB)), over = normalize(b.b - b.a), along = cross(over, middle);
                CHECK(terrain.waterAt(normalize(middle + over * (-30 * metre)), half, before, level));
                CHECK(terrain.waterAt(normalize(middle + over * (30 * metre)), half, after, level));
                CHECK(terrain.waterAt(normalize(middle + along * (30 * metre)), half, aside, level));
                const double slope = (after - before) / 2.0, drift = aside - 0.5 * (before + after);
                CHECK(std::fabs(drift) < 0.35 * std::fabs(slope));
            }
            // The road runs over its deck, and the walker's water is the river's.
            for (size_t r = 0; r < map.roads().size(); ++r) {
                if (map.roads()[r].bridge < 0) continue;
                const Bridge& b = map.bridges()[size_t(map.roads()[r].bridge)];
                size_t over = 0, wet = 0;
                for (const RoadPoint& q : map.road(r).points) {
                    double water;
                    const double ground = terrain.rawHeight(q.dir, kMaxOctaves, water);
                    if (q.bridge) ++over;
                    wet += !q.bridge && ground < water;
                    if (q.bridge) CHECK(q.heightKm > b.waterKm);
                }
                CHECK(over > 5);
                CHECK(wet == 0);
            }
            std::printf("%zu bridges, over %.0f m of water at most\n", map.bridges().size(), longest);
        }
        CHECK(joined > 12 * alone);
        bool reach = true, steps = true, dry = true, under = true;
        double worstMs = 0, allMs = 0, lengthM = 0, straightM = 0, steep = 0, steepStraight = 0;
        size_t laid = 0, drawnAt = 0;
        double drawnOff[kDrawnLevels] = {};
        for (size_t r = 0; r < map.roads().size(); r += map.roads().size() / 120 + 1) {
            const RoadLink& link = map.roads()[r];
            const auto from = std::chrono::steady_clock::now();
            const RoadPath& path = map.road(r);
            const double took = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count();
            worstMs = std::max(worstMs, took);
            allMs += took;
            ++laid;
            // Its ends stand on the roads through the fields of both (or in the gate city).
            auto ends = [&](const Settlement& s, const dvec3& end) {
                const dvec3 off = (end - s.dir) * radiusM;
                if (s.gate) return length(off) < 500.0;
                dvec3 east, north;
                settlementAxes(s.dir, east, north);
                return length(off) < fieldsRadiusM(s.kind) && roadDistanceM(s, dot(off, east), dot(off, north), fieldsRadiusM(s.kind)) < 1.0;
            };
            reach = reach && path.points.size() > 10 && ends(list[link.a], path.points.front().dir) && ends(list[link.b], path.points.back().dir);
            size_t wet = 0;
            for (size_t k = 0; k + 1 < path.points.size(); ++k) {
                const double m = length(path.points[k + 1].dir - path.points[k].dir) * radiusM;
                steps = steps && m < kRoadStepM * 1.1;
                lengthM += m;
                if (k % 10 == 0 && k + 10 < path.points.size()) steep += std::fabs(path.points[k + 10].heightKm - path.points[k].heightKm) * 1000.0 > 0.15 * 10 * kRoadStepM;
                wet += path.points[k].heightKm < 0.0;
            }
            dry = dry && double(wet) < 0.35 * double(path.points.size());
            const dvec3 a = path.points.front().dir, b = path.points.back().dir;
            const int n = int(length(b - a) * radiusM / kRoadStepM) + 1;
            double before = terrain.rawHeight(a, kMaxOctaves);
            for (int k = 1; k <= n; ++k) {
                const double h = terrain.rawHeight(normalize(a + (b - a) * (double(k) / n)), kMaxOctaves);
                if (k % 10 == 0) {
                    steepStraight += std::fabs(h - before) * 1000.0 > 0.15 * 10 * kRoadStepM;
                    before = h;
                }
            }
            straightM += length(b - a) * radiusM;
            if (link.bridge < 0) under = under && std::fabs(path.points[path.points.size() / 2].heightKm - terrain.rawHeight(path.points[path.points.size() / 2].dir, kMaxOctaves)) < 1e-6;
            // The ground as it is drawn: the finest mesh follows the road closely, the coarser ones less and less.
            if (r % 5 == 0) {
                DrawnGround drawn(terrain);
                CHECK(drawn.coarsestKm(path.points.front().dir) > 55.0);      // further than roads are drawn
                for (size_t k = 0; k < path.points.size(); k += 7) {
                    double offsets[kDrawnLevels];
                    drawn.offsets(path.points[k].dir, offsets);
                    for (int l = 0; l < kDrawnLevels; ++l) drawnOff[l] += std::fabs(offsets[l]) * 1000.0;
                    ++drawnAt;
                }
            }
            // Nothing wild on it, half way.
            if (r % 5 == 0) {
                const dvec3 middle = path.points[path.points.size() / 2].dir;
                CHECK(map.groundAt(middle) == SettlementGround::Road);
                WildCover cover(terrain, world.seed);
                for (int step = 0; step < 4000 && !cover.update(middle, 4000); ++step) {}
                bool clear = true;
                cover.visit([&](const WildThing& w) { clear = clear && map.countryRoadM(normalize(w.posKm)) > 1.0; });
                CHECK(clear);
            }
        }
        std::printf("%zu roads laid in %.1f ms each (%.1f at worst), %.2f times the straight line, with %.2f stretches a km steeper than 15%% against %.2f straight\n", laid, allMs / double(laid),
                    worstMs, lengthM / straightM, steep / lengthM * 1000.0, steepStraight / straightM * 1000.0);
        std::printf("the ground is drawn %.1f m off the roads at the coarsest level, %.2f m at the finest\n", drawnOff[0] / double(drawnAt), drawnOff[kDrawnLevels - 1] / double(drawnAt));
        CHECK(drawnOff[kDrawnLevels - 1] < 1.5 * double(drawnAt) && drawnOff[0] > 4.0 * drawnOff[kDrawnLevels - 1]);
        CHECK(reach);
        CHECK(steps);
        CHECK(dry);
        CHECK(under);
        CHECK(lengthM < 1.5 * straightM);
        CHECK(steep / lengthM <= steepStraight / straightM * 0.9);
    }

    // 10. A town of the old peoples grew along its lanes to its last houses, without a grid round it; a
    // later one has an old core with an uneven edge, and its lanes run on past it.
    {
        const Planet world = gateWorld(4711);
        for (uint64_t seed : {1ull, 2ull, 3ull, 4ull}) {
            for (CivilizationEra era : {CivilizationEra::Medieval, CivilizationEra::Industrial}) {
                const CivilizationProfile civ = civilizationProfile(world, era, SettlementState::Outpost);
                const SiteShape shape{SettlementKind::Town, float(settlementRadiusM(SettlementKind::Town, era)), seed, false, {}};
                const Site s = generateSite(world, &civ, &shape);
                const double R = double(s.cityRadius);
                size_t outer = 0, astray = 0;
                for (const Building& b : s.buildings) {
                    if (std::hypot(double(b.x), double(b.z)) < R * 0.55) continue;
                    ++outer;
                    double nearest = 1e9;
                    for (const Lane& l : s.lanes) nearest = std::min(nearest, laneDistance(l, double(b.x), double(b.z)));
                    astray += nearest > 45.0;
                }
                double least = 1e9, most = 0, farthest = 0;
                for (int k = 0; k < 64; ++k) {
                    const double m = organicEdgeM(s, 2 * kPi * k / 64);
                    least = std::min(least, m);
                    most = std::max(most, m);
                }
                for (const Lane& l : s.lanes) farthest = std::max(farthest, std::hypot(double(l.ax), double(l.az)));
                CHECK(double(outer) > 0.2 * double(s.buildings.size()));
                if (era == CivilizationEra::Medieval) CHECK(astray == 0);
                else CHECK(most > least * 1.2 && farthest > most);
            }
        }
    }

    if (failures == 0) std::printf("settlements: all tests passed\n");
    return failures == 0 ? 0 : 1;
}
