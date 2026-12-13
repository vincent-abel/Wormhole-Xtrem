// The flight of a called ship keeps clear of a bridge on its way: it passes over it, from the ground
// near by or down from the sky, and still leaves and lands where it should, smoothly.
#include <cmath>
#include <cstdio>
#include <vector>

#include "game/called_flight.h"

using namespace wx;

static int failures = 0;
#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);          \
            ++failures;                                                          \
        }                                                                        \
    } while (0)

// The largest step between two moments of the flight a thousandth apart, and the largest change of
// that step: a jump or a jolt shows in them.
static void steps(const CalledFlight& f, double& most, double& jolt) {
    most = jolt = 0;
    dvec3 before = calledFlightAt(f, 0.0), velocity;
    for (int i = 1; i <= 1000; ++i) {
        const dvec3 at = calledFlightAt(f, i / 1000.0), v = (at - before) * 1000.0;
        most = std::max(most, length(at - before));
        if (i > 1) jolt = std::max(jolt, length(v - velocity));
        velocity = v;
        before = at;
    }
}

int main() {
    const double aside = 27.0, over = 8.0;
    const dvec3 up(0, 1, 0), east(1, 0, 0), north(0, 0, 1);
    // A bridge across the way east, 50 m before the spot, its arch 30 m over the water.
    auto bridgeAt = [&](double eastKm, double topM) { return FlightObstacle{{eastKm, 0, 0}, north, up, east, 130.0, 4.0, topM}; };

    // From the ground near by, over a bridge half way.
    for (double topM : {6.0, 30.0, 48.0}) {
        CalledFlight f;
        f.fromKm = {0, 0.0018, 0};
        f.toKm = {0.12, 0.0018, 0};
        f.up = up;
        f.fromGround = true;
        const std::vector<FlightObstacle> bridge{bridgeAt(0.06, topM)};
        const double before = flightBreachM(f, bridge, aside, over);
        double most0, jolt0;
        steps(f, most0, jolt0);
        clearObstacles(f, bridge, aside, over);
        double most, jolt;
        steps(f, most, jolt);
        std::printf("from the ground over a bridge %.0f m high: %.1f m short before, %.2f after; steps %.2f/%.2f m, jolts %.0f/%.0f\n", topM, before, flightBreachM(f, bridge, aside, over),
                    most0 * 1000, most * 1000, jolt0 * 1000, jolt * 1000);
        CHECK(before > 0 || topM < 10.0);
        CHECK(flightBreachM(f, bridge, aside, over) < 0.05);
        CHECK(length(calledFlightAt(f, 0.0) - f.fromKm) < 1e-9 && length(calledFlightAt(f, 1.0) - f.toKm) < 1e-9);
        CHECK(most < 4.0 * most0 + 0.0005 && jolt < 0.006);      // under 10 g in an 8 s flight
    }

    // Down from the sky, a bridge across its descent just before the spot.
    {
        CalledFlight f;
        f.toKm = {0, 0.0018, 0};
        f.fromKm = f.toKm + up * 0.42 - east * 1.1;
        f.up = up;
        const std::vector<FlightObstacle> bridge{bridgeAt(-0.07, 30.0)};
        const double before = flightBreachM(f, bridge, aside, over);
        clearObstacles(f, bridge, aside, over);
        std::printf("from the sky: %.1f m short before, %.2f after, %zu lifts\n", before, flightBreachM(f, bridge, aside, over), f.lifts.size());
        CHECK(before > 0 && flightBreachM(f, bridge, aside, over) < 0.05);
        CHECK(length(calledFlightAt(f, 1.0) - f.toKm) < 1e-9 && length(calledFlightAt(f, 0.0) - f.fromKm) < 1e-9);
    }

    // Nothing in the way: the flight is left as it is.
    {
        CalledFlight f;
        f.fromKm = {0, 0.0018, 0};
        f.toKm = {0.12, 0.0018, 0};
        f.up = up;
        f.fromGround = true;
        const dvec3 middle = calledFlightAt(f, 0.5);
        clearObstacles(f, {bridgeAt(2.0, 30.0)}, aside, over);
        CHECK(f.lifts.empty() && length(calledFlightAt(f, 0.5) - middle) == 0.0);
    }

    if (failures) {
        std::printf("%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("all called flight tests passed\n");
    return 0;
}
