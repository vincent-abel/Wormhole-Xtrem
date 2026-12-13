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
#include "planet/terrain.h"
#include "planet/wild_cover.h"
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

// How near the rocks, trees and shrubs of the open ground come to the hulls of the ships parked at a
// settlement (metres from the hull's side to the thing's bulk; negative: in it), or 1e9 for none.
double wildClearance(const Terrain& land, uint64_t seed, const dvec3& centre, People people, const std::vector<AlienShipPlan>& ships, int* seen = nullptr) {
    dvec3 east, north;
    settlementAxes(centre, east, north);
    const double radiusM = land.radiusKm() * 1000.0;
    double least = 1e9;
    for (const AlienShipPlan& s : ships) {
        if (!s.parked) continue;
        const double hw = alienShipHalfWidth(people, s.design), hl = alienShipLength(people, s.design) * 0.5;
        const double dx = std::sin(double(s.heading)), dz = std::cos(double(s.heading));
        const dvec3 at = normalize(centre + (east * double(s.x) + north * double(s.z)) / radiusM);
        for (int tier = 0; tier < kWildTiers; ++tier) {
            const WildTier& t = wildTier(tier);
            int face;
            double a, b;
            wildFaceAngles(at, face, a, b);
            const double cell = t.cellM / radiusM;
            const int64_t ci = int64_t(std::floor(a / cell)), cj = int64_t(std::floor(b / cell)), n = int64_t(std::ceil((hl + 8.0) / t.cellM)) + 1;
            for (int64_t i = ci - n; i <= ci + n; ++i)
                for (int64_t j = cj - n; j <= cj + n; ++j) {
                    WildThing w;
                    if (!wildThingAt(land, seed, tier, face, i, j, w)) continue;
                    if (w.kind == WildKind::Cover) continue;
                    if (seen) ++*seen;
                    const dvec3 off = (normalize(w.posKm) - centre) * radiusM;
                    const double x = dot(off, east) - s.x, z = dot(off, north) - s.z;
                    const double along = std::clamp(x * dx + z * dz, -(hl - hw), hl - hw);
                    const double bulk = w.kind == WildKind::Tree ? std::max(1.2, 0.25 * double(w.sizeM)) : 0.4 * double(w.sizeM);
                    least = std::min(least, std::hypot(x - along * dx, z - along * dz) - hw - bulk);
                }
        }
    }
    return least;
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
        {
            // Even in the gate city, where its lights are thickest, the grid lists those that light a point.
            const AlienLightGrid grid = alienLightGrid(people, lights);
            int full = 0, cells = 0;
            for (const AlienLight& l : lights) {
                const uint16_t* here = grid.at(l.x, l.z);
                ++cells;
                full += here[AlienLightGrid::kPerCell - 1] != AlienLightGrid::kNone;
                bool own = false;
                for (int n = 0; n < AlienLightGrid::kPerCell && here[n] != AlienLightGrid::kNone; ++n) own = own || &lights[here[n]] == &l;
                CHECK(own);
            }
            std::printf("peoples: %s gate city, %zu lights, %d of %d cells under a light full\n", peopleName(people), lights.size(), full, cells);
        }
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
        // Each call is placed where its caller stands, as the camera sees it.
        for (const FolkCue& c : cues) CHECK(std::fabs(std::sqrt(c.right * c.right + c.up * c.up + c.ahead * c.ahead) - c.distance) < 2.5f);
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

    // A Taluun town is varied from the air: houses of several plans and heights, roofs of several
    // finishes carrying several uses, not one square repeated.
    {
        const Planet p = world(0x7A1Bull);
        const CivilizationProfile civ = civilizationProfile(p, CivilizationEra::Medieval, SettlementState::Outpost, People::Taluun);
        const SiteShape shape{SettlementKind::Town, float(settlementRadiusM(SettlementKind::Town, CivilizationEra::Medieval)), 0x51DEull, true, {}};
        const Site site = generateSite(p, &civ, &shape);
        const std::vector<ArchPart> parts = cityParts(site);
        double sum = 0, sum2 = 0;
        for (const Building& b : site.buildings) sum += b.height, sum2 += double(b.height) * b.height;
        const double mean = sum / double(site.buildings.size()), spread = std::sqrt(std::max(sum2 / double(site.buildings.size()) - mean * mean, 0.0));
        // Per house: how many blocks of walls stand on the ground, its domes, a wind tower's slats.
        std::vector<int> blocks(site.buildings.size(), 0), domes(site.buildings.size(), 0);
        int vats = 0, spices = 0, finishes[6] = {};
        for (const ArchPart& part : parts) {
            if (part.building < 0) continue;
            if (part.kind == PartKind::Facade && part.loft.kind == LoftKind::Body && part.bottom < -1.0f) ++blocks[size_t(part.building)];
            if (part.shape == ArchShape::Dome && part.kind == PartKind::Stone) ++domes[size_t(part.building)];
            if (part.kind == PartKind::Roof && part.style == 2.0f) ++vats;
            if (part.kind == PartKind::Roof && part.style == 3.0f) ++spices;
            if (part.kind == PartKind::Facade && part.loft.kind == LoftKind::Body)
                ++finishes[(int(std::fmod(part.seed * 5.31f, 1.0f) * 6.0f) + int(part.style + 0.5f)) % 6];
        }
        int several = 0, domed = 0, used = 0;
        for (size_t i = 0; i < blocks.size(); ++i) several += blocks[i] >= 2, domed += domes[i] > 0;
        for (int f : finishes) used += f > 0;
        std::printf("peoples: Taluun town of %zu houses, heights %.1f +- %.1f m, %d of several blocks, %d domed, %d vats, %d spice mats, %d finishes\n",
                    site.buildings.size(), mean, spread, several, domed, vats, spices, used);
        CHECK(spread > 0.25 * mean);
        CHECK(several * 5 > int(site.buildings.size()) && domed * 20 > int(site.buildings.size()));
        CHECK(vats > 0 && spices > 0 && used == 6);
        // Not a grid of rectangles: many houses stand on a round or rounded plan, or askew on their lots.
        std::vector<int> round(site.buildings.size(), 0), askew(site.buildings.size(), 0);
        for (const ArchPart& part : parts) {
            if (part.building < 0 || part.kind != PartKind::Facade || part.loft.kind != LoftKind::Body || part.bottom > -1.0f) continue;
            const Building& b = site.buildings[size_t(part.building)];
            round[size_t(part.building)] += part.loft.exponent < 4.0f;
            askew[size_t(part.building)] += std::fabs(std::remainder(double(part.yaw - b.yaw), kPi * 0.5)) > 0.1;
        }
        int rounded = 0, turned = 0;
        for (size_t i = 0; i < round.size(); ++i) rounded += round[i] > 0, turned += askew[i] > 0;
        std::printf("peoples: Taluun town, %d houses round or rounded, %d askew\n", rounded, turned);
        CHECK(rounded * 4 > int(site.buildings.size()) && turned * 12 > int(site.buildings.size()));
    }
    // The Vessik raise their crystals on plinths of several plans, the Oomri grow their yard walls in curves.
    for (People people : {People::Vessik, People::Oomri}) {
        const Planet p = world(0x7A1Cull);
        const CivilizationProfile civ = civilizationProfile(p, CivilizationEra::Medieval, SettlementState::Outpost, people);
        const SiteShape shape{SettlementKind::Town, float(settlementRadiusM(SettlementKind::Town, CivilizationEra::Medieval)), 0x51DFull, true, {}};
        const Site site = generateSite(p, &civ, &shape);
        std::vector<int> plain(site.buildings.size(), 0), other(site.buildings.size(), 0);
        int curved = 0, straight = 0;
        for (const ArchPart& part : cityParts(site)) {
            if (part.building < 0 || part.kind != PartKind::Stone || part.shape != ArchShape::BevelBox) continue;
            const Building& b = site.buildings[size_t(part.building)];
            const bool turnedPart = std::fabs(std::remainder(double(part.yaw - b.yaw), kPi * 0.5)) > 0.05;
            if (people == People::Vessik && part.bottom < -1.0f) {
                const bool whole = !turnedPart && part.halfW > b.halfW * 0.9f && part.halfD > b.halfD * 0.9f;
                (whole ? plain : other)[size_t(part.building)]++;
            }
            if (people == People::Oomri && part.top < 1.4f && part.halfD < 0.35f) (turnedPart ? curved : straight)++;
        }
        int shaped = 0;
        for (size_t i = 0; i < other.size(); ++i) shaped += other[i] > 0;
        std::printf("peoples: %s town of %zu houses, %d plinths not the whole lot, %d curved and %d straight wall pieces\n", peopleName(people), site.buildings.size(), shaped,
                    curved, straight);
        if (people == People::Vessik) CHECK(shaped * 3 > int(site.buildings.size()));
        else CHECK(curved > 50 && curved > 4 * straight);
    }

    // The map of the pools of a site's lights: bright where they stand, in their colours, dark between
    // them, and as much light in all as the pools give.
    for (int pi = 1; pi < kPeopleCount; ++pi) {
        const People people = People(pi);
        const Planet p = world(0x11A9ull + uint64_t(pi));
        const CivilizationProfile civ = civilizationProfile(p, CivilizationEra::Medieval, SettlementState::Outpost, people);
        const SiteShape shape{SettlementKind::Town, float(settlementRadiusM(SettlementKind::Town, CivilizationEra::Medieval)), 0x9A7ull + uint64_t(pi), true, {}};
        const Site site = generateSite(p, &civ, &shape);
        const std::vector<AlienLight> lights = alienLights(site);
        const AlienLightMap map = alienLightMap(people, lights);
        CHECK(map.size > 0 && map.rgb.size() == size_t(map.size) * map.size * 3);
        double given = 0, held = 0;
        for (const AlienLight& l : lights) {
            const AlienPool pool = alienPool(people, l);
            given += double(pool.peak) * kPi * pool.spread2 * (l.rgb[0] + l.rgb[1] + l.rgb[2]);
        }
        const double texel = 2.0 * map.halfM / map.size;
        for (float v : map.rgb) held += double(v) * texel * texel;
        CHECK(std::fabs(held - given) < 0.03 * given);
        // At a light alone, its own colour; far from all, nothing.
        int lit = 0, alone = 0;
        for (const AlienLight& l : lights) {
            bool lone = true;
            for (const AlienLight& o : lights) lone = lone && (&o == &l || std::hypot(o.x - l.x, o.z - l.z) > 12.0f);
            if (!lone) continue;
            ++alone;
            float at[3];
            map.at(l.x, l.z, at);
            const float peak = alienPool(people, l).peak;
            lit += at[0] > 0.4f * peak * l.rgb[0] && std::fabs(at[0] / std::max(at[1], 1e-6f) - l.rgb[0] / l.rgb[1]) < 0.05f * l.rgb[0] / l.rgb[1];
        }
        float empty[3];
        map.at(map.halfM * 0.999, map.halfM * 0.999, empty);
        CHECK(alone > 5 && lit == alone && empty[0] + empty[1] + empty[2] < 1e-3f);
        // The coarse pattern the map keeps of each pool: none at the light itself, about as much light
        // as the plain pool round it, and some pattern there.
        {
            const AlienLight& l = lights.front();
            const float texel = 2.0f * map.halfM / float(map.size);
            double mean = 0, low = 1e9, high = 0;
            for (int i = 0; i < 64; ++i) {
                const double a = 2.0 * kPi * i / 64.0;
                const double f = alienPoolPattern(people, l, float(4.0 * std::cos(a)), float(4.0 * std::sin(a)), texel);
                mean += f / 64.0;
                low = std::min(low, f);
                high = std::max(high, f);
            }
            CHECK(std::fabs(alienPoolPattern(people, l, 0.0f, 0.0f, texel) - 1.0f) < 1e-6f);
            CHECK(mean > 0.8 && mean < 1.45 && high - low > 0.1 && low > 0.3);
        }
        // The grid the ground finds its nearest pools by: round any point, the lights it lists give
        // nearly all the light that all of them give there.
        const AlienLightGrid grid = alienLightGrid(people, lights);
        CHECK(grid.cells > 0 && grid.index.size() == size_t(grid.cells) * grid.cells * AlienLightGrid::kPerCell);
        Rng pick(91);
        double all = 0, listed = 0;
        int full = 0;
        for (int k = 0; k < 4000; ++k) {
            const AlienLight& l = lights[size_t(pick.rangeInt(0, int(lights.size()) - 1))];
            const double x = l.x + pick.range(-12.0, 12.0), z = l.z + pick.range(-12.0, 12.0);
            auto light = [&](const AlienLight& o) {
                const AlienPool pool = alienPool(people, o);
                const double d2 = (o.x - x) * (o.x - x) + (o.z - z) * (o.z - z);
                return double(pool.peak) * std::exp(-d2 / pool.spread2) * (o.rgb[0] + o.rgb[1] + o.rgb[2]);
            };
            for (const AlienLight& o : lights) all += light(o);
            const uint16_t* here = grid.at(x, z);
            full += here[AlienLightGrid::kPerCell - 1] != AlienLightGrid::kNone;
            for (int n = 0; n < AlienLightGrid::kPerCell && here[n] != AlienLightGrid::kNone; ++n) listed += light(lights[here[n]]);
        }
        std::printf("peoples: %s light grid of %d cells a side, %.4f of the light listed, %d of 4000 cells full\n", peopleName(people), grid.cells, listed / all, full);
        CHECK(listed > 0.995 * all && listed <= all * (1.0 + 1e-9));
        // Seen from afar, a few points where the lights are, together as bright and as centred as they.
        for (size_t most : {size_t(28), size_t(110), lights.size()}) {
            const std::vector<AlienGlow> glows = alienGlows(lights, most);
            double share = 0, gx = 0, gz = 0, lx = 0, lz = 0, worst = 0;
            for (const AlienGlow& g : glows) {
                share += g.share, gx += g.x * g.share, gz += g.z * g.share;
                double nearest = 1e9;
                for (const AlienLight& l : lights) nearest = std::min(nearest, std::hypot(double(l.x - g.x), double(l.z - g.z)));
                worst = std::max(worst, nearest);
            }
            for (const AlienLight& l : lights) lx += l.x / double(lights.size()), lz += l.z / double(lights.size());
            CHECK(!glows.empty() && glows.size() <= most && std::fabs(share - 1.0) < 1e-4);
            CHECK(std::hypot(gx - lx, gz - lz) < 0.5 && worst < 60.0);
            if (most == lights.size()) CHECK(glows.size() == lights.size() && worst < 1e-3);
        }
    }
    // The Oomri pods light a small pool: half its light within about two metres for the tallest.
    {
        AlienLight tall{};
        tall.height = 4.4f;
        const AlienPool pod = alienPool(People::Oomri, tall);
        CHECK(std::sqrt(pod.spread2 * std::log(2.0)) < 2.0);
        CHECK(pod.spread2 < 0.5f * tall.height * tall.height + 1.0f);
    }

    // Ships parked at settlements on the real ground of a world keep off its trees, rocks and shrubs.
    for (int pi = 1; pi < kPeopleCount; ++pi) {
        const People people = People(pi);
        Planet p = world(0x7EE5ull + uint64_t(pi) * 101);
        p.radiusKm = 3000.0;
        const Terrain land(p);
        const CivilizationProfile civ = civilizationProfile(p, CivilizationEra::Medieval, SettlementState::Outpost, people);
        double least = 1e9;
        int towns = 0, things = 0, parked = 0, country = 0;
        for (const Settlement& s : land.settlements().list()) {
            if (towns >= 8) break;
            ++towns;
            SiteShape shape{s.kind, float(settlementRadiusM(s.kind, civ.era)), s.seed, false, {}};
            shape.exits.assign(s.exits, s.exits + s.exitCount);
            const Site site = generateSite(p, &civ, &shape);
            const std::vector<AlienShipPlan> ships = planAlienShips(site);
            for (const AlienShipPlan& sh : ships) parked += sh.parked;
            least = std::min(least, wildClearance(land, p.seed, s.dir, people, ships, &things));
            // The same ship out in the country does meet them: the check sees what stands there.
            AlienShipPlan out;
            out.parked = true;
            out.x = float(s.flatKm * 1000.0 + 400.0);
            std::vector<AlienShipPlan> lone{out};
            wildClearance(land, p.seed, s.dir, people, lone, &country);
        }
        if (land.hasSite()) {
            const Site gate = generateSite(p, &civ);
            least = std::min(least, wildClearance(land, p.seed, land.siteDir(), people, planAlienShips(gate), &things));
        }
        std::printf("peoples: %s %d places, %d parked ships, %d wild things near them (%d by one in the country), nearest %.1f m\n", peopleName(people), towns, parked, things, country, least);
        CHECK(towns > 0 && parked > 0 && country > 0);
        CHECK(least > 0.5);
    }

    if (failures) std::printf("%d failure(s)\n", failures);
    else std::printf("peoples: all passed\n");
    return failures ? 1 : 0;
}
