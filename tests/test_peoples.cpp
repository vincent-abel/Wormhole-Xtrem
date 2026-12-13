// Tests for the peoples other than humans: which one lives on a world, the settlements they build,
// their bodies and their ships.
#include <cmath>
#include <cstdio>
#include <cstring>

#include "core/hash.h"
#include "planet/alien_parts.h"
#include "planet/city_parts.h"
#include "planet/civilization.h"
#include "planet/collision.h"
#include "planet/peoples.h"
#include "planet/site.h"
#include "planet/site_obstacles.h"
#include "render/alien_folk.h"
#include "render/alien_meshes.h"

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

Planet world(uint64_t seed) {
    Planet p{};
    p.type = PlanetType::Terran;
    p.seed = seed;
    p.radiusKm = 6371.0;
    p.gravity = 1.0;
    p.atmosphere = true;
    p.gate = true;
    p.city = true;
    return p;
}

// Whether every parked ship's hull keeps a walker's way from the buildings, the gate, the plaza and
// the other ships.
bool hullsClear(const Site& site, const std::vector<AlienShipPlan>& ships) {
    const SiteObstacles ground(site, 16.0);
    for (size_t i = 0; i < ships.size(); ++i) {
        const AlienShipPlan& s = ships[i];
        if (!s.parked) continue;
        const double hw = alienShipHalfWidth(site.people, s.design), hl = alienShipLength(site.people, s.design) * 0.5;
        const double dx = std::sin(double(s.heading)), dz = std::cos(double(s.heading));
        for (double t = -(hl - hw); t <= hl - hw + 1e-6; t += 0.5) {
            const double x = s.x + dx * t, z = s.z + dz * t;
            if (ground.distance(x, z) < hw + 2.5) return false;
            for (size_t j = 0; j < ships.size(); ++j)
                if (j != i && ships[j].parked && std::hypot(double(ships[j].x) - x, double(ships[j].z) - z) < hw + 1.0) return false;
        }
    }
    return true;
}

// How many pairs of folk overlap by more than `by` metres, seen as the discs of their bodies.
int overlaps(const AlienFolk& folk, const std::vector<FolkPose>& p, double by) {
    const double r = folk.bodyRadius(), reach = folk.bodyReach();
    int count = 0;
    for (size_t i = 0; i < p.size(); ++i)
        for (size_t j = i + 1; j < p.size(); ++j) {
            if (std::fabs(p[i].x - p[j].x) > 8 || std::fabs(p[i].z - p[j].z) > 8) continue;
            double least = 1e9;
            for (double a : {-1.0, 1.0})
                for (double b : {-1.0, 1.0}) {
                    const double ax = p[i].x + std::sin(double(p[i].heading)) * reach * p[i].size * a, az = p[i].z + std::cos(double(p[i].heading)) * reach * p[i].size * a;
                    const double bx = p[j].x + std::sin(double(p[j].heading)) * reach * p[j].size * b, bz = p[j].z + std::cos(double(p[j].heading)) * reach * p[j].size * b;
                    least = std::min(least, std::hypot(ax - bx, az - bz) - r * (p[i].size + p[j].size));
                }
            if (least < -by) ++count;
        }
    return count;
}

}  // namespace

int main() {
    // Names round-trip; unknown names are refused.
    for (int i = 0; i < kPeopleCount; ++i) {
        People p = People::Human;
        CHECK(parsePeople(peopleLook(People(i)).id, p) && p == People(i));
    }
    {
        People p = People::Oomri;
        CHECK(!parsePeople("martian", p) && p == People::Oomri);
    }

    // The people of a world follows from its seed alone, the hub is human, and every people is found.
    int counts[kPeopleCount] = {};
    for (uint64_t i = 0; i < 4000; ++i) {
        const Planet p = world(mix64(i + 1));
        const People a = choosePeople(p), b = choosePeople(p);
        CHECK(a == b);
        CHECK(choosePeople(p, true) == People::Human);
        ++counts[int(a)];
    }
    for (int i = 0; i < kPeopleCount; ++i) CHECK(counts[i] > 4000 / 8);
    CHECK(counts[0] > 1400 && counts[0] < 2300);
    {
        // classifyPlanet carries it, without changing the era or the state drawn for the world.
        int aliens = 0;
        for (uint64_t i = 0; i < 300; ++i) {
            const Planet p = world(mix64(i * 31 + 7));
            const CivilizationProfile a = classifyPlanet(p), b = classifyPlanet(p);
            CHECK(a.people == b.people && a.era == b.era && a.state == b.state);
            if (a.era != CivilizationEra::None) CHECK(a.people == choosePeople(p));
            else CHECK(a.people == People::Human);
            aliens += alienPeople(a.people);
        }
        CHECK(aliens > 50);
        const CivilizationProfile hub = classifyPlanet(world(99), true);
        CHECK(hub.people == People::Human);
        // An alien night glows in its own colours.
        const CivilizationProfile glow = civilizationProfile(world(5), CivilizationEra::Medieval, SettlementState::Outpost, People::Vessik);
        CHECK(glow.people == People::Vessik && std::fabs(glow.skyGlowRgb[2] - peopleLook(People::Vessik).glow[2]) < 1e-6f);
    }

    // Every people builds settlements of every kind in every era: buildings with parts, folk, a landmark,
    // the same every time, every part inside its building's lot and under its height.
    for (int pi = 1; pi < kPeopleCount; ++pi) {
        const People people = People(pi);
        for (CivilizationEra era : {CivilizationEra::Prehistoric, CivilizationEra::Medieval, CivilizationEra::SciFi})
            for (SettlementKind kind : {SettlementKind::Hamlet, SettlementKind::Village, SettlementKind::Town, SettlementKind::City}) {
                const Planet p = world(0xA11E0ull + uint64_t(pi) * 17 + uint64_t(kind));
                const CivilizationProfile civ = civilizationProfile(p, era, SettlementState::Outpost, people);
                const SiteShape shape{kind, float(settlementRadiusM(kind, era)), mix64(uint64_t(pi) * 1000 + uint64_t(kind) * 10 + uint64_t(era)), true, {}};
                const Site site = generateSite(p, &civ, &shape);
                const Site again = generateSite(p, &civ, &shape);
                CHECK(site.people == people);
                CHECK(!site.buildings.empty());
                CHECK(site.buildings.size() == again.buildings.size());
                CHECK(!site.walkers.empty());
                int landmarks = 0;
                for (const Building& b : site.buildings) landmarks += b.style == kAlienLandmark;
                CHECK(landmarks == 1);
                const std::vector<ArchPart> parts = cityParts(site);
                CHECK(parts.size() == cityParts(again).size());
                CHECK(parts.size() >= site.buildings.size() * 3);
                bool inside = true;
                for (const ArchPart& part : parts) {
                    if (part.building < 0) continue;
                    const Building& b = site.buildings[size_t(part.building)];
                    // Its centre within the lot, and the whole of it when it is not turned.
                    double u, v;
                    b.local(part.x, part.z, u, v);
                    const bool turned = part.round || std::fabs(std::remainder(double(part.yaw - b.yaw), kPi * 0.5)) > 1e-3;
                    if (std::fabs(u) > b.halfW + 0.01 || std::fabs(v) > b.halfD + 0.01) inside = false;
                    if (!turned && (std::fabs(u) + part.halfW > b.halfW + 0.8 && std::fabs(u) + part.halfD > b.halfW + 0.8)) inside = false;
                    if (part.top > b.height + 0.05f) inside = false;
                }
                CHECK(inside);
                // The collisions know each of its buildings as a block up to its height.
                const SiteCollision solid(site, false);
                const Building& first = site.buildings.front();
                CHECK(std::fabs(solid.highestWithin(first.x, first.z, 0.5) - first.height) < 0.01);
                // Its ships: parked ones clear of every building over their whole hull.
                const std::vector<AlienShipPlan> ships = planAlienShips(site);
                CHECK(!ships.empty());
                CHECK(hullsClear(site, ships));
                // Its lights: some, none in a building.
                const std::vector<AlienLight> lights = alienLights(site);
                CHECK(!lights.empty());
                for (const AlienLight& l : lights)
                    for (const Building& b : site.buildings) CHECK(!b.contains(l.x, l.z, 0.5));
            }
        // In ruins: no folk, no ships, buildings still.
        const Planet p = world(77);
        const CivilizationProfile ruins = civilizationProfile(p, CivilizationEra::Medieval, SettlementState::Ruins, people);
        const SiteShape shape{SettlementKind::Town, float(settlementRadiusM(SettlementKind::Town, CivilizationEra::Medieval)), 4242, true, {}};
        const Site site = generateSite(p, &ruins, &shape);
        CHECK(!site.buildings.empty() && site.walkers.empty() && planAlienShips(site).empty());
    }
    // A human site keeps its own buildings and has no alien ships.
    {
        const Planet p = world(12);
        const CivilizationProfile civ = civilizationProfile(p, CivilizationEra::Medieval, SettlementState::Outpost);
        const Site site = generateSite(p, &civ);
        CHECK(site.people == People::Human && planAlienShips(site).empty());
    }

    // Bodies and ships: valid triangles, parts within range, unit normals, the coarse mesh lighter.
    for (int pi = 1; pi < kPeopleCount; ++pi) {
        const People people = People(pi);
        const AlienBody fine = buildAlienBody(people, 0), coarse = buildAlienBody(people, 1);
        CHECK(!fine.vertices.empty() && fine.vertices.size() % 3 == 0);
        CHECK(coarse.vertices.size() < fine.vertices.size());
        bool ok = true;
        float top = 0, bottom = 1e9f;
        for (const AlienVertex& v : fine.vertices) {
            ok = ok && v.part >= 0 && v.part < kAlienParts && v.mat >= 0 && v.mat <= 4;
            ok = ok && std::fabs(std::sqrt(v.nx * v.nx + v.ny * v.ny + v.nz * v.nz) - 1.0f) < 1e-3f;
            top = std::max(top, v.py);
            bottom = std::min(bottom, v.py);
        }
        CHECK(ok);
        CHECK(top > 1.6f && top < 3.2f && bottom > -0.1f);
        for (int design = 0; design < kAlienShipDesigns; ++design) {
            const AlienShip ship = buildAlienShip(people, design, 0);
            CHECK(!ship.vertices.empty() && ship.vertices.size() % 3 == 0);
            CHECK(buildAlienShip(people, design, 1).vertices.size() < ship.vertices.size());
            float zMin = 1e9f, zMax = -1e9f, yMin = 1e9f;
            for (const AlienVertex& v : ship.vertices) {
                zMin = std::min(zMin, v.pz);
                zMax = std::max(zMax, v.pz);
                yMin = std::min(yMin, v.py);
            }
            CHECK(yMin > -0.2f);                         // it stands on the ground, not in it
            CHECK(zMax - zMin < alienShipLength(people, design) * 1.15f && zMax - zMin > alienShipLength(people, design) * 0.7f);
        }
    }
    // A flying ship stays on its circle, at its height.
    {
        AlienShipPlan plan;
        plan.parked = false;
        plan.radius = 100;
        plan.height = 80;
        plan.speed = 15;
        for (double t : {0.0, 7.0, 31.0}) {
            float at[5];
            alienShipAt(plan, People::Oomri, t, at);
            CHECK(std::fabs(std::hypot(at[0], at[2]) - 100.0) < 0.01);
            CHECK(std::fabs(at[1] - 80.0f) < 4.01f);
            CHECK(std::fabs(at[4]) > 0.1f);
        }
    }

    // The gate city of each people: its parked ships keep off the plaza, its avenue and the gate; its
    // plaza has the people's own lights and none of the human lamp posts.
    for (int pi = 0; pi < kPeopleCount; ++pi) {
        const People people = People(pi);
        const Planet p = world(0x6A7Eull + uint64_t(pi));
        const CivilizationProfile civ = civilizationProfile(p, CivilizationEra::Medieval, SettlementState::Metropolis, people);
        const Site site = generateSite(p, &civ);
        CHECK(site.gate && hasFormalPlaza(site));
        int lampHeads = 0;
        for (const ArchPart& part : cityParts(site)) lampHeads += part.building < 0 && part.kind == PartKind::Lamp;
        if (people == People::Human) {
            CHECK(lampHeads > 0 && alienLights(site).empty());
            continue;
        }
        CHECK(lampHeads == 0);
        const std::vector<AlienLight> lights = alienLights(site);
        CHECK(lights.size() > 40);
        const std::vector<AlienShipPlan> ships = planAlienShips(site);
        CHECK(hullsClear(site, ships));
        for (const AlienShipPlan& s : ships)
            if (s.parked) CHECK(!(std::fabs(s.x) < 40.0f && s.z < 0.0f && s.z > -420.0f) && std::hypot(s.x, s.z) > kPlazaRadiusM);

        // The folk: those who stand are spread out of each other and of what stands there.
        AlienFolk folk;
        folk.setSite(site, ships);
        CHECK(folk.bodyRadius() > 0.3 && folk.bodyRadius() < 1.5);
        int standing = 0, stuck = 0;
        for (const Walker& w : folk.walkers()) {
            if (w.kind == WalkerKind::Walks) continue;
            ++standing;
            stuck += folk.clearance(w.ax, w.az, w.facing) < -0.3;
        }
        CHECK(standing > 20 && stuck * 20 <= standing);
        // Walking a minute, seen from above the plaza: far fewer of them overlap than on their bare
        // loops, and hardly any stands in a wall.
        FolkSurroundings sky;
        sky.cameraM = dvec3(0, 120, -40);
        int bare = 0, kept = 0;
        for (int frame = 0; frame <= 1800; ++frame) {
            const double t = 100.0 + frame / 30.0;
            folk.update(t, sky);
            if (frame % 30 != 0 || frame < 300) continue;
            // The same folk on their bare loops, at the time of their own clocks.
            std::vector<FolkPose> loops = folk.poses();
            for (size_t i = 0; i < loops.size(); ++i) {
                const WalkerState w = walkerState(folk.walkers()[i], t);
                loops[i].x = w.x, loops[i].z = w.z, loops[i].heading = w.heading;
            }
            bare += overlaps(folk, loops, 0.25);
            kept += overlaps(folk, folk.poses(), 0.25);
        }
        int inside = 0, near = 0;
        for (const FolkPose& f : folk.poses()) {
            if (std::hypot(f.x - sky.cameraM.x, f.z - sky.cameraM.z) > AlienFolk::kSimulatedWithinM) continue;
            ++near;
            inside += folk.clearance(f.x, f.z, f.heading, f.size) < -0.4;
        }
        std::printf("peoples: %s folk overlapping %d -> %d, %d of %d in a wall\n", peopleName(people), bare, kept, inside, near);
        CHECK(kept * 4 <= bare + 4);
        CHECK(near > 50 && inside * 25 <= near);

        // A pilot who walks up to them: some stop and greet him, the shy step back, and they call.
        std::vector<FolkCue> cues;
        folk.takeCues(cues);
        cues.clear();
        int greeted = 0, shy = 0, backed = 0;
        double t = 200.0;
        for (size_t i = 0; i < folk.walkers().size() && i < 400; ++i) {
            const Walker& w = folk.walkers()[i];
            if (w.kind == WalkerKind::Walks) continue;
            const FolkPose before = folk.poses()[i];
            FolkSurroundings foot;
            foot.onFoot = true;
            foot.cameraM = dvec3(before.x + 3.0 * std::sin(double(before.heading)), 1.7, before.z + 3.0 * std::cos(double(before.heading)));
            bool sawGreet = false, sawShy = false;
            for (int frame = 0; frame < 90; ++frame) {
                folk.update(t, foot);
                t += 1.0 / 30.0;
                sawGreet = sawGreet || folk.poses()[i].mood == FolkMood::Greet;
                sawShy = sawShy || folk.poses()[i].mood == FolkMood::Shy;
            }
            const FolkPose after = folk.poses()[i];
            greeted += sawGreet;
            shy += sawShy;
            if (sawShy && std::hypot(after.x - foot.cameraM.x, after.z - foot.cameraM.z) > std::hypot(before.x - foot.cameraM.x, before.z - foot.cameraM.z) + 0.8) ++backed;
            // He walks away again.
            FolkSurroundings gone;
            gone.cameraM = dvec3(0, 120, -40);
            for (int frame = 0; frame < 30; ++frame, t += 1.0 / 30.0) folk.update(t, gone);
        }
        folk.takeCues(cues);
        std::printf("peoples: %s greeted %d, shy %d (stepped back %d), %zu calls\n", peopleName(people), greeted, shy, backed, cues.size());
        CHECK(greeted > 0 && shy > 0 && backed * 2 >= shy && !cues.empty());

        // A ship that comes down among them: those near run, and are further from it a few seconds on.
        size_t who = 0;
        while (who < folk.poses().size() && std::hypot(folk.poses()[who].x, folk.poses()[who].z) < 30.0) ++who;
        CHECK(who < folk.poses().size());
        const FolkPose start = folk.poses()[who];
        FolkSurroundings landing;
        landing.cameraM = dvec3(start.x + 10.0, 30.0, start.z);
        landing.shipHere = true;
        int fled = 0;
        for (int frame = 0; frame < 120; ++frame, t += 1.0 / 30.0) {
            landing.shipM = dvec3(start.x + 12.0, 30.0 - frame * 0.2, start.z);
            folk.update(t, landing);
            fled += folk.poses()[who].mood == FolkMood::Flee;
        }
        CHECK(fled > 60);
        CHECK(std::hypot(folk.poses()[who].x - start.x - 12.0, folk.poses()[who].z - start.z) > 22.0);
    }

    if (failures) std::printf("%d failure(s)\n", failures);
    else std::printf("peoples: all passed\n");
    return failures ? 1 : 0;
}
