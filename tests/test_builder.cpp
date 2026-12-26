// The builder on its own: a fake game answers its questions and records what it is told and asked.
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "build/parcel.h"
#include "galaxy/system.h"
#include "game/builder.h"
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

namespace {

class FakeGame final : public BuildHost {
public:
    bool connected = false;
    std::vector<ParcelRecord> parcelRequests;
    std::vector<std::pair<ParcelId, uint8_t>> styleRequests;
    std::vector<StructureRecord> placementRequests;
    std::vector<StructureId> removalRequests;
    std::vector<std::string> notices;
    std::vector<Sound> sounds;

    double stock = 1000.0;
    double materials() const override { return stock; }
    void useMaterials(double units) override { stock -= units; }
    int changes = 0;
    void changed() override { ++changes; }
    bool online() const override { return connected; }
    void requestParcel(const ParcelRecord& candidate) override { parcelRequests.push_back(candidate); }
    void requestParcelStyle(const PlanetKey&, ParcelId parcelId, uint8_t style) override { styleRequests.emplace_back(parcelId, style); }
    void requestPlacement(const PlanetKey&, const StructureRecord& s) override { placementRequests.push_back(s); }
    void requestRemoval(const PlanetKey&, StructureId id) override { removalRequests.push_back(id); }
    std::string keyName(Action) const override { return "K"; }
    void notify(const std::string& text) override { notices.push_back(text); }
    void sound(Sound s) override { sounds.push_back(s); }
    bool lastTold(const std::string& start) const { return !notices.empty() && notices.back().rfind(start, 0) == 0; }
};

Planet testPlanet() {
    Planet p;
    p.type = PlanetType::Terran;
    p.seed = 42;
    p.radiusKm = 6371.0;
    p.tempK = 288.0;
    p.atmosphere = true;
    return p;
}

// A walker standing on the ground in direction `dir` from the centre, looking ahead and down.
BuildSituation standing(const Terrain& terrain, const dvec3& dir, uint64_t owner = 7) {
    BuildSituation at;
    at.nearWorld = true;
    at.planet = PlanetKey{{0, 0, 0}, StarId{}, 3};
    at.terrain = &terrain;
    at.relKm = dir * (terrain.radiusKm() + terrain.surfaceHeight(dir) + 0.0017);
    const dvec3 ref = std::fabs(dir.y) < 0.9 ? dvec3{0, 1, 0} : dvec3{0, 0, 1};
    const dvec3 ahead = normalize(cross(ref, dir));
    at.aim = normalize(ahead - dir);           // 45 degrees down: the ground a couple of metres ahead
    at.onFoot = true;
    at.ownerId = owner;
    at.playerName = "Pilot";
    return at;
}

void testClaimAndBuildOffline() {
    const Terrain terrain(testPlanet());
    FakeGame game;
    Builder b(game);
    const dvec3 dir = normalize(dvec3{0.3, 0.8, -0.5});
    BuildSituation at = standing(terrain, dir);
    CHECK(b.follow(3));
    CHECK(!b.follow(3));

    // Not on foot, not landed: nothing claimed.
    at.onFoot = false;
    b.claim("", at);
    CHECK(game.lastTold("Land or step on foot"));
    CHECK(b.parcels().empty());
    at.onFoot = true;

    // No parcel yet: build mode does not start.
    b.toggleBuilding(at);
    CHECK(!b.building() && game.lastTold("No parcel here - press K"));

    const uint64_t v0 = b.version();
    b.claim("", at);
    CHECK(game.lastTold("Parcel claimed: Pilot Outpost"));
    CHECK(b.parcels().size() == 1 && b.version() != v0);
    CHECK(b.parcels()[0].record.ownerId == 7 && b.parcels()[0].record.id == 100000);
    // The parcel's origin is under the feet.
    CHECK(length(b.parcels()[0].frame.originKm - dir * length(b.parcels()[0].frame.originKm)) < 1e-6);
    CHECK(game.parcelRequests.empty());

    // The same ground again overlaps it.
    b.claim("Second", at);
    CHECK(game.lastTold("Cannot claim parcel: overlaps"));
    CHECK(b.parcels().size() == 1);

    // Build mode: a preview on the ground ahead, shown as the parcel's ghost.
    b.toggleBuilding(at);
    CHECK(b.building());
    CHECK(b.preview() && b.preview()->valid);
    CHECK(b.ghost(0) != nullptr && b.ghost(1) == nullptr);

    b.selectPrefab(3);
    CHECK(b.prefab() == 3);
    const uint8_t material = b.material();
    b.nextMaterial();
    CHECK(b.material() == uint8_t((material + 1) % kBuiltMaterialCount));
    b.stepPrefab(-4);
    CHECK(b.prefab() == kPrefabCount - 1);
    b.selectPrefab(0);

    game.stock = 9.0;          // a slab takes ten
    b.place(at);
    CHECK(b.parcels()[0].structures.empty() && game.lastTold("Cannot place: it takes 10 materials, the hold has 9"));
    game.stock = 12.0;
    b.place(at);
    CHECK(game.stock == 2.0);
    CHECK(b.parcels()[0].structures.size() == 1);
    CHECK(b.parcels()[0].structures[0].ownerId == 7 && b.parcels()[0].structures[0].id == 100000);
    CHECK(!game.sounds.empty() && game.sounds.back() == Sound::Click);
    CHECK(b.parcels()[0].collision.boxCount() > 0);

    // Aimed at the slab just built: removed.
    b.removeAimed(at);
    CHECK(b.parcels()[0].structures.empty() && game.stock == 7.0);      // half of it comes back

    CHECK(game.changes == 3);          // claimed, built, removed

    // Aimed at nothing.
    BuildSituation up = at;
    up.aim = dir;
    b.removeAimed(up);
    CHECK(game.lastTold("No structure aimed"));

    // At the edge of the parcel, aiming outwards: the placement does not go ahead.
    const build::ParcelFrame& f = b.parcels()[0].frame;
    BuildSituation edge = at;
    edge.relKm = build::parcelToWorldKm(f, {kDefaultParcelRadiusM + 10.0, 1.7, 0.0});
    edge.aim = normalize(f.east * 2.0 - f.up);
    const size_t clicks = game.sounds.size();
    b.place(edge);
    CHECK(game.lastTold("Cannot place: outside parcel bounds"));
    CHECK(b.parcels()[0].structures.empty() && game.sounds.size() == clicks);

    // Cycling outpost style updates the parcel immediately and notifies.
    CHECK(b.activeStyle() == build::OutpostStyle::Orbital);
    const uint64_t preStyleVer = b.version();
    b.nextStyle(at);
    CHECK(b.activeStyle() == build::OutpostStyle::Frontier && b.parcels()[0].record.style == uint8_t(build::OutpostStyle::Frontier));
    CHECK(b.claimed()[0].style == uint8_t(build::OutpostStyle::Frontier) && b.version() != preStyleVer);
    CHECK(game.lastTold("Outpost style: Frontier Composite"));
    b.nextStyle(at);
    CHECK(b.activeStyle() == build::OutpostStyle::Monolith);
    b.nextStyle(at);
    CHECK(b.activeStyle() == build::OutpostStyle::Orbital);

    // Leaving build mode hides the ghost.
    b.toggleBuilding(at);
    CHECK(!b.building() && b.ghost(0) == nullptr && !b.preview());

    // The ground turns: so do the parcels.
    const Quat spin = Quat::axisAngle({0, 1, 0}, 0.5);
    b.turn(spin);
    CHECK(length(b.parcels()[0].frame.up - spin.rotate(b.parcels()[0].bodyFrame.up)) < 1e-12);

    // Another world: everything is forgotten.
    CHECK(b.follow(4));
    CHECK(b.parcels().empty() && !b.building());
}

void testSomeoneElsesParcel() {
    const Terrain terrain(testPlanet());
    FakeGame game;
    Builder b(game);
    b.follow(3);
    const dvec3 dir = normalize(dvec3{-0.6, 0.2, 0.7});
    const BuildSituation mine = standing(terrain, dir, 7);
    b.claim("Mine", mine);
    CHECK(b.parcels().size() == 1);

    const BuildSituation visitor = standing(terrain, dir, 99);
    b.toggleBuilding(visitor);
    CHECK(!b.building() && game.lastTold("Move inside an owned parcel to build (K to claim)"));
}

void testOnline() {
    const Terrain terrain(testPlanet());
    FakeGame game;
    game.connected = true;
    Builder b(game);
    b.follow(3);
    const dvec3 dir = normalize(dvec3{0.1, -0.9, 0.3});
    const BuildSituation at = standing(terrain, dir);

    // The claim goes to the server; nothing changes until it answers.
    b.claim("Base", at);
    CHECK(game.parcelRequests.size() == 1 && game.parcelRequests[0].title == "Base");
    CHECK(game.lastTold("Claiming parcel: Base"));
    CHECK(b.parcels().empty());

    ParcelRecord accepted = game.parcelRequests[0];
    accepted.id = 5;
    CHECK(b.addParcel(accepted));
    CHECK(!b.addParcel(accepted));
    b.refresh(at);
    CHECK(b.parcels().size() == 1);

    b.toggleBuilding(at);
    CHECK(b.building());
    b.place(at);
    CHECK(game.placementRequests.size() == 1 && b.parcels()[0].structures.empty());

    StructureRecord built = game.placementRequests[0];
    built.id = 11;
    const uint64_t v = b.version();
    CHECK(b.addStructure(built));
    CHECK(!b.addStructure(built));
    b.refresh(at);
    CHECK(b.parcels()[0].structures.size() == 1 && b.version() != v);
    CHECK(b.preview());          // still building: the preview was worked out again

    b.removeAimed(at);
    CHECK(game.removalRequests.size() == 1 && game.removalRequests[0] == 11);
    CHECK(b.parcels()[0].structures.size() == 1);
    CHECK(b.removeStructure(11));
    CHECK(!b.removeStructure(11));

    // Online style change updates locally and sends request; delta updates work too.
    b.nextStyle(at);
    CHECK(game.styleRequests.size() == 1 && game.styleRequests[0].first == 5 &&
          game.styleRequests[0].second == uint8_t(build::OutpostStyle::Frontier));
    CHECK(b.activeStyle() == build::OutpostStyle::Frontier);
    CHECK(!b.updateParcelStyle(5, uint8_t(build::OutpostStyle::Frontier)));  // already Frontier
    CHECK(b.updateParcelStyle(5, uint8_t(build::OutpostStyle::Monolith)));
    b.refresh(at);
    CHECK(b.activeStyle() == build::OutpostStyle::Monolith);

    // A snapshot replaces everything.
    b.replace({}, {}, at);
    CHECK(b.parcels().empty());
}

}  // namespace

int main() {
    testClaimAndBuildOffline();
    testSomeoneElsesParcel();
    testOnline();
    if (failures) {
        std::printf("%d failure(s)\n", failures);
        return 1;
    }
    std::printf("builder: all tests passed\n");
    return 0;
}
