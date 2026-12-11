// The tutorial on its own: each lesson is gone through by a pilot who does what it asks.
#include "game/training.h"

#include <cstdio>
#include <set>
#include <string>

#include "world/gameplay.h"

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

// What the pilot does for a step, a tenth of a second at a time.
void act(Step step, TrainingSituation& at, int tick) {
    switch (step) {
        case Step::Turn: at.rot = Quat::axisAngle({0, 1, 0}, tick * 0.05); break;
        case Step::Thrust: at.thrust = 1; break;
        case Step::Boost: at.thrust = at.boost = 1; break;
        case Step::View: at.chaseView = false; break;
        case Step::TargetWorld: at.otherWorldTargeted = true; break;
        case Step::Jump: at.inHyperspace = tick < 10; break;
        case Step::Descend:
            at.altitudeKm = std::max(0.0, at.altitudeKm - 0.01);
            at.landed = at.altitudeKm <= 0;
            break;
        case Step::StepOut: at.onFoot = true; at.landed = false; break;
        case Step::Walk: at.walkedM += 0.5; break;
        case Step::CallShip: at.shipComing = tick < 10; break;
        case Step::Board: at.onFoot = false; at.landed = true; break;
        case Step::TakeOff: at.landed = false; at.altitudeKm += 0.01; break;
        case Step::OpenDScan: at.dscanOpen = true; break;
        case Step::LaunchProbes: at.probesOut = true; break;
        case Step::FirstScan: at.scans = 3; break;
        case Step::CentreProbes: at.centred = true; break;
        case Step::LockEnergy: at.energyLock = std::min(100, at.energyLock + 10); break;
        case Step::JumpToEnergy: at.atEnergy = true; break;
        case Step::TakeCore: at.cores = 1; break;
        case Step::TakeThree: at.cores = std::min(play::kCoresPerGate, at.cores + 1); break;
        case Step::Mine: at.materials += 0.5; break;
        case Step::Claim: at.parcels = 1; break;
        case Step::OpenBuild: at.building = true; break;
        case Step::Place: at.structures = 1; break;
        case Step::PlaceOther: at.prefab = 3; at.structures = 2; break;
        case Step::CloseBuild: at.building = false; break;
        case Step::OpenConsole: at.console = true; break;
        case Step::SetCores:
            at.gateCores = std::min(play::kCoresPerGate, at.gateCores + 1);
            at.gateLit = at.gateCores == play::kCoresPerGate;
            at.console = !at.gateLit;
            break;
        case Step::OpenAgain: at.console = true; break;
        case Step::Dial: at.signs = std::min(7, at.signs + 1); at.dialling = at.signs == 7; break;
        case Step::WalkThrough: at.inTunnel = tick < 10; break;
    }
}

}  // namespace

int main() {
    std::set<std::string> said;
    for (int l = 0; l < kLessonCount; ++l) {
        const Lesson lesson = Lesson(l);
        CHECK(!lessonSteps(lesson).empty() && std::string(lessonTitle(lesson)).size() > 2);
        TrainingSituation at;
        at.altitudeKm = 0.12;
        Training t;
        CHECK(!t.active() && t.update(0.1, at) == TrainingEvent::None);
        t.begin(lesson);
        // Nothing is done by waiting.
        for (int i = 0; i < 100; ++i) CHECK(t.update(0.1, at) == TrainingEvent::None);
        CHECK(t.stepIndex() == 0 && t.progress() < 1.0);
        for (const Step step : lessonSteps(lesson)) {
            CHECK(said.insert(stepText(step, Settings()).what).second);
            const int index = t.stepIndex();
            t.update(0.1, at);          // the step begins
            bool ticked = false;
            int tick = 0;
            for (; tick < 300 && t.stepIndex() == index; ++tick) {
                if (!ticked) act(step, at, tick);
                ticked = t.update(0.1, at) == TrainingEvent::StepDone || ticked;
            }
            CHECK(ticked && t.stepIndex() == index + 1);
        }
        CHECK(t.finished() && t.skip() == TrainingEvent::None);
    }
    // A step can be skipped; the last one ends the lesson.
    Training t;
    t.begin(Lesson::Gathering);
    CHECK(t.skip() == TrainingEvent::None && t.stepIndex() == 1);
    CHECK(t.skip() == TrainingEvent::LessonDone && t.finished() && t.active());
    t.stop();
    CHECK(!t.active() && !t.finished());
    // The keys are the player's own.
    Settings s;
    s.key[int(Action::Jump)] = 'K';
    CHECK(stepText(Step::Jump, s).how[0].rfind("K starts", 0) == 0);
    if (failures) {
        std::printf("%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("training: all checks passed\n");
    return 0;
}
