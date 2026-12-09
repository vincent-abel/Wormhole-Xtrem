// Planets turn: the same clock must always give the same turn, a point taken into a planet's own
// frame must come back where it was, and the hours must follow the sun.
#include <cmath>
#include <cstdio>

#include "galaxy/galaxy.h"
#include "galaxy/real_stars.h"
#include "galaxy/spin.h"
#include "galaxy/system.h"
#include "planet/spun_terrain.h"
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

static bool same(const Quat& a, const Quat& b) { return a.w == b.w && a.x == b.x && a.y == b.y && a.z == b.z; }
static double angleBetween(const dvec3& a, const dvec3& b) { return std::acos(clampd(dot(normalize(a), normalize(b)), -1.0, 1.0)); }

// A planet made by hand: an Earth with a 24-hour day, a year long enough not to count.
static Planet earthLike() {
    Planet p;
    p.radiusKm = 6371.0;
    p.dayHours = 24.0;
    p.periodDays = 1.0e9;
    p.posKm = {kAuKm, 0.0, 0.0};
    p.seed = 1234;
    return p;
}

int main() {
    // The generator gives every planet a spin, the same one each time, and leaves the rest of the
    // system as it was: the tilt comes from its own hash of the seed.
    {
        const Galaxy galaxy(42);
        int planets = 0, tilted = 0, backwards = 0;
        for (int x = 0; x < 6; ++x) {
            const CellKey key{1, 400 + x, 0, 3};
            const std::vector<Star> cell = galaxy.generateCell(key);
            for (uint32_t i = 0; i < cell.size() && i < 4; ++i) {
                const StarSystem a = generateSystem(galaxy, {key, i}, cell[i]), b = generateSystem(galaxy, {key, i}, cell[i]);
                CHECK(a.planets.size() == b.planets.size());
                for (size_t k = 0; k < a.planets.size() && k < b.planets.size(); ++k) {
                    const Planet &pa = a.planets[k], &pb = b.planets[k];
                    CHECK(pa.axis.x == pb.axis.x && pa.axis.y == pb.axis.y && pa.axis.z == pb.axis.z && pa.spinPhaseRad == pb.spinPhaseRad);
                    CHECK(pa.spinPhaseRad >= 0.0 && pa.spinPhaseRad < 2.0 * kPi);
                    CHECK(std::fabs(length(planetAxis(pa)) - 1.0) < 1e-12);
                    // A gate world has days and nights: it does not lie on its side.
                    if (pa.gate) CHECK(planetObliquity(pa) <= kGateWorldMaxTiltRad + 1e-9);
                    // The same clock, the same turn, to the last bit; another clock, another turn.
                    CHECK(same(planetSpin(pa, 123456.789), planetSpin(pb, 123456.789)));
                    if (std::isfinite(solarDaySeconds(pa))) CHECK(!same(planetSpin(pa, 0.0), planetSpin(pa, 0.25 * std::fabs(solarDaySeconds(pa)))));
                    // The spin does not disturb what was generated before: assigning it again changes nothing else.
                    Planet again = pa;
                    assignSpin(again);
                    CHECK(again.radiusKm == pa.radiusKm && again.dayHours == pa.dayHours && again.posKm.x == pa.posKm.x && again.seed == pa.seed);
                    ++planets;
                    if (planetObliquity(pa) > 0.05) ++tilted;
                    if (planetObliquity(pa) > 0.5 * kPi) ++backwards;
                }
            }
        }
        CHECK(planets > 20 && tilted > planets / 2 && backwards < planets / 4);
    }

    // The axis leans by the tilt towards the azimuth, and the spin turns the planet about it: the
    // pole stays put, and a whole day brings every point back.
    {
        Planet p = earthLike();
        p.axis = tiltedAxis(23.44 * kPi / 180.0, 1.1);
        p.spinPhaseRad = 0.7;
        const dvec3 axis = planetAxis(p);
        CHECK(std::fabs(angleBetween(axis, {0, 1, 0}) - 23.44 * kPi / 180.0) < 1e-12 && std::fabs(planetObliquity(p) - 23.44 * kPi / 180.0) < 1e-12);
        const double day = solarDaySeconds(p);
        CHECK(std::fabs(day - 86400.0) < 1.0);
        const dvec3 point = normalize(dvec3(0.3, 0.5, -0.8));
        for (double clock : {0.0, 1000.0, 43200.0, 86399.0, 5.0e9}) {
            const Quat spin = planetSpin(p, clock);
            CHECK(length(spin.rotate({0, 1, 0}) - axis) < 1e-12);
            CHECK(length(planetSpin(p, clock + day).rotate(point) - spin.rotate(point)) < 1e-6);
            // A quarter of a day is a quarter of a turn about the axis.
            const dvec3 a = spin.rotate({1, 0, 0}), b = planetSpin(p, clock + 0.25 * day).rotate({1, 0, 0});
            CHECK(std::fabs(angleBetween(a, b) - 0.5 * kPi) < 1e-6);
            CHECK(dot(cross(a, b), axis) > 0.99);      // the way the east goes
        }
        CHECK(std::fabs(planetSpinAngle(p, 0.0) - 0.7) < 1e-12);
        // The angle keeps its precision after years: one second more is the same small turn as at the start.
        const double step0 = planetSpinAngle(p, 1.0) - planetSpinAngle(p, 0.0);
        const double late = 86400.0 * 365.0 * 50.0 * kGameSecondsPerSecond;
        const double step1 = planetSpinAngle(p, late + 1.0) - planetSpinAngle(p, late);
        CHECK(std::fabs(step0 - 2.0 * kPi / day) < 1e-12 && std::fabs(step1 - step0) < 1e-9);
    }

    // A point taken from the system into the planet's own frame and back is where it was, and a point
    // of the ground keeps its place in the planet's frame while its place in the system goes round.
    {
        Planet p = earthLike();
        assignSpin(p);
        const dvec3 inSystem = p.posKm + normalize(dvec3(0.2, -0.4, 0.9)) * 6372.5;
        double worst = 0.0;
        for (double clock = 0.0; clock < 2.0e5; clock += 7777.7) {
            const dvec3 body = systemToBodyKm(p, clock, inSystem);
            worst = std::max(worst, length(bodyToSystemKm(p, clock, body) - inSystem));
            CHECK(std::fabs(length(body) - 6372.5) < 1e-7);
        }
        CHECK(worst < 1e-7);       // a tenth of a millimetre, at one astronomical unit from the star
        const dvec3 stone = systemToBodyKm(p, 1000.0, inSystem);
        const dvec3 later = bodyToSystemKm(p, 1000.0 + 3600.0, stone);
        CHECK(length(later - inSystem) > 100.0);                               // carried a long way in an hour
        CHECK(length(systemToBodyKm(p, 4600.0, later) - stone) < 1e-7);         // and still the same stone
    }

    // The terrain turned by the spin answers with directions of the system frame what the terrain
    // answers with directions of the planet's own.
    {
        Planet p = earthLike();
        p.type = PlanetType::Terran;
        p.gate = p.city = true;
        assignSpin(p);
        const Terrain terrain(p);
        const Quat spin = planetSpin(p, 54321.0);
        const SpunTerrain ground(&terrain, spin);
        CHECK(bool(ground) && ground->hasSite());
        const dvec3 dir = normalize(dvec3(-0.5, 0.2, 0.6));
        CHECK(ground.surfaceHeight(spin.rotate(dir)) == terrain.surfaceHeight(ground.toBody(spin.rotate(dir))));
        CHECK(std::fabs(ground.surfaceHeight(spin.rotate(dir)) - terrain.surfaceHeight(dir)) < 1e-6);
        CHECK(length(ground.siteDir() - spin.rotate(terrain.siteDir())) < 1e-15);
        CHECK(length(ground.toBody(ground.fromBody(dir)) - dir) < 1e-15);
        // East, up and north of the site stay at right angles when turned.
        CHECK(std::fabs(dot(ground.siteEast(), ground.siteDir())) < 1e-12 && std::fabs(dot(ground.siteNorth(), ground.siteEast())) < 1e-12);
    }

    // The hours follow the sun: noon when it is highest, midnight when it is lowest, and the clock
    // can be set to any hour of a place.
    {
        Planet p = earthLike();
        p.axis = tiltedAxis(0.3, 2.0);
        p.spinPhaseRad = 4.0;
        const dvec3 place = normalize(dvec3(0.6, 0.35, 0.5));
        double lowest, highest;
        sunHeightRange(p, place, lowest, highest);
        const double noon = clockAtSolarHour(p, place, 12.0, 0.0), midnight = clockAtSolarHour(p, place, 0.0, 0.0);
        CHECK(noon >= 0.0 && noon < 86401.0 && midnight >= 0.0 && midnight < 86401.0);
        CHECK(std::fabs(solarHour(p, noon, place) - 12.0) < 1e-6);
        CHECK(std::fabs(sunHeight(p, noon, place) - highest) < 1e-6 && std::fabs(sunHeight(p, midnight, place) - lowest) < 1e-6);
        CHECK(highest > 0.3 && lowest < -0.3);
        double top = -2.0, bottom = 2.0;
        for (double clock = 0.0; clock < 86400.0; clock += 60.0) {
            const double h = sunHeight(p, clock, place);
            top = std::max(top, h);
            bottom = std::min(bottom, h);
        }
        CHECK(top <= highest + 1e-9 && top > highest - 1e-4 && bottom >= lowest - 1e-9 && bottom < lowest + 1e-4);
        // Morning comes before noon: the sun climbs at nine and goes down at fifteen.
        const double nine = clockAtSolarHour(p, place, 9.0, 0.0), fifteen = clockAtSolarHour(p, place, 15.0, 0.0);
        CHECK(sunHeight(p, nine + 600.0, place) > sunHeight(p, nine, place));
        CHECK(sunHeight(p, fifteen + 600.0, place) < sunHeight(p, fifteen, place));
        CHECK(std::fabs(solarHour(p, nine + 3600.0, place) - 10.0) < 1e-6);
        // Asked from a later time, the hour is found at or after it, less than a day later.
        const double next = clockAtSolarHour(p, place, 12.0, noon + 10.0);
        CHECK(std::fabs(next - (noon + 86400.0)) < 1e-3);
    }

    // The Solar System leans as the real one does; Venus turns backwards and slowly, and a world whose
    // day is its year always shows its sun the same face.
    {
        const Galaxy galaxy(42);
        const std::vector<Star> cell = galaxy.generateCell(kSolCell);
        CHECK(!cell.empty());
        if (!cell.empty()) {
            const StarSystem sol = generateSystem(galaxy, kSolStarId, cell[0]);
            CHECK(sol.planets.size() == 8);
            if (sol.planets.size() == 8) {
                const Planet &venus = sol.planets[1], &earth = sol.planets[2], &uranus = sol.planets[6];
                CHECK(std::fabs(planetObliquity(earth) * 180.0 / kPi - 23.44) < 0.01);
                CHECK(std::fabs(solarDaySeconds(earth) / 3600.0 - 24.0) < 0.1);
                CHECK(planetObliquity(venus) > 0.5 * kPi && planetObliquity(uranus) > 0.5 * kPi);
                // Venus: 5832.5 hours to turn once, backwards, against a year of 224.7 days: the sun
                // comes back after about 2800 hours.
                CHECK(std::fabs(solarDaySeconds(venus) / 3600.0 - 2802.0) < 15.0);
                CHECK(planetAxis(venus).y < -0.99);
            }
        }
        Planet locked = earthLike();
        locked.dayHours = 36.2;
        locked.periodDays = 1.51;
        CHECK(!std::isfinite(solarDaySeconds(locked)));
        CHECK(same(planetSpin(locked, 0.0), planetSpin(locked, 1.0e6)));
        CHECK(clockAtSolarHour(locked, {1, 0, 0}, 12.0, 77.0) == 77.0);
    }

    // The ship is carried whole near the ground, not at all high in orbit, and smoothly in between.
    {
        const Planet p = earthLike();
        CHECK(carriedShare(p, 0.0) == 1.0 && carriedShare(p, 100.0) == 1.0 && carriedShare(p, 0.5 * p.radiusKm) == 0.0);
        double before = 1.0;
        for (double alt = 0.0; alt < 3000.0; alt += 10.0) {
            const double share = carriedShare(p, alt);
            CHECK(share <= before && before - share < 0.02);
            before = share;
        }
    }

    // The clock of a shared universe is read from the time of day: a minute for every second.
    CHECK(worldClockAtUnixMs(1735689600000ull) == 0.0 && worldClockAtUnixMs(1735689601000ull) == kGameSecondsPerSecond);
    CHECK(worldClockAtUnixMs(1000) == 0.0);
    // The pace of the turn: a day of 24 hours passes in 24 real minutes, and only planets read it.
    CHECK(kGameSecondsPerSecond == 60.0);
    CHECK(std::fabs(solarDaySeconds(earthLike()) / kGameSecondsPerSecond - 24.0 * 60.0) < 1.0);

    if (failures == 0) std::printf("spin: all checks passed\n");
    return failures == 0 ? 0 : 1;
}
