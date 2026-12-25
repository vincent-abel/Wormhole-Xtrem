// The system the ship is in: entering and leaving it, its worlds, its clock and the planets carried along.
#include "game/game.h"

namespace wx {

void Game::enterSystem(const StarHit& hit) {
    WX_TRACE("enter-system");
    system_ = generateSystem(*galaxy_, hit.id, hit.star);
    sysKm_ = (gal_ - system_.starPos) * kLyKm;
    inSystem_ = true;
    {
        WX_TRACE("planets-system");
        planets_->setSystem(&system_);
    }
    if (target_ && target_->kind == Target::Kind::Planet) target_.reset();
    previewFovY_ = 0;
    eyeHeld_ = false;
    sitePlanet_ = -1;
    for (const Planet& p : system_.planets)
        if (p.gate) sitePlanet_ = p.index;
    gate_.reset();
    wakeAge_ = 1e9;
    dialUi_ = false;
    if (sitePlanet_ >= 0) {
        const CivilizationProfile civ = planetCivilization(sitePlanet_);
        if (!system_.wormhole && (!opt_.era.empty() || !opt_.state.empty()) &&
            civ.era == CivilizationEra::SciFi && civ.state == SettlementState::Metropolis &&
            system_.planets[size_t(sitePlanet_)].city) {
            system_.wormhole = cityOrbitalWormholeForPlanet(*galaxy_, system_.id, system_.planets[size_t(sitePlanet_)]);
        }
        Site site;
        model::SiteDressing dressing;
        {
            WX_TRACE("site-generate");
            site = generateSite(system_.planets[size_t(sitePlanet_)], &civ);
            dressing = model::dressSite(site, models_);
        }
        const PlanetType kind = system_.planets[size_t(sitePlanet_)].type;
        useSite(std::move(site), std::move(dressing), kind == PlanetType::Terran || kind == PlanetType::Ocean);
        {
            WX_TRACE("address-book");
            buildAddressBook();
        }
    }
    carrier_.forget();
    settleParked(nullptr);      // a ship left here earlier stands where its planet has taken it since
    bookmarks_.enteredSystem(bookmarkSituation());   // a bookmarked planet of it may become the target
    checkFindEarthCompletion();
}

void Game::useSite(Site site, model::SiteDressing dressing, bool trees) {
    site_ = std::move(site);
    dressing_ = std::move(dressing);
    {
        WX_TRACE("site-collision");
        solid_ = SiteCollision(site_, trees, &dressing_);
    }
    {
        WX_TRACE("site-upload");
        siteRenderer_->setSite(site_, dressing_);
    }
}

// The driver finishes compiling a program only when it first draws with it, for each state it draws
// in (into the sun's shadow maps, into the antialiased scene): for a city, its gate and its people
// that is about a second and a half (half of it for the buildings' program alone, which cannot be
// split), and it would freeze the picture when a city first comes into view, or when its system is
// entered at the end of a jump or in the tunnel of a gate. So while the game loads, behind its
// loading screen, a city made for the purpose is drawn once, as seen from its plaza with the gate
// open and the sun's shadows, into a single pixel. With the driver's own cache on disk this costs a
// few milliseconds at later starts.
void Game::warmUpSite() {
    if (siteWarm_ || fbW_ <= 0 || fbH_ <= 0) return;
    siteWarm_ = true;
    WX_TRACE("site-warm-up");
    Planet p;
    p.type = PlanetType::Terran;
    p.seed = 0x5741524D55505ull;
    p.radiusKm = 6000.0;
    p.atmosphere = p.gate = p.city = true;
    const CivilizationProfile civ = civilizationProfile(p, CivilizationEra::SciFi, SettlementState::Metropolis);
    const Site city = generateSite(p, &civ);
    siteRenderer_->setSite(city, model::dressSite(city, models_));
    // The site's own axes (east, up, north) taken as the world's, the camera on the plaza.
    const dvec3 east(1, 0, 0), up(0, 1, 0), north(0, 0, -1), camM(-26.0, kEyeM, -64.0);
    Basis basis;
    basis.fwd = normalize(north * 0.9 + east * 0.35);
    basis.up = up;
    basis.right = normalize(cross(basis.fwd, basis.up));
    const double aspect = double(fbW_) / fbH_;
    SiteView sv;
    sv.originKm = -(east * camM.x + up * camM.y + north * camM.z) / 1000.0;
    sv.east = east; sv.up = up; sv.north = north;
    sv.viewProj = viewProjection(basis, kFootFovY, aspect, kNearKm);
    sv.sunDir = normalize(up * 2.0 + east);       // the sun up, so that everything casts a shadow
    for (int i = 0; i < 3; ++i) sv.sunColor[i] = sv.skyColor[i] = 1.0f;
    sv.time = time_;
    sv.gateOpen = 1.0;
    sv.gateAge = 0.5;
    sv.locks = kGateLength;
    sv.dome = 1.0;
    sv.planetRadiusM = p.radiusKm * 1000.0;
    sv.cameraM = camM;
    environment_->bind({0.45, 0.89, 0.0}, 0.0, 1.0);
    glEnable(GL_SCISSOR_TEST);
    glScissor(0, 0, 1, 1);
    SunShadowMaps::Fit fit;
    fit.originKm = sv.originKm;
    fit.east = sv.east; fit.up = sv.up; fit.north = sv.north;
    fit.sunDir = sv.sunDir;
    fit.camera = basis;
    fit.fovY = kFootFovY;
    fit.aspect = aspect;
    sunShadows_->off();
    if (sunShadows_->fit(fit)) {
        for (int i = 0; i < kSunCascades; ++i) {
            sunShadows_->begin(i);
            SiteView caster = sv;
            caster.viewProj = sunShadows_->caster(i);
            siteRenderer_->draw(caster);
        }
        sunShadows_->end();
    }
    glBindFramebuffer(GL_FRAMEBUFFER, hdrFbo_);
    glViewport(0, 0, fbW_, fbH_);
    siteRenderer_->draw(sv);
    // And the passes that only work near the ground: the darkening of corners, and the glow of lights.
    hdrResolved_ = depthResolved_ = false;
    resolveHdr(true);
    AmbientOcclusion::View ao;
    ao.camera = basis;
    ao.tanHalf = std::tan(kFootFovY * 0.5);
    ao.aspect = aspect;
    ao.nearKm = kNearKm;
    ao.sunDir = sv.sunDir;
    occlusion_->compute(hdrDepth_, fbW_, fbH_, ao);
    occlusion_->apply(hdrColor_, hdrDepth_, fbW_, fbH_);
    if (samples_ > 1) {
        glBindFramebuffer(GL_FRAMEBUFFER, hdrFbo_);
        glViewport(0, 0, fbW_, fbH_);
        glDisable(GL_DEPTH_TEST);
        glDepthMask(GL_FALSE);
        glDisable(GL_BLEND);
        glUseProgram(copyProgram_);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, hdrColor_);
        setInt(copyProgram_, "uSrc", 0);
        glBindVertexArray(emptyVao_);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        glDepthMask(GL_TRUE);
    }
    bloom_->compute(hdrColor_, fbW_, fbH_, 2.0);
    hdrResolved_ = depthResolved_ = false;
    // The scanner's spheres, drawn over the finished picture: one, so that the first scan does not
    // wait for the driver either.
    {
        glBindFramebuffer(GL_FRAMEBUFFER, ldrFbo_);
        glViewport(0, 0, fbW_, fbH_);
        ScanView scan;
        scan.viewProj = viewProjection(basis, kFootFovY, aspect, kNearKm);
        scan.camera = basis;
        ScanSphere sphere;
        sphere.centreKm = basis.fwd * 10.0;
        sphere.radiusKm = 1.0;
        scan.spheres.push_back(sphere);
        scanRenderer_->draw(scan);
    }
    glDisable(GL_SCISSOR_TEST);
    sunShadows_->off();
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

void Game::leaveSystem() {
    WX_TRACE("leave-system");
    settleParked(nullptr);      // where the ship stands on its planet is fixed before the system is left
    gal_ = system_.starPos + sysKm_ / kLyKm;
    inSystem_ = false;
    carrier_.forget();
    nearPlanet_ = -1;
    planets_->setSystem(nullptr);
    sitePlanet_ = -1;
    dialUi_ = false;
    if (target_ && target_->kind == Target::Kind::Planet) target_.reset();
    hoverPlanet_ = -1;
    hole_.release();
    builder_.clear();
    net_.resubscribe();
}

void Game::startInSolarSystem() {
    const std::vector<Star> cell = galaxy_->generateCell(kSolCell);
    if (cell.empty()) return;
    const dvec3 solPos = Galaxy::starPosition(kSolCell, cell[0]);
    gal_ = solPos;
    enterSystem({kSolStarId, cell[0], solPos, 0.0, 0.0});
    if (system_.planets.size() > 2) {
        const Planet& earth = system_.planets[2];
        const dvec3 sunDir = normalize(-earth.posKm);
        const dvec3 side = normalize(cross(sunDir, dvec3(0, 1, 0)));
        sysKm_ = earth.posKm + (sunDir * 2.4 + side * 1.5 + dvec3(0, 0.7, 0)) * earth.radiusKm;
        rot_ = quatLookAt(earth.posKm - sysKm_, dvec3(0, 1, 0));
        lastRot_ = rot_;
        gal_ = system_.starPos + sysKm_ / kLyKm;
        referenceDistanceLy(&nearPlanet_, &altitudeKm_);
        syncCurrentPlanetState();
    }
}

void Game::startLostEarthMode() {
    FindEarthQuest& q = findEarth();
    if (!q.active) {
        startLostEarthQuest(q, universe_.seed());
        keepProgress();
    }
    gal_ = q.startPos;
    rot_ = quatLookAt(normalize(-gal_), dvec3(0, 1, 0));
    lastRot_ = rot_;
    notify("Find Earth: stranded on the outer arm  -  scan worlds or relight gates for clues");
}

PlanetKey Game::currentPlanetKey() const {
    return {frame_.cell, inSystem_ ? system_.id : StarId{}, inSystem_ ? nearPlanet_ : -1};
}

PlanetKey Game::hubPlanetKey() const {
    if (net_.online()) return net_.hubPlanet();
    if (galaxy_->params().isMilkyWay && frame_.cell == GalaxyCell{0, 0, 0}) return kEarthPlanetKey;
    return {};
}

CivilizationProfile Game::planetCivilization(int planetIndex) const {
    const Planet& p = system_.planets[size_t(planetIndex)];
    const PlanetKey pk{frame_.cell, system_.id, planetIndex};
    CivilizationProfile prof = classifyPlanet(p, pk == hubPlanetKey());
    // --people: every world that has a civilization is built by this people.
    People people = prof.people;
    if (!opt_.people.empty()) parsePeople(opt_.people.c_str(), people);
    if (opt_.era.empty() && opt_.state.empty()) return people == prof.people ? prof : civilizationProfile(p, prof.era, prof.state, people);
    CivilizationEra era = prof.era;
    SettlementState state = prof.state;
    if (!opt_.era.empty()) {
        parseCivilizationEra(opt_.era.c_str(), era);
        if (opt_.state.empty() && state == SettlementState::Wild && era != CivilizationEra::None) {
            state = (era == CivilizationEra::Prehistoric) ? SettlementState::Outpost : SettlementState::Metropolis;
        }
    }
    if (!opt_.state.empty()) {
        parseSettlementState(opt_.state.c_str(), state);
        if (state != SettlementState::Wild && era == CivilizationEra::None) era = CivilizationEra::SciFi;
    }
    return civilizationProfile(p, era, state, people);
}

std::string Game::planetDisplayName(const Planet& p) const {
    const PlanetKey pk{frame_.cell, system_.id, p.index};
    const DiscoveryRecord* given = worldName(pk);
    return given ? given->customName : p.name;
}

// Where the ship is near its planet, for the carrying.
CarrySituation Game::carrySituation() const {
    CarrySituation at;
    if (inSystem_ && nearPlanet_ >= 0) at.planet = &system_.planets[size_t(nearPlanet_)];
    at.altitudeKm = altitudeKm_;
    at.held = onFoot_ || landed_;
    at.loose = hyperdrive_.phase() == Drive::Hyper || hole_.falling();
    return at;
}

// The clock moves on by itself: at the pace of the server for everyone who plays on it, at the
// game's own pace otherwise. How much of its planet's turn the ship takes is settled first.
void Game::advanceClock(double dt) {
    carrier_.follow(carrySituation(), dt);
    setClock(clock_.next(dt, sharedClock() ? std::optional<double>(net_.worldClock()) : std::nullopt));
}

void Game::setClock(double clock) {
    const std::vector<Quat> before = spins();
    clock_.set(clock);
    if (planets_) planets_->setClock(clock_.now());
    carryWithPlanets(before);
}

// Turns what the planets carry from where their spin had it (`before`, one rotation per planet of
// the system) to where it has it now: the parked ship, what is built, the place the demonstration
// lands on, and, near a planet, the player, with the share of the turn that reaches that height.
// On the ground that share is the whole turn, so that someone who stands still stays on the same
// stone while the sun goes round; high in orbit it is none, and the planet is seen turning.
void Game::carryWithPlanets(const std::vector<Quat>& before) {
    if (!inSystem_ || before.size() != system_.planets.size()) return;
    settleParked(&before);
    turnParcelFrames();
    if (tour_ == Tour::Descent && tourPlanet_ >= 0 && tourPlanet_ < int(system_.planets.size()))
        tourEndDir_ = PlanetCarrier::turn(dvec3(), before[size_t(tourPlanet_)], spin(tourPlanet_), 1.0)->direction(tourEndDir_);
    if (nearPlanet_ < 0) return;
    const Planet& p = system_.planets[size_t(nearPlanet_)];
    const std::optional<PlanetTurn> turn = PlanetCarrier::turn(p.posKm, before[size_t(nearPlanet_)], spin(nearPlanet_), carrier_.share(carrySituation()));
    if (!turn) return;
    sysKm_ = turn->point(sysKm_);
    rot_ = turn->attitude(rot_);
    lastRot_ = turn->attitude(lastRot_);
    footHeading_ = turn->direction(footHeading_);
    shipVelDir_ = turn->direction(shipVelDir_);
    if (leavingShip_ > 0) {
        leaveFromKm_ = turn->point(leaveFromKm_);
        leaveToKm_ = turn->point(leaveToKm_);
        leaveHeadFrom_ = turn->direction(leaveHeadFrom_);
        leaveHeadTo_ = turn->direction(leaveHeadTo_);
    }
    if (shipArriving_ > 0) {
        arriveFromKm_ = turn->point(arriveFromKm_);
        arriveToKm_ = turn->point(arriveToKm_);
        arriveRot_ = turn->attitude(arriveRot_);
    }
    gal_ = system_.starPos + sysKm_ / kLyKm;
}

// The parked ship stands on its planet, and is set from where it stands there each time the clock
// moves (PlanetCarrier::settleParked). `before`: the planets' spins before the clock moved; null
// when it has not moved.
void Game::settleParked(const std::vector<Quat>* before) {
    if (!shipIsHere() || parked_.planet < 0 || parked_.planet >= int(system_.planets.size())) return;
    const Planet& p = system_.planets[size_t(parked_.planet)];
    const Quat now = spin(parked_.planet);
    const Quat was = before && before->size() == system_.planets.size() ? (*before)[size_t(parked_.planet)] : now;
    const CarriedPlace place = carrier_.settleParked({parked_.posKm, parked_.rot}, p.posKm, was, now);
    parked_.posKm = place.posKm;
    parked_.rot = place.rot;
}

// For scripted checks: prints once a second where the pilot and the parked ship stand on the ground
// of the nearest planet, in that planet's own frame (metres from where each stood at the first
// line) and, on a gate world, in the metres of the site. Someone who stands still must stay at zero
// while the hour goes by.
void Game::tracePlace() {
    if (!inSystem_ || nearPlanet_ < 0 || time_ - traceTime_ < 1.0) return;
    static bool first = true;
    static dvec3 pilotFrom, shipFrom;
    const Planet& p = system_.planets[size_t(nearPlanet_)];
    const Quat toBody = spin(nearPlanet_).conjugate();
    const dvec3 pilot = toBody.rotate(sysKm_ - p.posKm);
    const bool ship = shipIsHere() && parked_.planet == nearPlanet_;
    const dvec3 shipAt = ship ? toBody.rotate(parked_.posKm - p.posKm) : dvec3();
    if (first) {
        pilotFrom = pilot;
        shipFrom = shipAt;
        first = false;
    }
    traceTime_ = time_;
    const dvec3 moved = (pilot - pilotFrom) * 1000.0, shipMoved = (shipAt - shipFrom) * 1000.0;
    std::printf("place t=%6.1f s  clock=%9.1f  hour=%s  alt=%.4f km  carried=%.2f  pilot moved %.4f m (%.4f %.4f %.4f)", time_, clock_.now(),
                hourText(nearPlanet_, sysKm_).c_str(), altitudeKm_, carrier_.carried(), length(moved), moved.x, moved.y, moved.z);
    if (nearPlanet_ == sitePlanet_) {
        const dvec3 m = toSiteM(sysKm_);
        std::printf("  site %.3f %.3f %.3f", m.x, m.y, m.z);
    }
    if (ship) std::printf("  ship moved %.4f m", length(shipMoved));
    if (ship || (!onFoot_ && landed_))
        std::printf("  ship leaning %.2f deg nose up, %.2f deg right down%s, legs %+.2f %+.2f %+.2f %+.2f m", restPitch_ * 180.0 / kPi, restRoll_ * 180.0 / kPi,
                    rest_.steep ? " (steep: level)" : "", restLegs_[0], restLegs_[1], restLegs_[2], restLegs_[3]);
    std::printf("  sun %.3f\n", dot(normalize(sysKm_ - p.posKm), normalize(-p.posKm)));
    std::fflush(stdout);
}

std::string Game::hourText(int planet, const dvec3& posKm) const {
    return clock_.hourText(system_.planets[size_t(planet)], spin(planet), posKm);
}

// The hour a scene starts at (WorldClock::sceneHour). The clock is moved to the next time it is
// that hour at the place: the gate of the scene's world if it has one, the ground under the ship
// otherwise. What stands on the ground turns with it, and so stays where the scene put it.
void Game::setSceneHour() {
    const std::optional<WorldClock::SceneHour> hour = WorldClock::sceneHour(opt_.timeOfDay, opt_.planetType, opt_.scene);
    if (!hour) return;
    if (tour_ == Tour::Start) {
        // The demonstration has not reached its world yet: the hour is that of its gate.
        const StarSystem sys = generateSystem(*galaxy_, tourStar_.id, tourStar_.star);
        if (tourPlanet_ < 0 || tourPlanet_ >= int(sys.planets.size())) return;
        const Planet& p = sys.planets[size_t(tourPlanet_)];
        const Terrain there(p);
        if (!there.hasSite()) return;
        clock_.set(clock_.atHour(p, there.siteDir(), hour->tourStart));
        planets_->setClock(clock_.now());
        return;
    }
    if (!inSystem_) return;
    const int planet = nearPlanet_ >= 0 ? nearPlanet_ : sitePlanet_;
    if (planet < 0) return;
    const Planet& p = system_.planets[size_t(planet)];
    const Terrain* there = planets_->terrain(planet);
    const bool atGate = there->hasSite() && opt_.scene.rfind("resource", 0) != 0 && opt_.scene != "lake" && opt_.scene != "river" &&
                        opt_.scene != "sea" && opt_.scene.rfind("wild-", 0) != 0 && opt_.scene.rfind("outpost", 0) != 0;     // those scenes are out in the wild
    const dvec3 place = atGate ? there->siteDir() : spin(planet).conjugate().rotate(normalize(sysKm_ - p.posKm));
    carrier_.forget();
    setClock(clock_.atHour(p, place, hour->hour));
    // High above a settlement the ship does not turn with the ground: it is put over it again.
    if (opt_.scene == "settlement") placeSettlementScene();
}

}  // namespace wx
