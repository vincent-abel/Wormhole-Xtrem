// Between the game and its save: what is written comes from a few small pieces the game hands over
// (the ship, the place, the parked ship, the time), and what is read goes back as a plan of what to
// restore, which the game then gives to its parts. SaveGame (game/savegame.h) stays the one format;
// nothing here reads or changes the game itself, so the conversion can be tested on its own.
//
// Adding a field to the save (fuel, cargo, ...):
//   1. a member of SaveGame, with the value a save written before it should load as;
//   2. a member of the piece it belongs to here (or a new piece), copied in captureSave and given
//      back, checked or clamped, in restoreSave;
//   3. one line written in writeSave, and read in readSave only when present: a missing line keeps
//      the default, so that the saves written before it still load. The header does not change, and
//      an older game ignores the line it does not know.
#pragma once

#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "core/math.h"
#include "galaxy/galaxy.h"
#include "galaxy/system.h"
#include "galaxy/universe.h"
#include "game/savegame.h"

namespace wx {

// The ship: where it is in its galaxy, which way it points, and the pilot's settings.
struct SavedShip {
    dvec3 gal;                    // light-years, in the frame of the galaxy
    Quat rot;
    double throttle = 1.0, exposure = 1.0;
    bool chaseView = true;
};

// Where the pilot is: the universe, the galaxy, the system and, on foot, which way he looks.
struct SavedPlace {
    uint64_t seed = 0;
    GalaxyCell galaxy;
    bool inSystem = false;
    StarId star;                  // the system and the position in it, when in one
    dvec3 sysKm;
    bool onFoot = false;
    dvec3 footHeading{0, 0, -1};
    double footPitch = 0;
};

// The ship left on the ground: in the frame of its system, and from the centre of its planet in
// that planet's own turning frame.
struct SavedParking {
    bool valid = false;
    GalaxyCell galaxy;
    StarId system;
    int planet = 0;
    dvec3 posKm;
    Quat rot;
    dvec3 bodyKm;
    Quat bodyRot;
};

// The time: the world's clock, in game seconds.
struct SavedTime {
    double clock = 0;
};

// The save of the game as these pieces describe it.
SaveGame captureSave(const SavedShip& ship, const SavedPlace& place, const SavedParking& parked, const SavedTime& time);

// The world the game is in when a save is loaded: a galaxy already built is kept, not built again.
struct LoadingInto {
    uint64_t seed = 0;
    GalaxyCell galaxy;
    std::shared_ptr<const Galaxy> galaxyModel;
    bool sharedClock = false;     // the clock is a server's: the save does not set it
};

// What a save puts back.
struct SaveRestore {
    Universe universe{0};
    bool newUniverse = false;                  // its seed is not the one loaded
    GalaxyDesc galaxy;
    std::shared_ptr<const Galaxy> galaxyModel;
    bool newGalaxy = false;                    // the galaxy (or the universe) is not the one loaded
    SavedShip ship;                            // attitude made a rotation, settings in their range
    // The parked ship, with its place on its planet: as saved or, for a save made before planets
    // turned, worked out from where its planet stood (not valid when that planet does not exist).
    SavedParking parked;
    std::optional<double> clock;               // the game's own clock goes back to this
    // The system the pilot is in, when he is in one.
    struct System {
        StarId id;
        Star star{};
        dvec3 starPos;                         // light-years, in the frame of the galaxy
        dvec3 sysKm;
        bool onFoot = false;                   // asked: only on the ground of a world one can stand on
        dvec3 footHeading;                     // made a direction
        double footPitch = 0;                  // in its range
        // The clock is not the save's (a server's, or the save has none): the planets have turned
        // since its positions were taken, and take along what stands on them.
        bool planetsTurned = false;
        std::optional<double> savedClock;      // when the save's positions were taken; none: planets standing still
        // How each planet was turned when the save's positions were taken.
        std::vector<Quat> spinsAtSave(const std::vector<Planet>& planets) const;
    };
    std::optional<System> system;
};

// Works out what a save puts back in the world `into`. False, with `error` saying why, when it
// names a galaxy or a star that does not exist: then nothing should change.
bool restoreSave(const SaveGame& save, const LoadingInto& into, SaveRestore& out, std::string& error);

// Where saves go: the file chosen (--save-file), or the default one when none was.
std::string savePathFor(const std::string& chosen);

}  // namespace wx
