// A saved position must come back exactly as it was written, and a damaged file must be refused.
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

#include "core/paths.h"
#include "game/savegame.h"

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

int main() {
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / fsPath("wormhole-xtrem-test-save-José-ж");
    std::filesystem::remove_all(dir);
    const std::string path = utf8Path(dir / "deep" / "position.txt");

    SaveGame s;
    s.seed = 18446744073709551557ull;                 // uses all 64 bits
    s.galaxy = {-3, 9007199254740993ll, 2};           // more than a double can hold exactly
    s.gal = {25498.040000000001, -25.920000000000002, 74.010000000000005};
    s.rot = Quat::axisAngle(normalize(dvec3(0.3, -0.8, 0.5)), 1.234567890123);
    s.inSystem = true;
    s.star = {{1, 398, 0, -7}, 3};
    s.sysKm = {1.0e8 / 3.0, -123456.78901234567, 0.1};
    s.onFoot = true;
    s.footHeading = normalize(dvec3(0.1, 0.2, -0.97));
    s.footPitch = -0.123456789;
    s.parked = true;
    s.parkedGalaxy = {-3, 9007199254740993ll, 2};
    s.parkedStar = {{1, 398, 0, -7}, 3};
    s.parkedPlanet = 2;
    s.parkedKm = {1.0e8 / 3.0 + 0.046, -123456.7, 0.044};
    s.parkedRot = Quat::axisAngle({0, 1, 0}, 0.4);
    s.throttle = 1.69;
    s.exposure = 2.25;
    s.chaseView = false;
    s.clock = 987654321.12345678;                     // the world's clock, on which the hour depends
    s.parkedBodyKm = {4504.9876543210123, -2301.25, 3870.0000001};
    s.parkedBodyRot = Quat::axisAngle(normalize(dvec3(0.9, 0.1, -0.4)), 2.5);

    std::string error;
    CHECK(writeSave(path, s, error));                 // creates the missing directories
    SaveGame r;
    CHECK(readSave(path, r, error));
    CHECK(r.seed == s.seed && r.galaxy == s.galaxy && same(r.gal, s.gal) && same(r.rot, s.rot));
    CHECK(r.inSystem && r.star == s.star && same(r.sysKm, s.sysKm));
    CHECK(r.onFoot && same(r.footHeading, s.footHeading) && r.footPitch == s.footPitch);
    CHECK(r.parked && r.parkedGalaxy == s.parkedGalaxy && r.parkedStar == s.parkedStar && r.parkedPlanet == 2);
    CHECK(same(r.parkedKm, s.parkedKm) && same(r.parkedRot, s.parkedRot));
    CHECK(r.throttle == s.throttle && r.exposure == s.exposure && !r.chaseView);
    CHECK(r.hasClock && r.clock == s.clock && same(r.parkedBodyKm, s.parkedBodyKm) && same(r.parkedBodyRot, s.parkedBodyRot));

    // Writing again replaces the file.
    s.seed = 42;
    s.onFoot = false;
    CHECK(writeSave(path, s, error) && readSave(path, r, error) && r.seed == 42 && !r.onFoot);

    // Refused: no file, another kind of file, a missing line, a line that is not numbers, an attitude
    // that is not a rotation. A refused file leaves the caller's save untouched.
    SaveGame untouched;
    untouched.seed = 7;
    CHECK(!readSave(utf8Path(dir / "absent.txt"), untouched, error) && !error.empty());
    const std::string bad = utf8Path(dir / "bad.txt");
    auto rewrite = [&](const std::string& from, const std::string& to) {
        std::ifstream in(fsPath(path));
        std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        const size_t at = text.find(from);
        CHECK(at != std::string::npos);
        if (at != std::string::npos) text.replace(at, from.size(), to);
        std::ofstream(fsPath(bad), std::ios::trunc) << text;
    };
    std::ofstream(fsPath(bad), std::ios::trunc) << "hello\nseed 1\n";
    CHECK(!readSave(bad, untouched, error));
    rewrite("position ", "nowhere ");
    CHECK(!readSave(bad, untouched, error) && error.find("position") != std::string::npos);
    rewrite("seed 42", "seed forty-two");
    CHECK(!readSave(bad, untouched, error));
    rewrite("seed 42", "seed -42");
    CHECK(!readSave(bad, untouched, error));
    rewrite("attitude ", "attitude 5 ");
    CHECK(!readSave(bad, untouched, error));
    rewrite("in_system 1", "in_system 1 2");
    CHECK(!readSave(bad, untouched, error));
    CHECK(untouched.seed == 7);

    // A save of the format before planets turned is still read: it has no clock, which the reader
    // says, so that its positions are taken as those of planets that stand still.
    {
        std::ifstream in(fsPath(path));
        std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        auto dropLine = [&](const std::string& key) {
            const size_t at = text.find("\n" + key + " ");
            CHECK(at != std::string::npos);
            if (at != std::string::npos) text.erase(at + 1, text.find('\n', at + 1) - at);
        };
        const std::string header = "wormhole-xtrem position 2";
        CHECK(text.compare(0, header.size(), header) == 0);
        text.replace(0, header.size(), "wormhole-xtrem position 1");
        dropLine("clock");
        dropLine("ship_on_planet_km");
        dropLine("ship_on_planet_attitude");
        const std::string old = utf8Path(dir / "old.txt");
        std::ofstream(fsPath(old), std::ios::trunc) << text;
        SaveGame before;
        CHECK(readSave(old, before, error));
        CHECK(!before.hasClock && before.clock == 0.0);
        CHECK(before.seed == 42 && same(before.sysKm, s.sysKm) && before.parked && same(before.parkedKm, s.parkedKm) && same(before.parkedRot, s.parkedRot));
        // The new format needs its clock: without the line the file is refused, as with a clock before time.
        rewrite("clock ", "clocks ");
        CHECK(!readSave(bad, untouched, error) && error.find("clock") != std::string::npos);
        rewrite("clock ", "clock -");
        CHECK(!readSave(bad, untouched, error));
        rewrite("ship_on_planet_attitude ", "ship_on_planet_attitude 3 ");
        CHECK(!readSave(bad, untouched, error));
        CHECK(untouched.seed == 7);
        // A save made now says it has a clock, even one that reads zero.
        SaveGame fresh;
        CHECK(fresh.hasClock && fresh.clock == 0.0);
    }

    // The default files under a home whose name is not ASCII, as for a Windows user named José: the
    // position and the known places beside it keep the name, through the directories made on the way.
    {
        const std::string home = utf8Path(dir / fsPath("José"));
#ifdef _WIN32
        CHECK(setEnvironment("APPDATA", home));
#else
        CHECK(setEnvironment("XDG_DATA_HOME", home));
#endif
        CHECK(defaultSavePath() == home + "/wormhole-xtrem/position.txt");
        CHECK(writeSave(defaultSavePath(), s, error));
        CHECK(std::filesystem::is_regular_file(dir / fsPath("José") / "wormhole-xtrem" / "position.txt"));
        SaveGame again;
        CHECK(readSave(defaultSavePath(), again, error) && again.seed == s.seed);
        CHECK(defaultKnownPath() == home + "/wormhole-xtrem/known.txt");
        KnownPlaces known, back;
        CHECK(known.add({42, {0, 0, 0}, {{1, 406, 0, 0}, 0}, 2}));
        CHECK(writeKnownPlaces(defaultKnownPath(), known, error));
        CHECK(readKnownPlaces(defaultKnownPath(), back, error) && back.places() == known.places());
    }

    // The default place is under the user's data directory.
#ifdef _WIN32
    _putenv_s("APPDATA", "C:/Users/user/AppData/Roaming");
    CHECK(defaultSavePath() == "C:/Users/user/AppData/Roaming/wormhole-xtrem/position.txt");
#else
    setenv("XDG_DATA_HOME", "/data/home", 1);
    CHECK(defaultSavePath() == "/data/home/wormhole-xtrem/position.txt");
    unsetenv("XDG_DATA_HOME");
    setenv("HOME", "/home/user", 1);
    CHECK(defaultSavePath() == "/home/user/.local/share/wormhole-xtrem/position.txt");
#endif

    // What the pilot found survives a restart: written, read back the same, damage refused.
    {
        const std::string knownPath = utf8Path(dir / "deep" / "known.txt");
        KnownPlaces known;
        CHECK(known.add({42, {0, 0, 0}, {{1, 406, 0, 0}, 0}, 2}));
        CHECK(!known.add({42, {0, 0, 0}, {{1, 406, 0, 0}, 0}, 2}));          // already known
        CHECK(known.places().size() == 2);                                     // the world brought its system
        CHECK(known.knowsSystem(42, {0, 0, 0}, {{1, 406, 0, 0}, 0}));
        CHECK(known.knowsPlanet(42, {0, 0, 0}, {{1, 406, 0, 0}, 0}, 2));
        CHECK(!known.knowsPlanet(42, {0, 0, 0}, {{1, 406, 0, 0}, 0}, 3));
        CHECK(!known.knowsSystem(43, {0, 0, 0}, {{1, 406, 0, 0}, 0}));          // another universe
        CHECK(known.add({18446744073709551557ull, {-3, 9007199254740993ll, 2}, {{1, -2048, 7, 2047}, 4000000000u}, -1}));
        std::string error;
        CHECK(writeKnownPlaces(knownPath, known, error));
        KnownPlaces back;
        CHECK(readKnownPlaces(knownPath, back, error));
        CHECK(back.places() == known.places());
        CHECK(back.knowsSystem(18446744073709551557ull, {-3, 9007199254740993ll, 2}, {{1, -2048, 7, 2047}, 4000000000u}));
        CHECK(back.knowsPlanet(42, {0, 0, 0}, {{1, 406, 0, 0}, 0}, 2));
        // A damaged line leaves what was known as it was.
        std::ofstream(fsPath(knownPath), std::ios::app) << "known 42 0 0 zero\n";
        KnownPlaces kept = back;
        CHECK(!readKnownPlaces(knownPath, kept, error));
        CHECK(kept.places() == back.places());
        CHECK(!readKnownPlaces(utf8Path(dir / "missing.txt"), kept, error));
        std::ofstream(fsPath(knownPath), std::ios::trunc) << "something else\n";
        CHECK(!readKnownPlaces(knownPath, kept, error));
    }

    std::filesystem::remove_all(dir);
    if (failures == 0) std::printf("savegame: all checks passed\n");
    return failures == 0 ? 0 : 1;
}
