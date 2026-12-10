// The black hole module on its own: the pull, the fall and the wormhole, given where the ship is
// (the physics of the hole itself is tested in test_black_hole.cpp).
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "galaxy/galaxy.h"
#include "galaxy/universe.h"
#include "game/black_hole_fall.h"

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

constexpr double kDt = 1.0 / 30.0;

const Universe universe(42);
const GalaxyDesc home = universe.home();
const Galaxy galaxy(42);

// A stellar hole of ten suns, somewhere in the disc.
StarSystem stellarHole() {
    StarSystem sys;
    sys.id = {{2, 40, 0, 12}, 3};
    sys.star = {StarClass::BlackHole, 0, 0, 10.0, 10.0 * kSchwarzschildKmPerSolarMass / kSolarRadiusKm, "", ""};
    sys.starPos = {26000.0, 10.0, 3000.0};
    return sys;
}

// The supermassive hole at the centre of the galaxy.
StarSystem centralHole() {
    StarSystem sys;
    sys.id = {{kLevels - 1, 0, 0, 0}, 0};
    sys.star = galaxy.describe(sys.id, galaxy.generateCell(sys.id.cell)[0]);
    return sys;
}

HoleSituation near(const StarSystem& sys, double radii) {
    HoleSituation at;
    at.galaxy = &galaxy;
    at.system = &sys;
    at.sysKm = normalize(dvec3(1.0, 0.2, 0.3)) * (radii * BlackHoleFall::radiusKm(sys));
    at.rot = quatLookAt(dvec3(0, 0, 1), dvec3(0, 1, 0));
    at.universe = &universe;
    at.frame = &home;
    at.galLy = sys.starPos + at.sysKm / kLyKm;
    return at;
}

bool samePose(const HoleStep& step, const HoleSituation& at) {
    return step.sysKm.x == at.sysKm.x && step.sysKm.y == at.sysKm.y && step.sysKm.z == at.sysKm.z && step.rot.w == at.rot.w &&
           step.rot.x == at.rot.x && step.rot.y == at.rot.y && step.rot.z == at.rot.z;
}

// Falls from just inside the point of no return until the wormhole opens; returns its far mouth.
std::optional<WormholeExit> fall(BlackHoleFall& hole, const StarSystem& sys, Quat* rotOut = nullptr) {
    HoleSituation at = near(sys, 2.9);
    HoleStep step = hole.update(kDt, at);
    CHECK(step.captured && hole.falling() && !hole.danger() && samePose(step, at));
    double lastRs = 2.9, lastSpeed = 0.0;
    int captures = 0;
    for (int i = 0; i < 1000; ++i) {
        step = hole.update(kDt, at);
        captures += step.captured ? 1 : 0;
        at.sysKm = step.sysKm;
        at.rot = step.rot;
        if (step.exit) {
            CHECK(!hole.falling() && hole.flash() == 1.0);
            CHECK(std::abs(hole.fallTime() - kFallSeconds) < 2 * kDt);
            if (rotOut) *rotOut = step.rot;
            return step.exit;
        }
        const double rs = length(at.sysKm) / BlackHoleFall::radiusKm(sys);
        const double speed = hole.fallSpeed(at.sysKm, BlackHoleFall::radiusKm(sys));
        CHECK(rs <= lastRs + 1e-9 && rs >= 1.0);
        CHECK(speed >= lastSpeed - 1e-12 && speed < 1.0);
        CHECK(hole.flash() == 0.0 || hole.fallTime() > 0.75 * kFallSeconds);
        lastRs = rs;
        lastSpeed = speed;
    }
    CHECK(captures == 0);
    CHECK(false);   // never reached the bottom
    return std::nullopt;
}

}  // namespace

// Away from any hole, or in hyperspace, the hole does nothing to the ship.
void testNothingAway() {
    BlackHoleFall hole;
    const StarSystem sys = stellarHole();
    HoleSituation at = near(sys, 4.0);
    at.system = nullptr;
    CHECK(samePose(hole.update(kDt, at), at) && !hole.danger() && !hole.falling());

    StarSystem sun = sys;
    sun.star.cls = StarClass::G;
    at.system = &sun;
    CHECK(samePose(hole.update(kDt, at), at) && !hole.danger());

    at = near(sys, 2.0);
    at.hyperspace = true;
    const HoleStep step = hole.update(kDt, at);
    CHECK(samePose(step, at) && !step.captured && !hole.falling());

    // Far outside the danger radius, no pull either.
    const double danger = BlackHoleFall::model(galaxy, sys.id, sys.star.mass).dangerRs;
    at = near(sys, 2.0 * danger);
    CHECK(samePose(hole.update(kDt, at), at) && !hole.danger());
}

// Inside the danger radius the ship drifts straight in, never faster than half the speed of light.
void testPull() {
    BlackHoleFall hole;
    const StarSystem sys = stellarHole();
    const double danger = BlackHoleFall::model(galaxy, sys.id, sys.star.mass).dangerRs;
    for (double radii : {0.5 * (danger + kCaptureRadius), kCaptureRadius + 0.01, danger - 0.01}) {
        const HoleSituation at = near(sys, radii);
        const HoleStep step = hole.update(kDt, at);
        CHECK(hole.danger() && !hole.falling() && !step.captured && !step.exit);
        const double moved = length(at.sysKm) - length(step.sysKm);
        CHECK(moved > 0.0 && moved <= 0.5 * 299792.458 * kDt * (1 + 1e-12));
        CHECK(length(cross(normalize(step.sysKm), normalize(at.sysKm))) < 1e-9);
    }
    // Leaving the system lets go.
    hole.release();
    CHECK(!hole.danger());
}

// A stellar hole: the fall lasts kFallSeconds, the ship spirals down without ever reaching the horizon,
// the white of the wormhole comes in its last quarter, and the far mouth opens in the same galaxy,
// always at the same place, with the ship facing it.
void testStellarFall() {
    BlackHoleFall hole;
    const StarSystem sys = stellarHole();
    Quat rot;
    const std::optional<WormholeExit> exit = fall(hole, sys, &rot);
    CHECK(exit.has_value());
    if (!exit) return;
    CHECK(!exit->galaxy && exit->label == "wormhole");
    const dvec3 there = near(sys, 2.9).galLy + exit->jumpLy;
    CHECK(std::hypot(there.x, there.z) <= 0.75 * galaxy.radius() * (1 + 1e-9));
    CHECK(dot(basisFromQuat(rot).fwd, normalize(exit->jumpLy)) > 0.999);
    // The white fades once through, and not while falling.
    hole.fade(0.75);
    CHECK(std::abs(hole.flash() - 0.5) < 1e-9);
    BlackHoleFall again;
    const std::optional<WormholeExit> second = fall(again, sys);
    CHECK(second && length(second->jumpLy - exit->jumpLy) < 1e-9);
    again.update(kDt, near(sys, 2.9));
    CHECK(again.falling());
    const double flash = again.flash();
    again.fade(1.0);
    CHECK(again.flash() == flash);
    again.reset();
    CHECK(!again.falling() && !again.danger() && again.flash() == 0.0);
}

// The supermassive hole at the centre of a galaxy opens into another galaxy, to be loaded on the way.
void testCentralFall() {
    const StarSystem sys = centralHole();
    CHECK(galaxy.isCentralBlackHole(sys.id) && sys.star.cls == StarClass::BlackHole);
    BlackHoleFall hole;
    Quat rot;
    const std::optional<WormholeExit> exit = fall(hole, sys, &rot);
    CHECK(exit && exit->galaxy.has_value());
    if (!exit || !exit->galaxy) return;
    std::printf("central hole: wormhole to %s, %.0f ly\n", exit->galaxy->name.c_str(), length(exit->jumpLy));
    CHECK(!(exit->galaxy->cell == home.cell));
    CHECK(exit->label == "wormhole to " + exit->galaxy->name);
    CHECK(length(exit->jumpLy) > 2.0 * galaxy.radius());
    CHECK(dot(basisFromQuat(rot).fwd, normalize(exit->jumpLy)) > 0.999);
}

int main() {
    testNothingAway();
    testPull();
    testStellarFall();
    testCentralFall();
    if (failures) {
        std::printf("%d failure(s)\n", failures);
        return 1;
    }
    std::printf("black hole fall: all tests passed\n");
    return 0;
}
