// The rules of the loop: which gates are lit, what lies on the worlds, what jumps and modules cost,
// and the file that keeps what a pilot gathered and changed.
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <set>

#include "core/paths.h"
#include "galaxy/real_stars.h"
#include "galaxy/universe.h"
#include "game/progress.h"
#include "planet/site.h"
#include "planet/terrain.h"
#include "world/gameplay.h"
#include "world/gate_state.h"
#include "world/resources.h"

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
PlanetKey keyAt(int x, int y, int z, int planet = 1) {
    PlanetKey k;
    k.star.cell = CellKey{1, x, y, z};
    k.planet = planet;
    return k;
}
}  // namespace

int main() {
    const PlanetKey hub = kEarthPlanetKey;
    // One gate in a hundred is lit at the start, the same ones each time; the hub's always is.
    {
        int lit = 0;
        constexpr int kSide = 400;
        for (int x = 0; x < kSide; ++x)
            for (int z = 0; z < kSide; ++z) lit += gateLitAtStart(42, keyAt(x, 0, z), {});
        CHECK(std::fabs(lit / double(kSide * kSide) - 0.01) < 0.001);
        int same = 0;
        for (int x = 0; x < kSide; ++x) same += gateLitAtStart(42, keyAt(x, 3, 7), {}) && gateLitAtStart(43, keyAt(x, 3, 7), {});
        CHECK(same < 3);
        for (uint64_t seed = 0; seed < 50; ++seed) CHECK(gateLitAtStart(seed, hub, hub));
    }
    // Lighting a gate: three cores, then it stays lit, with who did it.
    {
        WorldLedger w;
        w.begin(42, hub);
        PlanetKey gate = keyAt(0, 0, 0);
        while (gateLitAtStart(42, gate, hub)) ++gate.star.cell.x;
        CHECK(!w.lit(gate) && w.coresSet(gate) == 0 && !w.record(gate));
        CHECK(w.install(gate, "Ada", 10) == InstallResult::Installed);
        CHECK(w.install(gate, "Bo", 11) == InstallResult::Installed);
        CHECK(!w.lit(gate) && w.coresSet(gate) == 2);
        CHECK(w.install(gate, "Cy", 12) == InstallResult::Lit);
        CHECK(w.lit(gate) && w.record(gate)->litBy == "Cy" && w.record(gate)->litAt == 12);
        CHECK(w.install(gate, "Di", 13) == InstallResult::AlreadyLit);
        CHECK(w.install(hub, "Di", 13) == InstallResult::AlreadyLit);
        // Taken once, back a day later.
        CHECK(w.take(gate, 1, 1000) && !w.take(gate, 1, 2000) && w.take(gate, 2, 2000));
        CHECK(w.taken(gate, 1, 1000 + play::kReturnSeconds - 1) && !w.taken(gate, 1, 1000 + play::kReturnSeconds));
        CHECK(w.takenNow(1000 + play::kReturnSeconds).size() == 1);
    }
    // What lies in the systems: the same each time, on solid dry ground, enough cores to light the gate.
    {
        const Universe universe(42);
        const Galaxy galaxy(universe.home().params);
        int systems = 0, withCores = 0, withDeposits = 0;
        for (int x = 0; x < 14; ++x) {
            GateWorld w;
            if (!gateWorldOfCell(galaxy, CellKey{1, kSolStarId.cell.x + x, 0, kSolStarId.cell.z + 2}, w)) continue;
            const StarSystem sys = generateSystem(galaxy, w.star, w.starData);
            const std::vector<ResourceNode> nodes = systemResources(sys, {}, hub, false);
            const std::vector<ResourceNode> again = systemResources(sys, {}, hub, false);
            CHECK(nodes.size() == again.size());
            int cores = 0, deposits = 0;
            std::set<std::pair<int, uint32_t>> ids;
            for (size_t i = 0; i < nodes.size(); ++i) {
                const ResourceNode& n = nodes[i];
                CHECK(n.id == again[i].id && length(n.dir - again[i].dir) == 0.0);
                CHECK(ids.insert({n.planet, n.id}).second);
                const Planet& p = sys.planets[size_t(n.planet)];
                CHECK(isLandable(p.type));
                CHECK(std::fabs(length(n.dir) - 1.0) < 1e-12);
                const Terrain t(p);
                if (n.kind != ResourceKind::Debris) CHECK(!t.hasSea() || t.rawHeight(n.dir, 14) > -0.02);
                (n.core() ? cores : deposits)++;
            }
            ++systems;
            withCores += cores >= play::kCoresPerGate;
            withDeposits += deposits > 0;
            CHECK(cores <= play::kCoresMax);
            CHECK(cores == 0 || cores >= play::kCoresMin);
            for (const ResourceNode& n : systemResources(sys, {}, hub, true)) CHECK(!n.core());
        }
        std::printf("resources: %d gate systems, %d with cores, %d with deposits\n", systems, withCores, withDeposits);
        CHECK(systems > 5);
        CHECK(withCores >= systems - 1);       // an all-ocean system may have none
        CHECK(withDeposits > 0);
    }
    // Costs.
    {
        CHECK(jumpFuel(50.0, true) == 1.0 && std::fabs(jumpFuel(100.0, false) - 11.0) < 1e-12);
        for (uint16_t p = 0; p < kPrefabCount; ++p) CHECK(moduleCost(p) >= 2 && moduleCost(p) <= 40 && moduleRefund(p) * 2 == moduleCost(p));
        CHECK(moduleCost(kPrefabCount) == 0);
        const Hold h = sane({1e9, 99, -4});
        CHECK(h.fuel == play::kTank && h.cores == play::kCoresHeld && h.materials == 0);
    }
    CHECK(cleanWorldName("  New   Terra-2!  ") == "New Terra-2");
    CHECK(cleanWorldName("\xC3\xA9?") == "");
    CHECK(cleanWorldName(std::string(60, 'a')).size() == size_t(play::kWorldNameMax));
    // The file: everything comes back, universe by universe; lines of a newer game are skipped.
    {
        const std::string dir = utf8Path(std::filesystem::temp_directory_path()) + "/wx_progress_test";
        std::filesystem::remove_all(fsPath(dir));
        const std::string path = dir + "/progress.txt";
        std::string error;
        PlanetKey gate = keyAt(-3, 0, 5, 0);
        while (gateLitAtStart(7, gate, {}) || gateLitAtStart(42, gate, {})) ++gate.star.cell.x;
        {
            Progress p;
            p.useFile(path);
            p.follow(42, hub);
            CHECK(p.here().hold.fuel == play::kTank);
            p.here().hold = {12.5, 2, 33.0};
            for (int i = 0; i < 3; ++i) p.here().world.install(gate, "Ada L", 99);
            p.here().world.take(gate, 4, 1000);
            CHECK(p.giveName({gate, "New Terra", "Ada L", 77}));
            CHECK(!p.giveName({gate, "Other", "Bo", 78}));
            ParcelRecord land;
            land.id = 100000;
            land.planet = gate;
            land.ownerId = 1;
            land.title = "Ada's base";
            land.ownerName = "Ada L";
            land.anchorDir = normalize(dvec3(0.3, -0.5, 0.7));
            land.anchorHeightKm = 1.0 / 3.0;
            StructureRecord wall;
            wall.id = 100001;
            wall.parcelId = land.id;
            wall.prefabId = 2;
            wall.x = 1.1f;
            wall.yaw = 0.7f;
            wall.ownerId = 1;
            p.here().bases[gate] = {{land}, {wall}};
            p.here().notes[gate][101] = {true, 12.25};
            p.here().notes[gate][102] = {};
            p.here().locks[1] = {{gate, SignatureCategory::Energy, 100, {1.5, -2.0, 0.25}, 0.0}};
            p.follow(7, {});
            p.here().world.install(gate, "Bo", 5);
            p.touch();
            CHECK(p.save(error, 1000));
        }
        {
            std::ofstream more(fsPath(path), std::ios::app);
            more << "wings 3 4\nhold nonsense\n";
        }
        Progress p;
        p.useFile(path);
        p.follow(42, hub);
        CHECK(p.here().hold.fuel == 12.5 && p.here().hold.cores == 2 && p.here().hold.materials == 33.0);
        CHECK(p.here().world.lit(gate) && p.here().world.record(gate)->litBy == "Ada L");
        CHECK(p.here().world.taken(gate, 4, 1001) && !p.here().world.taken(gate, 5, 1001));
        CHECK(p.name(gate) && p.name(gate)->customName == "New Terra" && p.name(gate)->discovererName == "Ada L" && p.name(gate)->discoveredAt == 77);
        const WorldBase& base = p.here().bases[gate];
        CHECK(base.parcels.size() == 1 && base.structures.size() == 1);
        if (base.parcels.size() == 1 && base.structures.size() == 1) {
            CHECK(base.parcels[0].title == "Ada's base" && base.parcels[0].ownerName == "Ada L" && base.parcels[0].anchorHeightKm == 1.0 / 3.0);
            CHECK(length(base.parcels[0].anchorDir - normalize(dvec3(0.3, -0.5, 0.7))) == 0.0);
            CHECK(base.structures[0].prefabId == 2 && base.structures[0].x == 1.1f && base.structures[0].yaw == 0.7f && base.structures[0].parcelId == 100000);
        }
        CHECK(p.here().notes[gate][101].seen && p.here().notes[gate][101].left == 12.25 && p.here().notes[gate].size() == 1);
        const std::vector<ScanLock>& locks = p.here().locks[1];
        CHECK(p.here().locks[0].empty() && locks.size() == 1 && locks[0].key == gate && locks[0].category == SignatureCategory::Energy &&
              locks[0].lock == 100 && length(locks[0].estimate - dvec3(1.5, -2.0, 0.25)) == 0.0);
        p.follow(7, {});
        CHECK(!p.here().world.lit(gate) && p.here().world.coresSet(gate) == 1);
        CHECK(p.here().hold.fuel == play::kTank && !p.name(gate));
        std::filesystem::remove_all(fsPath(dir));
    }
    if (failures) {
        std::printf("%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("resources: all checks passed\n");
    return 0;
}
