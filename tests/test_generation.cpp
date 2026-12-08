// Behaviour tests of the procedural generation: determinism, ranges and consistency.
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

#include "galaxy/galaxy.h"
#include "galaxy/system.h"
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
    double total = g.estimateTotalStars();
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
    int landable = 0, giants = 0, planets = 0;
    for (int level = 0; level < kLevels; ++level) {
        CellKey key = Galaxy::cellAt(level, {25000.0, 30.0, -2000.0});
        auto stars = g.generateCell(key);
        for (uint32_t i = 0; i < stars.size() && i < 200; ++i) {
            StarId id{key, i};
            StarInfo info = describeStar(level, stars[i].seed);
            CHECK(info.mass > 0 && info.radius > 0 && !info.spectral.empty());
            CHECK(float(info.lum) == stars[i].lum);
            StarSystem a = generateSystem(g, id, stars[i]);
            StarSystem b = generateSystem(g, id, stars[i]);
            CHECK(a.name == b.name && a.planets.size() == b.planets.size());
            CHECK(a.name == starName(g.seed(), id));
            double lastOrbit = 0;
            for (size_t p = 0; p < a.planets.size(); ++p) {
                const Planet& pa = a.planets[p];
                const Planet& pb = b.planets[p];
                CHECK(pa.seed == pb.seed && pa.type == pb.type && pa.radiusKm == pb.radiusKm && pa.posKm.x == pb.posKm.x);
                CHECK(pa.orbitAu > lastOrbit);
                CHECK(pa.radiusKm > 1000 && pa.gravity > 0 && pa.periodDays > 0);
                lastOrbit = pa.orbitAu;
                ++planets;
                if (isLandable(pa.type)) ++landable; else ++giants;
            }
        }
    }
    CHECK(planets > 100 && landable > 0 && giants > 0);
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

    p.type = PlanetType::GasGiant;
    Terrain gas(p);
    CHECK(!gas.solid() && gas.surfaceHeight(d) == 0.0);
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

int main() {
    testCellsAreDeterministic();
    testNegativeCoordinates();
    testGalaxyShape();
    testStarsAndSystems();
    testTerrain();
    testChunksShareBorders();
    if (failures) {
        std::printf("%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("all generation tests passed\n");
    return 0;
}
