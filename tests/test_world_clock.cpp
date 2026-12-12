// The world's clock and what the planets carry, on their own: the pace, the hours, the share of the
// turn the ship takes, and the parked ship that stays on its stone however long the clock runs.
#include <cmath>
#include <cstdio>
#include <string>

#include "galaxy/spin.h"
#include "game/planet_carry.h"
#include "game/world_clock.h"

using namespace wx;

static int failures = 0;
#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);          \
            ++failures;                                                          \
        }                                                                        \
    } while (0)

static bool near(const dvec3& a, const dvec3& b, double tol) { return length(a - b) < tol; }

// An Earth with a 24-hour day and a year long enough not to count.
static Planet earthLike() {
    Planet p;
    p.radiusKm = 6371.0;
    p.dayHours = 24.0;
    p.periodDays = 1.0e9;
    p.posKm = {kAuKm, 0.0, 0.0};
    p.seed = 1234;
    return p;
}

// The pace: held still, the game's own, or the server's.
static void testPace() {
    WorldClock clock;
    clock.start(100.0, 0.0);
    CHECK(clock.next(1.0, std::nullopt) == 100.0);
    CHECK(clock.ahead(10.0, false) == 100.0);
    CHECK(clock.ahead(10.0, true) == 100.0 + 10.0 * kGameSecondsPerSecond);
    CHECK(clock.next(1.0, 5000.0) == 5000.0);
    clock.start(100.0, 60.0);
    CHECK(clock.rate() == 60.0 && clock.pace(false) == 60.0);
    CHECK(clock.next(0.5, std::nullopt) == 130.0);
    clock.set(clock.next(0.5, std::nullopt));
    CHECK(clock.now() == 130.0);
}

// The hour read at a place is the one the clock was set to.
static void testHours() {
    const Planet p = earthLike();
    const dvec3 dir = normalize(dvec3(0.3, 0.2, 1.0));
    WorldClock clock;
    clock.start(0.0, kGameSecondsPerSecond);
    for (double hour : {0.5, 9.0, 13.25, 21.75}) {
        clock.set(clock.atHour(p, dir, hour));
        const Quat spin = planetSpin(p, clock.now());
        const dvec3 place = p.posKm + spin.rotate(dir) * p.radiusKm;
        const int minutes = int(std::lround(hour * 60.0));
        char want[32];
        std::snprintf(want, sizeof want, "%02d:%02d", minutes / 60, minutes % 60);
        CHECK(clock.hourText(p, spin, place) == want);
    }
    // The next time it is that hour is never before now.
    const double from = clock.now();
    CHECK(clock.atHour(p, dir, 3.0) >= from);
}

// The hour a scene asks for.
static void testSceneHour() {
    std::optional<WorldClock::SceneHour> h = WorldClock::sceneHour(-1.0, "nightcity", "orbit");
    CHECK(h && h->hour == 0.5 && h->tourStart == 19.5);
    h = WorldClock::sceneHour(-1.0, "city", "orbit");
    CHECK(h && h->hour == 10.0 && h->tourStart == 7.5);
    CHECK(!WorldClock::sceneHour(-1.0, "city", "city"));        // a scene on foot in a city keeps its own light
    CHECK(!WorldClock::sceneHour(-1.0, "rock", "orbit"));
    h = WorldClock::sceneHour(-1.0, "terran", "surface");       // a landing in the wild is shown in the morning
    CHECK(h && std::fabs(h->hour - 9.5) < 1e-9);
    h = WorldClock::sceneHour(25.0, "nightcity", "city");
    CHECK(h && h->hour == 1.0 && h->tourStart == 1.0);
    h = WorldClock::sceneHour(0.0, "", "");      // midnight asked
    CHECK(h && h->hour == 0.0);
}

// The share of the turn: all of it held, none in a jump, and smoothly in between.
static void testShare() {
    const Planet p = earthLike();
    PlanetCarrier carrier;
    CarrySituation at;
    carrier.follow(at, 0.1);
    CHECK(carrier.carried() < 0);
    at.planet = &p;
    at.held = true;
    CHECK(carrier.share(at) == 1.0);
    carrier.follow(at, 0.1);
    CHECK(carrier.carried() == 1.0);
    at.held = false;
    at.loose = true;
    carrier.follow(at, 0.1);
    CHECK(std::fabs(carrier.carried() - 0.8) < 1e-12);     // at most twice dt a second
    for (int i = 0; i < 10; ++i) carrier.follow(at, 0.1);
    CHECK(carrier.carried() == 0.0);
    carrier.forget();
    at.loose = false;
    at.altitudeKm = p.radiusKm;                             // high in orbit
    CHECK(carrier.share(at) == 0.0);
    at.altitudeKm = 0.0;
    CHECK(carrier.share(at) == 1.0);
}

// The turn carries what stands on the ground with it; a share of it turns by that share of the angle.
static void testTurn() {
    const Planet p = earthLike();
    const Quat before = planetSpin(p, 1000.0), now = planetSpin(p, 1300.0);
    CHECK(!PlanetCarrier::turn(p.posKm, before, now, 0.0));
    CHECK(!PlanetCarrier::turn(p.posKm, before, before, 0.5));     // no turn to tell an axis from
    const std::optional<PlanetTurn> whole = PlanetCarrier::turn(p.posKm, before, now, 1.0);
    CHECK(whole.has_value());
    const dvec3 body = normalize(dvec3(1, 0.4, -0.2)) * (p.radiusKm + 0.01);
    const dvec3 was = p.posKm + before.rotate(body), is = whole->point(was);
    CHECK(near(now.conjugate().rotate(is - p.posKm), body, 1e-6));
    const std::optional<PlanetTurn> half = PlanetCarrier::turn(p.posKm, before, now, 0.5);
    CHECK(half.has_value());
    auto angleOf = [](const Quat& q) { return 2.0 * std::acos(clampd(std::fabs(q.w), 0.0, 1.0)); };
    CHECK(angleOf(whole->turn) > 0.01 && std::fabs(angleOf(half->turn) - 0.5 * angleOf(whole->turn)) < 1e-9);
    const Quat r = Quat::axisAngle(normalize(dvec3(0, 1, 1)), 0.7);
    CHECK(near(whole->attitude(r).rotate({0, 0, -1}), whole->direction(r.rotate({0, 0, -1})), 1e-12));
}

// The parked ship stays on its stone however long the clock runs, until the game moves it.
static void testParked() {
    const Planet p = earthLike();
    PlanetCarrier carrier;
    const dvec3 body = normalize(dvec3(-0.2, 0.5, 1.0)) * p.radiusKm;
    double clock = 500.0;
    Quat spin = planetSpin(p, clock);
    CarriedPlace held{p.posKm + spin.rotate(body), spin};      // set down by the game
    held = carrier.settleParked(held, p.posKm, spin, spin);
    CHECK(near(carrier.parkedBodyKm(), body, 1e-6));
    for (int i = 0; i < 2000; ++i) {
        const Quat was = spin;
        clock += 7.3;
        spin = planetSpin(p, clock);
        held = carrier.settleParked(held, p.posKm, was, spin);
    }
    CHECK(near(spin.conjugate().rotate(held.posKm - p.posKm), body, 1e-6));
    CHECK(near(carrier.parkedBodyKm(), body, 1e-6));
    // Called elsewhere: the new place counts, as it was before the clock moved.
    const dvec3 other = normalize(dvec3(1.0, -0.3, 0.1)) * p.radiusKm;
    const Quat was = spin;
    spin = planetSpin(p, clock + 60.0);
    held = carrier.settleParked({p.posKm + was.rotate(other), was}, p.posKm, was, spin);
    CHECK(near(carrier.parkedBodyKm(), other, 1e-6));
    CHECK(near(held.posKm, p.posKm + spin.rotate(other), 1e-6));
    // Loaded: the saved place on the planet is taken as it is.
    PlanetCarrier loaded;
    loaded.loadParked(held, carrier.parkedBodyKm(), carrier.parkedBodyRot());
    const CarriedPlace again = loaded.settleParked(held, p.posKm, spin, spin);
    CHECK(near(again.posKm, held.posKm, 1e-9));
}

int main() {
    testPace();
    testHours();
    testSceneHour();
    testShare();
    testTurn();
    testParked();
    if (failures) {
        std::printf("%d failure(s)\n", failures);
        return 1;
    }
    std::printf("world clock: all checks passed\n");
    return 0;
}
