// The tutorial, learnt by doing: lessons made of small steps, each a thing to do in the game itself.
// A step says what to do, with the keys as they are bound, and watches the game until it is done; then
// the next one comes. The game sets the scene of each lesson, in a universe apart (game_training.cpp).
//
// The module knows nothing of the world: it is told each frame what the pilot is doing
// (TrainingSituation) and judges from that alone.
#pragma once

#include <string>
#include <vector>

#include "core/math.h"
#include "game/settings.h"

namespace wx {

enum class Lesson { Flying, Landing, Scanning, Gathering, Building, Gates, Count };
constexpr int kLessonCount = int(Lesson::Count);
const char* lessonTitle(Lesson lesson);
const char* lessonAbout(Lesson lesson);      // in a few words, for the menu

enum class Step {
    Turn, Thrust, Boost, View, TargetWorld, Jump,
    Descend, StepOut, Walk, CallShip, Board, TakeOff,
    OpenDScan, LaunchProbes, FirstScan, CentreProbes, LockEnergy, JumpToEnergy,
    TakeCore, TakeThree,
    Mine, Claim, OpenBuild, Place, PlaceOther, CloseBuild,
    OpenConsole, SetCores, OpenAgain, Dial, WalkThrough,
};
const std::vector<Step>& lessonSteps(Lesson lesson);

// What the pilot is doing, as the steps need to know it.
struct TrainingSituation {
    Quat rot;                        // where the ship points, or the eyes on foot
    bool onFoot = false;
    bool landed = false;
    bool chaseView = true;
    double thrust = 0;               // 0..1
    double boost = 0;                // 0..1, how much of the ten-times speed
    double altitudeKm = 1e30;
    double walkedM = 0;              // in all
    int nearPlanet = -1;
    bool otherWorldTargeted = false; // a planet that is not the one the ship is at
    bool inHyperspace = false;
    bool shipComing = false;         // called, still in the air
    bool dscanOpen = false;
    bool probesOut = false;
    int scans = 0;                   // results there are to see, of the last scan
    bool centred = false;            // the probes stand on a signature
    int energyLock = 0;              // the best lock on energy cores in this system, per cent
    bool atEnergy = false;           // near the world that holds them
    int cores = 0;                   // in the hold
    double materials = 0;
    int parcels = 0, structures = 0;
    int prefab = 0;
    bool building = false;
    bool console = false;            // open
    bool gateLit = false;
    int gateCores = 0;               // set in the gate so far
    int signs = 0;                   // typed at the console
    bool dialling = false;           // the gate turns, or is open
    bool inTunnel = false;           // between two gates
};

enum class TrainingEvent { None, StepDone, LessonDone };

class Training {
public:
    void begin(Lesson lesson);
    void stop() { active_ = false; }
    bool active() const { return active_; }
    Lesson lesson() const { return lesson_; }
    bool finished() const { return active_ && index_ >= int(lessonSteps(lesson_).size()); }   // the lesson's last step is done
    int stepIndex() const { return index_; }
    // How far the current step is, 0 to 1.
    double progress() const { return progress_; }

    TrainingEvent update(double dt, const TrainingSituation& at);
    TrainingEvent skip();            // leaves the current step as it is

private:
    double measure(double dt, const TrainingSituation& at);
    TrainingEvent next();

    bool active_ = false;
    Lesson lesson_ = Lesson::Flying;
    int index_ = 0;
    bool fresh_ = true;              // the step has not seen a situation yet
    TrainingSituation from_, last_;  // as the step began, and a frame ago
    double done_ = 0;                // what is counted over the step: radians, seconds or metres
    bool jumped_ = false;
    double progress_ = 0;
    double held_ = 0;                // seconds since the step was done: it is shown ticked a moment
};

// What the panel of the tutorial says of a step: what to do, then how, with the keys of `settings`.
struct StepText {
    std::string what;
    std::vector<std::string> how;
};
StepText stepText(Step step, const Settings& settings);

}  // namespace wx
