// Tests for modular parcel frames, prefab catalogue, validation, placement raycast/snapping, and OBB collisions.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "build/parcel.h"
#include "build/placement.h"
#include "build/prefabs.h"
#include "galaxy/galaxy.h"
#include "galaxy/system.h"
#include "game/progress.h"
#include "planet/site.h"
#include "planet/terrain.h"
#include "test_dirs.h"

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

// The catalogue of construction pieces is data (data/prefabs/build.wxprefab, embedded at build time).
// These fingerprints were taken from the catalogue as it was written in C++: the data must give the
// same pieces, every float to the bit, and the same placed boxes.
uint64_t fnvBytes(uint64_t h, const void* data, size_t n) {
    const auto* p = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < n; ++i) h = (h ^ p[i]) * 0x100000001b3ull;
    return h;
}
template <typename T>
uint64_t fnv(uint64_t h, const T& v) { return fnvBytes(h, &v, sizeof v); }
uint64_t fnvText(uint64_t h, const char* s) { return fnvBytes(h, s, std::strlen(s) + 1); }

uint64_t prefabFingerprint(const PrefabDesc& d) {
    uint64_t h = 0xcbf29ce484222325ull;
    h = fnv(h, d.id);
    h = fnvText(h, d.name);
    h = fnvText(h, d.category);
    h = fnv(h, d.halfW); h = fnv(h, d.halfD); h = fnv(h, d.height);
    h = fnv(h, d.defaultMaterial);
    h = fnv(h, uint8_t(d.emissive));
    for (const LocalBox& b : d.boxes) {
        for (float f : {b.x, b.z, b.bottom, b.top, b.halfW, b.halfD, b.yaw}) h = fnv(h, f);
        h = fnv(h, b.material); h = fnv(h, b.flags); h = fnv(h, uint8_t(b.shape));
        h = fnv(h, b.tintRgba); h = fnv(h, uint8_t(b.visualOnly));
    }
    return h;
}

// Placed boxes, their lengths to the nanometre (so a last bit of cos or sin from another libm does not
// matter), everything else exactly.
uint64_t placedFingerprint(const std::vector<WorldBox>& boxes) {
    uint64_t h = 0xcbf29ce484222325ull;
    for (const WorldBox& b : boxes) {
        for (double v : {b.cx, b.cz, b.bottom, b.top, b.halfW, b.halfD, b.cosYaw, b.sinYaw}) h = fnv(h, int64_t(std::llround(v * 1e9)));
        h = fnv(h, b.material); h = fnv(h, b.flags); h = fnv(h, uint8_t(b.shape));
        h = fnv(h, uint8_t(b.visualOnly)); h = fnv(h, b.colorRgba); h = fnv(h, b.structureId);
    }
    return h;
}

constexpr float kGoldenYaws[4] = {0.0f, 0.3f, 1.57079637f, 2.1f};
constexpr float kGoldenScales[3] = {0.25f, 1.0f, 4.0f};

StructureRecord goldenRecord(uint16_t id, int yaw, int scale) {
    StructureRecord s;
    s.id = 77;
    s.parcelId = 3;
    s.prefabId = id;
    s.x = 10.5f; s.y = 2.0f; s.z = -7.25f;
    s.yaw = kGoldenYaws[yaw];
    s.scale = kGoldenScales[scale];
    s.material = uint8_t((id * 5 + yaw + scale) % kBuiltMaterialCount);
    s.colorRgba = (id % 2) ? 0x80C0E0FFu : 0xFFFFFFFFu;
    return s;
}

constexpr uint64_t kGoldenPrefabs[kPrefabCount] = {
    0x9bcfe315fe74b67cull,
    0xaa0810284d1bcab8ull,
    0x8c391e2de27d8b70ull,
    0x28661b422a8f19f8ull,
    0x0e4c404304dfccd6ull,
    0x40138aba0e2a7bc2ull,
    0x9e78ec2f6bda4c70ull,
    0xdeaca2b184eb9fbcull,
    0x14f1e0cdbc096e70ull,
    0x3d8ceb2d76449299ull,
    0xbf91f2e0d97749fdull,
    0x6be31d7a2e24b640ull,
};
constexpr uint64_t kGoldenPlaced[kPrefabCount][4][3] = {
    {{0x6e96bdd8da98fab9ull, 0x33d1fbf947252bcdull, 0x8d243a8960bf4236ull}, {0x2d6d5e920f89779dull, 0x2b3b1213256fa571ull, 0xfdc24c910d435ef4ull}, {0xfb28349bee0a3288ull, 0x2e63102c980e331eull, 0xfe435bb8f710648full}, {0xc6df5697d972c1ffull, 0xd402455a18e83908ull, 0x0b827e968d2be9d0ull}},
    {{0x7c71b125fd7b012aull, 0x135413f92a0cda26ull, 0xadf957a4caeaf818ull}, {0xefabf0f9b156141eull, 0xe669d57f64a45b33ull, 0xf5cae7c37fc393b7ull}, {0xb9e534a21bfff82dull, 0xa5831eb0535722f8ull, 0xdd6fba2755ad1cb9ull}, {0xe14b0b2c0c99a8f5ull, 0x18470120cd6ba97bull, 0x1dbbf4025b59ecc1ull}},
    {{0x3deead9d9bb124fdull, 0xda6d5d13e4dc0666ull, 0xecb83f070e7cdb0full}, {0xabd28aece208b5c7ull, 0xd9ceb343fc8bf8ccull, 0x788802f37d4668cbull}, {0xf03c77dd914dc929ull, 0x41dd3e121f079b4dull, 0x01b1b9fc1e6c960full}, {0x3cee305a9a308793ull, 0x2b04262da3eb4d87ull, 0xd1f4a99c29d80c3dull}},
    {{0x96627857ea1ddd1cull, 0x138939fab76f165eull, 0x78be8c659c6fd972ull}, {0xf0b43512f4128542ull, 0x625fd5bce43a7e00ull, 0x2a47eee28b02cd24ull}, {0x8810c33bf7e56f1bull, 0x50d5b9903ca7f309ull, 0x3855b1545f3ed7f5ull}, {0x03a4196378c69a93ull, 0x047f0f9d2c40e9a5ull, 0x27d4b9809116e755ull}},
    {{0x6ef237980e34da2cull, 0x68810668d0c7f365ull, 0xaab3f9d671020589ull}, {0x80d2877fef1e802dull, 0xff987a6385d8e6baull, 0x715de5074b428508ull}, {0xec5314e2e3c13f32ull, 0xced0debd696a07cfull, 0x135300a8f3f2339full}, {0x916a874ba7373957ull, 0xbb78a9457923e504ull, 0x2e996e108476a81aull}},
    {{0xe33399ebf4ef418bull, 0xb70f3a043edef905ull, 0xbd94a24dc9033e12ull}, {0x396fb5a9f0e45d2cull, 0xf74018bf1e707b31ull, 0x72e385d61e400a0aull}, {0xab04e3a5171865f4ull, 0x6aba846b90f3d951ull, 0x7c9df4df6929be7aull}, {0xc414446660d3bcc5ull, 0xf14724defc8ee174ull, 0xcce24f2ab8700aefull}},
    {{0x3038e20ee7bdacb1ull, 0x0ba95c2849a2efbdull, 0xe08f72395cd6e0a3ull}, {0x030f84e40eaa9da9ull, 0xf7b6607dcbf3c79cull, 0x39ab238b132aec7full}, {0xad3db5d7bddf02c0ull, 0xf134668c29eae362ull, 0x329d1bdc6fd41c9bull}, {0x3eec40f9340108f0ull, 0xc7fa06a76fac51beull, 0xb5b7165f615d0c6full}},
    {{0x881facfd0c954418ull, 0xb3e8d566bfd1558aull, 0x7c5d0b846cb140bfull}, {0x1461399ad3daacccull, 0x0bdf2b08d73e57ccull, 0xf789beaac5fea201ull}, {0x342c5cd302db7732ull, 0x4ac18c5fdbdc5690ull, 0x70b2676e078e5a06ull}, {0x24c800c3ae5cfb42ull, 0x213f91ebc7832291ull, 0xa4e537c1dfe6ab50ull}},
    {{0xf74c52c386f2b832ull, 0x40850e8365fdb62dull, 0x8ebc77a1ab4970fcull}, {0xb9d51b3043d0dcf3ull, 0xf7fcf8f32238b052ull, 0x30b9eb12ecbcf82dull}, {0xb009d14be32ef8a0ull, 0x3870e1e256d87bebull, 0x9fbb9686135989d2ull}, {0x4e61bf2eb772df65ull, 0x98b180e44c4a3274ull, 0x80f9688a240769daull}},
    {{0x4f30f805ed0e0a65ull, 0x54e486a9a59b3687ull, 0xdba3647d6fbbde1eull}, {0x133e7e741dfa4f94ull, 0xab67ae2671719a30ull, 0xbd6f4ecb942572e3ull}, {0x86461c8cd39ce89bull, 0x3fa7685ab6b1fccdull, 0x91bc443d5089cb9cull}, {0x5add77235b8e18aaull, 0x7f955571cb7ed346ull, 0x814d3aa0edbe0221ull}},
    {{0x147b550f8ef8c53aull, 0x90c5abdbfdb2c0acull, 0xc5df73a543d9f10aull}, {0x5d30fbcae4952ea6ull, 0xc842a22837063864ull, 0x7c4b81c32f12edcfull}, {0xd8cad3f9860eb5e7ull, 0x054e88f9dce91e26ull, 0x78755d2b33ee7149ull}, {0xf7dcabf8f45698daull, 0x98c3b2ee638c6b08ull, 0x8fe06c695031ead6ull}},
    {{0x1abc81406cc08e66ull, 0xc6ed497c9401830aull, 0x71941b554747d2b2ull}, {0xe268bed9d11b8e96ull, 0x6d902b090c0e885eull, 0x14da91e986e4a506ull}, {0xdb32d25d87314c52ull, 0xfa5ce0055ddcb73aull, 0xa0f0bea3e73a084aull}, {0xe81f6dc46542869aull, 0x8fcf2c86733f54feull, 0x711db27b4e0042daull}},
};

void printGolden() {
    for (uint16_t id = 0; id < kPrefabCount; ++id) std::printf("    0x%016llxull,\n", (unsigned long long)prefabFingerprint(*getPrefab(id)));
    std::printf("----\n");
    for (uint16_t id = 0; id < kPrefabCount; ++id) {
        std::printf("    {");
        for (int y = 0; y < 4; ++y) {
            std::printf("{");
            for (int s = 0; s < 3; ++s)
                std::printf("0x%016llxull%s", (unsigned long long)placedFingerprint(structureBoxes(goldenRecord(id, y, s))), s < 2 ? ", " : "");
            std::printf("}%s", y < 3 ? ", " : "");
        }
        std::printf("},\n");
    }
}

void testGoldenCatalogue() {
    for (uint16_t id = 0; id < kPrefabCount; ++id) {
        CHECK(prefabFingerprint(*getPrefab(id)) == kGoldenPrefabs[id]);
        for (int y = 0; y < 4; ++y)
            for (int s = 0; s < 3; ++s) CHECK(placedFingerprint(structureBoxes(goldenRecord(id, y, s))) == kGoldenPlaced[id][y][s]);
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

    CHECK(std::strcmp(outpostStyleSlug(OutpostStyle::Orbital), "orbital") == 0);
    CHECK(std::strcmp(outpostStyleSlug(OutpostStyle::Frontier), "frontier") == 0);
    CHECK(std::strcmp(outpostStyleSlug(OutpostStyle::Monolith), "monolith") == 0);
    OutpostStyle parsed = OutpostStyle::Orbital;
    CHECK(parseOutpostStyle("orbital", parsed) && parsed == OutpostStyle::Orbital);
    CHECK(parseOutpostStyle("frontier", parsed) && parsed == OutpostStyle::Frontier);
    CHECK(parseOutpostStyle("monolith", parsed) && parsed == OutpostStyle::Monolith);
    CHECK(!parseOutpostStyle("invalid", parsed));
    CHECK(!parseOutpostStyle(nullptr, parsed));
    CHECK(std::strcmp(outpostStyleName(OutpostStyle::Orbital), "Orbital Clean") == 0);
    CHECK(std::strcmp(outpostStyleName(OutpostStyle::Frontier), "Frontier Composite") == 0);
    CHECK(std::strcmp(outpostStyleName(OutpostStyle::Monolith), "Basalt Monolith") == 0);
    CHECK(nextOutpostStyle(OutpostStyle::Orbital) == OutpostStyle::Frontier);
    CHECK(nextOutpostStyle(OutpostStyle::Frontier) == OutpostStyle::Monolith);
    CHECK(nextOutpostStyle(OutpostStyle::Monolith) == OutpostStyle::Orbital);
    CHECK(isValidOutpostStyle(0) && isValidOutpostStyle(1) && isValidOutpostStyle(2) && !isValidOutpostStyle(3));
    CHECK(sanitizeOutpostStyle(99) == OutpostStyle::Orbital);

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
    cand.style = 99;
    CHECK(validateParcelClaim(tGate, cand, {}, reason) == ActionError::InvalidArgument);
    cand.style = uint8_t(OutpostStyle::Monolith);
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

void testParcelStylePersistence() {
    const std::filesystem::path dir = testDirectory("parcel-style");
    std::filesystem::create_directories(dir);
    const std::string path = (dir / "progress.txt").string();
    const PlanetKey world{{0, 0, 0}, StarId{{2, 1, -1, 3}, 7}, 2};

    {
        Progress prog;
        prog.useFile(path);
        prog.follow(42, world);
        ParcelRecord pOrbital;
        pOrbital.id = 1;
        pOrbital.planet = world;
        pOrbital.ownerId = 10;
        pOrbital.ownerName = "Ada";
        pOrbital.title = "Orbital Spire";
        pOrbital.anchorDir = {1.0, 0.0, 0.0};
        pOrbital.anchorHeightKm = 0.1;
        pOrbital.radiusM = 128.0f;
        pOrbital.flags = kParcelPublicVisit;
        pOrbital.style = uint8_t(OutpostStyle::Orbital);

        ParcelRecord pFrontier = pOrbital;
        pFrontier.id = 2;
        pFrontier.title = "Frontier Rig";
        pFrontier.anchorDir = {0.0, 1.0, 0.0};
        pFrontier.style = uint8_t(OutpostStyle::Frontier);

        ParcelRecord pMonolith = pOrbital;
        pMonolith.id = 3;
        pMonolith.title = "Basalt Keep";
        pMonolith.anchorDir = {0.0, 0.0, 1.0};
        pMonolith.style = uint8_t(OutpostStyle::Monolith);

        prog.here().bases[world].parcels = {pOrbital, pFrontier, pMonolith};
        prog.touch();
        std::string err;
        CHECK(prog.save(err, 1000));
    }

    {
        Progress reloaded;
        reloaded.useFile(path);
        reloaded.follow(42, world);
        const auto it = reloaded.here().bases.find(world);
        CHECK(it != reloaded.here().bases.end() && it->second.parcels.size() == 3);
        if (it != reloaded.here().bases.end() && it->second.parcels.size() == 3) {
            CHECK(it->second.parcels[0].title == "Orbital Spire" && it->second.parcels[0].ownerName == "Ada" &&
                  it->second.parcels[0].style == uint8_t(OutpostStyle::Orbital));
            CHECK(it->second.parcels[1].title == "Frontier Rig" && it->second.parcels[1].ownerName == "Ada" &&
                  it->second.parcels[1].style == uint8_t(OutpostStyle::Frontier));
            CHECK(it->second.parcels[2].title == "Basalt Keep" && it->second.parcels[2].ownerName == "Ada" &&
                  it->second.parcels[2].style == uint8_t(OutpostStyle::Monolith));
        }
    }

    // Backwards compatibility: legacy save without the third `| <style>` field defaults to Orbital.
    const std::string legacyPath = (dir / "legacy_progress.txt").string();
    {
        std::ofstream out(legacyPath);
        out << "wormhole-xtrem progress 1\n";
        out << "universe 42\n";
        out << "parcel 0 0 0 2 1 -1 3 7 2 11 99 1 0 0 0.25 128 1 12345 Legacy Base | PilotOne\n";
    }
    {
        Progress legacy;
        legacy.useFile(legacyPath);
        legacy.follow(42, world);
        const auto it = legacy.here().bases.find(world);
        CHECK(it != legacy.here().bases.end() && it->second.parcels.size() == 1);
        if (it != legacy.here().bases.end() && it->second.parcels.size() == 1) {
            CHECK(it->second.parcels[0].id == 11);
            CHECK(it->second.parcels[0].title == "Legacy Base");
            CHECK(it->second.parcels[0].ownerName == "PilotOne");
            CHECK(it->second.parcels[0].style == uint8_t(OutpostStyle::Orbital));
        }
    }
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

}  // namespace

int main(int argc, char** argv) {
    if (argc > 1 && std::strcmp(argv[1], "--print-golden") == 0) {
        printGolden();
        return 0;
    }
    testGoldenCatalogue();
    testParcelFrameOrthonormality();
    testPrefabsAndValidation();
    testCollisionsAndCruiserLanding();
    testPlacementRaycastAndSnap();
    testParcelStylePersistence();
    if (failures) {
        std::printf("%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("all build tests passed\n");
    return 0;
}
