// Nothing may end up inside what is solid on a gate site: not a walker, not the ship, however fast.
#include <cmath>
#include <cstdio>
#include <vector>

#include "planet/collision.h"

using namespace wx;

static int failures = 0;
#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);          \
            ++failures;                                                          \
        }                                                                        \
    } while (0)

// Distance from a point to a box's footprint: 0 inside it.
static double toFootprint(const SolidBox& b, double x, double z) {
    return std::hypot(std::fmax(std::fabs(x - b.x) - b.halfW, 0.0), std::fmax(std::fabs(z - b.z) - b.halfD, 0.0));
}

int main() {
    Planet planet{};
    planet.city = true;
    planet.seed = 0x5EEDull;
    const Site site = generateSite(planet);
    const SiteCollision solid(site);
    CHECK(site.buildings.size() > 100);
    const double radius = 0.35, eps = 1e-6;

    // A walker put in the middle of any building comes out of it, and of its neighbours.
    int tall = 0;
    for (const Building& b : site.buildings) {
        const std::vector<SolidBox> tiers = buildingTiers(b);
        CHECK(!tiers.empty() && tiers.front().halfW == double(b.halfW));
        for (size_t i = 1; i < tiers.size(); ++i) CHECK(tiers[i].halfW < tiers[i - 1].halfW && tiers[i].top > tiers[i - 1].top);
        tall += tiers.size() > 1;
        const dvec3 out = solid.pushWalkerOut({b.x + 1.0, 0.0, b.z - 2.0}, radius);
        CHECK(out.y == 0.0);
        for (const Building& other : site.buildings)
            if (std::fabs(other.x - out.x) < 40 && std::fabs(other.z - out.z) < 40) CHECK(toFootprint(buildingTiers(other).front(), out.x, out.z) >= radius - eps);
    }
    CHECK(tall > 0);

    // On the open plaza nothing moves him, and the ground carries him at height 0.
    const dvec3 plaza = solid.pushWalkerOut({40.0, 0.0, -50.0}, radius);
    CHECK(plaza.x == 40.0 && plaza.z == -50.0);
    CHECK(solid.floorUnder(40.0, -50.0, 0.0) == 0.0);
    // The steps of the platform carry him higher and higher.
    CHECK(solid.floorUnder(8.0, 0.0, 0.0) == 0.4 && solid.floorUnder(7.0, 0.0, 0.4) == 0.8 && solid.floorUnder(0.0, -3.0, 0.8) == kGatePlatformM);
    // They go all the way round: south of the gate, on the way from the console, they are the same.
    CHECK(solid.floorUnder(0.0, -8.0, 0.0) == 0.4 && solid.floorUnder(0.0, -7.0, 0.4) == 0.8 && solid.floorUnder(0.0, -5.9, 0.8) == kGatePlatformM);

    // Walking into a wall in small steps: he slides along it and never gets in.
    const Building& first = site.buildings.front();
    const SolidBox wall = buildingTiers(first).front();
    dvec3 walker{wall.x - wall.halfW - 6.0, 0.0, wall.z + 1.0};
    for (int i = 0; i < 400; ++i) {
        walker.x += 0.08;
        walker.z += 0.01;
        walker = solid.pushWalkerOut(walker, radius);
        CHECK(toFootprint(wall, walker.x, walker.z) >= radius - eps);
    }
    CHECK(walker.x <= wall.x - wall.halfW - radius + eps);   // still on the side he came from

    // A roof carries whoever is on it, and is a wall for whoever is at its foot.
    CHECK(solid.floorUnder(wall.x, wall.z, wall.top) == wall.top);
    CHECK(solid.floorUnder(wall.x, wall.z, wall.top + 30.0) >= wall.top);
    CHECK(solid.floorUnder(wall.x, wall.z, 0.0) == 0.0);
    const dvec3 onRoof = solid.pushWalkerOut({wall.x, wall.top, wall.z}, radius);
    CHECK(onRoof.x == wall.x && onRoof.z == wall.z);

    // The ring: its sides stop him, its opening lets him through.
    const dvec3 side = solid.pushWalkerOut({kGateRadiusM - 0.4, 1.2, 0.0}, radius);
    CHECK(std::fabs(side.z) >= 0.9 + radius - eps || std::fabs(side.x) < kGateBoreM - 1.4 - radius + eps || std::fabs(side.x) > kGateRadiusM + 0.6);
    const dvec3 through = solid.pushWalkerOut({0.0, 1.2, 0.0}, radius);
    CHECK(through.x == 0.0 && through.z == 0.0);
    // The console.
    const dvec3 console = solid.pushWalkerOut({0.1, 0.0, -kConsoleDistanceM}, radius);
    CHECK(std::fabs(console.x) >= 0.65 + radius - eps || std::fabs(console.z + kConsoleDistanceM) >= 0.50 + radius - eps);

    // The parked ship, turned 30 degrees: he is put back outside its rectangle.
    ShipFootprint ship;
    ship.x = 46.0; ship.z = -44.0;
    ship.dirX = std::sin(0.52); ship.dirZ = std::cos(0.52);
    const dvec3 beside = solid.pushWalkerOut({47.0, 0.0, -42.0}, radius, &ship);
    const double dx = beside.x - ship.x, dz = beside.z - ship.z;
    const double across = dx * ship.dirZ - dz * ship.dirX, along = dx * ship.dirX + dz * ship.dirZ;
    CHECK(std::fabs(across) >= ship.halfWidth + radius - 1e-6 || std::fabs(along) >= ship.halfLength + radius - 1e-6);

    // The ship: a body of three balls thrown at a building at three kilometres a frame stops in front of it.
    const std::vector<BodyBall> hull = {{{0, 0, -9}, 3.5}, {{0, 0, 0}, 3.5}, {{0, 0, 9}, 3.5}};
    bool hit = false;
    dvec3 normal;
    const double y = std::fmin(20.0, wall.top * 0.5);
    const dvec3 start{wall.x - wall.halfW - 60.0, y, wall.z}, target{wall.x + wall.halfW + 3000.0, y, wall.z};
    const dvec3 end = solid.moveBody(start, target, hull, &hit, &normal);
    CHECK(hit);
    for (const BodyBall& b : hull) {
        const dvec3 c = end + b.offset;
        CHECK(c.y - b.radius >= wall.top - 1e-6 || toFootprint(wall, c.x, c.z) >= b.radius - 1e-6);
    }
    // In the open sky it goes where it was sent.
    hit = true;
    const dvec3 high = solid.moveBody({0, 900, 0}, {500, 900, 200}, hull, &hit);
    CHECK(!hit && high.x == 500 && high.z == 200);
    // Coming down on a roof, it rests on it.
    dvec3 ball{wall.x, wall.top + 1.0, wall.z};
    CHECK(solid.pushBallOut(ball, 3.5, &normal) && normal.y == 1.0 && std::fabs(ball.y - (wall.top + 3.5)) < 1e-6);
    // And it cannot fly through the ring's metal, while a ball far from it is left alone.
    dvec3 atRing{kGateRadiusM, kGateCentreHeightM, 0.3};
    CHECK(solid.pushBallOut(atRing, 1.0));
    CHECK(std::hypot(std::hypot(atRing.x, atRing.y - kGateCentreHeightM) - kGateRadiusM, atRing.z) >= 1.0 + 0.6);
    dvec3 away{0.0, 60.0, 30.0};
    CHECK(!solid.pushBallOut(away, 3.5));

    // The plaza of a green city: a walker goes round a tree's planter and a fountain's basin, the ship
    // is kept off a tree, and the camera's way is cut short by a tower.
    const SiteCollision planted(site, true);
    for (const PlazaThing& thing : plazaThings()) {
        const dvec3 out = planted.pushWalkerOut({thing.x + 0.1, 0.0, thing.z}, radius);
        CHECK(std::hypot(out.x - thing.x, out.z - thing.z) >= (thing.kind == PlazaThingKind::FlagPole ? 0.25 : double(thing.radius)) + radius - 1e-6);
        if (thing.kind != PlazaThingKind::Tree) continue;
        dvec3 low{thing.x + 1.0, 4.0, thing.z};
        CHECK(planted.pushBallOut(low, 3.5) && std::hypot(low.x - thing.x, low.z - thing.z) >= 2.6 + 3.5 - 1e-6);
        dvec3 stays{thing.x + 1.0, 4.0, thing.z};
        CHECK(!solid.pushBallOut(stays, 3.5));          // the same place on a world without trees
    }
    const double part = solid.freeFraction({wall.x - wall.halfW - 40.0, y, wall.z}, {wall.x + wall.halfW + 40.0, y, wall.z}, 1.0);
    CHECK(part > 0.2 && part < 0.5);
    CHECK(solid.freeFraction({0, 900, 0}, {300, 900, 0}, 1.0) == 1.0);

    // The highest roof near a point: the tower's own top beside it, nothing over the plaza.
    CHECK(solid.highestWithin(wall.x + wall.halfW + 10.0, wall.z, 26.0) >= wall.top);
    CHECK(solid.highestWithin(0.0, -40.0, 26.0) == 0.0);

    // A gate without a city still has its platform, ring and console.
    Planet bare{};
    bare.seed = 7;
    const SiteCollision lonely(generateSite(bare));
    CHECK(lonely.floorUnder(0.0, 0.0, 0.0) == kGatePlatformM);
    const dvec3 free = lonely.pushWalkerOut({200.0, 0.0, 300.0}, radius);
    CHECK(free.x == 200.0 && free.z == 300.0);

    if (failures == 0) std::printf("collision: all checks passed\n");
    return failures == 0 ? 0 : 1;
}
