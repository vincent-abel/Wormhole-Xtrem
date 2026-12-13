// How the folk of another people (planet/peoples.h) move among themselves and react to a visitor,
// worked out on the CPU each frame before alien_renderer.cpp draws them.
//
// Each walker still follows the loop of its Walker, but from a place of its own beside it: it steps
// aside from those it meets, from the buildings, the things of the plaza and the parked ships, and
// slows down behind one who stands in its way. Those who stand in groups are spread out to the size of
// their bodies. Towards the pilot each has a temper drawn from its seed: most stop, turn and look, and
// some greet him with a gesture of their people; the shy step back when he comes too close; and all
// run from a ship that comes down near them, coming back once it is down. Each reaction may leave a
// cue, which the game turns into a soft call of that people.
#pragma once
#include <cstdint>
#include <vector>

#include "core/math.h"
#include "planet/site_obstacles.h"
#include "render/alien_meshes.h"

namespace wx {

enum class FolkMood : uint8_t {
    Calm = 0,     // about its business
    Watch,        // stopped, looking at the pilot
    Greet,        // a gesture of its people towards the pilot
    Shy,          // stepping back from a pilot who came too close
    Flee,         // running from a ship that comes down, or from the pilot
};

struct FolkPose {
    float x = 0, z = 0, heading = 0;   // site metres; radians from north towards east
    double walked = 0;                 // metres stepped: drives the legs
    float moving = 0;                  // 0 standing .. 1 at a walk .. up to 2 running
    float attention = 0;               // 0..1, turned to the pilot
    float gesture = 0;                 // 0..1 through its greeting
    float fear = 0;                    // 0..1, cowering
    float size = 1, seed = 0;          // of its body, 0..1 for its colours
    FolkMood mood = FolkMood::Calm;
};

enum class FolkCueKind : uint8_t { Greet, Startle };
struct FolkCue {
    FolkCueKind kind;
    People people;
    float x, z;        // where, site metres
    float distance;    // from the camera
    float right = 0, up = 0, ahead = 0;   // where from the camera: metres along its right, its up and its view
};

// What the folk react to, in the site's metres.
struct FolkSurroundings {
    dvec3 cameraM;
    dvec3 cameraRight{1, 0, 0}, cameraAhead{0, 0, 1};   // unit, in the site's axes: where the calls are heard from
    bool onFoot = false;
    bool shipHere = false;     // the player's ship is at this site: shipM and shipDir mean something
    dvec3 shipM;
    dvec3 shipDir{0, 0, 1};
};

class AlienFolk {
public:
    static constexpr double kSimulatedWithinM = 260.0;   // further from the camera they keep to their loops
    static constexpr double kCueWithinM = 45.0;          // no call is heard from further

    void setSite(const Site& site, const std::vector<AlienShipPlan>& ships);
    // Moves everyone to `time`; a jump back or of more than half a second is not played through.
    void update(double time, const FolkSurroundings& around);
    const std::vector<FolkPose>& poses() const { return poses_; }
    // The cues since the last call.
    void takeCues(std::vector<FolkCue>& out);

    // The two discs a body is seen as, along its heading (the Oomri are long), and their radius.
    double bodyRadius() const { return radius_; }
    double bodyReach() const { return reach_; }
    // Signed clearance of a body standing at (x, z) facing `heading` from every footprint of the site.
    double clearance(double x, double z, double heading, double size = 1.0) const;
    const std::vector<Walker>& walkers() const { return walkers_; }

private:
    struct State {
        double clock = 0, stepped = 0;
        double ox = 0, oz = 0;          // where it stands from its loop
        double attention = 0, fear = 0, gesture = 0;
        double heading = 0;
        double moodSince = 0, watched = 0;
        double fromX = 0, fromZ = 0;    // what it runs from or steps back from
        float temper = 0;               // 0..1: < 0.3 shy, > 0.55 greets
        bool greeted = false;
        FolkMood mood = FolkMood::Calm;
    };
    void spreadStanding();
    double pushOut(double x, double z, double heading, double size, double& px, double& pz) const;

    People people_ = People::Human;
    std::vector<Walker> walkers_;
    std::vector<State> states_;
    std::vector<FolkPose> poses_;
    std::vector<FolkCue> cues_;
    SiteObstacles ground_{6.0};
    double radius_ = 0.8, reach_ = 0.0;
    double lastTime_ = -1, lastCue_ = -1e9;
    dvec3 lastShip_;
    bool hadShip_ = false;
    std::vector<std::pair<uint64_t, uint32_t>> grid_;   // walkers by cell of 4 m
};

}  // namespace wx
