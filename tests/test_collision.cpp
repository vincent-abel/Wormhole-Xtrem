// Nothing may end up inside what is solid on a gate site: not a walker, not the ship, however fast.
#include <cmath>
#include <cstdio>
#include <vector>

#include "model/site_dressing.h"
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

// A building drawn from a model that has a slab 10 x 10 m from 4 to 6 m up, a low one, and a pillar.
static void testRaisedBoxes() {
    Site site;
    site.city = true;
    site.era = CivilizationEra::SciFi;
    Building b{};
    b.x = 256;
    b.z = 256;
    b.halfW = b.halfD = 25;
    b.height = 30;
    site.buildings = {b};
    model::SiteDressing dressing;
    dressing.byBuilding = {0};
    dressing.dressed.resize(1);
    dressing.dressed[0].building = 0;
    // centre, bottom and top, half sizes
    dressing.dressed[0].solids = {{256, 256, 4, 6, 5, 5}, {276, 256, 1.5f, 3, 4, 4}, {256, 276, 0.3f, 8, 3, 3}};
    const SiteCollision solid(site, false, &dressing);
    const double radius = 0.4, kStep = SiteCollision::kStepM;

    // He walks under the slab from side to side, and the ground carries him there.
    dvec3 walker{248.0, 0.0, 256.0};
    for (int i = 0; i < 200; ++i) {
        walker.x += 0.08;
        const dvec3 out = solid.pushWalkerOut(walker, radius);
        CHECK(out.x == walker.x && out.z == walker.z);
        CHECK(solid.floorUnder(out.x, out.z, 0.0) == 0.0);
    }
    // In a jump his head touches it: he is not shoved aside.
    for (double feet : {0.5, 1.5, 2.1, 2.5, 3.5}) {
        const dvec3 out = solid.pushWalkerOut({253.0, feet, 257.0}, radius);
        CHECK(out.x == 253.0 && out.z == 257.0);
    }
    // At its own height it is a wall, and its top a roof.
    const dvec3 level = solid.pushWalkerOut({251.5, 4.5, 256.0}, radius);
    CHECK(level.x <= 251.0 - radius + 1e-9);
    CHECK(solid.floorUnder(256, 256, 6.0) == 6.0 && solid.floorUnder(256, 256, 6.0 - 0.5 * kStep) == 6.0 && solid.floorUnder(256, 256, 4.0) == 0.0);
    const dvec3 onTop = solid.pushWalkerOut({256.0, 6.0, 256.0}, radius);
    CHECK(onTop.x == 256.0 && onTop.z == 256.0);
    // Under the low one a person has no room, and a gap of a step is no gap.
    CHECK(solid.pushWalkerOut({278.0, 0.0, 256.0}, radius).x >= 280.0 + radius - 1e-9);
    CHECK(solid.pushWalkerOut({256.0, 0.0, 274.0}, radius).z < 273.0);
    dvec3 low{256.0, 1.0, 272.8};
    CHECK(solid.pushBallOut(low, 0.5) && low.y == 1.0 && low.z <= 272.5 + 1e-9);

    // A ball passes under, is stopped from below by the underside, and rests on the top.
    dvec3 normal, ball{256.0, 2.0, 256.0};
    CHECK(!solid.pushBallOut(ball, 1.5));
    ball = {256.0, 3.0, 256.0};
    CHECK(solid.pushBallOut(ball, 1.5, &normal) && normal.y == -1.0 && std::fabs(ball.y - 2.5) < 1e-9);
    ball = {256.0, 4.5, 256.0};       // its centre inside: out by the nearest face
    CHECK(solid.pushBallOut(ball, 1.5, &normal) && normal.y == -1.0 && std::fabs(ball.y - 2.5) < 1e-9);
    ball = {256.0, 5.5, 256.0};
    CHECK(solid.pushBallOut(ball, 1.5, &normal) && normal.y == 1.0 && std::fabs(ball.y - 7.5) < 1e-9);
    const std::vector<BodyBall> hull = {{{0, 0, 0}, 1.5}};
    bool hit = true;
    const dvec3 through = solid.moveBody({240, 2, 256}, {266, 2, 256}, hull, &hit);
    CHECK(!hit && through.x == 266);
    const dvec3 up = solid.moveBody({256, 2, 256}, {256, 60, 256}, hull, &hit, &normal);
    CHECK(hit && normal.y == -1.0 && up.y <= 2.5 + 1e-6);
    // The camera sees through under it and not across it; the roof is as high as ever for a flight.
    CHECK(solid.freeFraction({240, 2, 256}, {266, 2, 256}, 1.0) == 1.0);
    CHECK(solid.freeFraction({240, 5, 256}, {266, 5, 256}, 1.0) < 0.5);
    CHECK(solid.highestWithin(256, 256, 1.0) == 6.0);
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

    // The prismatic arch: its two pillars stop him, its opening lets him through.
    const dvec3 side = solid.pushWalkerOut({3.6, 1.2, 0.0}, radius);
    CHECK(std::fabs(side.z) >= 1.05 + radius - eps || std::fabs(side.x) <= 2.8 - radius + eps || std::fabs(side.x) >= 4.8 + radius - eps);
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
    // The ball round the whole body changes nothing: a long hull of many balls, flown low through the
    // streets, ends where it would if each of its balls had been tried at every step.
    std::vector<BodyBall> many;
    for (int i = 0; i < 41; ++i) many.push_back({{(i % 5 - 2) * 1.8, 1.0 + 0.1 * (i % 3), -22.0 + i * 1.05}, 1.2 + 0.07 * (i % 7)});
    for (int run = 0; run < 24; ++run) {
        const dvec3 a{-400.0 + 13.0 * run, 4.0 + 3.0 * (run % 4), -300.0 + 21.0 * run}, b{350.0 - 9.0 * run, 6.0 + 2.0 * (run % 3), 280.0 - 17.0 * run};
        bool quickHit = false, slowHit = false;
        dvec3 quickN, slowN;
        const dvec3 quick = solid.moveBody(a, b, many, &quickHit, &quickN);
        const dvec3 slow = sweepBody(
            a, b, many, &slowHit, &slowN, [&](dvec3& c, double r, dvec3& n) { return solid.pushBallOut(c, r, &n); }, [](const dvec3&, double) { return false; });
        CHECK(quick.x == slow.x && quick.y == slow.y && quick.z == slow.z && quickHit == slowHit);
    }
    // In the open sky it goes where it was sent.
    hit = true;
    const dvec3 high = solid.moveBody({0, 900, 0}, {500, 900, 200}, hull, &hit);
    CHECK(!hit && high.x == 500 && high.z == 200);
    // Coming down on a roof, it rests on it.
    dvec3 ball{wall.x, wall.top + 1.0, wall.z};
    CHECK(solid.pushBallOut(ball, 3.5, &normal) && normal.y == 1.0 && std::fabs(ball.y - (wall.top + 3.5)) < 1e-6);
    // And it cannot fly through the arch pillars or lintel, while the opening and sky stay free.
    dvec3 atPillar{3.8, kGateCentreHeightM, 0.3};
    CHECK(solid.pushBallOut(atPillar, 1.0));
    CHECK(std::fabs(atPillar.z) >= 1.05 + 1.0 - eps || std::fabs(atPillar.x) <= 2.8 - 1.0 + eps || std::fabs(atPillar.x) >= 4.8 + 1.0 - eps);
    dvec3 inOpening{0.0, kGateCentreHeightM, 0.0};
    CHECK(!solid.pushBallOut(inOpening, 1.0));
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

    // A Wormhole Relay site (SciFi Metropolis with relay seed): its 3 oblique pylons stop a walker
    // and a ball while the central focal volume stays completely clear.
    Site relaySite = site;
    relaySite.era = CivilizationEra::SciFi;
    relaySite.state = SettlementState::Metropolis;
    relaySite.seed = 0x5EEFull;
    CHECK(siteGateStyle(relaySite) == GateStyle::WormholeRelay);
    const SiteCollision relaySolid(relaySite);
    const dvec3 relayCentre = relaySolid.pushWalkerOut({0.0, 1.2, 0.0}, radius);
    CHECK(relayCentre.x == 0.0 && relayCentre.z == 0.0);
    const dvec3 relayPylon = relaySolid.pushWalkerOut({0.0, 1.2, 5.8}, radius);
    CHECK(std::hypot(relayPylon.x, relayPylon.z - 5.8) >= 1.15 + radius - eps);
    dvec3 relayBall{0.0, 5.25, 0.0};
    CHECK(!relaySolid.pushBallOut(relayBall, 1.0));
    dvec3 hitPylon{0.0, 5.5, 4.2};
    CHECK(relaySolid.pushBallOut(hitPylon, 1.0));

    testRaisedBoxes();

    if (failures == 0) std::printf("collision: all checks passed\n");
    return failures == 0 ? 0 : 1;
}
