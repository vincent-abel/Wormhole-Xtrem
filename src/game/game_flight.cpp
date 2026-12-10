// Flying the ship: collisions, hyperspace jumps, the ship controls and what the pointer hovers.
#include "game/game.h"

namespace wx {

// Distance from a planet's centre to the surface one can stand on under a point at eye height: the
// terrain, the steps of the gate's platform, and the roofs that are under the feet.
double Game::groundRadiusKm(int planet, const dvec3& posKm) const {
    const Planet& p = system_.planets[size_t(planet)];
    const dvec3 dir = normalize(posKm - p.posKm);
    double radius = p.radiusKm + planets_->ground(planet)->surfaceHeight(dir);
    if (planet == sitePlanet_) {
        const dvec3 m = toSiteM(posKm);
        const double r = std::hypot(m.x, m.z);
        if (r < kCityRadiusM + 100.0) {
            // The platform with its steps, or a roof that is under the feet.
            const double floor = std::max(gatePlatformHeightM(m.x, m.z), solid_.floorUnder(m.x, m.z, m.y - kEyeM));
            // Buildings stand on the flat plane of the site, the terrain follows the planet's curve:
            // a roof is as much higher above the ground as the ground has dropped under that plane.
            const double drop = floor > 2.5 ? r * r / (2.0 * p.radiusKm * 1000.0) : 0.0;
            radius += (floor + drop) / 1000.0;
        }
    }
    if (planet == nearPlanet_ && !builder_.parcels().empty()) {
        const dvec3 relKm = posKm - p.posKm;
        for (const ActiveParcel& ap : builder_.parcels()) {
            if (ap.collision.boxCount() == 0) continue;
            const dvec3 m = build::worldKmToParcel(ap.frame, relKm);
            if (std::hypot(m.x, m.z) < double(ap.record.radiusM) + 20.0) {
                const double floor = ap.collision.floorUnder(m.x, m.z, m.y - kEyeM);
                if (floor > 0.0) {
                    radius = std::max(radius, length(build::parcelToWorldKm(ap.frame, {m.x, floor, m.z})));
                }
            }
        }
    }
    return radius;
}

// The ship against the buildings, the gate's platform and its ring: it slides along what it meets,
// however fast it came, and may come to rest on a roof. `beforeKm` is where it was a frame ago.
void Game::collideShip(const dvec3& beforeKm) {
    // The hull as a few balls, in the ship's own metres (x right, y up, bow towards -z); their
    // undersides are level with the landing feet.
    static const double kHull[][4] = {{0.0, 0.75, -20.0, 2.5}, {0.0, 1.75, -13.0, 3.5}, {0.0, 2.05, -6.0, 3.8}, {0.0, 2.05, 1.0, 3.8},
                                      {0.0, 2.05, 8.0, 3.8},   {0.0, 1.75, 15.5, 3.5},  {0.0, 5.0, 12.5, 2.6},  {-6.6, 0.85, 5.0, 2.6},
                                      {6.6, 0.85, 5.0, 2.6},   {-6.6, 0.85, 9.5, 2.6},  {6.6, 0.85, 9.5, 2.6},  {-6.6, 0.85, 13.5, 2.6},
                                      {6.6, 0.85, 13.5, 2.6}};
    const Basis b = basisFromQuat(rot_);
    bool anyHit = false;
    if (nearPlanet_ == sitePlanet_) {
        const dvec3 to = toSiteM(sysKm_);
        if (std::hypot(to.x, to.z) <= kCityRadiusM + 200.0 && to.y <= 600.0) {
            dvec3 from = toSiteM(beforeKm);
            if (length(to - from) > 5000.0) from = to;      // it has just arrived from far away
            const SiteFrame f = siteFrame();
            std::vector<BodyBall> balls;
            balls.reserve(13);
            for (const auto& ball : kHull) {
                const dvec3 w = b.right * ball[0] + b.up * ball[1] - b.fwd * ball[2];
                balls.push_back({{dot(w, f.east), dot(w, f.up), dot(w, f.north)}, ball[3]});
            }
            bool hit = false;
            dvec3 normal;
            const dvec3 end = solid_.moveBody(from, to, balls, &hit, &normal);
            if (hit) {
                sysKm_ = fromSiteM(end);
                altitudeKm_ = std::min(altitudeKm_, planets_->altitude(nearPlanet_, sysKm_));
                // Standing on a roof or on the platform is being landed.
                if (normal.y > 0.7) landed_ = true;
                anyHit = true;
            }
        }
    }
    if (nearPlanet_ >= 0 && !builder_.parcels().empty()) {
        const dvec3 pCentre = system_.planets[size_t(nearPlanet_)].posKm;
        for (const ActiveParcel& ap : builder_.parcels()) {
            if (ap.collision.boxCount() == 0) continue;
            const dvec3 to = build::worldKmToParcel(ap.frame, sysKm_ - pCentre);
            if (std::hypot(to.x, to.z) > double(ap.record.radiusM) + 60.0 || to.y > 600.0) continue;
            dvec3 from = build::worldKmToParcel(ap.frame, beforeKm - pCentre);
            if (length(to - from) > 5000.0) from = to;
            std::vector<BodyBall> balls;
            balls.reserve(13);
            for (const auto& ball : kHull) {
                const dvec3 w = b.right * ball[0] + b.up * ball[1] - b.fwd * ball[2];
                balls.push_back({{dot(w, ap.frame.east), dot(w, ap.frame.up), dot(w, ap.frame.north)}, ball[3]});
            }
            bool hit = false;
            dvec3 normal;
            const dvec3 end = ap.collision.moveBody(from, to, balls, &hit, &normal);
            if (hit) {
                sysKm_ = pCentre + build::parcelToWorldKm(ap.frame, end);
                altitudeKm_ = std::min(altitudeKm_, planets_->altitude(nearPlanet_, sysKm_));
                if (normal.y > 0.7) landed_ = true;
                anyHit = true;
            }
        }
    }
    if (anyHit && !shipTouching_) synth_->trigger(Sound::Land);
    shipTouching_ = anyHit;
}

bool Game::shipIsHere() const {
    return parked_.valid && inSystem_ && parked_.galaxy == frame_.cell && parked_.system == system_.id;
}

std::vector<Quat> Game::spins() const {
    std::vector<Quat> all;
    if (!inSystem_ || !planets_) return all;
    for (const Planet& p : system_.planets) all.push_back(spin(p.index));
    return all;
}

void Game::moveBy(const dvec3& ly) {
    if (inSystem_) {
        sysKm_ += ly * kLyKm;
        gal_ = system_.starPos + sysKm_ / kLyKm;
    } else {
        gal_ += ly;
    }
}

void Game::startJumpBy(const dvec3& vectorLy, const std::string& label, bool forced) {
    if ((drive_ != Drive::Normal && !forced) || length(vectorLy) <= 0) return;
    hyperVector_ = vectorLy;
    hyperLabel_ = label;
    arriveFacingCity_ = -1;     // set again by the caller when the jump goes to a city
    hyperDone_ = 0;
    driveTime_ = 0;
    hyperForced_ = forced;
    // A jump lasts at least 12.5 s, even between two planets of a system: about one second to enter the
    // tunnel, one to leave it, and more than 10 s inside. It lasts longer with the distance: about 15 s
    // to a nearby star, 25 s across a galaxy, 31 s to another galaxy.
    hyperDuration_ = clampd(12.5 + 2.8 * std::log10(1.0 + length(vectorLy)), 12.5, 31.5);
    drive_ = forced ? Drive::Hyper : Drive::Charging;
    if (forced) synth_->trigger(Sound::GateTravel);
}

// Starts generating a galaxy on worker threads.
void Game::beginLoad(const GalaxyDesc& desc) {
    if (loading_ && loading_->desc.cell == desc.cell) return;
    if (loading_) abandoned_.push_back(std::move(loading_->future));
    loading_ = Loading{desc, std::async(std::launch::async, [params = desc.params] {
                           return buildGalaxyData(std::make_shared<const Galaxy>(params));
                       })};
}

bool Game::loadReady() const {
    return loading_ && loading_->future.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
}

// Makes the loaded galaxy the current one: the ship's position, attitude and jump vector are
// re-expressed in its frame, so nothing moves on screen.
void Game::switchGalaxy() {
    std::shared_ptr<const GalaxyData> data = loading_->future.get();
    const GalaxyDesc desc = loading_->desc;
    loading_.reset();
    if (inSystem_) leaveSystem();
    gal_ = Universe::convertPoint(frame_, desc, gal_);
    rot_ = Universe::convertOrientation(frame_, desc, rot_);
    hyperVector_ = Universe::convertDirection(frame_, desc, hyperVector_);
    frame_ = desc;
    galaxy_ = data->galaxy;
    stars_ = std::make_unique<Starfield>(data, *jobs_);
    target_.reset();
    hoverStar_.reset();
    hoverGalaxy_.reset();
    hoverNebula_.reset();
    nearestStar_.reset();
    hyperGalaxy_.reset();
}

// Vector from the ship to the centre of a target, in light-years.
std::optional<dvec3> Game::citySiteKm() const {
    if (!inSystem_ || sitePlanet_ < 0 || !citySiteKnown(sitePlanet_)) return std::nullopt;
    const Terrain* terrain = planets_->terrain(sitePlanet_);
    if (!terrain || !terrain->hasSite()) return std::nullopt;
    return siteFrame().originKm;
}

dvec3 Game::targetOffsetLy(const Target& t) const {
    switch (t.kind) {
        case Target::Kind::Planet: return (system_.planets[size_t(t.planetIndex)].posKm - sysKm_) / kLyKm;
        case Target::Kind::Galaxy: return galaxyCenter(t.galaxy) - gal_;
        case Target::Kind::Nebula: return stars_->nebulae()[t.nebula].pos - gal_;
        case Target::Kind::Star: break;
    }
    return inSystem_ && system_.id == t.star.id ? -sysKm_ / kLyKm : t.star.pos - gal_;
}

// Arms a jump to the target, or straight ahead by the free-jump distance when there is none.
void Game::startJump() {
    if (drive_ != Drive::Normal || falling_) return;
    if (!target_) {
        startJumpBy(basisFromQuat(rot_).fwd * freeJumpLy_, formatDistanceKm(freeJumpLy_ * kLyKm) + " ahead");
        return;
    }
    // A gate world whose city is known: the jump ends high above it, a little to its south, and the
    // ship comes out looking at it.
    if (target_->kind == Target::Kind::Planet && target_->planetIndex == sitePlanet_) {
        if (const std::optional<dvec3> city = citySiteKm()) {
            const Planet& p = system_.planets[size_t(sitePlanet_)];
            auto above = [&](const SiteFrame& f) { return p.posKm + normalize(f.up * 1.35 - f.north * 0.45) * (p.radiusKm * 1.5); };
            const dvec3 vectorKm = above(siteFrame()) - sysKm_;
            if (length(vectorKm) > p.radiusKm * 0.2) {
                startJumpBy(vectorKm / kLyKm, target_->name);
                if (drive_ == Drive::Charging) {
                    arriveFacingCity_ = sitePlanet_;
                    // The planet turns during the jump: the way out is above where the city will be then.
                    const double rate = sharedClock() ? kGameSecondsPerSecond : clockRate_;
                    const Quat then = planetSpin(p, clock_ + (kChargeSeconds + hyperDuration_) * rate);
                    hyperVector_ = (above(siteFrame(then)) - sysKm_) / kLyKm;
                }
            }
            return;
        }
    }
    const dvec3 to = targetOffsetLy(*target_);
    double stop = 0;    // light-years short of the target's centre
    switch (target_->kind) {
        case Target::Kind::Planet: stop = system_.planets[size_t(target_->planetIndex)].radiusKm * 3.0 / kLyKm; break;
        case Target::Kind::Galaxy: stop = target_->galaxy.params.radius * 1.3; break;
        case Target::Kind::Nebula: stop = stars_->nebulae()[target_->nebula].radius * 2.2; break;
        case Target::Kind::Star: {
            // Arrive just outside the outermost planet, so the whole system is in view.
            StarSystem sys = generateSystem(*galaxy_, target_->star.id, target_->star.star);
            const double starKm = sys.star.radius * kSolarRadiusKm;
            double arriveKm = std::max(2.0 * kAuKm, starKm * 30.0);
            if (!sys.planets.empty()) arriveKm = std::max(arriveKm, 1.25 * sys.planets.back().orbitAu * kAuKm);
            // From among its planets, a jump to the star goes close: three radii, where its disc takes two
            // thirds of the height of the view (at ten it took a fifth, and the star looked small).
            // From further out the jump still ends at the edge of the system, for the view of the whole.
            if (sys.star.cls != StarClass::BlackHole && inSystem_ && system_.id == target_->star.id && length(sysKm_) < 3.0 * arriveKm) arriveKm = starKm * 3.0;
            if (sys.star.cls == StarClass::BlackHole) {
                // A black hole is too large to be approached on normal engines: light itself takes
                // minutes to cross what is left. The first jump ends where its disc fills the view, safely
                // outside its pull and its tides; each further jump halves the distance, down to a
                // quarter outside the danger zone.
                const BlackHoleModel model = holeModel(target_->star.id, sys.star.mass);
                arriveKm = starKm * model.arrivalRs;
                if (inSystem_ && system_.id == target_->star.id) arriveKm = std::max(starKm * model.closestRs, std::min(arriveKm, 0.5 * length(sysKm_)));
            }
            stop = arriveKm / kLyKm;
            break;
        }
    }
    const double dist = length(to);
    if (dist <= stop * 1.05) return;
    if (target_->kind == Target::Kind::Galaxy) {
        hyperGalaxy_ = target_->galaxy;
        beginLoad(target_->galaxy);
    }
    startJumpBy(to / dist * (dist - stop), target_->name);
}

void Game::updateShip(double dt) {
    time_ += dt;
    advanceClock(dt);       // before anything looks at the ground: the planets turn, and carry what stands on them
    if (!falling_) flash_ = std::max(0.0, flash_ - dt / 1.5);
    std::erase_if(abandoned_, [](auto& f) { return f.wait_for(std::chrono::seconds(0)) == std::future_status::ready; });

    // A ship that wandered into another galaxy without targeting it: load that galaxy, then move in.
    const GalaxyCell frameBefore = frame_.cell;
    if (drive_ != Drive::Hyper && !loading_) {
        GalaxyHit around;
        if (far_->containing(frame_, gal_, around)) beginLoad(around.desc);
    }
    if (!hyperGalaxy_ && loadReady()) switchGalaxy();

    // Which system are we in?
    StarHit near;
    nearestStar_.reset();
    if (stars_->nearest(gal_, near)) nearestStar_ = near;
    if (inSystem_) {
        if (length(sysKm_) / kLyKm > kLeaveSystemLy) leaveSystem();
    }
    // In hyperspace, the systems crossed on the way are not entered.
    const bool passingBy = drive_ == Drive::Hyper;
    if (!inSystem_ && !passingBy && nearestStar_ && nearestStar_->distance < kEnterSystemLy) enterSystem(*nearestStar_);

    updateGate(dt);
    // For scripted checks: the position is saved once, at a set time, as if the pilot pressed F5.
    if (opt_.saveAt >= 0 && time_ >= opt_.saveAt) {
        saveGame();
        opt_.saveAt = -1;
    }
    if (onFoot_ && inSystem_ && nearPlanet_ >= 0) {
        flyVel_ = {};
        boostLevel_ = 0;
        updateTour(dt);
        updateOnFoot(dt);
        updateShipLook(dt);
        return;
    }

    const dvec3 before = inSystem_ ? sysKm_ : gal_ * kLyKm;
    const bool wasInSystem = inSystem_;
    updateTour(dt);   // after `before`, so the speed gauge follows the demonstration flight too
    const double ref = referenceDistanceLy(nullptr, nullptr);
    const Basis b = basisFromQuat(rot_);
    auto down = [&](int key) { return glfwGetKey(window_, key) == GLFW_PRESS; };
    dvec3 dir;
    if (!chatInput_) {
        if (held(Action::Forward)) dir += b.fwd;
        if (held(Action::Back)) dir -= b.fwd;
        if (held(Action::Right)) dir += b.right;
        if (held(Action::Left)) dir -= b.right;
        if (held(Action::Up) || down(GLFW_KEY_SPACE)) dir += b.up;
        if (held(Action::Down)) dir -= b.up;      // Ctrl is kept for the camera (Ctrl + wheel)
    }

    const double wanted = drive_ == Drive::Hyper ? 1.0 : (length(dir) > 0 && !falling_ ? 0.8 : 0.0);
    thrust_ += (wanted - thrust_) * std::min(1.0, 6.0 * dt);

    if (drive_ == Drive::Hyper) {
        double next = driveTime_ + dt;
        // A jump to another galaxy changes frame at mid-course, and waits there, in the tunnel, until
        // the destination has been generated.
        if (hyperGalaxy_ && next >= 0.5 * hyperDuration_) {
            if (loadReady()) switchGalaxy();
            else next = 0.5 * hyperDuration_;
        }
        driveTime_ = next;
        double u = std::min(driveTime_ / hyperDuration_, 1.0);
        double eased = u * u * u * (u * (u * 6.0 - 15.0) + 10.0);
        moveBy(hyperVector_ * (eased - hyperDone_));
        hyperDone_ = eased;
        if (u >= 1.0) {
            drive_ = Drive::Normal;
            hyperForced_ = false;
            synth_->trigger(Sound::JumpEnd);
            if (arriveFacingCity_ >= 0 && arriveFacingCity_ == sitePlanet_) {
                if (const std::optional<dvec3> city = citySiteKm()) {
                    rot_ = lastRot_ = quatLookAt(normalize(*city - sysKm_), siteFrame().up);
                    notify("Above the city  -  fly down to the cyan marker");
                }
            }
            arriveFacingCity_ = -1;
        }
    } else if (falling_) {
        // Captured by a black hole: the controls are dead.
    } else if (drive_ == Drive::Charging && length(dir) > 0) {
        drive_ = Drive::Normal;   // touching the controls cancels the jump
    } else if (drive_ == Drive::Charging) {
        driveTime_ += dt;
        dvec3 fwd = normalize(b.fwd + (normalize(hyperVector_) - b.fwd) * std::min(1.0, 5.0 * dt));
        rot_ = quatLookAt(fwd, b.up);
        if (driveTime_ >= kChargeSeconds) {
            drive_ = Drive::Hyper;
            driveTime_ = 0;
            synth_->trigger(Sound::JumpStart);
        }
    }
    if (drive_ == Drive::Normal && !falling_) {
        // Normal engines: the speed follows the distance to the nearest body and never exceeds light.
        // It is kept as a fraction of that distance per second, in the ship's axes, and eases towards
        // what the keys ask for (a quarter of a second to get going, a little more to coast to a stop),
        // so a ship that brakes near a planet still brakes at once with the distance.
        const bool boosting = held(Action::Fast) && length(dir) > 0;
        boostLevel_ += ((boosting ? 1.0 : 0.0) - boostLevel_) * (1.0 - std::exp(-(boosting ? 5.0 : 4.0) * dt));
        const dvec3 local = length(dir) > 0 ? normalize(dvec3(dot(dir, b.right), dot(dir, b.up), dot(dir, b.fwd))) : dvec3();
        const dvec3 wantedVel = local * (throttle_ * std::pow(10.0, boostLevel_));
        const double ease = length(wantedVel) >= length(flyVel_) ? 9.0 : 7.0;
        flyVel_ += (wantedVel - flyVel_) * (1.0 - std::exp(-ease * dt));
        if (length(wantedVel) == 0.0 && length(flyVel_) < 0.01 * throttle_) flyVel_ = {};
        if (length(flyVel_) > 0) {
            double step = std::min(length(flyVel_) * ref, kLightSpeedLyS) * dt;
            if (inSystem_) step = std::min(step, 0.5 * ref);   // never jump through a planet
            const dvec3 heading = normalize(b.right * flyVel_.x + b.up * flyVel_.y + b.fwd * flyVel_.z);
            moveBy(heading * step);
        }
    } else {
        flyVel_ = {};
        boostLevel_ = 0;
    }

    // For scripted checks: the ship flies straight ahead at a set speed, as if the pilot held the stick.
    if (opt_.flyMS != 0 && inSystem_ && !onFoot_ && drive_ == Drive::Normal) moveBy(b.fwd * (opt_.flyMS * dt / 1000.0 / kLyKm));
    // Stay out of the star and above the ground.
    landed_ = giantFloor_ = false;
    nearPlanet_ = -1;
    altitudeKm_ = 1e30;
    updateBlackHole(dt);
    if (inSystem_) {
        double starFloor = system_.star.radius * kSolarRadiusKm * 1.03;
        if (system_.star.cls != StarClass::BlackHole && length(sysKm_) < starFloor) sysKm_ = normalize(sysKm_) * starFloor;
        referenceDistanceLy(&nearPlanet_, &altitudeKm_);
        if (nearPlanet_ >= 0) {
            const Planet& p = system_.planets[size_t(nearPlanet_)];
            const bool solid = isLandable(p.type);
            const double floor = solid ? kEyeHeightKm : p.radiusKm * 0.02;
            if (altitudeKm_ < floor) {
                sysKm_ += normalize(sysKm_ - p.posKm) * (floor - altitudeKm_);
                altitudeKm_ = floor;
            }
            landed_ = solid && altitudeKm_ < kEyeHeightKm * 2.0;
            giantFloor_ = !solid && altitudeKm_ < floor * 1.5;
            // What is built on a gate site or parcel is solid too.
            if (solid && (nearPlanet_ == sitePlanet_ || !builder_.parcels().empty()) && drive_ == Drive::Normal && wasInSystem &&
                (tour_ == Tour::Off || tour_ == Tour::Done))
                collideShip(before);
        }
        syncCurrentPlanetState();
        gal_ = system_.starPos + sysKm_ / kLyKm;
    }
    if (wasInSystem == inSystem_ && frameBefore == frame_.cell && dt > 0) {
        const dvec3 after = inSystem_ ? sysKm_ : gal_ * kLyKm;
        speedKmS_ = length(after - before) / dt;
        if (speedKmS_ > 1e-9) shipVelDir_ = normalize(after - before);
        // Falling into a black hole, the ship passes the observers at rest ever faster, but never as
        // fast as light (the picture's swirl round the hole is not its speed).
        if (falling_) speedKmS_ = fallSpeed() * kLightSpeedKmS;
    }
    updateShipLook(dt);
}

// What the hull shows of the flight: it leans into its turns, glows when it rubs against air, and
// lowers its ramp once the pilot is out.
void Game::updateShipLook(double dt) {
    rampDown_ = clampd(rampDown_ + (onFoot_ && shipArriving_ <= 0 ? dt : -dt) / 1.6, 0.0, 1.0);
    if (dt <= 0) return;
    // Turn made during the frame, in the ship's own axes: x = nose up, y = nose left, z = roll.
    const Quat turn = lastRot_.conjugate() * rot_;
    lastRot_ = rot_;
    const double sign = turn.w < 0 ? -1.0 : 1.0;
    const double pitchRate = 2.0 * sign * turn.x / dt, yawRate = 2.0 * sign * turn.y / dt;
    const bool steady = onFoot_ || drive_ == Drive::Hyper;
    const double roll = steady ? 0.0 : clampd(yawRate * 0.45, -0.55, 0.55);
    double pitch = steady ? 0.0 : clampd(pitchRate * 0.25, -0.22, 0.22);

    // Coming down on a planet, the hull raises its nose as it sinks (more for a fast descent), and
    // when the gear touches it rocks once or twice before it is still. Lifting off, the nose comes up first.
    const bool low = !onFoot_ && inSystem_ && nearPlanet_ >= 0 && altitudeKm_ < 0.25;
    const double sink = low && lastAltitudeKm_ < 1.0 ? (lastAltitudeKm_ - altitudeKm_) * 1000.0 / dt : 0.0;
    lastAltitudeKm_ = altitudeKm_;
    sinkMS_ += (clampd(sink, -60.0, 60.0) - sinkMS_) * std::min(1.0, 5.0 * dt);
    if (low && !landed_) pitch += 0.17 * saturate(sinkMS_ / 18.0) * (1.0 - smoothstep(0.10, 0.25, altitudeKm_));
    if (!onFoot_ && landed_ != wasLandedLook_) {
        settleVel_ += landed_ ? -(0.25 + 0.5 * saturate(sinkMS_ / 6.0)) : 0.30;
        camSwayVel_.y += landed_ ? -(0.8 + 2.0 * saturate(sinkMS_ / 6.0)) : 0.0;
    }
    wasLandedLook_ = landed_;
    settleVel_ += (-70.0 * settle_ - 7.0 * settleVel_) * dt;
    settle_ = clampd(settle_ + settleVel_ * dt, -0.08, 0.08);
    leanRoll_ += (roll - leanRoll_) * std::min(1.0, 3.5 * dt);
    leanTurnPitch_ += (pitch - leanTurnPitch_) * std::min(1.0, 3.5 * dt);
    leanPitch_ = leanTurnPitch_ + (onFoot_ ? 0.0 : settle_);

    // Friction: the product of the air's density and the square of the speed, with a ceiling.
    double heat = 0.0;
    if (!onFoot_ && inSystem_ && nearPlanet_ >= 0 && system_.planets[size_t(nearPlanet_)].atmosphere && drive_ == Drive::Normal) {
        const double density = std::exp(-std::max(altitudeKm_, 0.0) / 9.0);
        heat = saturate(density * speedKmS_ * speedKmS_ / 9.0);
    }
    shipHeat_ += (heat - shipHeat_) * std::min(1.0, 2.5 * dt);

    // The chase camera is not bolted to the ship: it falls back when the engines push, swings to the
    // outside of a turn, and comes back like a weight on a spring.
    const dvec3 swayTo = onFoot_ ? dvec3() : dvec3(clampd(yawRate * 2.6, -5.0, 5.0), clampd(-pitchRate * 1.6, -3.0, 3.0),
                                                    3.5 * thrust_ + (drive_ == Drive::Hyper ? 7.0 : 0.0) + (drive_ == Drive::Charging ? -2.0 : 0.0));
    const double stiff = 4.5;
    camSwayVel_ += ((swayTo - camSwayM_) * (stiff * stiff) - camSwayVel_ * (2.0 * stiff)) * dt;
    camSwayM_ += camSwayVel_ * dt;
    // The free look eases back behind the ship when asked, and by itself when a jump starts.
    if (onFoot_) camYaw_ = camPitch_ = 0;
    if ((camRecentre_ || drive_ != Drive::Normal) && !orbiting_) {
        const double keep = std::exp(-4.0 * dt);
        camYaw_ *= keep;
        camPitch_ *= keep;
        if (std::fabs(camYaw_) < 1e-3 && std::fabs(camPitch_) < 1e-3) {
            camYaw_ = camPitch_ = 0;
            camRecentre_ = false;
        }
    }
}

dvec3 Game::cursorRay() const {
    const Basis b = viewBasis();
    const double tanY = std::tan(fovY() * 0.5), tanX = tanY * fbW_ / fbH_;
    double nx = cursorX_ / fbW_ * 2.0 - 1.0, ny = 1.0 - cursorY_ / fbH_ * 2.0;
    return normalize(b.right * (nx * tanX) + b.up * (ny * tanY) + b.fwd);
}

void Game::updateHover() {
    if (dialUi_) {
        hoverStar_.reset();
        hoverGalaxy_.reset();
        hoverNebula_.reset();
        hoverPlanet_ = -1;
        if (clickPending_) dialUiClick();
        clickPending_ = false;
        return;
    }
    if (builder_.building() && onFoot_) {
        hoverStar_.reset();
        hoverGalaxy_.reset();
        hoverNebula_.reset();
        hoverPlanet_ = -1;
        const BuildSituation at = buildSituation();
        builder_.updatePreview(at);
        if (clickPending_) {
            builder_.place(at);
            clickPending_ = false;
        }
        return;
    }
    if (looking_ || orbiting_ || cursorX_ < 0 || cursorY_ < 0 || cursorX_ >= fbW_ || cursorY_ >= fbH_ || overBookmarkHud(cursorX_, cursorY_)) {
        hoverStar_.reset();
        hoverGalaxy_.reset();
        hoverNebula_.reset();
        hoverPlanet_ = -1;
        clickPending_ = false;
        return;
    }
    const dvec3 ray = cursorRay();
    const double pixelsPerRadian = fbH_ / (2.0 * std::tan(fovY() * 0.5));
    hoverPlanet_ = -1;
    bool overOwnStar = false, groundBelow = false;
    if (inSystem_) {
        double best = 1e300;
        auto angleTo = [&](const dvec3& rel, double radius, double& dist) {
            dist = length(rel);
            double angle = std::acos(clampd(dot(rel / dist, ray), -1.0, 1.0));
            return angle - std::max(std::asin(clampd(radius / dist, 0.0, 1.0)), kHoverPixels / pixelsPerRadian);
        };
        for (const Planet& p : system_.planets) {
            double dist;
            if (angleTo(p.posKm - sysKm_, p.radiusKm, dist) < 0 && dist < best) {
                best = dist;
                hoverPlanet_ = p.index;
            }
        }
        double dist;
        const double starKm = system_.star.radius * kSolarRadiusKm * (system_.star.cls == StarClass::BlackHole ? kShadowRs : 1.0);
        if (hoverPlanet_ < 0 && angleTo(-sysKm_, starKm, dist) < 0) overOwnStar = true;
        // Standing on a planet, the ground hides everything below the horizon.
        if (nearPlanet_ >= 0 && altitudeKm_ < 50.0) {
            dvec3 up = normalize(sysKm_ - system_.planets[size_t(nearPlanet_)].posKm);
            groundBelow = dot(ray, up) < -0.02;
        }
    }
    if (groundBelow) {
        hoverPlanet_ = -1;
        hoverStar_.reset();
        hoverGalaxy_.reset();
        hoverNebula_.reset();
    } else if (hoverPlanet_ >= 0) {
        hoverStar_.reset();
        hoverGalaxy_.reset();
        hoverNebula_.reset();
    } else if (overOwnStar) {
        Star s{};
        hoverGalaxy_.reset();
        hoverNebula_.reset();
        if (stars_->find(system_.id, s)) hoverStar_ = StarHit{system_.id, s, system_.starPos, length(sysKm_) / kLyKm, 0.0};
    } else if (frameCount_ % 2 == 0) {
        const double exposure = starExposure();
        StarHit star;
        const bool hasStar = stars_->pick(gal_, ray, pixelsPerRadian, exposure, star) && !(inSystem_ && star.id == system_.id);
        NebulaHit nebula;
        const bool hasNebula = NebulaRenderer::pick(stars_->nebulae(), gal_, ray, pixelsPerRadian, nebula);
        GalaxyHit galaxy;
        const bool hasGalaxy = far_->pick(frame_, gal_, ray, pixelsPerRadian, galaxy);
        // A star wins when the cursor is right on it; otherwise the nebula or the galaxy behind it.
        hoverStar_.reset();
        hoverGalaxy_.reset();
        hoverNebula_.reset();
        if (hasStar && (star.pixels < 5.0 || (!hasNebula && !hasGalaxy))) hoverStar_ = star;
        else if (hasNebula) hoverNebula_ = nebula;
        else if (hasGalaxy) hoverGalaxy_ = galaxy;
    }

    if (clickPending_ && (hoverPlanet_ >= 0 || hoverStar_ || hoverNebula_ || hoverGalaxy_)) synth_->trigger(Sound::Target);
    if (clickPending_) {
        Target t;
        if (hoverPlanet_ >= 0) {
            t.kind = Target::Kind::Planet;
            t.planetIndex = hoverPlanet_;
            t.name = system_.planets[size_t(hoverPlanet_)].name;
            target_ = t;
        } else if (hoverStar_) {
            t.kind = Target::Kind::Star;
            t.star = *hoverStar_;
            t.name = galaxy_->starName(hoverStar_->id);
            target_ = t;
        } else if (hoverNebula_) {
            t.kind = Target::Kind::Nebula;
            t.nebula = hoverNebula_->index;
            t.name = stars_->nebulae()[hoverNebula_->index].name;
            target_ = t;
        } else if (hoverGalaxy_) {
            t.kind = Target::Kind::Galaxy;
            t.galaxy = hoverGalaxy_->desc;
            t.name = hoverGalaxy_->desc.name + " galaxy";
            target_ = t;
        }
    }
    clickPending_ = false;
}

}  // namespace wx
