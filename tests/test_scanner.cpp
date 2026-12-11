// The scanner module on its own: a fake game answers its questions and records what it is told.
#include <cmath>
#include <cstdio>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "galaxy/galaxy.h"
#include "galaxy/real_stars.h"
#include "galaxy/system.h"
#include "game/scanner.h"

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

struct KeyLess {
    bool operator()(const PlanetKey& a, const PlanetKey& b) const {
        auto t = [](const PlanetKey& k) {
            return std::make_tuple(k.galaxy.x, k.galaxy.y, k.galaxy.z, k.star.cell.level, k.star.cell.x, k.star.cell.y, k.star.cell.z, k.star.index, k.planet);
        };
        return t(a) < t(b);
    }
};

class FakeGame final : public ScanHost {
public:
    const StarSystem* system = nullptr;
    PlanetKey hub;
    std::set<PlanetKey, KeyLess> known, discoveries;
    std::vector<std::string> notices;
    std::vector<Sound> sounds;
    int lockedFirstCalls = 0;

    bool knows(const PlanetKey& place) const override { return known.count(place) > 0; }
    bool learn(const PlanetKey& place) override { return known.insert(place).second; }
    void discovered(const PlanetKey& place) override { discoveries.insert(place); }
    std::vector<ScanLock> kept[2];
    const std::vector<ScanLock>& locks(ScanScale scale) const override { return kept[size_t(scale)]; }
    void keepLocks(ScanScale scale, std::vector<ScanLock> l) override { kept[size_t(scale)] = std::move(l); }
    void lockedFirst(const ScanResult&) override { ++lockedFirstCalls; }
    CivilizationProfile civilization(int planetIndex) const override {
        const Planet& p = system->planets[size_t(planetIndex)];
        return classifyPlanet(p, PlanetKey{{0, 0, 0}, system->id, planetIndex} == hub);
    }
    std::string keyName(Action) const override { return "K"; }
    void notify(const std::string& text) override { notices.push_back(text); }
    void sound(Sound s) override { sounds.push_back(s); }
    bool told(const std::string& start) const {
        for (const std::string& n : notices)
            if (n.rfind(start, 0) == 0) return true;
        return false;
    }
};

}  // namespace

// No probes in hyperspace; launching gives a click and a notice.
void testLaunch() {
    FakeGame game;
    Scanner scanner(game);
    ScanSituation at;
    at.inWorld = true;
    at.normalSpace = false;
    scanner.toggleProbes(at);
    CHECK(!scanner.probes().out);
    CHECK(game.told("Probes cannot be launched in hyperspace"));
    at.normalSpace = true;
    scanner.toggleProbes(at);
    CHECK(scanner.probes().out && scanner.probes().scale == ScanScale::Galactic);
    CHECK(!game.sounds.empty() && game.sounds.back() == Sound::Click);
    scanner.startScan();
    CHECK(scanner.probes().scanLeft > 0 && game.sounds.back() == Sound::Ping);
    scanner.toggleProbes(at);
    CHECK(!scanner.probes().out && game.told("Probes recalled"));
}

// Inside Sol, a scripted run closes in on the worlds and locks them: each new one is learnt,
// reported as discovered, and the first targeted. Leaving the system brings the probes back.
void testScriptedScansInSol() {
    const Galaxy galaxy(42);
    const std::vector<Star> solCell = galaxy.generateCell(kSolCell);
    const StarSystem sol = generateSystem(galaxy, kSolStarId, solCell[0]);
    FakeGame game;
    game.system = &sol;
    game.hub = kEarthPlanetKey;
    Scanner scanner(game);
    ScanSituation at;
    at.seed = 42;
    at.galaxyModel = &galaxy;
    at.system = &sol;
    at.sysKm = dvec3(kAuKm, 0, 0);
    at.hub = kEarthPlanetKey;
    at.inWorld = true;
    scanner.script(12, 0);
    for (int i = 0; i < 2000 && game.discoveries.empty(); ++i) {
        at.frame = uint64_t(i);
        at.time = i * 0.1;
        scanner.update(0.1, at);
    }
    std::printf("Sol: %zu worlds discovered, %zu notices\n", game.discoveries.size(), game.notices.size());
    CHECK(scanner.probes().out && scanner.probes().scale == ScanScale::System);
    CHECK(!scanner.probes().results.empty());
    CHECK(!game.discoveries.empty());
    for (const PlanetKey& k : game.discoveries) CHECK(game.known.count(k) == 1);
    CHECK(game.lockedFirstCalls >= 1);
    CHECK(scanner.lockedChoice() != nullptr);
    CHECK(game.told("Locked: ") || game.told("2 signatures locked") || game.told("3 signatures locked"));
    // What is known shows as locked in the scanner's view of it.
    const ScanResult seen = scanner.view(scanner.lockedChoice()->sig, at);
    CHECK(seen.lockPct == 100);

    ScanSituation between = at;
    between.system = nullptr;
    between.galLy = kSolGalacticPos;
    scanner.update(0.1, between);
    CHECK(!scanner.probes().out && game.told("Probes recalled: out of range"));
}

// The cores and the materials of a world: signatures of their own, locked apart from the world's and
// from each other, that tell where they lie but discover nothing; gone once all is taken.
void testResources() {
    const Galaxy galaxy(42);
    const StarSystem sol = generateSystem(galaxy, kSolStarId, galaxy.generateCell(kSolCell)[0]);
    const PlanetKey mars{{0, 0, 0}, sol.id, 3}, earth{{0, 0, 0}, sol.id, 2};
    FakeGame game;
    game.system = &sol;
    game.hub = kEarthPlanetKey;
    Scanner scanner(game);
    std::vector<WorldResources> left = {{3, 2, 4}, {2, 0, 5}};
    ScanSituation at;
    at.seed = 42;
    at.galaxyModel = &galaxy;
    at.system = &sol;
    at.sysKm = sol.planets[3].posKm;
    at.hub = kEarthPlanetKey;
    at.inWorld = true;
    auto seen = [&](const PlanetKey& world, SignatureCategory c) {
        int n = 0;
        for (const Signature& s : scanner.dscan()) n += s.key == world && s.category == c;
        return n;
    };
    auto look = [&] {
        at.time += 2.0;
        scanner.update(0.01, at);
    };
    scanner.toggleDScan();
    look();
    const size_t worldsOnly = scanner.dscan().size();
    at.resources = &left;
    look();
    CHECK(scanner.dscan().size() == worldsOnly + 3);
    CHECK(seen(mars, SignatureCategory::Energy) == 1 && seen(mars, SignatureCategory::Mineral) == 1);
    CHECK(seen(earth, SignatureCategory::Energy) == 0 && seen(earth, SignatureCategory::Mineral) == 1 && seen(earth, SignatureCategory::World) == 1);
    for (const Signature& s : scanner.dscan())
        if (s.category == SignatureCategory::Energy) CHECK(rawSignalText(s) == "Energy signature");

    // The probes round Mars, tightened until its cores are locked: the ore takes another step.
    scanner.toggleProbes(at);
    auto scan = [&] {
        scanner.startScan();
        for (int i = 0; i < 40; ++i) {
            at.time += 0.1;
            scanner.update(0.1, at);
        }
    };
    for (int i = 0; i < 20 && !scanner.located(mars, SignatureCategory::Energy); ++i) {
        scan();
        if (!scanner.located(mars, SignatureCategory::Energy)) scanner.changeRadius(1);
    }
    CHECK(scanner.located(mars, SignatureCategory::Energy) && !scanner.located(mars, SignatureCategory::Mineral));
    CHECK(game.told("Locked: ") && game.lockedFirstCalls == 1);
    CHECK(scanner.lockedChoice() && scanner.lockedChoice()->sig.category == SignatureCategory::Energy);
    CHECK(scanResultLabel(*scanner.lockedChoice(), {}) == "Energy signature, " + sol.planets[3].name);
    const size_t notices = game.notices.size();
    scan();
    CHECK(game.lockedFirstCalls == 1 && game.notices.size() == notices + 1 && game.notices.back().rfind("Locked", 0) != 0);   // no news twice
    for (int i = 0; i < 8; ++i) {
        scanner.changeRadius(1);
        scan();
    }
    CHECK(scanner.located(mars, SignatureCategory::Mineral) && !scanner.located(earth, SignatureCategory::Mineral));
    Signature own;      // Mars is learnt by its own signature, if it gives one, and by nothing else
    CHECK(game.known.count(mars) == (planetSignature(sol.planets[3], mars, game.civilization(3), own) ? 1u : 0u));
    CHECK(game.discoveries == game.known);

    // All the cores are taken: only the ore is left.
    left[0].cores = 0;
    look();
    CHECK(seen(mars, SignatureCategory::Energy) == 0 && seen(mars, SignatureCategory::Mineral) == 1);
    // Another universe: nothing is located there.
    const std::vector<ScanLock> ofFirst = std::exchange(game.kept[1], {});
    at.seed = 43;
    look();
    CHECK(!scanner.located(mars, SignatureCategory::Energy));
    // Back in the first, what was kept of it is found again, as by another session.
    game.kept[1] = ofFirst;
    at.seed = 42;
    look();
    CHECK(scanner.located(mars, SignatureCategory::Energy) && scanner.located(mars, SignatureCategory::Mineral));
}

// Between the stars, the directional scanner fills its list over a few frames, nearest first.
void testDScan() {
    const Galaxy galaxy(42);
    FakeGame game;
    Scanner scanner(game);
    ScanSituation at;
    at.seed = 42;
    at.galaxyModel = &galaxy;
    at.galLy = kSolGalacticPos;
    at.hub = kEarthPlanetKey;
    at.inWorld = true;
    scanner.toggleDScan();
    int frames = 0;
    do {
        at.time += 1.0 / 60.0;
        scanner.update(1.0 / 60.0, at);
        ++frames;
    } while (scanner.dscanMissing() > 0 && frames < 10000);
    std::printf("D-Scan: %zu signatures after %d frames\n", scanner.dscan().size(), frames);
    CHECK(scanner.dscanMissing() == 0 && !scanner.dscan().empty());
    for (size_t i = 1; i < scanner.dscan().size(); ++i)
        CHECK(length(scanner.dscan()[i - 1].pos - at.galLy) <= length(scanner.dscan()[i].pos - at.galLy));
    // On foot it closes.
    at.onFoot = true;
    scanner.update(1.0 / 60.0, at);
    CHECK(!scanner.dscanOpen());
}

int main() {
    testLaunch();
    testScriptedScansInSol();
    testResources();
    testDScan();
    if (failures) {
        std::printf("%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("all scanner tests passed\n");
    return 0;
}
