// A saved position: where the pilot is, in which galaxy of which universe, and where the ship was
// left. It is written as a small text file, one named value per line, that can be read, copied and
// shared: the seed and the coordinates are enough to find the same place again.
#pragma once
#include <cstdint>
#include <string>
#include <unordered_set>
#include <vector>

#include "core/math.h"
#include "galaxy/galaxy.h"
#include "galaxy/universe.h"

namespace wx {

struct SaveGame {
    uint64_t seed = 0;            // seed of the universe
    GalaxyCell galaxy;            // universe cell of the galaxy the pilot is in
    dvec3 gal;                    // position in that galaxy's frame, light-years
    Quat rot;                     // attitude of the ship (or of the pilot's last flight)
    bool inSystem = false;
    StarId star;                  // the system, when in one
    dvec3 sysKm;                  // position relative to its star, kilometres
    bool onFoot = false;
    dvec3 footHeading{0, 0, -1};  // which way the walker faces
    double footPitch = 0;
    bool parked = false;          // the ship was left on the ground somewhere
    GalaxyCell parkedGalaxy;
    StarId parkedStar;
    int parkedPlanet = 0;
    dvec3 parkedKm;
    Quat parkedRot;
    double throttle = 1.0, exposure = 1.0;
    bool chaseView = true;
    // Planets turn (see galaxy/spin.h): the positions above are those of the moment the world's
    // clock read `clock`, in game seconds. A save written before planets turned has no clock
    // (hasClock is false, and clock is 0): its positions are those of planets that stand still.
    double clock = 0;
    bool hasClock = true;
    // The parked ship from the centre of its planet, in that planet's own turning frame: where it
    // stands on the ground whatever the hour. Only in saves that have a clock.
    dvec3 parkedBodyKm;
    Quat parkedBodyRot;
};

// Where positions are saved unless told otherwise: wormhole-xtrem/position.txt in the user's data
// directory ($XDG_DATA_HOME, or .local/share in the home directory).
std::string defaultSavePath();
// A file beside the default save (the known places, the bookmarks), written with the same separators
// as the save's own path (on Windows, the APPDATA part keeps its own separators).
std::string besideSavePath(const std::string& name);

// Writes a save, creating the directory if needed. Returns false and sets `error` on failure.
bool writeSave(const std::string& path, const SaveGame& save, std::string& error);
// Reads one back, exactly as it was written. Returns false and sets `error` when the file is
// missing, incomplete or not a save. Saves of the format before planets turned are read too.
bool readSave(const std::string& path, SaveGame& save, std::string& error);

// What the pilot has found out, in every universe: the systems and worlds whose secrets (their
// gate, their civilization, their city, their immutable code) a probe locked at 100 %, or that he
// went to. Until then only what a telescope tells is shown. It is kept beside the saved position,
// one place per line, and written as soon as something new is found, so that it survives a restart.
struct KnownPlace {
    uint64_t seed = 0;       // the universe
    GalaxyCell galaxy;
    StarId star;
    int planet = -1;         // index of the world in its system, or -1 for the system itself
    bool operator==(const KnownPlace& o) const {
        return seed == o.seed && galaxy == o.galaxy && star == o.star && planet == o.planet;
    }
};
struct KnownPlaceHash {
    size_t operator()(const KnownPlace& k) const;
};

class KnownPlaces {
public:
    // Adds a place; a world brings its system along. True when something was new.
    bool add(const KnownPlace& place);
    bool knowsSystem(uint64_t seed, const GalaxyCell& galaxy, const StarId& star) const;
    bool knowsPlanet(uint64_t seed, const GalaxyCell& galaxy, const StarId& star, int planet) const;
    const std::vector<KnownPlace>& places() const { return places_; }
    void clear();

private:
    std::vector<KnownPlace> places_;     // in the order found
    std::unordered_set<KnownPlace, KnownPlaceHash> set_;
};

constexpr size_t kMaxKnownPlaces = 100000;

// Where they are kept unless told otherwise: known.txt beside the saved position.
std::string defaultKnownPath();
bool writeKnownPlaces(const std::string& path, const KnownPlaces& known, std::string& error);
// Reads the file back. False, with `known` left as it was, when it is missing or damaged.
bool readKnownPlaces(const std::string& path, KnownPlaces& known, std::string& error);

}  // namespace wx
