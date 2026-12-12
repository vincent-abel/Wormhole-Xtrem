// On foot: leaving, boarding and calling the ship, and walking.
#include "game/game.h"

namespace wx {

namespace {
constexpr double kJumpMS = 5.5;      // into the water, from the height of the ship's door
}

void Game::leaveShip() {
    if (onFoot_ || !landed_ || nearPlanet_ < 0) return;
    const Basis b = basisFromQuat(rot_);
    parked_ = {true, frame_.cell, system_.id, nearPlanet_, sysKm_, rot_};
    const dvec3 up = normalize(sysKm_ - system_.planets[size_t(nearPlanet_)].posKm);
    // The pilot comes out beside the hull, on its right at the foot of the stairs, and walks a few
    // metres out from it, turning to face the way the ship points.
    const dvec3 side = normalize(b.right - up * dot(b.right, up)), ahead = normalize(b.fwd - up * dot(b.fwd, up));
    const dvec3 door = sysKm_ - ahead * (shipMeasures(shipDesign_).doorZ / 1000.0);      // the bow is towards -z
    leaveFromKm_ = door + side * (kHatchRightM / 1000.0);
    leaveToKm_ = door + side * (kLeaveOutM / 1000.0) + ahead * 0.002;
    leaveHeadFrom_ = side;
    leaveHeadTo_ = ahead;
    leavingShip_ = kLeaveSeconds;
    shipArriving_ = 0;
    sysKm_ = leaveFromKm_;
    footHeading_ = side;
    footPitch_ = -0.10;
    footBob_ = footBobAmount_ = 0;
    wader_.reset();
    camYaw_ = camPitch_ = 0;
    onFoot_ = true;
    hyperdrive_.halt();
    target_.reset();
    synth_->trigger(Sound::Board);
}

void Game::boardShip() {
    if (shipArriving_ > 0) return;      // it is still in the air
    leavingShip_ = 0;
    sysKm_ = parked_.posKm;
    rot_ = parked_.rot;
    onFoot_ = false;
    wader_.reset();
    dialUi_ = false;
    builder_.stopBuilding();
    synth_->trigger(Sound::Board);
}

// The ship comes on its own and lands a few steps ahead of the walker: it lifts off from where it
// stands, or comes down from the sky if it is elsewhere, and flies to the spot.
void Game::callShip() {
    if (!onFoot_ || nearPlanet_ < 0 || shipArriving_ > 0 || leavingShip_ > 0) return;
    const dvec3 up = normalize(sysKm_ - system_.planets[size_t(nearPlanet_)].posKm);
    dvec3 spot = sysKm_ + footHeading_ * 0.034;
    // On a gate site the ship needs open ground: its spot is moved away from walls, trees and the gate.
    if (nearPlanet_ == sitePlanet_) {
        dvec3 m = toSiteM(spot);
        if (std::hypot(m.x, m.z) < double(site_.cityRadius) + 100.0) {
            const dvec3 open = solid_.pushWalkerOut({m.x, m.y - kEyeM, m.z}, kShipHalfLength + 1.0);
            if (std::hypot(open.x, open.z) < 9.0 + kShipHalfLength) {       // not on the gate's platform either
                const double r = std::max(std::hypot(open.x, open.z), 1e-6), keep = 10.0 + kShipHalfLength;
                m.x = open.x / r * keep;
                m.z = open.z / r * keep;
            } else {
                m.x = open.x;
                m.z = open.z;
            }
            spot = fromSiteM(m);
        }
    }
    // In a settlement, away from its walls.
    if (settlementHere()) {
        dvec3 m = toSettlementM(spot);
        if (std::hypot(m.x, m.z) < double(settlementSite().cityRadius) + 100.0) {
            const dvec3 open = settlementSolid().pushWalkerOut({m.x, m.y - kEyeM, m.z}, kShipHalfLength + 1.0);
            m.x = open.x;
            m.z = open.z;
            spot = fromSettlementM(m);
        }
    }
    const dvec3 centre = system_.planets[size_t(nearPlanet_)].posKm;
    spot = centre + normalize(spot - centre) * (groundRadiusKm(nearPlanet_, spot) + kEyeHeightKm);
    // In the open it looks for level ground or open water near the walker, neither a dune nor a bank.
    const bool built = (nearPlanet_ == sitePlanet_ && std::hypot(toSiteM(spot).x, toSiteM(spot).z) < double(site_.cityRadius) + 100.0) ||
                       (settlementHere() && std::hypot(toSettlementM(spot).x, toSettlementM(spot).z) < double(settlementSite().cityRadius) + 100.0);
    if (!built) spot = findBerth(nearPlanet_, spot, footHeading_, 240.0, false);
    arriveFromGround_ = shipIsHere() && parked_.planet == nearPlanet_ && length(parked_.posKm - spot) < 30.0;
    arriveFromKm_ = arriveFromGround_ ? parked_.posKm : spot + up * 0.42 - footHeading_ * 1.1 + normalize(cross(footHeading_, up)) * 0.35;
    arriveToKm_ = spot;
    arriveRot_ = quatLookAt(footHeading_, up);
    shipArriving_ = kArriveSeconds;
    onStructure_ = false;
    parked_ = {true, frame_.cell, system_.id, nearPlanet_, arriveFromKm_, arriveFromGround_ ? parked_.rot : arriveRot_};
    gateMessage_ = "Your ship is on its way";
    gateMessageTime_ = time_;
    synth_->trigger(Sound::Board);
}

// Moves the called ship along its flight: up and over if it left the ground, a long descent otherwise,
// the nose turning to the heading it will stand on and rising a little before the gear touches.
void Game::updateShipArrival(double dt) {
    if (shipArriving_ <= 0) return;
    shipArriving_ = std::max(0.0, shipArriving_ - dt);
    const double u = 1.0 - shipArriving_ / kArriveSeconds;
    const Basis goal = basisFromQuat(arriveRot_);
    const dvec3 up = goal.up;
    // Along the way: slow to start, slow to end.
    const double along = smoothstep(0.0, 1.0, std::pow(u, 0.85));
    dvec3 at;
    if (arriveFromGround_) {
        // An arch whose height grows with the distance to cover.
        const double span = length(arriveToKm_ - arriveFromKm_);
        at = arriveFromKm_ + (arriveToKm_ - arriveFromKm_) * smoothstep(0.12, 0.92, u) + up * ((0.012 + 0.25 * span) * std::pow(std::sin(kPi * smoothstep(0.0, 1.0, u)), 1.5));
    } else {
        // Down a slope that flattens out over the spot, then straight down the last metres.
        const dvec3 over = arriveToKm_ + up * 0.012;
        at = u < 0.78 ? arriveFromKm_ + (over - arriveFromKm_) * (1.0 - std::pow(1.0 - smoothstep(0.0, 0.78, u), 1.6)) : over + (arriveToKm_ - over) * smoothstep(0.78, 1.0, u);
    }
    (void)along;
    // Heading: along the flight at first, then the heading it will stand on.
    const dvec3 travel = arriveToKm_ - arriveFromKm_;
    dvec3 flat = travel - up * dot(travel, up);
    if (length(flat) < 1e-6) flat = goal.fwd;
    const double turned = smoothstep(0.45, 0.85, u), flare = 0.10 * std::sin(kPi * smoothstep(0.55, 1.0, u));
    const dvec3 fwd = normalize(normalize(flat) * (1.0 - turned) + goal.fwd * turned + up * flare);
    parked_.posKm = at;
    parked_.rot = shipArriving_ > 0 ? quatLookAt(fwd, up) : arriveRot_;
    if (shipArriving_ <= 0) {
        parked_.posKm = arriveToKm_;
        const bool onWater = nearPlanet_ >= 0 && shipRestAt(nearPlanet_, parked_.posKm, goal).afloat;
        gateMessage_ = onWater ? "Your ship is afloat near you" : "Your ship has landed near you";
        gateMessageTime_ = time_;
        if (!onWater) synth_->trigger(Sound::Land);
    }
}

// The E key: leave the ship, board it, use the dialling console, or take what lies at one's feet.
double Game::shipAwayM() const {
    const dvec3 rel = (sysKm_ - parked_.posKm) * 1000.0, bow = basisFromQuat(parked_.rot).fwd;
    const double half = kShipHalfLength - 6.0;
    return length(rel - bow * clampd(dot(rel, bow), -half, half));
}

void Game::interact() {
    if (!onFoot_) {
        leaveShip();
        return;
    }
    if (dialUi_) {
        dialUi_ = false;
        return;
    }
    if (gathering_.interact(gatherSituation())) return;
    if (sitePlanet_ >= 0 && nearPlanet_ == sitePlanet_ && gate_.state() == GateRing::State::Idle &&
        length(toSiteM(sysKm_) - dvec3(0, kEyeM, -kConsoleDistanceM - 1.2)) < kConsoleRangeM) {
        openConsole();
        return;
    }
    if (shipIsHere() && shipAwayM() < kBoardRangeM) boardShip();
}

std::string Game::footPrompt() const {
    const std::string use = keyName(settings_.key[int(Action::Interact)]);
    const std::string land = "    " + keyName(settings_.key[int(Action::ClaimParcel)]) + ": claim parcel    " +
                             keyName(settings_.key[int(Action::BuildMode)]) + ": build";
    if (dialUi_ && !siteLit()) return "Enter: install a core    " + use + ": close";
    if (dialUi_) return "Type or click seven symbols    Backspace: erase    " + use + ": close";
    if (builder_.building()) {
        const auto* pd = build::getPrefab(builder_.prefab());
        const std::string pName = pd ? pd->name : "?";
        const auto& preview = builder_.preview();
        const std::string status = preview ? (preview->valid ? "OK" : preview->reason) : "Move inside your parcel";
        return fmt("BUILD [%u:%s | %s%s] (%s)   LMB: place   Backspace: del   Q/R: rot   -/=/Wheel: prefab   M: mat   %s/Esc: exit",
                   unsigned(builder_.prefab() + 1), pName.c_str(), builtMaterialName(builder_.material()),
                   rulesHold() ? fmt(" | %.0f of %.0f materials", moduleCost(builder_.prefab()), std::floor(hold().materials)).c_str() : "", status.c_str(),
                   keyName(settings_.key[int(Action::BuildMode)]).c_str());
    }
    // In the tunnel there is nothing to do; out of it, the arrival is told for a few seconds, and a
    // gate opened from the far side for someone else has nothing to say to the walker.
    if (gate_.transit() > 0) return "";
    if (gate_.state() == GateRing::State::Open && gate_.incoming() && time_ - gate_.exitTime() < kArrivedNoticeSeconds) return "You have arrived";
    if (gate_.state() == GateRing::State::Open && !gate_.incoming()) return "The gate is open - walk through it";
    if (gate_.state() == GateRing::State::Dialling) return "Dialling...";
    if (const std::string take = gathering_.prompt(gatherSituation()); !take.empty()) return take + land;
    if (sitePlanet_ >= 0 && nearPlanet_ == sitePlanet_ && length(toSiteM(sysKm_) - dvec3(0, kEyeM, -kConsoleDistanceM - 1.2)) < kConsoleRangeM)
        return use + (siteLit() ? ": use the dialling console" : ": look at the console of the dormant gate") + land;
    if (shipIsHere() && shipAwayM() < kBoardRangeM)
        return use + ": board the ship" + land;
    auto key = [&](Action a) { return keyName(settings_.key[int(a)]); };
    return key(Action::Forward) + key(Action::Left) + key(Action::Back) + key(Action::Right) + (wader_.footing() == Footing::Swimming ? ": swim    " : ": walk    ") + key(Action::Fast) +
           (wader_.footing() == Footing::Swimming ? ": faster    " : ": run    ") + key(Action::CallShip) + ": call ship    " + key(Action::ClaimParcel) + ": parcel    " +
           key(Action::BuildMode) + ": build    " + key(Action::Chat) + ": chat";
}

void Game::updateOnFoot(double dt) {
    const Planet& p = system_.planets[size_t(nearPlanet_)];
    dvec3 up = normalize(sysKm_ - p.posKm);
    const dvec3 before = sysKm_;
    updateShipArrival(dt);
    if (eyeHeld_) {
        // The eye of the `model` scene stays in the air until the pilot sets off.
        eyeHeld_ = opt_.walkMS == 0 && !held(Action::Forward) && !held(Action::Back) && !held(Action::Left) && !held(Action::Right);
        if (eyeHeld_) {
            footHeading_ = normalize(footHeading_ - up * dot(footHeading_, up));
            rot_ = quatLookAt(normalize(footHeading_ * std::cos(footPitch_) + up * std::sin(footPitch_)), up);
            gal_ = system_.starPos + sysKm_ / kLyKm;
            speedKmS_ = 0;
            altitudeKm_ = kEyeM / 1000.0;
            return;
        }
    }

    // Where the walker goes this frame. (The demonstration has already moved sysKm_ in updateTour.)
    dvec3 wanted = sysKm_;
    const bool leaving = leavingShip_ > 0;
    if (leaving) {
        // Just out of the ship: a few steps away from the hull, turning to face forward.
        leavingShip_ = std::max(0.0, leavingShip_ - dt);
        const double u = 1.0 - leavingShip_ / kLeaveSeconds;
        wanted = leaveFromKm_ + (leaveToKm_ - leaveFromKm_) * smoothstep(0.02, 1.0, u);
        const double turned = smoothstep(0.40, 0.95, u);
        footHeading_ = normalize(leaveHeadFrom_ * (1.0 - turned) + leaveHeadTo_ * turned);
        footPitch_ += (0.0 - footPitch_) * std::min(1.0, 2.0 * dt);
    } else if (!dialUi_ && !typing() && tour_ == Tour::Off) {
        const dvec3 side = normalize(cross(footHeading_, up));
        dvec3 move;
        if (held(Action::Forward)) move += footHeading_;
        if (held(Action::Back)) move -= footHeading_;
        if (held(Action::Right)) move += side;
        if (held(Action::Left)) move -= side;
        // For scripted checks: the walker goes straight ahead at a set speed, as if a key were held.
        if (opt_.walkMS != 0 && !dialUi_ && !typing() && tour_ == Tour::Off) move += footHeading_ * (opt_.walkMS > 0 ? 1.0 : -1.0);
        const double pace = opt_.walkMS != 0 ? std::fabs(opt_.walkMS) : (held(Action::Fast) ? kRunMS : kWalkMS) * (1.0 - 0.65 * wader_.sunkM() / kFloatM);      // water slows him
        if (length(move) > 0) wanted += normalize(move) * (pace * dt / 1000.0);
    }
    // Walls, the ring's sides, the console, the plaza's trees and fountains and the parked ship are
    // solid: the walker slides along them. While he walks away from the hull, or while the called ship
    // is still in the air, the ship does not stop him.
    if (nearPlanet_ == sitePlanet_) {
        dvec3 m = toSiteM(wanted);
        if (std::hypot(m.x, m.z) < double(site_.cityRadius) + 100.0) {
            const SiteFrame f = siteFrame();
            ShipFootprint ship;
            const bool shipInWay = shipIsHere() && parked_.planet == nearPlanet_ && leavingShip_ <= 0 && shipArriving_ <= 0;
            if (shipInWay) {
                const dvec3 at = toSiteM(parked_.posKm), fwd = basisFromQuat(parked_.rot).fwd;
                const dvec3 dir = normalize(dvec3(dot(fwd, f.east), 0.0, dot(fwd, f.north)));
                ship = {at.x, at.z, dir.x, dir.z, shipMeasures(shipDesign_).halfWidth + 0.2, kShipHalfLength + 0.2};
            }
            const dvec3 feet(m.x, m.y - kEyeM, m.z);
            const dvec3 out = solid_.pushWalkerOut(feet, 0.4, shipInWay && std::fabs(toSiteM(parked_.posKm).y - m.y) < 8.0 ? &ship : nullptr);
            m.x = out.x;
            m.z = out.z;
            wanted = fromSiteM(m);
        }
    }
    if (settlementHere()) {
        // The walls of the settlement he is in, and the parked ship.
        dvec3 m = toSettlementM(wanted);
        if (std::hypot(m.x, m.z) < double(settlementSite().cityRadius) + 100.0) {
            const SiteFrame f = settlementFrame();
            ShipFootprint ship;
            const bool shipInWay = shipIsHere() && parked_.planet == nearPlanet_ && leavingShip_ <= 0 && shipArriving_ <= 0;
            if (shipInWay) {
                const dvec3 at = toSettlementM(parked_.posKm), fwd = basisFromQuat(parked_.rot).fwd;
                const dvec3 dir = normalize(dvec3(dot(fwd, f.east), 0.0, dot(fwd, f.north)));
                ship = {at.x, at.z, dir.x, dir.z, shipMeasures(shipDesign_).halfWidth + 0.2, kShipHalfLength + 0.2};
            }
            const dvec3 out = settlementSolid().pushWalkerOut({m.x, m.y - kEyeM, m.z}, 0.4,
                                                             shipInWay && std::fabs(toSettlementM(parked_.posKm).y - m.y) < 8.0 ? &ship : nullptr);
            m.x = out.x;
            m.z = out.z;
            wanted = fromSettlementM(m);
        }
    }
    wanted = bridgeWalkerOut(wanted);
    if (leavingShip_ <= 0) {
        // The rocks and the crystals that lie about.
        const Quat turned = spin(nearPlanet_);
        const dvec3 lift = normalize(wanted - p.posKm) * (kEyeM / 1000.0);
        const dvec3 feet = turned.conjugate().rotate(wanted - lift - p.posKm), out = gathering_.pushWalkerOut(feet, nearPlanet_, 0.4);
        if (length(out - feet) > 0) wanted = p.posKm + turned.rotate(out) + lift;
        if (wild_) {
            const dvec3 from = turned.conjugate().rotate(wanted - lift - p.posKm), to = wild_->pushWalkerOut(from, 0.4);
            if (length(to - from) > 0) wanted = p.posKm + turned.rotate(to) + lift;
        }
    }
    if (!builder_.parcels().empty()) {
        for (const ActiveParcel& ap : builder_.parcels()) {
            if (ap.collision.boxCount() == 0) continue;
            dvec3 m = build::worldKmToParcel(ap.frame, wanted - p.posKm);
            if (std::hypot(m.x, m.z) < double(ap.record.radiusM) + 20.0) {
                const dvec3 out = ap.collision.pushWalkerOut({m.x, m.y - kEyeM, m.z}, 0.4);
                m.x = out.x;
                m.z = out.z;
                wanted = p.posKm + build::parcelToWorldKm(ap.frame, m);
            }
        }
    }
    // The walker's new position is decided here, before it is put on the ground.
    sysKm_ = wanted;
    // Feet on the ground, eyes above it; keep facing along the ground as the planet curves. Stepping
    // off a roof or a ledge, the walker falls instead of being put down at once.
    up = normalize(sysKm_ - p.posKm);
    double depthM = 0, fellMS = 0;
    {
        // In a river, a lake or the sea he wades on its bed, and swims where he has no footing left; on a
        // roof or a deck over the water he stays dry.
        const double standKm = groundRadiusKm(nearPlanet_, sysKm_);
        depthM = waterDepthM(nearPlanet_, sysKm_, standKm);
        const double floorKm = standKm + (kEyeM - std::min(depthM, kFloatM)) / 1000.0;
        double heightKm = length(sysKm_ - p.posKm);
        if (heightKm > floorKm + 0.0007 && !leaving) {
            fallMS_ += 9.81 * dt;
            heightKm = std::max(floorKm, heightKm - fallMS_ * dt / 1000.0);
        } else if (floorKm > heightKm && floorKm - heightKm < 0.0006) {
            // Up a step (those of the gate's platform are 0.4 m): the eyes rise over a few frames
            // instead of jumping up with the feet.
            heightKm += (floorKm - heightKm) * std::min(1.0, 8.0 * dt);
        } else {
            heightKm = floorKm;
        }
        if (heightKm <= floorKm) {
            fellMS = fallMS_;
            fallMS_ = 0;
        } else if (heightKm > floorKm + 0.0002) {
            depthM = 0;         // still over the water
        }
        sysKm_ = p.posKm + up * heightKm;
    }
    // From the stairs of a ship afloat he jumps in.
    if (leaving && depthM > 0.8 && wader_.footing() == Footing::Dry) fellMS = kJumpMS;
    footHeading_ = normalize(footHeading_ - up * dot(footHeading_, up));
    rot_ = quatLookAt(normalize(footHeading_ * std::cos(footPitch_) + up * std::sin(footPitch_)), up);
    gal_ = system_.starPos + sysKm_ / kLyKm;

    const double walked = length(sysKm_ - before) * 1000.0;
    speedKmS_ = dt > 0 ? walked / 1000.0 / dt : 0.0;
    stepDistance_ += walked;
    walkedM_ += walked;
    footVelKmS_ = dt > 0 ? (sysKm_ - before) / dt : dvec3();
    // The view rises and falls with the steps, one step every 0.8 m like the sound of them.
    footBob_ = std::fmod(footBob_ + walked / 0.8 * kPi, 2.0 * kPi);
    const bool steps = dt > 0 && walked / dt > 0.4 && wader_.footing() != Footing::Swimming;
    footBobAmount_ += ((steps ? 1.0 + 0.8 * std::min(depthM, 1.0) : 0.0) - footBobAmount_) * std::min(1.0, 6.0 * dt);      // he rocks more in the water
    if (stepDistance_ > 0.8) {
        stepDistance_ = 0;
        if (wader_.footing() == Footing::Dry) synth_->trigger(Sound::Step);
    }
    if (dt > 0) stirWater(nearPlanet_, sysKm_, footHeading_, wader_.update({depthM, std::min(walked, 20.0 * dt), fellMS, dt}), std::min(walked / dt, 20.0), 1.0);
    altitudeKm_ = kEyeM / 1000.0;
    landed_ = false;

    // Walking into the open gate. A gate that receives a call only lets travellers out: its surface
    // stops whoever walks into it.
    if (gate_.state() == GateRing::State::Open && gate_.open() > 0.3 && nearPlanet_ == sitePlanet_ && gate_.transit() <= 0) {
        const dvec3 was = toSiteM(before), now = toSiteM(sysKm_);
        // The surface is entered a little before the eye reaches it: closer, the near plane, whose
        // corners lie up to 0.7 m from the eye, would cut it and show the plaza behind the ring.
        const bool crossed = (was.z < 0) != (now.z < 0) || std::fabs(now.z) < 0.8;
        if (crossed && std::hypot(now.x, now.y - kGateCentreHeightM) < 3.9) {
            if (!gate_.incoming() && gate_.open() > 0.9) travelThroughGate();
            else if (gate_.incoming()) {
                sysKm_ = before;
                if (time_ - gateMessageTime_ > 3.0) {
                    gateMessage_ = "This gate only receives: dial out from its console";
                    gateMessageTime_ = time_;
                }
            }
        }
    }
}

}  // namespace wx
