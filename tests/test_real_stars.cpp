// Tests for the Solar System, nearby real neighbours, and Yale BSC5 constellations in the Milky Way.
#include <cmath>
#include <cstdio>
#include <optional>
#include <string>
#include <vector>

#include "galaxy/galaxy.h"
#include "galaxy/real_stars.h"
#include "galaxy/system.h"
#include "galaxy/universe.h"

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

bool findNamedStarNear(const Galaxy& g, const dvec3& approxPos, const std::string& name, double maxDistLy, StarId& outId, Star& outStar) {
    for (int level = 0; level < kLevels; ++level) {
        const CellKey center = Galaxy::cellAt(level, approxPos);
        for (int dx = -1; dx <= 1; ++dx) {
            for (int dy = -1; dy <= 1; ++dy) {
                for (int dz = -1; dz <= 1; ++dz) {
                    const CellKey ck{level, center.x + dx, center.y + dy, center.z + dz};
                    const auto stars = g.generateCell(ck);
                    for (uint32_t i = 0; i < stars.size(); ++i) {
                        const StarId id{ck, i};
                        if (g.starName(id) == name) {
                            const double dist = length(Galaxy::starPosition(ck, stars[i]) - approxPos);
                            if (dist <= maxDistLy) {
                                outId = id;
                                outStar = stars[i];
                                return true;
                            }
                        }
                    }
                }
            }
        }
    }
    return false;
}

void testSolarSystem() {
    Universe u(42);
    const Galaxy milky(u.home().params);
    CHECK(milky.params().isMilkyWay);

    const auto solCell = milky.generateCell(kSolCell);
    CHECK(!solCell.empty());
    const Star& sol = solCell[0];
    CHECK(milky.starName(kSolStarId) == "Sol");

    const dvec3 solPos = Galaxy::starPosition(kSolCell, sol);
    CHECK(length(solPos - kSolGalacticPos) < 0.01);
    CHECK(std::fabs(length(solPos - dvec3{0.0, 20.0, 0.0}) - 26000.0) < 0.01);

    const StarInfo solInfo = milky.describe(kSolStarId, sol);
    CHECK(solInfo.spectral == "G2 V" && std::fabs(solInfo.lum - 1.0) < 1e-4 && std::fabs(solInfo.mass - 1.0) < 1e-4);

    const StarSystem sys = generateSystem(milky, kSolStarId, sol);
    CHECK(sys.name == "Sol" && sys.planets.size() == 8);
    const char* expectedNames[8] = {"Mercury", "Venus", "Earth", "Mars", "Jupiter", "Saturn", "Uranus", "Neptune"};
    double lastOrbit = 0.0;
    for (size_t i = 0; i < 8; ++i) {
        CHECK(sys.planets[i].name == expectedNames[i]);
        CHECK(sys.planets[i].orbitAu > lastOrbit);
        lastOrbit = sys.planets[i].orbitAu;
    }
    const Planet& earth = sys.planets[2];
    CHECK(earth.type == PlanetType::Terran && earth.atmosphere && earth.gate && earth.city);
    CHECK(std::fabs(earth.orbitAu - 1.0) < 1e-6 && std::fabs(earth.radiusKm - 6371.0) < 1e-6);

    // Named stars are found by their name (the `--star` option of the star scene), and only those.
    {
        const std::optional<dvec3> betelgeuse = realStarPosition("Betelgeuse");
        CHECK(betelgeuse && std::fabs(length(*betelgeuse - kSolGalacticPos) - 548.0) < 0.01);
        const std::optional<dvec3> sol = realStarPosition("Sol");
        CHECK(sol && length(*sol - kSolGalacticPos) < 1e-9);
        CHECK(!realStarPosition("Nowhere"));
    }

    // Rings: Saturn's C, B and A rings with the Cassini division, Uranus's dark narrow ones tipped
    // over with the planet, faint ones round Jupiter and Neptune, none round the rocky worlds.
    const Planet& saturn = sys.planets[5];
    CHECK(saturn.rings.style == RingStyle::Saturn);
    CHECK(std::fabs(saturn.rings.innerRadii - 1.24) < 0.01 && std::fabs(saturn.rings.outerRadii - 2.27) < 0.01);
    CHECK(std::fabs(planetObliquity(saturn) * 180.0 / kPi - 26.7) < 0.1);
    CHECK(std::fabs(dot(planetAxis(saturn), dvec3(0, 1, 0)) - std::cos(planetObliquity(saturn))) < 1e-9);
    {
        const int n = 2048;
        const std::vector<float> prof = ringProfile(saturn.rings, n);
        auto tauAt = [&](double radii) {
            const int i = int((radii - saturn.rings.innerRadii) / (saturn.rings.outerRadii - saturn.rings.innerRadii) * n);
            return prof[size_t(i) * 4 + 3];
        };
        CHECK(tauAt(1.75) > 1.0);                  // B ring: opaque
        CHECK(tauAt(1.99) < 0.3);                  // Cassini division
        CHECK(tauAt(2.10) > 0.3 && tauAt(2.10) < 1.5);   // A ring
        CHECK(tauAt(2.214) < 0.1);                 // Encke gap
        CHECK(tauAt(1.40) < 0.3);                  // C ring: thin
        for (float v : prof) CHECK(std::isfinite(v) && v >= 0.0f);
    }
    const Planet& uranus = sys.planets[6];
    CHECK(uranus.rings.style == RingStyle::Uranus && std::fabs(planetObliquity(uranus) * 180.0 / kPi - 97.77) < 0.1);
    CHECK(uranus.rings.innerRadii > 1.5 && uranus.rings.outerRadii < 2.1 && uranus.rings.color[0] < 0.4f);
    CHECK(sys.planets[4].rings.present() && sys.planets[4].rings.opacity < 0.05);
    CHECK(sys.planets[7].rings.present() && sys.planets[7].rings.opacity < 0.05);
    // The rocky planets have no rings, and lean by their real tilts.
    const double rockyTiltDeg[] = {0.03, 177.36, 23.44, 25.19};
    for (size_t i = 0; i < 4; ++i)
        CHECK(!sys.planets[i].rings.present() && std::fabs(planetObliquity(sys.planets[i]) * 180.0 / kPi - rockyTiltDeg[i]) < 0.01);
}

void testNearbyAndHeroStars() {
    const Galaxy milky(42);

    struct Target {
        const char* name;
        double l, b, dist;
        size_t expectedPlanets;
    };
    const Target targets[] = {
        {"Proxima Centauri", 313.92, -1.92, 4.2465, 2},
        {"Alpha Centauri A", 315.73, -0.68, 4.344, 0},
        {"Sirius A", 227.22, -8.88, 8.60, 0},
        {"Tau Ceti", 173.10, -73.44, 11.91, 4},
        {"Vega", 67.44, 19.24, 25.04, 0},
        {"TRAPPIST-1", 69.71, -56.64, 40.66, 7},
        {"Polaris", 123.28, 26.46, 433.0, 0},
        {"Betelgeuse", 199.79, -8.96, 548.0, 0},
    };

    for (const Target& t : targets) {
        const dvec3 pos = galacticFromSol(t.l, t.b, t.dist);
        StarId id;
        Star star{};
        CHECK(findNamedStarNear(milky, pos, t.name, 0.25, id, star));
        if (t.expectedPlanets > 0) {
            const StarSystem sys = generateSystem(milky, id, star);
            CHECK(sys.name == t.name && sys.planets.size() == t.expectedPlanets);
        }
    }
}

void testBrightCatalogAndOtherGalaxies() {
    Universe u(42);
    const Galaxy milky(u.home().params);

    // Count real bright-catalog stars near Sol across cells (excluding procedural ones).
    int realCount = 0;
    for (int level = 0; level < kLevels; ++level) {
        const int radiusCells = (level == 3) ? 4 : 2;
        const CellKey c = Galaxy::cellAt(level, kSolGalacticPos);
        for (int dx = -radiusCells; dx <= radiusCells; ++dx) {
            for (int dy = -radiusCells; dy <= radiusCells; ++dy) {
                for (int dz = -radiusCells; dz <= radiusCells; ++dz) {
                    const CellKey ck{level, c.x + dx, c.y + dy, c.z + dz};
                    const auto stars = milky.generateCell(ck);
                    const auto reals = realStarsInCell(ck);
                    realCount += int(reals.size());
                    for (const Star& s : reals) {
                        CHECK(s.lum > 0.0f && s.temp > 1000.0f);
                        CHECK((Galaxy::cellAt(level, Galaxy::starPosition(ck, s)) == ck));
                    }
                    CHECK(stars.size() >= reals.size());
                }
            }
        }
    }
    CHECK(realCount > 2000);

    // Non-home galaxies must NOT inject Sol or Milky Way stars.
    std::optional<GalaxyDesc> other;
    for (int64_t x = 1; x < 32 && !other; ++x) other = u.galaxyAt({x, 0, 0});
    CHECK(other.has_value() && !other->params.isMilkyWay);
    const Galaxy foreign(other->params);
    const auto cell = foreign.generateCell(kSolCell);
    for (uint32_t i = 0; i < cell.size(); ++i) {
        CHECK(foreign.starName({kSolCell, i}) != "Sol");
    }
}

}  // namespace

int main() {
    testSolarSystem();
    testNearbyAndHeroStars();
    testBrightCatalogAndOtherGalaxies();
    if (failures) {
        std::printf("%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("all real Milky Way tests passed\n");
    return 0;
}
