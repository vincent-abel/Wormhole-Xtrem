#include "game/training.h"

#include <algorithm>
#include <cmath>

#include "world/gameplay.h"

namespace wx {

namespace {

constexpr double kTurnRad = 0.7;            // to have turned the ship
constexpr double kThrustS = 2.0;            // seconds of engine
constexpr double kBoostS = 1.5;
constexpr double kWalkM = 25.0;
constexpr double kMineUnits = 10.0;
constexpr double kTakeOffKm = 0.05;
constexpr double kTickedS = 1.2;            // how long a step done is shown before the next

double share(double done, double wanted) { return clampd(done / wanted, 0.0, 1.0); }
double yes(bool b) { return b ? 1.0 : 0.0; }

double angleBetween(const Quat& a, const Quat& b) {
    const double d = std::fabs(a.w * b.w + a.x * b.x + a.y * b.y + a.z * b.z);
    return 2.0 * std::acos(std::min(d, 1.0));
}

}  // namespace

const char* lessonTitle(Lesson lesson) {
    static const char* const names[kLessonCount] = {"Flying", "Landing and walking", "Scanning", "Energy cores", "Building", "Ring gates"};
    return names[int(lesson)];
}

const char* lessonAbout(Lesson lesson) {
    static const char* const about[kLessonCount] = {"steer, target, jump", "touch down, step out", "probes and signatures", "pick them up",
                                                    "mine, claim, build", "light one, dial, cross"};
    return about[int(lesson)];
}

const std::vector<Step>& lessonSteps(Lesson lesson) {
    static const std::vector<Step> steps[kLessonCount] = {
        {Step::Turn, Step::Thrust, Step::Boost, Step::View, Step::TargetWorld, Step::Jump},
        {Step::Descend, Step::StepOut, Step::Walk, Step::CallShip, Step::Board, Step::TakeOff},
        {Step::OpenDScan, Step::LaunchProbes, Step::FirstScan, Step::CentreProbes, Step::LockEnergy, Step::JumpToEnergy},
        {Step::TakeCore, Step::TakeThree},
        {Step::Mine, Step::Claim, Step::OpenBuild, Step::Place, Step::PlaceOther, Step::CloseBuild},
        {Step::OpenConsole, Step::SetCores, Step::OpenAgain, Step::Dial, Step::WalkThrough},
    };
    return steps[int(lesson)];
}

void Training::begin(Lesson lesson) {
    active_ = true;
    lesson_ = lesson;
    index_ = 0;
    fresh_ = true;
    progress_ = held_ = 0;
}

// How far the current step is. What can only be told from one frame to the next is added up in done_.
double Training::measure(double dt, const TrainingSituation& at) {
    switch (lessonSteps(lesson_)[size_t(index_)]) {
        case Step::Turn: return share(done_ += angleBetween(at.rot, last_.rot), kTurnRad);
        case Step::Thrust: return share(done_ += at.thrust > 0.3 ? dt : 0.0, kThrustS);
        case Step::Boost: return share(done_ += at.thrust > 0.3 && at.boost > 0.3 ? dt : 0.0, kBoostS);
        case Step::View: return yes(at.chaseView != from_.chaseView);
        case Step::TargetWorld: return yes(at.otherWorldTargeted);
        case Step::Jump:
            jumped_ = jumped_ || at.inHyperspace;
            return yes(jumped_ && !at.inHyperspace);
        case Step::Descend: return at.landed ? 1.0 : 0.95 * share(from_.altitudeKm - at.altitudeKm, std::max(from_.altitudeKm, 1e-6));
        case Step::StepOut: return yes(at.onFoot);
        case Step::Walk: return share(at.walkedM - from_.walkedM, kWalkM);
        case Step::CallShip:
            jumped_ = jumped_ || at.shipComing;
            return yes(jumped_ && !at.shipComing);
        case Step::Board: return yes(!at.onFoot);
        case Step::TakeOff: return at.onFoot || at.landed ? 0.0 : share(at.altitudeKm, kTakeOffKm);
        case Step::OpenDScan: return yes(at.dscanOpen);
        case Step::LaunchProbes: return yes(at.probesOut);
        case Step::FirstScan: return yes(at.scans > 0);
        case Step::CentreProbes: return yes(at.centred);
        case Step::LockEnergy: return share(at.energyLock, 100.0);
        case Step::JumpToEnergy: return yes(at.atEnergy && !at.inHyperspace);
        case Step::TakeCore: return yes(at.cores >= 1);
        case Step::TakeThree: return share(at.cores, play::kCoresPerGate);
        case Step::Mine: return share(at.materials - from_.materials, kMineUnits);
        case Step::Claim: return yes(at.parcels > 0);
        case Step::OpenBuild: return yes(at.building);
        case Step::Place: return yes(at.structures > 0);
        case Step::PlaceOther: return yes(at.structures > from_.structures) * 0.5 + yes(at.structures > from_.structures && at.prefab != from_.prefab) * 0.5;
        case Step::CloseBuild: return yes(!at.building);
        case Step::OpenConsole: return yes(at.console || at.gateLit);
        case Step::SetCores: return at.gateLit ? 1.0 : 0.95 * share(at.gateCores, play::kCoresPerGate);
        case Step::OpenAgain: return yes(at.console || at.dialling);
        case Step::Dial: return at.dialling ? 1.0 : 0.95 * share(at.signs, 7.0);
        case Step::WalkThrough:
            jumped_ = jumped_ || at.inTunnel;
            return yes(jumped_ && !at.inTunnel);
    }
    return 0.0;
}

TrainingEvent Training::update(double dt, const TrainingSituation& at) {
    if (!active_ || finished()) return TrainingEvent::None;
    if (held_ > 0) {
        held_ -= dt;
        last_ = at;
        return held_ <= 0 ? next() : TrainingEvent::None;
    }
    if (fresh_) {
        fresh_ = false;
        from_ = last_ = at;
        done_ = 0;
        jumped_ = false;
    }
    progress_ = measure(dt, at);
    last_ = at;
    if (progress_ < 1.0) return TrainingEvent::None;
    held_ = kTickedS;
    return TrainingEvent::StepDone;
}

TrainingEvent Training::skip() { return active_ && !finished() ? next() : TrainingEvent::None; }

TrainingEvent Training::next() {
    ++index_;
    fresh_ = true;
    progress_ = held_ = 0;
    return finished() ? TrainingEvent::LessonDone : TrainingEvent::None;
}

StepText stepText(Step step, const Settings& settings) {
    auto k = [&](Action a) { return keyName(settings.key[int(a)]); };
    switch (step) {
        case Step::Turn:
            return {"Turn the ship", {"Hold the right mouse button and move the", "mouse, or use the arrows."}};
        case Step::Thrust:
            return {"Start the engines", {"Hold " + k(Action::Forward) + " to fly ahead. The speed follows the", "distance to the nearest thing."}};
        case Step::Boost:
            return {"Go ten times faster", {"Hold " + k(Action::Fast) + " and " + k(Action::Forward) + " together."}};
        case Step::View:
            return {"Change the view", {k(Action::View) + " switches between the cockpit and the", "chase view."}};
        case Step::TargetWorld:
            return {"Target another world", {"Click one, or press its number: the labels", "1 to 9 are the planets of this system."}};
        case Step::Jump:
            return {"Jump to it", {k(Action::Jump) + " starts the hyperdrive. A jump takes fuel:", "see the gauge at the top left."}};
        case Step::Descend:
            return {"Land", {"Hold " + k(Action::Down) + " to go down until the ship stands on", "the ground. " + k(Action::LevelHorizon) + " levels it."}};
        case Step::StepOut:
            return {"Leave the ship", {"Press " + k(Action::Interact) + "."}};
        case Step::Walk:
            return {"Walk a little", {k(Action::Forward) + ", " + k(Action::Left) + ", " + k(Action::Back) + " and " + k(Action::Right) + " walk, " + k(Action::Fast) + " runs. Look round", "with the right mouse button or the arrows."}};
        case Step::CallShip:
            return {"Call the ship", {k(Action::CallShip) + " brings it to you, wherever it is."}};
        case Step::Board:
            return {"Board it", {"Walk up to the ship and press " + k(Action::Interact) + "."}};
        case Step::TakeOff:
            return {"Take off", {"Hold " + k(Action::Up) + " to rise."}};
        case Step::OpenDScan:
            return {"Open the directional scanner", {k(Action::DScan) + " lists what gives a signal in this system.", "Something here holds energy cores."}};
        case Step::LaunchProbes:
            return {"Launch the probes", {k(Action::Probes) + " sends four of them round the ship."}};
        case Step::FirstScan:
            return {"Scan", {k(Action::ProbeScan) + " scans with them. It takes a few seconds."}};
        case Step::CentreProbes:
            return {"Centre the probes", {k(Action::ProbeNext) + " moves them onto the next signature", "found. Stop on an energy signature."}};
        case Step::LockEnergy:
            return {"Lock the energy signature at 100 %", {"With the probes on it: one step tighter (" + k(Action::ProbeTighter) + "), scan", "(" + k(Action::ProbeScan) + "), and again. Nothing within reach: wider", "(" + k(Action::ProbeWider) + "). Another signature: " + k(Action::ProbeNext)}};
        case Step::JumpToEnergy:
            return {"Go to that world", {"What has just been locked is targeted:", k(Action::Jump) + " jumps there."}};
        case Step::TakeCore:
            return {"Pick up the energy core", {"Walk to the blue crystal and press " + k(Action::Interact) + "."}};
        case Step::TakeThree:
            return {"Find two more", {"Look round for the blue marks and go to them;", k(Action::Fast) + " runs. A gate takes three cores."}};
        case Step::Mine:
            return {"Mine some ore", {"Walk to the rock and hold " + k(Action::Interact) + ". Everything you", "build takes materials."}};
        case Step::Claim:
            return {"Claim this land", {k(Action::ClaimParcel) + " makes a parcel of yours round you."}};
        case Step::OpenBuild:
            return {"Open build mode", {"Press " + k(Action::BuildMode) + ". The green shape is where the piece", "would stand."}};
        case Step::Place:
            return {"Place a piece", {"Aim at the ground and click. Red means it", "does not fit there."}};
        case Step::PlaceOther:
            return {"Place another kind of piece", {"The wheel, or - and =, choose it. Q and R turn", "it, M changes its material. Then click."}};
        case Step::CloseBuild:
            return {"Leave build mode", {k(Action::BuildMode) + " again. What you build stays."}};
        case Step::OpenConsole:
            return {"Go to the console of the gate", {"This gate is dormant. Walk to the console in", "front of the ring and press " + k(Action::Interact) + "."}};
        case Step::SetCores:
            return {"Set three energy cores", {"Enter sets one, or click the button. The", "third one wakes the gate for good."}};
        case Step::OpenAgain:
            return {"Open the console again", {"The gate is lit: it can dial now. Press " + k(Action::Interact), "at the console."}};
        case Step::Dial:
            return {"Dial an address", {"Click one of the gates you have found, or", "type its seven signs."}};
        case Step::WalkThrough:
            return {"Walk through", {"Wait for the surface to settle, go round the", "console and walk into the ring. If it closes,", "dial again."}};
    }
    return {};
}

}  // namespace wx
