// Between the game and its save: the pieces the game hands over make the save, and a save read back
// says what to restore, for a save of now as for one written before planets turned.
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

#include "core/paths.h"
#include "galaxy/real_stars.h"
#include "galaxy/spin.h"
#include "game/save_state.h"

using namespace wx;

static int failures = 0;
#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);          \
            ++failures;                                                          \
        }                                                                        \
    } while (0)

static bool same(const dvec3& a, const dvec3& b) { return a.x == b.x && a.y == b.y && a.z == b.z; }
static bool same(const Quat& a, const Quat& b) { return a.w == b.w && a.x == b.x && a.y == b.y && a.z == b.z; }
static bool near(const Quat& a, const Quat& b) {
    return std::fabs(a.w - b.w) < 1e-12 && std::fabs(a.x - b.x) < 1e-12 && std::fabs(a.y - b.y) < 1e-12 && std::fabs(a.z - b.z) < 1e-12;
}

namespace {

// A pilot on foot on Earth, his ship parked beside him, in universe 42.
struct Scene {
    SavedShip ship{{26000.5, 20.25, -0.125}, Quat::axisAngle(normalize(dvec3(0.3, -0.8, 0.5)), 1.234567890123), 1.69, 2.25, false};
    SavedPlace place{42, {0, 0, 0}, true, kSolStarId, {1.496e8 / 3.0, -6371.5, 0.1}, true, normalize(dvec3(0.1, 0.2, -0.97)), -0.123456789};
    SavedParking parked{true, {0, 0, 0}, kSolStarId, 2, {1.496e8 / 3.0 + 0.046, -6371.4, 0.044}, Quat::axisAngle({0, 1, 0}, 0.4),
                        {4504.9876543210123, -2301.25, 3870.0000001}, Quat::axisAngle(normalize(dvec3(0.9, 0.1, -0.4)), 2.5)};
    SavedTime time{987654321.12345678};
};

std::string readText(const std::string& path) {
    std::ifstream in(fsPath(path));
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

}  // namespace

// The pieces make the save, line for line; outside a system the system's fields are left out.
void testCapture() {
    const Scene c;
    const SaveGame s = captureSave(c.ship, c.place, c.parked, c.time);
    CHECK(s.seed == 42 && s.galaxy == GalaxyCell{} && same(s.gal, c.ship.gal) && same(s.rot, c.ship.rot));
    CHECK(s.inSystem && s.star == kSolStarId && same(s.sysKm, c.place.sysKm));
    CHECK(s.onFoot && same(s.footHeading, c.place.footHeading) && s.footPitch == c.place.footPitch);
    CHECK(s.parked && s.parkedStar == kSolStarId && s.parkedPlanet == 2 && same(s.parkedKm, c.parked.posKm) && same(s.parkedRot, c.parked.rot));
    CHECK(same(s.parkedBodyKm, c.parked.bodyKm) && same(s.parkedBodyRot, c.parked.bodyRot));
    CHECK(s.throttle == 1.69 && s.exposure == 2.25 && !s.chaseView && s.hasClock && s.clock == c.time.clock);

    SavedPlace between = c.place;
    between.inSystem = false;
    const SaveGame b = captureSave(c.ship, between, c.parked, c.time);
    CHECK(!b.inSystem && b.star == StarId{} && same(b.sysKm, dvec3()));
}

// Captured, written, read and restored in another universe: everything comes back, the universe and
// the galaxy are new, and the clock is the save's.
void testRoundTrip(const std::string& path) {
    const Scene c;
    std::string error;
    CHECK(writeSave(path, captureSave(c.ship, c.place, c.parked, c.time), error));
    SaveGame s;
    CHECK(readSave(path, s, error));
    SaveRestore r;
    CHECK(restoreSave(s, {7, {1, 2, 3}, nullptr, false}, r, error));
    CHECK(r.newUniverse && r.newGalaxy && r.universe.seed() == 42 && r.galaxy.cell == GalaxyCell{} && r.galaxyModel);
    CHECK(same(r.ship.gal, c.ship.gal) && near(r.ship.rot, c.ship.rot) && r.ship.throttle == 1.69 && r.ship.exposure == 2.25 && !r.ship.chaseView);
    CHECK(r.parked.valid && r.parked.galaxy == GalaxyCell{} && r.parked.system == kSolStarId && r.parked.planet == 2);
    CHECK(same(r.parked.posKm, c.parked.posKm) && near(r.parked.rot, c.parked.rot));
    CHECK(same(r.parked.bodyKm, c.parked.bodyKm) && near(r.parked.bodyRot, c.parked.bodyRot));
    CHECK(r.clock && *r.clock == c.time.clock);
    CHECK(r.system.has_value());
    if (r.system) {
        const std::vector<Star> cell = r.galaxyModel->generateCell(kSolCell);
        CHECK(r.system->id == kSolStarId && same(r.system->starPos, Galaxy::starPosition(kSolCell, cell[0])));
        CHECK(same(r.system->sysKm, c.place.sysKm) && r.system->onFoot);
        CHECK(std::fabs(length(r.system->footHeading) - 1.0) < 1e-12 && r.system->footPitch == c.place.footPitch);
        CHECK(!r.system->planetsTurned && r.system->savedClock && *r.system->savedClock == c.time.clock);
    }

    // Captured again from what was restored, the save is the same file.
    SavedPlace place{r.universe.seed(), r.galaxy.cell, true, r.system->id, r.system->sysKm, r.system->onFoot, s.footHeading, s.footPitch};
    const std::string again = path + ".again";
    CHECK(writeSave(again, captureSave({r.ship.gal, s.rot, r.ship.throttle, r.ship.exposure, r.ship.chaseView}, place,
                                       {r.parked.valid, r.parked.galaxy, r.parked.system, r.parked.planet, r.parked.posKm, s.parkedRot,
                                        r.parked.bodyKm, s.parkedBodyRot},
                                       {*r.clock}),
                    error));
    CHECK(readText(again) == readText(path));

    // A line the game does not know yet (a field added after it) is passed over.
    std::ofstream(fsPath(again), std::ios::app) << "fuel 0.75\n";
    SaveGame withMore;
    CHECK(readSave(again, withMore, error) && withMore.seed == 42 && withMore.clock == c.time.clock);
}

// Loaded into the galaxy already there, its model is kept; under a server's clock, the save does not
// set the clock and the planets have turned since: they turned from where the save's clock had them.
void testSameGalaxyAndSharedClock() {
    const Scene c;
    const SaveGame s = captureSave(c.ship, c.place, c.parked, c.time);
    auto model = std::make_shared<const Galaxy>(Universe(42).home().params);
    SaveRestore r;
    std::string error;
    CHECK(restoreSave(s, {42, {0, 0, 0}, model, true}, r, error));
    CHECK(!r.newUniverse && !r.newGalaxy && r.galaxyModel == model);
    CHECK(!r.clock && r.system && r.system->planetsTurned && r.system->savedClock && *r.system->savedClock == c.time.clock);
    if (r.system) {
        const std::vector<Star> cell = model->generateCell(kSolCell);
        const StarSystem sol = generateSystem(*model, kSolStarId, cell[0]);
        const std::vector<Quat> spins = r.system->spinsAtSave(sol.planets);
        CHECK(spins.size() == sol.planets.size() && !spins.empty());
        for (size_t i = 0; i < spins.size(); ++i) CHECK(same(spins[i], planetSpin(sol.planets[i], c.time.clock)));
    }
}

// What is out of range is brought back into it; a place that does not exist is refused, and the
// plan given is left as it was.
void testRangesAndRefusals() {
    const Scene c;
    SaveGame s = captureSave(c.ship, c.place, c.parked, c.time);
    s.throttle = 1000;
    s.exposure = 0.001;
    s.footPitch = 3;
    s.footHeading = {0, 0, -2};
    SaveRestore r;
    std::string error;
    CHECK(restoreSave(s, {}, r, error));
    CHECK(r.ship.throttle == 50.0 && r.ship.exposure == 0.01 && r.system && r.system->footPitch == 1.4 && same(r.system->footHeading, {0, 0, -1}));

    SaveRestore untouched;
    untouched.ship.throttle = 3;
    SaveGame noStar = s;
    noStar.star.index = 1000000;
    CHECK(!restoreSave(noStar, {}, untouched, error) && error == "the saved star does not exist");
    GalaxyCell empty{1, 0, 0};
    while (Universe(42).galaxyAt(empty)) ++empty.x;
    SaveGame noGalaxy = s;
    noGalaxy.galaxy = empty;
    CHECK(!restoreSave(noGalaxy, {}, untouched, error) && error == "the saved galaxy does not exist");
    CHECK(untouched.ship.throttle == 3 && !untouched.system);

    // Between the stars there is no system to enter, however the star fields read.
    SaveGame between = s;
    between.inSystem = false;
    between.star.index = 1000000;
    CHECK(restoreSave(between, {}, r, error) && !r.system);
}

// A save written before planets turned: no clock to go back to, planets that stood still, and the
// parked ship's place on its planet taken from where that planet stood. A ship parked on a world
// that does not exist is no longer parked.
void testBeforeClock(const std::string& path) {
    const Scene c;
    std::string error;
    CHECK(writeSave(path, captureSave(c.ship, c.place, c.parked, c.time), error));
    std::string text = readText(path);
    auto dropLine = [&](const std::string& key) {
        const size_t at = text.find("\n" + key + " ");
        CHECK(at != std::string::npos);
        if (at != std::string::npos) text.erase(at + 1, text.find('\n', at + 1) - at);
    };
    text.replace(0, std::string("wormhole-xtrem position 2").size(), "wormhole-xtrem position 1");
    dropLine("clock");
    dropLine("ship_on_planet_km");
    dropLine("ship_on_planet_attitude");
    std::ofstream(fsPath(path), std::ios::trunc) << text;

    SaveGame s;
    CHECK(readSave(path, s, error) && !s.hasClock);
    SaveRestore r;
    CHECK(restoreSave(s, {42, {0, 0, 0}, nullptr, false}, r, error));
    CHECK(!r.clock && r.system && r.system->planetsTurned && !r.system->savedClock);
    const Galaxy galaxy(Universe(42).home().params);
    const StarSystem sol = generateSystem(galaxy, kSolStarId, galaxy.generateCell(kSolCell)[0]);
    CHECK(r.parked.valid && same(r.parked.bodyKm, c.parked.posKm - sol.planets[2].posKm) && same(r.parked.bodyRot, r.parked.rot));
    if (r.system)
        for (const Quat& q : r.system->spinsAtSave(sol.planets)) CHECK(same(q, Quat()));

    s.parkedPlanet = 99;
    CHECK(restoreSave(s, {}, r, error) && !r.parked.valid);
}

int main() {
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "wormhole-xtrem-test-save-state";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    testCapture();
    testRoundTrip(utf8Path(dir / "position.txt"));
    testSameGalaxyAndSharedClock();
    testRangesAndRefusals();
    testBeforeClock(utf8Path(dir / "old.txt"));
    CHECK(savePathFor("/home/user/elsewhere.txt") == "/home/user/elsewhere.txt" && savePathFor("") == defaultSavePath());
    std::filesystem::remove_all(dir);
    if (failures == 0) std::printf("save_state: all checks passed\n");
    return failures == 0 ? 0 : 1;
}
