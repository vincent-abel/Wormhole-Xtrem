// The tutorial (game/training.h) on the game's side: the universe apart it is played in, the scene of
// each lesson, and what it is told of the pilot.
//
// The pilot's own game is set aside, whole, when the tutorial starts: where he was, what he holds and
// has built, what he knows. Nothing of the tutorial is ever written; leaving it puts everything back.
#include "game/game.h"

namespace wx {

namespace {

// The lessons are always played in the same universe, so that what they need is always there.
constexpr uint64_t kTutorialSeed = 42;
constexpr double kDescendFromKm = 0.12;       // the landing lesson begins that high over the plaza
constexpr double kNearWorldRadii = 10.0;      // at a world: closer than this

}  // namespace

void Game::startLesson(Lesson lesson) {
    startWorld();
    closeMenu();
    if (hole_.falling() || gate_.transit() > 0) {
        notify("The tutorial has to wait: the ship is on its way through a hole in space");
        return;
    }
    showLoading("Preparing the lesson");
    if (!ownGame_) {
        net_.disconnect();
        coreAsked_ = false;
        const SaveGame save = currentSave();
        saveProgress(true);
        ownGame_ = OwnGame{save, std::move(progress_), std::move(known_), knownPath_, opt_.planetType, opt_.playRules};
        knownPath_.clear();
        opt_.playRules = true;
    }
    training_.stop();
    progress_ = Progress();
    known_ = KnownPlaces();
    SaveGame s;
    s.seed = kTutorialSeed;
    const double radius = Universe(kTutorialSeed).home().params.radius;
    s.gal = {radius * (26.0 / 60.0), 20.0, radius * 0.005};
    s.rot = quatLookAt(dvec3(-1, 0, 0), dvec3(0, 1, 0));
    std::string error;
    if (!applySave(s, error)) {
        notify("No tutorial: " + error);
        endTutorial();
        return;
    }
    followProgress();
    scanner_.startOver();
    bookmarks_.close();
    gateMessageTime_ = noticeTime_ = -1e9;
    camYaw_ = camPitch_ = 0;
    flyVel_ = {};
    boostLevel_ = 0;
    try {
        placeLesson(lesson);
    } catch (const std::exception& e) {
        notify(std::string("No tutorial: ") + e.what());
        endTutorial();
        return;
    }
    lastRot_ = rot_;
    syncCurrentPlanetState();
    training_.begin(lesson);
}

// Where each lesson is played, and what the pilot has for it.
void Game::placeLesson(Lesson lesson) {
    opt_.planetType.clear();
    switch (lesson) {
        case Lesson::Flying: startInSolarSystem(); break;
        case Lesson::Landing:
        case Lesson::Scanning: {
            opt_.planetType = "city";
            placeScene("city");
            onFoot_ = false;
            parked_ = {};
            int world = sitePlanet_;
            if (lesson == Lesson::Landing) {
                // Over the plaza, its open ground below.
                const dvec3 dir = landingDirection(world);
                const Planet& p = system_.planets[size_t(world)];
                sysKm_ = p.posKm + dir * (p.radiusKm + planets_->ground(world)->surfaceHeight(dir) + kDescendFromKm);
                rot_ = landingView(world, dir);
                markKnown(frame_.cell, system_.id, world);
            } else {
                // In orbit of a world that has no cores: they are for the probes to find.
                std::vector<bool> holds(system_.planets.size(), false);
                for (const ResourceNode& n : systemResources(system_, frame_.cell, hubPlanetKey(), false))
                    if (n.core()) holds[size_t(n.planet)] = true;
                for (size_t i = 0; i < holds.size(); ++i)
                    if (!holds[i] && isLandable(system_.planets[i].type)) world = int(i);
                const Planet& p = system_.planets[size_t(world)];
                const dvec3 sunDir = normalize(-p.posKm), side = normalize(cross(sunDir, dvec3(0, 1, 0)));
                sysKm_ = p.posKm + (sunDir * 2.4 + side * 1.5 + dvec3(0, 0.7, 0)) * p.radiusKm;
                rot_ = quatLookAt(p.posKm - sysKm_, dvec3(0, 1, 0));
            }
            gal_ = system_.starPos + sysKm_ / kLyKm;
            referenceDistanceLy(&nearPlanet_, &altitudeKm_);
            break;
        }
        case Lesson::Gathering:
        case Lesson::Building:
            placeResourceScene(lesson == Lesson::Gathering ? ResourceKind::Core : ResourceKind::Deposit, play::kCoresPerGate);
            // They are marked from the start: the probes are another lesson.
            for (const GroundNode& n : gathering_.nodes())
                if (n.node.planet == nearPlanet_) progress_.here().notes[currentPlanetKey()][n.node.id].seen = true;
            if (lesson == Lesson::Building) hold().materials = 40.0;
            break;
        case Lesson::Gates: {
            opt_.planetType = "city";
            placeScene("city");
            hold().cores = play::kCoresPerGate;
            GateAddress there;
            CellKey cell;
            GateWorld world;
            if (tourDestination(there) && decodeGateAddress(there, cell) && gateWorldOfCell(*galaxy_, cell, world)) markKnown(frame_.cell, world.star, world.planet);
            break;
        }
        case Lesson::Count: break;
    }
}

// Back to the pilot's own game, as he left it.
void Game::endTutorial() {
    if (!ownGame_) return;
    OwnGame own = std::move(*ownGame_);
    ownGame_.reset();
    training_.stop();
    progress_ = std::move(own.progress);
    known_ = std::move(own.known);
    knownPath_ = own.knownPath;
    opt_.planetType = own.planetType;
    opt_.playRules = own.playRules;
    builder_.clear();            // what stands on the worlds is read again from his progress
    showLoading("Back to your game");
    std::string error;
    if (applySave(own.save, error)) notify("Back to your own game");
    else notify("Your game could not be taken up again: " + error);
    naming_.clear();
    scanner_.startOver();
}

void Game::nextInTutorial() {
    if (!training_.active()) return;
    if (!training_.finished()) tellTraining(training_.skip());
    else if (const int next = int(training_.lesson()) + 1; next < kLessonCount) startLesson(Lesson(next));
    else endTutorial();
}

void Game::updateTraining(double dt) {
    if (training_.active()) tellTraining(training_.update(dt, trainingSituation()));
}

void Game::tellTraining(TrainingEvent event) {
    // For scripted checks (--lesson): how far it went.
    if (opt_.hidden && event == TrainingEvent::StepDone) std::printf("lesson %d: step %d done at %.1f s\n", int(training_.lesson()) + 1, training_.stepIndex() + 1, time_);
    if (event == TrainingEvent::StepDone) synth_->trigger(Sound::Target);
    if (event == TrainingEvent::LessonDone) synth_->trigger(Sound::GateOpen);
}

TrainingSituation Game::trainingSituation() const {
    TrainingSituation at;
    at.rot = rot_;
    at.onFoot = onFoot_ && leavingShip_ <= 0;
    at.landed = landed_;
    at.chaseView = chaseView_;
    at.thrust = thrust_;
    at.boost = boostLevel_;
    at.altitudeKm = altitudeKm_;
    at.walkedM = walkedM_;
    at.nearPlanet = nearPlanet_;
    at.otherWorldTargeted = target_ && target_->kind == Target::Kind::Planet && target_->planetIndex != nearPlanet_;
    at.inHyperspace = hyperdrive_.phase() == Drive::Hyper;
    at.shipComing = shipArriving_ > 0;
    at.dscanOpen = scanner_.dscanOpen();
    at.probesOut = scanner_.probes().out;
    at.scans = int(scanner_.probes().results.size());
    at.centred = scanner_.probes().selected >= 0;
    for (const ScanLock& l : progress_.here().locks[size_t(ScanScale::System)]) {
        if (!inSystem_ || l.category != SignatureCategory::Energy || !(l.key.star == system_.id)) continue;
        at.energyLock = std::max(at.energyLock, l.lock);
        if (l.lock >= 100 && l.key.planet == nearPlanet_ && altitudeKm_ < kNearWorldRadii * system_.planets[size_t(nearPlanet_)].radiusKm) at.atEnergy = true;
    }
    at.cores = hold().cores;
    at.materials = hold().materials;
    at.parcels = int(builder_.parcels().size());
    at.structures = int(builder_.built().size());
    at.prefab = builder_.prefab();
    at.building = builder_.building();
    at.console = dialUi_;
    at.gateLit = sitePlanet_ >= 0 && siteLit();
    if (sitePlanet_ >= 0) at.gateCores = ledger().coresSet(siteKey());
    at.signs = int(gate_.dialled().size());
    at.dialling = gate_.state() != GateRing::State::Idle;
    at.inTunnel = gate_.transit() > 0;
    return at;
}

void Game::drawTutorial() {
    if (gate_.transit() > 0) return;
    drawTraining(*ui_, training_, settings_, float(fbW_) - ui_->px(18), float(fbH_) - ui_->px(onFoot_ ? 90 : 18));
}

}  // namespace wx
