// Behaviour tests of the procedural generation: determinism, ranges and consistency.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <string>

#include "core/hash.h"
#include "galaxy/galaxy.h"
#include "galaxy/system.h"
#include "galaxy/universe.h"
#include "planet/site.h"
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

static bool sameStars(const std::vector<Star>& a, const std::vector<Star>& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (a[i].x != b[i].x || a[i].y != b[i].y || a[i].z != b[i].z || a[i].seed != b[i].seed || a[i].lum != b[i].lum) return false;
    return true;
}

static void testCellsAreDeterministic() {
    Galaxy a(42), b(42), c(43);
    for (int level = 0; level < kLevels; ++level) {
        CellKey key = Galaxy::cellAt(level, {26000.0, 10.0, 300.0});
        auto sa = a.generateCell(key);
        CHECK(!sa.empty());
        CHECK(sameStars(sa, b.generateCell(key)));
        CHECK(!sameStars(sa, c.generateCell(key)));
        const float size = float(kCellSize[level]);
        for (const Star& s : sa) {
            CHECK(s.x >= 0 && s.x < size && s.y >= 0 && s.y < size && s.z >= 0 && s.z < size);
            CHECK(s.lum > 0 && s.temp > 1000);
            dvec3 p = Galaxy::starPosition(key, s);
            CHECK(Galaxy::cellAt(level, p) == key);
        }
    }
}

static void testNegativeCoordinates() {
    Galaxy g(7);
    CellKey key = Galaxy::cellAt(1, {-12000.5, -40.0, -9000.25});
    CHECK(key.x < 0 && key.y < 0 && key.z < 0);
    auto stars = g.generateCell(key);
    CHECK(!stars.empty());
    for (const Star& s : stars) CHECK(Galaxy::cellAt(1, Galaxy::starPosition(key, s)) == key);
}

static void testGalaxyShape() {
    Galaxy g(42);
    CHECK(g.density({0, 0, 0}) > g.density({26000, 0, 0}));
    CHECK(g.density({26000, 0, 0}) > g.density({26000, 3000, 0}));
    CHECK(g.density({70000, 0, 0}) == 0.0);
    CHECK(g.generateCell(Galaxy::cellAt(3, {90000, 0, 0})).empty());
    double total = g.totalStars();
    std::printf("estimated stars in the galaxy: %.3g\n", total);
    CHECK(total > 2e10 && total < 1e12);
    // The generated count of a cell matches the density it was sampled from.
    CellKey key = Galaxy::cellAt(2, {20000.0, 0.0, 5000.0});
    double expected = 0;
    const int n = 12;
    for (int i = 0; i < n; ++i)
        for (int j = 0; j < n; ++j)
            for (int k = 0; k < n; ++k)
                expected += g.levelDensity(2, Galaxy::cellOrigin(key) + dvec3(i + 0.5, j + 0.5, k + 0.5) * (kCellSize[2] / n));
    expected *= std::pow(kCellSize[2] / n, 3);
    double got = double(g.generateCell(key).size());
    CHECK(std::fabs(got - expected) < 5.0 * std::sqrt(expected) + 2.0);
}

static void testStarsAndSystems() {
    Galaxy g(42);
    int landable = 0, giants = 0, planets = 0, kinds[8] = {};
    for (int level = 0; level < kLevels; ++level) {
        CellKey key = Galaxy::cellAt(level, {25000.0, 30.0, -2000.0});
        auto stars = g.generateCell(key);
        for (uint32_t i = 0; i < stars.size() && i < 200; ++i) {
            StarId id{key, i};
            StarInfo info = g.describe(id, stars[i]);
            CHECK(info.mass > 0 && info.radius > 0 && !info.spectral.empty());
            CHECK(float(info.lum) == stars[i].lum);
            StarSystem a = generateSystem(g, id, stars[i]);
            StarSystem b = generateSystem(g, id, stars[i]);
            CHECK(a.name == b.name && a.planets.size() == b.planets.size());
            CHECK(a.name == g.starName(id));
            double lastOrbit = 0;
            for (size_t p = 0; p < a.planets.size(); ++p) {
                const Planet& pa = a.planets[p];
                const Planet& pb = b.planets[p];
                CHECK(pa.seed == pb.seed && pa.type == pb.type && pa.radiusKm == pb.radiusKm && pa.posKm.x == pb.posKm.x);
                CHECK(pa.orbitAu > lastOrbit);
                CHECK(pa.radiusKm > 1000 && pa.gravity > 0 && pa.periodDays > 0);
                lastOrbit = pa.orbitAu;
                ++planets;
                ++kinds[int(pa.type)];
                if (isLandable(pa.type)) ++landable; else ++giants;
            }
        }
    }
    CHECK(planets > 100 && landable > 0 && giants > 0);
    // Every kind of planet exists.
    for (int k = 0; k < 8; ++k) CHECK(kinds[k] > 0);
    CHECK(!isLandable(PlanetType::GasGiant) && !isLandable(PlanetType::IceGiant) && isLandable(PlanetType::Terran));
}

static void testTerrain() {
    Planet p;
    p.type = PlanetType::Terran; p.seed = 1234; p.radiusKm = 6371; p.tempK = 280;
    Terrain a(p), b(p);
    p.seed = 1235;
    Terrain c(p);
    dvec3 d = normalize({0.3, 0.8, -0.5});
    CHECK(a.rawHeight(d, 20) == b.rawHeight(d, 20));
    CHECK(a.rawHeight(d, 20) != c.rawHeight(d, 20));
    CHECK(a.surfaceHeight(d) >= 0.0);
    // Continuity: one metre away, the ground moves by much less than a metre... or a few.
    dvec3 d2 = normalize(d + dvec3(1e-3 / 6371.0, 0, 0));
    CHECK(std::fabs(a.rawHeight(d, kMaxOctaves) - a.rawHeight(d2, kMaxOctaves)) < 0.01);
    double lo = 1e9, hi = -1e9;
    for (int i = 0; i < 2000; ++i) {
        double t = i * 0.37, u = i * 0.011;
        double h = a.rawHeight(normalize({std::cos(t) * std::cos(u), std::sin(u), std::sin(t) * std::cos(u)}), 16);
        lo = std::min(lo, h); hi = std::max(hi, h);
    }
    CHECK(lo < 0 && hi > 0.5 && hi < 20 && lo > -20);
    // Mountain ranges: somewhere on a green, a desert or an ice world the ground rises more than a
    // kilometre within ten, which rolling hills never do.
    for (PlanetType type : {PlanetType::Terran, PlanetType::Desert, PlanetType::Ice}) {
        Planet w;
        w.type = type; w.seed = 77; w.radiusKm = 5000; w.tempK = 250;
        Terrain t(w);
        double steepest = 0;
        for (int i = 0; i < 4000; ++i) {
            const double s = i * 0.73, u = std::asin(2.0 * ((i * 0.618034) - std::floor(i * 0.618034)) - 1.0);
            const dvec3 at = {std::cos(s) * std::cos(u), std::sin(u), std::sin(s) * std::cos(u)};
            const dvec3 side = normalize(cross(at, dvec3(0.3, 1, 0.2)));
            const double a = t.rawHeight(at, 16), b = t.rawHeight(normalize(at + side * (10.0 / w.radiusKm)), 16);
            steepest = std::max(steepest, std::fabs(a - b));
        }
        CHECK(steepest > 1.2);
    }

    p.type = PlanetType::GasGiant;
    Terrain gas(p);
    CHECK(!gas.solid() && gas.surfaceHeight(d) == 0.0);
}

// Worlds without people, of several sizes. Working out the rivers of one is most of the time of these tests,
// so that they share them.
static Planet wildPlanet(PlanetType type, int n) {
    Planet p;
    p.type = type; p.seed = uint64_t(100 + n); p.radiusKm = 4000 + 400 * n; p.tempK = 285; p.atmosphere = true;
    return p;
}
static const Terrain& wildWorld(PlanetType type, int n) {
    static std::map<std::pair<int, int>, std::unique_ptr<Terrain>> worlds;
    std::unique_ptr<Terrain>& world = worlds[{int(type), n}];
    if (!world) world = std::make_unique<Terrain>(wildPlanet(type, n));
    return *world;
}

// The landing site with a view: the same for the same world, dry, away from the poles and nearly level.
static void testVista() {
    for (PlanetType type : {PlanetType::Terran, PlanetType::Ocean, PlanetType::Desert, PlanetType::Ice, PlanetType::Lava, PlanetType::Barren})
        for (int n : {0, 5, 2}) {
            const Planet p = wildPlanet(type, n);
            const Terrain& a = wildWorld(type, n);
            const Terrain::Vista v = a.vista();
            if (n == 0) {
                const Terrain b(p);
                const Terrain::Vista w = b.vista();
                CHECK(v.dir.x == w.dir.x && v.dir.y == w.dir.y && v.dir.z == w.dir.z);
                CHECK(v.toward.x == w.toward.x && v.toward.y == w.toward.y && v.toward.z == w.toward.z);
                // The rivers too, though they are worked out on several threads.
                const std::vector<RiverPoint>&ours = a.rivers().points(), &theirs = b.rivers().points();
                CHECK(a.rivers().rivers().size() == b.rivers().rivers().size() && ours.size() == theirs.size());
                CHECK(ours.empty() || std::memcmp(ours.data(), theirs.data(), ours.size() * sizeof(RiverPoint)) == 0);
            }
            CHECK(std::fabs(length(v.dir) - 1.0) < 1e-9 && std::fabs(length(v.toward) - 1.0) < 1e-6);
            CHECK(std::fabs(dot(v.dir, v.toward)) < 1e-3 && std::fabs(v.dir.y) < 0.7);
            double water;
            CHECK(a.rawHeight(v.dir, kMaxOctaves, water) > water);
            if (a.hasSea()) CHECK(water >= 0.0);
            const double there = a.surfaceHeight(v.dir), ahead = a.surfaceHeight(normalize(v.dir + v.toward * (0.05 / p.radiusKm)));
            CHECK(std::fabs(there - ahead) < 0.02);
        }
}

// What a landing shows: the highest angle of the skyline (degrees) in a field of 90 degrees towards the
// heights, and how many of its 31 bearings meet water, or lava, in sight within 15 km.
struct LandingView {
    double skyline = -90;
    int water = 0;
    double waterKm = 1e9;          // to the nearest of it in sight
};
static LandingView landingView(const Terrain& t) {
    const Terrain::Vista v = t.vista();
    const dvec3 side = cross(v.toward, v.dir);
    const double eye = t.surfaceHeight(v.dir) + 0.006, radius = t.radiusKm();
    LandingView out;
    for (int b = -45; b <= 45; b += 3) {
        const dvec3 along = v.toward * std::cos(b * kPi / 180) + side * std::sin(b * kPi / 180);
        double hidden = -90;
        bool wet = false;
        for (double km = 0.03; km < 40; km *= 1.12) {
            const dvec3 d = normalize(v.dir + along * (km / radius));
            double h, water;
            const Terrain::Cover cover = t.cover(d, 18, h, water);
            const double angle = std::atan2(std::max(h, water) - eye - km * km / (2 * radius), km) * 180 / kPi;
            if (angle < hidden) continue;
            hidden = angle;
            if (km >= 15 || (h >= water && !(t.type() == PlanetType::Lava && cover.dry > 0.4f))) continue;
            wet = true;
            out.waterKm = std::min(out.waterKm, km);
        }
        out.skyline = std::max(out.skyline, hidden);
        out.water += wet;
    }
    return out;
}

// Landings open on peaks on a living world, on the sea on an ocean one, on lava on a molten one.
static void testLandingViews() {
    for (PlanetType type : {PlanetType::Terran, PlanetType::Ocean, PlanetType::Lava}) {
        int watered = 0;
        const int count = type == PlanetType::Lava ? 6 : 10;
        for (int n = 0; n < count; ++n) {
            const LandingView view = landingView(wildWorld(type, n));
            watered += view.water > 0;
            if (type == PlanetType::Terran) CHECK(view.skyline > 10.0);
            if (type == PlanetType::Ocean) CHECK(view.water >= 12 && view.waterKm < 0.8);      // a wide sea, close by
            if (type == PlanetType::Lava) CHECK(view.skyline > 8.0 && view.water > 0);
        }
        CHECK(watered >= (type == PlanetType::Terran ? 8 : count));
    }
}

// Rivers and lakes: there are some, well above the sea, each level across with ground above it on its
// banks; nothing grows in them, and no settlement, field or thing to gather lies in one.
static void testInlandWater() {
    for (int n : {3, 5, 7}) {
        const Planet p = wildPlanet(PlanetType::Terran, n);
        const Terrain& t = wildWorld(PlanetType::Terran, n);
        Rng rng(p.seed);
        int wet = 0, high = 0, land = 0, level = 0, tried = 0;
        std::vector<dvec3> lakes;
        for (int i = 0; i < 60000; ++i) {
            const dvec3 d = normalize(dvec3(rng.range(-1, 1), rng.range(-1, 1), rng.range(-1, 1)));
            double h, water;
            h = t.rawHeight(d, 16, water);
            if (h > 0) ++land;
            if (i < 2000 && h > water + 0.02) CHECK(t.waterDepth(d) == 0.0);
            if (h >= water || water < 0.01) continue;
            ++wet;
            high += water > 0.2;
            CHECK(t.nearWater(d, 0.6));
            CHECK(std::fabs(d.y) > 0.93f || std::fabs(t.waterDepth(d) - std::max(water - t.rawHeight(d, kMaxOctaves), 0.0)) < 1e-9);
            CHECK(std::fabs(t.surfaceHeight(d, 16) - water) < 1e-12);
            // A hundred metres away the water stands as high, or there is ground over it.
            const dvec3 side = normalize(cross(d, dvec3(0.3, 1, 0.2)));
            double there;
            const double ground = t.rawHeight(normalize(d + side * (0.1 / p.radiusKm)), 16, there);
            ++tried;
            level += ground > water - 0.002 || std::fabs(there - water) < 0.002;
            if (lakes.size() < 20) lakes.push_back(d);
        }
        std::printf("inland water, seed %d: %.2f %% of the land, %d of %d samples over 200 m\n", int(p.seed), 100.0 * wet / std::max(land, 1), high, wet);
        CHECK(wet > land / 500 && wet < land / 10 && high > 0);
        CHECK(level == tried);
        // Nothing wild stands in the water, but for the reeds in its shallows.
        for (const dvec3& d : lakes) {
            WildCover cover(t, p.seed);
            for (int step = 0; step < 50 && !cover.update(d, 4000); ++step) {}
            bool dry = true;
            cover.visit([&](const WildThing& w) {
                double water;
                const dvec3 at = normalize(w.posKm);
                const double ground = t.rawHeight(at, kMaxOctaves, water);
                dry = dry && (ground > water || (w.species == Species::Reeds && ground > water - 0.0007));
            });
            CHECK(dry);
        }
    }
    // Settlements and their fields.
    Galaxy g(42);
    int places = 0, worlds = 0;
    for (int x = 400; x < 412 && worlds < 3; ++x)
        for (int z = 0; z < 8 && worlds < 3; ++z) {
            GateWorld w;
            if (!gateWorldOfCell(g, {1, x, 0, z}, w)) continue;
            const Planet p = generateSystem(g, w.star, w.starData).planets[size_t(w.planet)];
            if (p.type != PlanetType::Terran || !p.city) continue;
            ++worlds;
            const Terrain t(p);
            bool dry = true;
            for (const Settlement& s : t.settlements().list()) {
                dvec3 east, north;
                settlementAxes(s.dir, east, north);
                const double reachKm = s.gate ? s.flatKm : fieldsRadiusM(s.kind) / 1000.0;
                for (double r : {0.0, 0.3, 0.6, 0.85, 1.0})
                    for (int k = 0; k < 24; ++k) {
                        const double a = 2 * kPi * k / 24;
                        double water;
                        const double h = t.rawHeight(normalize(s.dir + (east * std::cos(a) + north * std::sin(a)) * (r * reachKm / p.radiusKm)), 16, water);
                dry = dry && (h >= water || water < 0.01);       // the sea may reach the last fields
                    }
                ++places;
            }
            CHECK(dry);
            // Each stands level with the country round it, not on a pedestal nor in a pit.
            int off = 0, seen = 0;
            for (const Settlement& s : t.settlements().list()) {
                if (s.gate) continue;
                dvec3 east, north;
                settlementAxes(s.dir, east, north);
                double mean = 0;
                for (int k = 0; k < 16; ++k) {
                    const double a = 2 * kPi * k / 16;
                    mean += t.rawHeight(normalize(s.dir + (east * std::cos(a) + north * std::sin(a)) * (1.03 * s.blendKm / p.radiusKm)), kMaxOctaves) / 16;
                }
                ++seen;
                off += std::fabs(mean - s.heightKm) > 0.04;
                CHECK(std::fabs(mean - s.heightKm) < 0.09);
            }
            std::printf("%d of %d settlements over 40 m off their surroundings\n", off, seen);
            CHECK(off * 300 < seen);
            // Roads keep out of it.
            size_t points = 0, wet = 0;
            const SettlementMap& map = t.settlements();
            for (size_t r = 0; r < map.roads().size(); r += 12)
                for (const RoadPoint& q : map.road(r).points) {
                    if (q.bridge) continue;
                    double water;
                    const double h = t.rawHeight(q.dir, kMaxOctaves, water);
                    ++points;
                    wet += h < water && water > 0.01;
                }
            std::printf("%zu road points, %zu in a river or a lake\n", points, wet);
            CHECK(points > 1000 && wet * 500 < points);
        }
    CHECK(worlds > 0 && places > 1000);
}

// The rivers: each falls from its spring to a lake or the sea, and its water, as the ground has it, never
// climbs on the way, never stops on dry land and starts no wider than a brook.
static void testRiversRunDown() {
    for (PlanetType type : {PlanetType::Terran, PlanetType::Ocean, PlanetType::Lava})
        for (int world : {0, 5, 2}) {
            const Planet p = wildPlanet(type, world);
            const Terrain& t = wildWorld(type, world);
            const RiverMap& map = t.rivers();
            const std::vector<RiverPoint>& at = map.points();
            int toSea = 0, toLake = 0, climbs = 0, dry = 0, badEnd = 0, wideSpring = 0, tried = 0, lost = 0;
            double worst = 0, fall = 0;
            for (size_t n = 0; n < map.rivers().size(); ++n) {
                const River& r = map.rivers()[n];
                const RiverPoint &spring = at[r.first], &end = at[r.first + r.count - 1];
                for (uint32_t i = r.first; i + 1 < r.first + r.count; ++i) climbs += at[i + 1].levelKm > at[i].levelKm;
                (r.toSea ? toSea : toLake)++;
                fall += double(spring.levelKm - end.levelKm);
                float lake = 0;
                for (uint32_t i = r.first + r.count - std::min(r.count, 8u); i < r.first + r.count; ++i) lake = std::max(lake, at[i].lake);
                badEnd += r.toSea ? end.levelKm > 1e-6f : lake < 0.9f;
                wideSpring += spring.halfKm > 0.0f || spring.valley > 0.0f;
                if (n % 18) continue;
                // The ground as it is drawn, every few hundred metres along the middle of the water.
                double before = 1e9;
                for (uint32_t i = r.first; i + 1 < r.first + r.count; ++i)
                    for (double u : {0.0, 0.25, 0.5, 0.75}) {
                        const dvec3 from = normalize(at[i].dir + (at[i + 1].dir - at[i].dir) * u);
                        dvec3 d = from;
                        double half, middle, level;
                        if (!t.waterAt(d, half, middle, level) || half < 0.03) continue;
                        // Onto the middle of the river from the line between two of its points.
                        const dvec3 east = normalize(cross(dvec3(0, 1, 0), d)), north = cross(d, east);
                        for (int pass = 0; pass < 3; ++pass) {
                            double h, e, w, l;
                            const double km = 0.05 / p.radiusKm;
                            if (!t.waterAt(normalize(d + east * km), h, e, l) || !t.waterAt(normalize(d + north * km), h, w, l)) break;
                            const dvec3 slope = (east * (e - middle) + north * (w - middle)) / 0.05;
                            if (dot(slope, slope) < 0.01) break;
                            d = normalize(d - slope * (middle / dot(slope, slope) / p.radiusKm));
                            if (!t.waterAt(d, half, middle, level)) break;
                        }
                        double water;
                        const double ground = t.rawHeight(d, kMaxOctaves, water);
                        if (water <= 0.0 || t.settlements().flatten(d, 1e6) != 1e6) continue;
                        if (at[i].valley < 1.0f) continue;
                        ++tried;
                        // Not found where the map has it, or the next river instead of this one.
                        if (std::fabs(middle) > 0.2 * half || length(d - from) * p.radiusKm > 0.5) {
                            ++lost;
                            continue;
                        }
                        dry += ground >= water;
                        if (water > before) worst = std::max(worst, water - before);
                        before = std::min(before, water);
                    }
            }
            std::printf("rivers, type %d seed %d: %zu, %d to the sea, %d to a lake, %.0f m of fall on average; %d places on the water, %d dry, %d lost, highest climb %.2f m\n", int(type), int(p.seed),
                        map.rivers().size(), toSea, toLake, 1000.0 * fall / std::max<size_t>(map.rivers().size(), 1), tried, dry, lost, worst * 1000.0);
            CHECK(climbs == 0);
            CHECK(badEnd == 0);
            CHECK(wideSpring == 0);
            CHECK(dry * 500 <= tried + 1000);
            CHECK(lost * 200 <= tried);
            CHECK(worst < 0.001);
            if (type != PlanetType::Ocean) CHECK(toSea > 20 && toLake > 20 && tried > 1000);
        }
}

static void testChunksShareBorders() {
    Planet p;
    p.type = PlanetType::Barren; p.seed = 99; p.radiusKm = 3000; p.tempK = 200;
    Terrain t(p);
    ChunkMesh left = buildChunk(t, 4, 3, 2, 5), right = buildChunk(t, 4, 3, 3, 5);
    ChunkMesh again = buildChunk(t, 4, 3, 2, 5);
    CHECK(left.vertices.size() == size_t(kChunkGrid * kChunkGrid));
    CHECK(std::memcmp(left.vertices.data(), again.vertices.data(), left.vertices.size() * sizeof(ChunkVertex)) == 0);
    // The right edge of one chunk and the left edge of its neighbour describe the same points.
    for (int b = 1; b < kChunkGrid - 1; ++b) {
        const ChunkVertex& l = left.vertices[size_t(b * kChunkGrid + kChunkGrid - 2)];
        const ChunkVertex& r = right.vertices[size_t(b * kChunkGrid + 1)];
        dvec3 pl = left.center + dvec3(l.px, l.py, l.pz), pr = right.center + dvec3(r.px, r.py, r.pz);
        CHECK(length(pl - pr) < 0.01);
    }
    CHECK(chunkIndices().size() == size_t((kChunkGrid - 1) * (kChunkGrid - 1) * 6));
}

static void testUniverse() {
    Universe a(42), b(42), c(43);
    GalaxyDesc home = a.home();
    CHECK(home.params.seed == 42 && home.params.type == GalaxyType::Spiral && home.params.radius == 60000.0);
    int found = 0, types[8] = {};
    for (int64_t x = -6; x <= 6; ++x)
        for (int64_t y = -6; y <= 6; ++y)
            for (int64_t z = -6; z <= 6; ++z) {
                auto ga = a.galaxyAt({x, y, z}), gb = b.galaxyAt({x, y, z});
                CHECK(ga.has_value() == gb.has_value());
                if (!ga) continue;
                ++found;
                ++types[int(ga->params.type)];
                CHECK(ga->params.seed == gb->params.seed && ga->offset.x == gb->offset.x && ga->rot.w == gb->rot.w && ga->name == gb->name);
                CHECK(ga->params.radius > 1000 && ga->params.radius <= 90000 && ga->params.halfHeight <= 90112);
                // The galaxy never reaches the faces of its cell.
                for (double o : {ga->offset.x, ga->offset.y, ga->offset.z})
                    CHECK(o - ga->params.radius > 0 && o + ga->params.radius < Universe::kCellLy);
            }
    CHECK(found > 1000);
    for (int t = 0; t < 8; ++t) CHECK(types[t] > 0);
    auto far = a.galaxyAt({123456789012345, -98765432109876, 5});
    auto farAgain = a.galaxyAt({123456789012345, -98765432109876, 5});
    CHECK(far.has_value() == farAgain.has_value());
    CHECK(c.galaxyAt({1, 0, 0}).has_value() != a.galaxyAt({1, 0, 0}).has_value() ||
          !a.galaxyAt({1, 0, 0}) || c.galaxyAt({1, 0, 0})->params.seed != a.galaxyAt({1, 0, 0})->params.seed);

    // Frame conversions: there and back, and independent of the distance to the origin of the universe.
    GalaxyDesc g1 = home, g2 = home;
    for (int64_t x = 1; x < 40; ++x)
        if (auto g = a.galaxyAt({x, 2, -1})) { g2 = *g; break; }
    CHECK(!(g2.cell == g1.cell));
    dvec3 p(1234.5, -67.25, 9876.0);
    dvec3 there = Universe::convertPoint(g1, g2, p), back = Universe::convertPoint(g2, g1, there);
    CHECK(length(back - p) < 1e-6);
    CHECK(std::fabs(length(there) - length(g1.rot.rotate(p) - Universe::separation(g1, g2))) < 1e-6);
    GalaxyDesc f1 = g1, f2 = g2;
    const int64_t shift = int64_t(1) << 60;
    f1.cell.x += shift; f2.cell.x += shift;
    dvec3 thereFar = Universe::convertPoint(f1, f2, p);
    CHECK(thereFar.x == there.x && thereFar.y == there.y && thereFar.z == there.z);
    CHECK(Universe::cellOfPoint(g1, {0, 0, 0}) == g1.cell);
    CHECK(Universe::cellOfPoint(g1, g1.rot.conjugate().rotate(Universe::separation(g1, g2))) == g2.cell);
}

static void testGalaxyShapes() {
    Universe u(42);
    bool seen[8] = {};
    int done = 0;
    for (int64_t x = -8; x <= 8 && done < 8; ++x)
        for (int64_t y = -8; y <= 8 && done < 8; ++y) {
            auto d = u.galaxyAt({x, y, 3});
            if (!d || seen[int(d->params.type)]) continue;
            seen[int(d->params.type)] = true;
            ++done;
            Galaxy g(d->params), again(d->params);
            double total = g.totalStars();
            std::printf("%-26s %-6s radius %6.0f ly  %.3g stars\n", galaxyTypeName(d->params.type), d->classLabel.c_str(), d->params.radius, total);
            CHECK(total > 1e6 && total < 5e12);
            CHECK(g.density({0, 0, 0}) > 0 && g.density({0, 0, 0}) <= 0.31);
            CHECK(g.density({d->params.radius * 1.01, 0, 0}) == 0.0);
            // Cells are deterministic for every type, at every level.
            for (int level = 0; level < kLevels; ++level) {
                CellKey key = Galaxy::cellAt(level, {d->params.radius * 0.1, 3.0, d->params.radius * 0.05});
                CHECK(sameStars(g.generateCell(key), again.generateCell(key)));
            }
            auto glow = g.glowCloud(4000);
            CHECK(glow.size() > 50 && glow.size() < 40000);
            CHECK(g.distanceOutside({0, 0, 0}) == 0.0 && g.distanceOutside({d->params.radius * 3, 0, 0}) > d->params.radius);
        }
    CHECK(done == 8);
}

static void testNebulaeAndBlackHoles() {
    Galaxy g(42), again(42);
    // The supermassive black hole is the first star of the central bright cell, exactly at the centre.
    CellKey center{kLevels - 1, 0, 0, 0};
    auto cell = g.generateCell(center);
    CHECK(!cell.empty() && cell[0].cls == StarClass::BlackHole && cell[0].x == 0.0f && cell[0].y == 0.0f && cell[0].z == 0.0f);
    StarId hole{center, 0};
    CHECK(g.isCentralBlackHole(hole) && !g.isCentralBlackHole({center, 1}));
    StarInfo info = g.describe(hole, cell[0]);
    CHECK(info.cls == StarClass::BlackHole && info.mass > 1e5 && info.mass < 2.1e10);
    CHECK(std::fabs(info.radius * kSolarRadiusKm - kSchwarzschildKmPerSolarMass * info.mass) < 1e-3 * info.radius * kSolarRadiusKm);
    CHECK(generateSystem(g, hole, cell[0]).planets.empty());

    // Stellar black holes exist among the level-2 stars, and their systems keep planets far away.
    int holes = 0, stars = 0;
    for (int dx = 0; dx < 60; ++dx) {
        CellKey key = Galaxy::cellAt(2, {20000.0 + (dx % 10) * 256.0, 0.0, 5000.0 + (dx / 10) * 256.0});
        auto level2 = g.generateCell(key);
        for (uint32_t i = 0; i < level2.size(); ++i) {
            ++stars;
            if (level2[i].cls != StarClass::BlackHole) continue;
            ++holes;
            StarSystem sys = generateSystem(g, {key, i}, level2[i]);
            CHECK(sys.star.radius * kSolarRadiusKm < 200.0);
            for (const Planet& p : sys.planets) CHECK(p.orbitAu >= 0.3);
        }
    }
    std::printf("level-2 sample: %d stars, %d black holes\n", stars, holes);
    CHECK(stars > 1000 && holes > 0 && holes < stars / 40);

    // Nebulae: deterministic, inside their cell, mostly near the plane.
    size_t count = 0;
    int kinds[5] = {};
    for (int x = 18; x < 30; ++x)
        for (int y = -1; y <= 0; ++y)
            for (int z = -6; z < 6; ++z) {
                CellKey key{kLevels - 1, x, y, z};
                auto a = g.generateNebulae(key), b = again.generateNebulae(key);
                CHECK(a.size() == b.size());
                for (size_t i = 0; i < a.size(); ++i) {
                    CHECK(a[i].pos.x == b[i].pos.x && a[i].seed == b[i].seed && a[i].name == b[i].name && a[i].radius == b[i].radius);
                    CHECK(Galaxy::cellAt(kLevels - 1, a[i].pos) == key);
                    CHECK(a[i].radius > 0.2 && a[i].radius < 300.0 && !a[i].name.empty());
                    ++kinds[int(a[i].type)];
                }
                count += a.size();
            }
    CHECK(count > 20);
    for (int k = 0; k < 5; ++k) CHECK(kinds[k] > 0);
    CHECK(g.generateNebulae({0, 0, 0, 0}).empty());
}

static void testGateNetwork() {
    // Addresses and cells correspond one to one.
    for (int x : {-1407, -300, 0, 5, 406, 1407})
        for (int y : {-128, -1, 0, 77})
            for (int z : {-900, 0, 33, 1200}) {
                CellKey cell{1, x, y, z}, back;
                GateAddress a;
                CHECK(encodeGateAddress(cell, a));
                CHECK(decodeGateAddress(a, back) && back == cell);
                for (uint8_t symbol : a.symbol) CHECK(symbol < kGateSymbols);
                CHECK(gateAddressText(a).size() == size_t(kGateLength));
            }
    GateAddress a, b;
    encodeGateAddress({1, 406, 0, 4}, a);
    encodeGateAddress({1, 407, 0, 4}, b);
    int different = 0;
    for (int i = 0; i < kGateLength; ++i) different += a.symbol[size_t(i)] != b.symbol[size_t(i)];
    CHECK(different >= 3);                                   // neighbours do not look alike
    GateAddress invalid;
    invalid.symbol.fill(35);
    CellKey none;
    CHECK(!decodeGateAddress(invalid, none));
    CHECK(!encodeGateAddress({1, 5000, 0, 0}, a) && !encodeGateAddress({0, 1, 1, 1}, a));
    for (int s = 0; s < kGateSymbols; ++s) {
        CHECK(gateSymbolFromChar(gateSymbolChar(s)) == s);
        CHECK(gateGlyph(s).size() >= 3);
    }

    // The band of signs: turned as asked, every sign comes to stand under every lock, by a turn of
    // six tenths at most, clockwise for the even locks unless that is the long way round.
    for (int lock = 0; lock < kGateLength; ++lock)
        for (int symbol = 0; symbol < kGateSymbols; ++symbol) {
            const double turn = gateBandTurnFor(symbol, lock);
            const double at = gateSignTurn(symbol) + turn;
            CHECK(turn >= 0.0 && turn < 1.0);
            CHECK(std::fabs(at - std::floor(at) - gateLockTurn(lock)) < 1e-9 || std::fabs(at - std::floor(at) - gateLockTurn(lock) - 1.0) < 1e-9);
            for (double from : {0.0, 0.37, 0.92}) {
                const double travel = gateBandTravel(from, symbol, lock);
                const double end = from + travel - turn;
                CHECK(std::fabs(travel) <= 0.6 + 1e-9);
                CHECK(std::fabs(end - std::round(end)) < 1e-9);
            }
        }
    CHECK(gateBandTravel(0.0, 18, 0) > 0.0 && gateBandTravel(0.0, 18, 1) < 0.0);
    // The platform: three round steps, whole all the way round, and flat ground beyond.
    CHECK(gatePlatformHeightM(0.0, 0.0) == kGatePlatformM && gatePlatformHeightM(8.0, 0.0) == 0.4 && gatePlatformHeightM(20.0, 5.0) == 0.0);
    for (int i = 0; i < 36; ++i) {
        const double a = 2 * kPi * i / 36, x = std::sin(a), z = std::cos(a);
        CHECK(gatePlatformHeightM(5.5 * x, 5.5 * z) == kGatePlatformM && gatePlatformHeightM(6.8 * x, 6.8 * z) == 0.8);
        CHECK(gatePlatformHeightM(8.2 * x, 8.2 * z) == 0.4 && gatePlatformHeightM(9.5 * x, 9.5 * z) == 0.0);
    }
    // The opening of the ring starts just above the platform, so that one can walk through it.
    CHECK(kGateCentreHeightM - kGateBoreM > kGatePlatformM && kGateCentreHeightM - kGateBoreM < kGatePlatformM + 0.3);

    // Gate worlds: found again from their cell, landable, and some of them have a city.
    Galaxy g(42);
    int gates = 0, cities = 0;
    for (int x = 400; x < 412; ++x)
        for (int z = 0; z < 8; ++z) {
            GateWorld w;
            if (!gateWorldOfCell(g, {1, x, 0, z}, w)) continue;
            ++gates;
            StarSystem sys = generateSystem(g, w.star, w.starData);
            const Planet& p = sys.planets[size_t(w.planet)];
            CHECK(p.gate && isLandable(p.type) && w.star.index == 0);
            int marked = 0;
            for (const Planet& q : sys.planets) marked += q.gate;
            CHECK(marked == 1);
            // The gate stands on the most hospitable ground of its system: never on bare rock or lava
            // when a world with a milder climate can be landed on, never off a terran world when there is one.
            for (const Planet& q : sys.planets) {
                if (q.type == PlanetType::Terran) CHECK(p.type == PlanetType::Terran);
                const bool mild = isLandable(q.type) && q.atmosphere && q.type != PlanetType::Lava && q.type != PlanetType::Barren;
                if (mild) CHECK(p.city);
            }
            if (!p.city) continue;
            ++cities;
            const Site site = generateSite(p);
            CHECK(site.city && site.buildings.size() > 100 && site.population > 0);
            if (cities % 5 == 1) CHECK(generateSite(p).buildings.size() == site.buildings.size());
            CHECK(site.walkers.size() > 100);
            for (const Building& bld : site.buildings) {
                CHECK(std::hypot(bld.x, bld.z) > kPlazaRadiusM && std::hypot(bld.x, bld.z) < kCityRadiusM * 1.1 && bld.height > 5);
            }
            // The ground is level under the city and still natural far away.
            Terrain t(p);
            CHECK(t.hasSite());
            const dvec3 d = t.siteDir(), e = t.siteEast();
            CHECK(std::fabs(dot(d, e)) < 1e-9 && std::fabs(dot(d, t.siteNorth())) < 1e-9);
            for (double metres : {0.0, 300.0, 1000.0})
                CHECK(std::fabs(t.surfaceHeight(normalize(d + e * (metres / 1000.0 / p.radiusKm))) - t.siteHeightKm()) < 1e-6);
            float wx_, wz_, heading;
            walkerPosition(site.walkers[50], 12.5, wx_, wz_, heading);
            CHECK(std::isfinite(wx_) && std::isfinite(wz_) && std::isfinite(heading));
            // People: some walk, some stand; nobody is inside a building or on the gate's steps, and a
            // walker never jumps or flips round: between two instants it moves and turns a little.
            int standing = 0, pausing = 0;
            for (size_t i = 0; i < site.walkers.size(); i += 7) {
                const Walker& w = site.walkers[i];
                standing += w.kind != WalkerKind::Walks;
                pausing += w.pauseAt >= 0;
                for (double t : {0.0, 33.3, 250.0, 1234.5}) {
                    const WalkerState a = walkerState(w, t), b = walkerState(w, t + 0.05);
                    CHECK(std::hypot(double(b.x - a.x), double(b.z - a.z)) <= double(w.speed) * 0.05 + 1e-3);
                    const double turn = std::remainder(double(b.heading) - double(a.heading), 2 * kPi);
                    CHECK(std::fabs(turn) < 0.2);
                    CHECK(b.walked >= a.walked && a.moving >= 0 && a.moving <= 1);
                    CHECK(std::hypot(double(a.x), double(a.z)) > 10.0);
                    for (const Building& bld : site.buildings)
                        CHECK(!(std::fabs(a.x - bld.x) < bld.halfW && std::fabs(a.z - bld.z) < bld.halfD));
                }
            }
            CHECK(standing > 5 && pausing > 0);
        }
    std::printf("gate worlds in 96 cells: %d, with a city: %d\n", gates, cities);
    CHECK(gates > 10 && cities > 0);
}

// A digest of every planet field that existed before rings, over a few thousand generated planets.
// Rings and tilts draw from their own hash of each planet's seed, so this must never change: the
// value was taken from the generator as it was before rings were added.
static uint64_t planetDigest(int& count) {
    uint64_t h = 0x9E3779B97F4A7C15ull;
    count = 0;
    for (uint64_t seed : {42ull, 7ull}) {
        Galaxy g(seed);
        for (int level = 0; level < kLevels; ++level) {
            CellKey key = Galaxy::cellAt(level, {25000.0, 30.0, -2000.0});
            auto stars = g.generateCell(key);
            for (uint32_t i = 0; i < stars.size() && i < 200; ++i) {
                const StarSystem sys = generateSystem(g, {key, i}, stars[i]);
                for (const Planet& p : sys.planets) {
                    uint64_t nameHash = 1469598103934665603ull;
                    for (char c : p.name) nameHash = (nameHash ^ uint8_t(c)) * 1099511628211ull;
                    h = hashCombine(h, nameHash, uint64_t(p.type), p.seed, uint64_t(std::llround(p.radiusKm * 1000.0)));
                    h = hashCombine(h, uint64_t(std::llround(p.orbitAu * 1e9)), uint64_t(std::llround(p.massEarth * 1e6)),
                                    uint64_t(std::llround(p.dayHours * 1e6)), uint64_t(p.moons));
                    h = hashCombine(h, uint64_t(std::llround(p.posKm.x)), uint64_t(std::llround(p.posKm.y)), uint64_t(std::llround(p.posKm.z)),
                                    uint64_t(p.atmosphere) | uint64_t(p.gate) << 1 | uint64_t(p.city) << 2);
                    ++count;
                }
            }
        }
    }
    return h;
}

static void testRings() {
    int count = 0;
    CHECK(planetDigest(count) == 0xE54D551FC44E038Cull);
    CHECK(count == 2261);

    Galaxy g(42);
    int giants = 0, ringed = 0, styles[8] = {};
    for (int level = 0; level < kLevels; ++level) {
        CellKey key = Galaxy::cellAt(level, {25000.0, 30.0, -2000.0});
        auto stars = g.generateCell(key);
        for (uint32_t i = 0; i < stars.size() && i < 200; ++i) {
            const StarSystem a = generateSystem(g, {key, i}, stars[i]);
            const StarSystem b = generateSystem(g, {key, i}, stars[i]);
            for (size_t k = 0; k < a.planets.size(); ++k) {
                const Planet& p = a.planets[k];
                const Planet& q = b.planets[k];
                CHECK(p.rings.style == q.rings.style && p.rings.seed == q.rings.seed && p.rings.innerRadii == q.rings.innerRadii &&
                      p.rings.outerRadii == q.rings.outerRadii && p.axis.x == q.axis.x && p.axis.y == q.axis.y && p.axis.z == q.axis.z);
                if (isLandable(p.type)) {
                    // A world with a ground has no rings; it leans as its spin has it (galaxy/spin.h).
                    CHECK(!p.rings.present() && std::fabs(length(p.axis) - 1.0) < 1e-9);
                    continue;
                }
                ++giants;
                CHECK(std::fabs(length(p.axis) - 1.0) < 1e-9 && planetObliquity(p) < 1.8);
                if (!p.rings.present()) {
                    CHECK(p.rings.innerRadii == 0.0 && p.rings.outerRadii == 0.0 && p.rings.opacity == 0.0);
                    continue;
                }
                ++ringed;
                ++styles[int(p.rings.style)];
                CHECK(p.rings.style == RingStyle::Icy || p.rings.style == RingStyle::Dusty || p.rings.style == RingStyle::Narrow);
                CHECK(p.rings.innerRadii > 1.1 && p.rings.outerRadii > p.rings.innerRadii + 0.2 && p.rings.outerRadii < 3.5);
                const std::vector<float> prof = ringProfile(p.rings, 256);
                CHECK(prof == ringProfile(q.rings, 256));
                float maxTau = 0.0f;
                for (size_t t = 0; t < prof.size(); ++t) {
                    CHECK(std::isfinite(prof[t]) && prof[t] >= 0.0f);
                    if (t % 4 == 3) maxTau = std::max(maxTau, prof[t]);
                }
                CHECK(maxTau > 0.0f);
            }
        }
    }
    std::printf("giants %d, ringed %d (icy %d, dusty %d, narrow %d)\n", giants, ringed, styles[int(RingStyle::Icy)], styles[int(RingStyle::Dusty)], styles[int(RingStyle::Narrow)]);
    // About a third of the cold giants have rings, of every kind.
    CHECK(giants > 50);
    CHECK(ringed > giants / 6 && ringed < giants / 2);
    CHECK(styles[int(RingStyle::Icy)] > 0 && styles[int(RingStyle::Dusty)] > 0 && styles[int(RingStyle::Narrow)] > 0);
}

// The rocks drawn when flying through rings: from centimetres to tens of metres, only near the ring
// plane and within the ring, fuller where the ring is denser, fewer in a dusty ring.
static void testRingRocks() {
    Planet p;
    p.type = PlanetType::GasGiant;
    p.radiusKm = 58232.0;
    p.axis = tiltedAxis(0.47, 1.0);
    p.rings.style = RingStyle::Saturn;
    p.rings.innerRadii = 1.239;
    p.rings.outerRadii = 2.269;
    p.rings.forward = 0.1;
    const dvec3 axis = planetAxis(p);
    const dvec3 inPlane = normalize(cross(axis, dvec3(1, 0, 0)));
    const RingPlace place = ringPlace(p, inPlane * (1.8 * p.radiusKm) + axis * 0.3);
    CHECK(std::fabs(place.radiusRadii - 1.8) < 1e-9 && std::fabs(place.heightKm - 0.3) < 1e-9);
    CHECK(nearRingRocks(p, place));
    CHECK(!nearRingRocks(p, ringPlace(p, inPlane * (1.8 * p.radiusKm) + axis * 10.0)));     // 10 km above
    CHECK(!nearRingRocks(p, ringPlace(p, inPlane * (3.0 * p.radiusKm))));                  // outside the rings
    CHECK(ringRockTier(0).minSizeM <= 0.01 && ringRockTier(kRingRockTiers - 1).maxSizeM >= 20.0);
    for (int t = 0; t < kRingRockTiers; ++t) {
        const RingRockTier& tier = ringRockTier(t);
        CHECK(tier.minSizeM < tier.maxSizeM && tier.rangeM <= tier.cellM * tier.grid / 2);   // the grid reaches as far as the rocks show
        if (t > 0) CHECK(std::fabs(tier.minSizeM - ringRockTier(t - 1).maxSizeM) < 1e-9);
    }
    CHECK(ringRockFill(p.rings, 0.0) == 0.0 && ringRockFill(p.rings, 0.2) < ringRockFill(p.rings, 2.0) && ringRockFill(p.rings, 50.0) <= 1.0);
    PlanetRings dusty = p.rings;
    dusty.forward = 0.9;
    CHECK(ringRockFill(dusty, 1.0) < 0.3 * ringRockFill(p.rings, 1.0));
}

// The colour of a star up close follows its temperature: the Sun a warm white, a red supergiant
// clearly orange-red, a hot star blue-white, the brightest channel always 1.
void testStarLightColours() {
    float sun[3], betelgeuse[3], rigel[3];
    starLightRgb(5772.0, sun);
    starLightRgb(3600.0, betelgeuse);
    starLightRgb(12100.0, rigel);
    CHECK(sun[0] == 1.0f && sun[1] < 1.0f && sun[2] < sun[1] && sun[2] > 0.6f);
    CHECK(betelgeuse[0] == 1.0f && betelgeuse[1] < 0.6f && betelgeuse[2] < 0.3f);
    CHECK(rigel[2] == 1.0f && rigel[0] < 0.6f && rigel[1] > rigel[0]);
    // A hotter star is never redder.
    float prev[3];
    starLightRgb(2000.0, prev);
    for (double t = 2500.0; t <= 40000.0; t += 500.0) {
        float c[3];
        starLightRgb(t, c);
        CHECK(c[2] / c[0] >= prev[2] / prev[0] - 1e-4f);
        for (int i = 0; i < 3; ++i) prev[i] = c[i];
    }
}

int main() {
    testCellsAreDeterministic();
    testStarLightColours();
    testNegativeCoordinates();
    testGalaxyShape();
    testStarsAndSystems();
    testTerrain();
    testVista();
    testLandingViews();
    testInlandWater();
    testRiversRunDown();
    testChunksShareBorders();
    testUniverse();
    testGalaxyShapes();
    testNebulaeAndBlackHoles();
    testGateNetwork();
    testRings();
    testRingRocks();
    if (failures) {
        std::printf("%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("all generation tests passed\n");
    return 0;
}
