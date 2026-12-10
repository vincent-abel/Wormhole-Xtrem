#include "game/savegame.h"

#include "core/hash.h"

#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <vector>

#include "core/paths.h"

namespace wx {

namespace {

// Format 2 added the world's clock and the parked ship's place on its turning planet.
constexpr const char* kHeader = "wormhole-xtrem position 2";
constexpr const char* kHeaderBeforeClock = "wormhole-xtrem position 1";

// Numbers are written with 17 significant digits: enough to read back the very same double.
std::string numbers(std::initializer_list<double> values) {
    std::string out;
    char buf[40];
    for (double v : values) {
        std::snprintf(buf, sizeof buf, " %.17g", v);
        out += buf;
    }
    return out;
}
std::string integers(std::initializer_list<long long> values) {
    std::string out;
    for (long long v : values) out += " " + std::to_string(v);
    return out;
}

// The values of a line, or false if there are not exactly `count` of them or one is not a number.
bool readNumbers(const std::string& text, size_t count, std::vector<double>& out) {
    out.clear();
    const char* p = text.c_str();
    while (true) {
        char* end = nullptr;
        const double v = std::strtod(p, &end);
        if (end == p) break;
        if (!std::isfinite(v)) return false;
        out.push_back(v);
        p = end;
    }
    while (*p == ' ' || *p == '\t' || *p == '\r') ++p;
    return *p == '\0' && out.size() == count;
}
bool readIntegers(const std::string& text, size_t count, std::vector<long long>& out) {
    out.clear();
    const char* p = text.c_str();
    while (true) {
        char* end = nullptr;
        const long long v = std::strtoll(p, &end, 10);
        if (end == p) break;
        out.push_back(v);
        p = end;
    }
    while (*p == ' ' || *p == '\t' || *p == '\r') ++p;
    return *p == '\0' && out.size() == count;
}

}  // namespace

std::string defaultSavePath() {
    std::string base;
#ifdef _WIN32
    if (const std::string appData = environment("APPDATA"); !appData.empty()) return appData + "/wormhole-xtrem/position.txt";
#endif
    if (const std::string data = environment("XDG_DATA_HOME"); !data.empty()) base = data;
    else if (const std::string home = environment("HOME"); !home.empty()) base = home + "/.local/share";
    else base = ".";
    return base + "/wormhole-xtrem/position.txt";
}

bool writeSave(const std::string& path, const SaveGame& s, std::string& error) {
    std::error_code ec;
    const std::filesystem::path file = fsPath(path);
    if (file.has_parent_path()) std::filesystem::create_directories(file.parent_path(), ec);
    std::ofstream out(fsPath(path), std::ios::trunc);
    if (!out) {
        error = "cannot write " + path;
        return false;
    }
    out << kHeader << "\n";
    out << "seed " << s.seed << "\n";
    out << "galaxy" << integers({s.galaxy.x, s.galaxy.y, s.galaxy.z}) << "\n";
    out << "position" << numbers({s.gal.x, s.gal.y, s.gal.z}) << "\n";
    out << "attitude" << numbers({s.rot.w, s.rot.x, s.rot.y, s.rot.z}) << "\n";
    out << "in_system " << (s.inSystem ? 1 : 0) << "\n";
    out << "star" << integers({s.star.cell.level, s.star.cell.x, s.star.cell.y, s.star.cell.z, s.star.index}) << "\n";
    out << "from_star_km" << numbers({s.sysKm.x, s.sysKm.y, s.sysKm.z}) << "\n";
    out << "on_foot " << (s.onFoot ? 1 : 0) << "\n";
    out << "facing" << numbers({s.footHeading.x, s.footHeading.y, s.footHeading.z, s.footPitch}) << "\n";
    out << "ship_parked " << (s.parked ? 1 : 0) << "\n";
    out << "ship_galaxy" << integers({s.parkedGalaxy.x, s.parkedGalaxy.y, s.parkedGalaxy.z}) << "\n";
    out << "ship_star" << integers({s.parkedStar.cell.level, s.parkedStar.cell.x, s.parkedStar.cell.y, s.parkedStar.cell.z, s.parkedStar.index, s.parkedPlanet}) << "\n";
    out << "ship_from_star_km" << numbers({s.parkedKm.x, s.parkedKm.y, s.parkedKm.z}) << "\n";
    out << "ship_attitude" << numbers({s.parkedRot.w, s.parkedRot.x, s.parkedRot.y, s.parkedRot.z}) << "\n";
    out << "settings" << numbers({s.throttle, s.exposure, s.chaseView ? 1.0 : 0.0}) << "\n";
    out << "clock" << numbers({s.clock}) << "\n";
    out << "ship_on_planet_km" << numbers({s.parkedBodyKm.x, s.parkedBodyKm.y, s.parkedBodyKm.z}) << "\n";
    out << "ship_on_planet_attitude" << numbers({s.parkedBodyRot.w, s.parkedBodyRot.x, s.parkedBodyRot.y, s.parkedBodyRot.z}) << "\n";
    out.flush();
    if (!out) {
        error = "cannot write " + path;
        return false;
    }
    return true;
}

bool readSave(const std::string& path, SaveGame& save, std::string& error) {
    std::ifstream in(fsPath(path));
    if (!in) {
        error = "no saved position at " + path;
        return false;
    }
    std::string line;
    if (!std::getline(in, line)) line.clear();
    line = line.substr(0, line.find('\r'));
    const bool beforeClock = line == kHeaderBeforeClock;
    if (line != kHeader && !beforeClock) {
        error = path + " is not a saved position of this version";
        return false;
    }
    std::map<std::string, std::string> values;
    while (std::getline(in, line)) {
        const size_t space = line.find(' ');
        if (space == std::string::npos || space == 0) continue;
        values[line.substr(0, space)] = line.substr(space + 1);
    }
    std::vector<double> d;
    std::vector<long long> n;
    auto fail = [&](const char* key) {
        error = std::string("the saved position has no valid '") + key + "' line";
        return false;
    };
    auto real = [&](const char* key, size_t count) { return values.count(key) && readNumbers(values[key], count, d); };
    auto whole = [&](const char* key, size_t count) { return values.count(key) && readIntegers(values[key], count, n); };
    SaveGame s;
    // The seed is unsigned and may use all 64 bits.
    if (!values.count("seed")) return fail("seed");
    {
        const std::string& text = values["seed"];
        char* end = nullptr;
        errno = 0;
        s.seed = std::strtoull(text.c_str(), &end, 10);
        if (end == text.c_str() || errno != 0 || text[0] == '-') return fail("seed");
    }
    if (!whole("galaxy", 3)) return fail("galaxy");
    s.galaxy = {n[0], n[1], n[2]};
    if (!real("position", 3)) return fail("position");
    s.gal = {d[0], d[1], d[2]};
    if (!real("attitude", 4)) return fail("attitude");
    s.rot = Quat{d[0], d[1], d[2], d[3]};
    if (!whole("in_system", 1)) return fail("in_system");
    s.inSystem = n[0] != 0;
    if (!whole("star", 5) || n[4] < 0) return fail("star");
    s.star = {{int32_t(n[0]), int32_t(n[1]), int32_t(n[2]), int32_t(n[3])}, uint32_t(n[4])};
    if (!real("from_star_km", 3)) return fail("from_star_km");
    s.sysKm = {d[0], d[1], d[2]};
    if (!whole("on_foot", 1)) return fail("on_foot");
    s.onFoot = n[0] != 0;
    if (!real("facing", 4)) return fail("facing");
    s.footHeading = {d[0], d[1], d[2]};
    s.footPitch = d[3];
    if (!whole("ship_parked", 1)) return fail("ship_parked");
    s.parked = n[0] != 0;
    if (!whole("ship_galaxy", 3)) return fail("ship_galaxy");
    s.parkedGalaxy = {n[0], n[1], n[2]};
    if (!whole("ship_star", 6) || n[4] < 0) return fail("ship_star");
    s.parkedStar = {{int32_t(n[0]), int32_t(n[1]), int32_t(n[2]), int32_t(n[3])}, uint32_t(n[4])};
    s.parkedPlanet = int(n[5]);
    if (!real("ship_from_star_km", 3)) return fail("ship_from_star_km");
    s.parkedKm = {d[0], d[1], d[2]};
    if (!real("ship_attitude", 4)) return fail("ship_attitude");
    s.parkedRot = Quat{d[0], d[1], d[2], d[3]};
    if (!real("settings", 3)) return fail("settings");
    s.throttle = d[0];
    s.exposure = d[1];
    s.chaseView = d[2] != 0.0;
    s.hasClock = !beforeClock;
    if (s.hasClock) {
        if (!real("clock", 1) || d[0] < 0) return fail("clock");
        s.clock = d[0];
        if (!real("ship_on_planet_km", 3)) return fail("ship_on_planet_km");
        s.parkedBodyKm = {d[0], d[1], d[2]};
        if (!real("ship_on_planet_attitude", 4)) return fail("ship_on_planet_attitude");
        s.parkedBodyRot = Quat{d[0], d[1], d[2], d[3]};
    }
    // An attitude must be a rotation.
    for (const Quat* q : {&s.rot, &s.parkedRot, &s.parkedBodyRot}) {
        const double norm = q->w * q->w + q->x * q->x + q->y * q->y + q->z * q->z;
        if (std::fabs(norm - 1.0) > 1e-3) return fail("attitude");
    }
    if (s.throttle <= 0 || s.exposure <= 0) return fail("settings");
    save = s;
    return true;
}

size_t KnownPlaceHash::operator()(const KnownPlace& k) const {
    return size_t(hashCombine(k.seed, uint64_t(k.galaxy.x), uint64_t(k.galaxy.y), uint64_t(k.galaxy.z), uint64_t(k.star.cell.level),
                              uint64_t(k.star.cell.x), uint64_t(k.star.cell.y), uint64_t(k.star.cell.z), uint64_t(k.star.index),
                              uint64_t(int64_t(k.planet))));
}

bool KnownPlaces::add(const KnownPlace& place) {
    bool added = false;
    if (place.planet >= 0) {
        KnownPlace system = place;
        system.planet = -1;
        added = add(system);
    }
    if (place.planet < -1 || places_.size() >= kMaxKnownPlaces || !set_.insert(place).second) return added;
    places_.push_back(place);
    return true;
}

bool KnownPlaces::knowsSystem(uint64_t seed, const GalaxyCell& galaxy, const StarId& star) const {
    return set_.count(KnownPlace{seed, galaxy, star, -1}) > 0;
}

bool KnownPlaces::knowsPlanet(uint64_t seed, const GalaxyCell& galaxy, const StarId& star, int planet) const {
    return set_.count(KnownPlace{seed, galaxy, star, planet}) > 0;
}

void KnownPlaces::clear() {
    places_.clear();
    set_.clear();
}

namespace {
constexpr const char* kKnownHeader = "wormhole-xtrem known 1";
}

std::string besideSavePath(const std::string& name) {
    const std::string save = defaultSavePath();
    const size_t cut = save.find_last_of("/\\");
    return (cut == std::string::npos ? std::string() : save.substr(0, cut + 1)) + name;
}

std::string defaultKnownPath() { return besideSavePath("known.txt"); }

bool writeKnownPlaces(const std::string& path, const KnownPlaces& known, std::string& error) {
    std::error_code ec;
    const std::filesystem::path file = fsPath(path);
    if (file.has_parent_path()) std::filesystem::create_directories(file.parent_path(), ec);
    std::ofstream out(fsPath(path), std::ios::trunc);
    if (!out) {
        error = "cannot write " + path;
        return false;
    }
    out << kKnownHeader << "\n";
    for (const KnownPlace& k : known.places())
        out << "known " << k.seed << integers({k.galaxy.x, k.galaxy.y, k.galaxy.z, k.star.cell.level, k.star.cell.x, k.star.cell.y,
                                               k.star.cell.z, k.star.index, k.planet})
            << "\n";
    out.flush();
    if (!out) {
        error = "cannot write " + path;
        return false;
    }
    return true;
}

bool readKnownPlaces(const std::string& path, KnownPlaces& known, std::string& error) {
    std::ifstream in(fsPath(path));
    if (!in) {
        error = "nothing known yet in " + path;
        return false;
    }
    std::string line;
    if (!std::getline(in, line) || line.substr(0, line.find('\r')) != kKnownHeader) {
        error = path + " is not a file of known places";
        return false;
    }
    KnownPlaces read;
    int number = 1;
    while (std::getline(in, line)) {
        ++number;
        line = line.substr(0, line.find('\r'));
        if (line.empty()) continue;
        std::istringstream fields(line);
        std::string word;
        KnownPlace k;
        long long index = -1;
        if (!(fields >> word) || word != "known" ||
            !(fields >> k.seed >> k.galaxy.x >> k.galaxy.y >> k.galaxy.z >> k.star.cell.level >> k.star.cell.x >> k.star.cell.y >>
              k.star.cell.z >> index >> k.planet) ||
            index < 0 || k.planet < -1 || !(fields >> std::ws).eof()) {
            error = path + ": line " + std::to_string(number) + " is damaged";
            return false;
        }
        k.star.index = uint32_t(index);
        read.add(k);
    }
    known = std::move(read);
    return true;
}

}  // namespace wx
