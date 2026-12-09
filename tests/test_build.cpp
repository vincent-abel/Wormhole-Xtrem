// Tests for modular parcel frames, prefab catalogue, validation, placement raycast/snapping, and OBB collisions.
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "build/parcel.h"
#include "build/placement.h"
#include "build/prefabs.h"
#include "galaxy/galaxy.h"
#include "galaxy/system.h"
#include "planet/site.h"
#include "planet/terrain.h"

using namespace wx;
using namespace wx::build;

static int failures = 0;
#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);          \
            ++failures;                                                          \
        }                                                                        \
    } while (0)

namespace {

void testParcelFrameOrthonormality() {
    Planet p;
    p.type = PlanetType::Terran;
    p.seed = 42;
    p.radiusKm = 6371.0;
    p.tempK = 288.0;
    Terrain t(p);

    const dvec3 dirs[] = {
        {0, 1, 0},
        {0, -1, 0},
        {1, 0, 0},
        normalize({0.4, -0.7, 0.5}),
    };
    for (const dvec3& d : dirs) {
        const ParcelFrame f = makeParcelFrame(t, d, 1.25);
        CHECK(std::fabs(length(f.east) - 1.0) < 1e-12);
        CHECK(std::fabs(length(f.up) - 1.0) < 1e-12);
        CHECK(std::fabs(length(f.north) - 1.0) < 1e-12);
        CHECK(std::fabs(dot(f.east, f.up)) < 1e-12);
        CHECK(std::fabs(dot(f.east, f.north)) < 1e-12);
        CHECK(std::fabs(dot(f.up, f.north)) < 1e-12);
        CHECK(length(cross(f.up, f.east) - f.north) < 1e-12);

        const dvec3 m{18.5, 4.25, -43.75};
        const dvec3 worldKm = parcelToWorldKm(f, m);
        const dvec3 back = worldKmToParcel(f, worldKm);
        CHECK(length(back - m) < 1e-6);
    }
}

void testPrefabsAndValidation() {
    const auto& all = allPrefabs();
    CHECK(all.size() == kPrefabCount);
    for (uint16_t i = 0; i < kPrefabCount; ++i) {
        const PrefabDesc* d = getPrefab(i);
        CHECK(d != nullptr && d->id == i && !d->boxes.empty());
        CHECK(d->defaultMaterial < kBuiltMaterialCount);
        for (const LocalBox& lb : d->boxes) CHECK(lb.material < kBuiltMaterialCount);
    }
    CHECK(getPrefab(kPrefabCount) == nullptr);

    Planet gatePlanet;
    gatePlanet.type = PlanetType::Terran;
    gatePlanet.seed = 77;
    gatePlanet.radiusKm = 6400.0;
    gatePlanet.tempK = 285.0;
    gatePlanet.atmosphere = true;
    gatePlanet.gate = true;
    gatePlanet.city = true;
    Terrain tGate(gatePlanet);
    CHECK(tGate.hasSite());

    Planet gasPlanet = gatePlanet;
    gasPlanet.type = PlanetType::GasGiant;
    gasPlanet.gate = false;
    gasPlanet.city = false;
    Terrain tGas(gasPlanet);

    std::string reason;
    ParcelRecord cand;
    cand.id = 1;
    cand.ownerId = 10;
    cand.title = "Base One";
    cand.anchorDir = tGate.siteDir();
    cand.radiusM = 128.0f;
    CHECK(validateParcelClaim(tGas, cand, {}, reason) == ActionError::InvalidArgument);
    CHECK(validateParcelClaim(tGate, cand, {}, reason) == ActionError::ProtectedZone);

    const dvec3 ref = std::fabs(tGate.siteDir().y) < 0.9 ? dvec3{0, 1, 0} : dvec3{0, 0, 1};
    const dvec3 safeDir = normalize(cross(ref, tGate.siteDir()));
    cand.anchorDir = safeDir;
    CHECK(validateParcelClaim(tGate, cand, {}, reason) == ActionError::Ok);

    ParcelRecord overlap = cand;
    overlap.id = 2;
    overlap.ownerId = 20;
    overlap.anchorDir = normalize(safeDir + tGate.siteDir() * (60.0 / (tGate.radiusKm() * 1000.0)));
    CHECK(validateParcelClaim(tGate, overlap, {cand}, reason) == ActionError::Overlap);

    // Structure placement validation + quota + community flag.
    StructureRecord s;
    s.parcelId = cand.id;
    s.prefabId = 8;
    s.material = kMatAsphalt;
    s.x = 12.0f;
    s.z = -12.0f;
    s.scale = 1.0f;

    CHECK(validateStructurePlacement(cand, {}, s, 20, reason) == ActionError::PermissionDenied);
    cand.flags |= kParcelCommunityBuild;
    CHECK(validateStructurePlacement(cand, {}, s, 20, reason) == ActionError::Ok);
    cand.flags &= ~uint32_t(kParcelCommunityBuild);

    s.x = 200.0f;
    CHECK(validateStructurePlacement(cand, {}, s, 10, reason) == ActionError::OutOfBounds);
    s.x = 12.0f;

    std::vector<StructureRecord> full(kMaxStructuresPerParcel, s);
    CHECK(validateStructurePlacement(cand, full, s, 10, reason) == ActionError::QuotaExceeded);
}

void testCollisionsAndCruiserLanding() {
    std::vector<StructureRecord> structs;

    // 0: Foundation at origin (8x8x0.5 m)
    StructureRecord found;
    found.id = 1;
    found.prefabId = 0;
    found.x = 0.0f;
    found.z = 0.0f;
    found.y = 0.0f;
    structs.push_back(found);

    // 1: Ramp ascending +Z from z=4..12 up to y=4.0
    StructureRecord ramp;
    ramp.id = 2;
    ramp.prefabId = 5;
    ramp.x = 0.0f;
    ramp.z = 8.0f;
    ramp.y = 0.0f;
    structs.push_back(ramp);

    // 2: WallSolid rotated 45 deg at (30, 0, 0)
    StructureRecord wall;
    wall.id = 3;
    wall.prefabId = 1;
    wall.x = 30.0f;
    wall.z = 0.0f;
    wall.y = 0.0f;
    wall.yaw = float(kPi * 0.25);
    structs.push_back(wall);

    // 3: LandingPad (32x32x1 m) at (-40, 0, 0)
    StructureRecord pad;
    pad.id = 4;
    pad.prefabId = 8;
    pad.x = -40.0f;
    pad.z = 0.0f;
    pad.y = 0.0f;
    structs.push_back(pad);

    ParcelCollision col(structs);
    CHECK(col.boxCount() > 10);

    // Walker stands on FoundationSlab (top 0.5 m) and climbs the Ramp step by step up to 4.0 m.
    CHECK(std::fabs(col.floorUnder(0.0, 0.0, 0.0) - 0.5) < 1e-6);
    double feetY = 0.0;
    for (double z = 4.2; z <= 11.8; z += 0.5) {
        const double nextFloor = col.floorUnder(0.0, z, feetY);
        CHECK(nextFloor >= feetY - 1e-6 && nextFloor <= feetY + ParcelCollision::kStepM);
        feetY = nextFloor;
    }
    CHECK(std::fabs(feetY - 4.0) < 1e-6);

    // Walker is pushed out of rotated 45-degree wall.
    const dvec3 pushed = col.pushWalkerOut({30.0, 0.2, 0.0}, 0.45);
    CHECK(std::hypot(pushed.x - 30.0, pushed.z) >= 0.45 + 0.25 - 1e-4);

    // Patrol cruiser descending onto LandingPad settles cleanly on top of the 1.0 m deck.
    const std::vector<BodyBall> cruiserBalls = {
        {{0, 1.5, 0}, 1.5},
        {{-6, 1.5, 10}, 1.5},
        {{6, 1.5, -10}, 1.5},
    };
    bool hit = false;
    dvec3 hitN;
    const dvec3 landed = col.moveBody({-40.0, 4.0, 0.0}, {-40.0, -2.0, 0.0}, cruiserBalls, &hit, &hitN);
    CHECK(hit && landed.y >= 1.0 - 1e-4 && hitN.y > 0.9);
    CHECK(col.highestWithin(-40.0, 0.0, 10.0) >= 1.0);

    // Camera line blocked by rotated wall.
    CHECK(col.freeFraction({30.0, 2.0, -5.0}, {30.0, 2.0, 5.0}, 0.25) < 0.7);
    CHECK(col.freeFraction({0.0, 10.0, 0.0}, {10.0, 10.0, 0.0}, 0.25) == 1.0);
}

void testPlacementRaycastAndSnap() {
    ParcelRecord parcel;
    parcel.id = 1;
    parcel.ownerId = 42;
    parcel.radiusM = 128.0f;

    StructureRecord foundation;
    foundation.id = 1;
    foundation.parcelId = 1;
    foundation.prefabId = 0;
    foundation.x = 0.0f;
    foundation.z = 0.0f;
    foundation.y = 0.0f;
    const std::vector<StructureRecord> existing = {foundation};
    ParcelCollision col(existing);

    // Looking down from above foundation stacks cleanly at y = 0.5 m and snaps x/z to 0.5 m grid.
    const PlacementPreview onTop = computePlacement(
        parcel, existing, col, {0.21, 5.0, -0.18}, {0.0, -1.0, 0.0}, 3, 0.28f, kMatHullPlate, 0xFFFFFFFFu, 42);
    CHECK(onTop.valid && onTop.error == ActionError::Ok);
    CHECK(std::fabs(onTop.candidate.x - 0.0f) < 1e-5 && std::fabs(onTop.candidate.z - 0.0f) < 1e-5);
    CHECK(std::fabs(onTop.candidate.y - 0.5f) < 1e-5);

    // Aiming at open ground far outside radiusM flags OutOfBounds.
    const PlacementPreview farAway = computePlacement(
        parcel, existing, col, {150.0, 10.0, 0.0}, {0.0, -1.0, 0.0}, 6, 0.0f, kMatConcrete, 0xFFFFFFFFu, 42);
    CHECK(!farAway.valid && farAway.error == ActionError::OutOfBounds);
}

}  // namespace

int main() {
    testParcelFrameOrthonormality();
    testPrefabsAndValidation();
    testCollisionsAndCruiserLanding();
    testPlacementRaycastAndSnap();
    if (failures) {
        std::printf("%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("all build tests passed\n");
    return 0;
}
