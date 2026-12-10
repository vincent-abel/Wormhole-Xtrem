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
    sitePlanet_ = -1;
    for (const Planet& p : system_.planets)
        if (p.gate) sitePlanet_ = p.index;
    gate_ = GateState::Idle;
    gateOpen_ = 0;
    locks_ = 0;
    dialled_.clear();
    dialUi_ = false;
    if (sitePlanet_ >= 0) {
        const CivilizationProfile civ = planetCivilization(sitePlanet_);
        {
            WX_TRACE("site-generate");
            site_ = generateSite(system_.planets[size_t(sitePlanet_)], &civ);
        }
        const PlanetType kind = system_.planets[size_t(sitePlanet_)].type;
        {
            WX_TRACE("site-collision");
            solid_ = SiteCollision(site_, kind == PlanetType::Terran || kind == PlanetType::Ocean);
        }
        {
            WX_TRACE("site-upload");
            siteRenderer_->setSite(site_);
        }
        {
            WX_TRACE("address-book");
            buildAddressBook();
        }
    }
    carried_ = -1;
    settleParked(nullptr);      // a ship left here earlier stands where its planet has taken it since
    if (pendingBookmark_ && pendingBookmark_->star == system_.id) {
        const Bookmark b = *pendingBookmark_;
        pendingBookmark_.reset();
        if (b.planet >= 0 && b.planet < int(system_.planets.size())) {
            Target t;
            t.kind = Target::Kind::Planet;
            t.planetIndex = b.planet;
            t.name = system_.planets[size_t(b.planet)].name;
            target_ = t;
            notify("Bookmark: " + b.name + " targeted  -  " + keyName(settings_.key[int(Action::Jump)]) + " to jump there");
        }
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
    siteRenderer_->setSite(generateSite(p, &civ));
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
    carried_ = -1;
    nearPlanet_ = -1;
    planets_->setSystem(nullptr);
    sitePlanet_ = -1;
    dialUi_ = false;
    if (target_ && target_->kind == Target::Kind::Planet) target_.reset();
    hoverPlanet_ = -1;
    falling_ = danger_ = false;
    clearParcelState();
    parcelPlanet_ = -1;
    netSubscribed_ = false;
    subscribedPlanet_ = {};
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

PlanetKey Game::currentPlanetKey() const {
    return {frame_.cell, inSystem_ ? system_.id : StarId{}, inSystem_ ? nearPlanet_ : -1};
}

PlanetKey Game::hubPlanetKey() const {
    if (netClient_ && netClient_->state() == net::ConnectionState::Connected) return netClient_->hubPlanet();
    if (galaxy_->params().isMilkyWay && frame_.cell == GalaxyCell{0, 0, 0}) return kEarthPlanetKey;
    return {};
}

CivilizationProfile Game::planetCivilization(int planetIndex) const {
    const Planet& p = system_.planets[size_t(planetIndex)];
    const PlanetKey pk{frame_.cell, system_.id, planetIndex};
    CivilizationProfile prof = classifyPlanet(p, pk == hubPlanetKey());
    if (opt_.era.empty() && opt_.state.empty()) return prof;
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
    return civilizationProfile(p, era, state);
}

std::string Game::planetDisplayName(const Planet& p) const {
    const PlanetKey pk{frame_.cell, system_.id, p.index};
    if (planetDiscovery_ && planetDiscovery_->planet == pk && !planetDiscovery_->customName.empty()) {
        return planetDiscovery_->customName;
    }
    return p.name;
}

// The clock moves on by itself: at the pace of the server for everyone who plays on it, at the
// game's own pace otherwise. How much of its planet's turn the ship takes is settled first: all of it
// on the ground and in the low air, none in a jump, and a share that changes smoothly in between.
void Game::advanceClock(double dt) {
    if (inSystem_ && nearPlanet_ >= 0) {
        const bool held = onFoot_ || landed_;
        const double wanted = held ? 1.0 : (hyperdrive_.phase() == Drive::Hyper || falling_ ? 0.0 : carriedShare(system_.planets[size_t(nearPlanet_)], altitudeKm_));
        carried_ = carried_ < 0 || held ? wanted : carried_ + clampd(wanted - carried_, -2.0 * dt, 2.0 * dt);
    } else {
        carried_ = -1;
    }
    setClock(sharedClock() ? netClient_->worldClock() : clock_ + dt * clockRate_);
}

void Game::setClock(double clock) {
    const std::vector<Quat> before = spins();
    clock_ = clock;
    if (planets_) planets_->setClock(clock_);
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
    auto turnOf = [&](int planet) { return (spin(planet) * before[size_t(planet)].conjugate()).normalized(); };
    if (tour_ == Tour::Descent && tourPlanet_ >= 0 && tourPlanet_ < int(system_.planets.size())) tourEndDir_ = turnOf(tourPlanet_).rotate(tourEndDir_);
    if (nearPlanet_ < 0) return;
    const Planet& p = system_.planets[size_t(nearPlanet_)];
    const double share = carried_ >= 0 ? carried_ : (onFoot_ || landed_ ? 1.0 : carriedShare(p, altitudeKm_));
    if (share <= 0) return;
    Quat turn = turnOf(nearPlanet_);
    if (share < 1) {
        // A part of the turn: about the same axis, by that share of the angle.
        const dvec3 axis(turn.x, turn.y, turn.z);
        const double sine = length(axis);
        if (sine < 1e-15) return;
        const double angle = 2.0 * std::atan2(sine, std::fabs(turn.w));
        turn = Quat::axisAngle(axis / (turn.w < 0 ? -sine : sine), angle * share);
    }
    auto carry = [&](dvec3& atKm) { atKm = p.posKm + turn.rotate(atKm - p.posKm); };
    carry(sysKm_);
    rot_ = (turn * rot_).normalized();
    lastRot_ = (turn * lastRot_).normalized();
    footHeading_ = turn.rotate(footHeading_);
    shipVelDir_ = turn.rotate(shipVelDir_);
    if (leavingShip_ > 0) {
        carry(leaveFromKm_);
        carry(leaveToKm_);
        leaveHeadFrom_ = turn.rotate(leaveHeadFrom_);
        leaveHeadTo_ = turn.rotate(leaveHeadTo_);
    }
    if (shipArriving_ > 0) {
        carry(arriveFromKm_);
        carry(arriveToKm_);
        arriveRot_ = (turn * arriveRot_).normalized();
    }
    gal_ = system_.starPos + sysKm_ / kLyKm;
}

// The parked ship stands on its planet. parked_ holds it in the frame of the system, which is right
// for one reading of the clock only; so its place on the planet is kept too, in the planet's own
// frame, and parked_ is set from it each time the clock moves: it does not drift, however long it
// waits. A parked_ that is no longer what was written here has been given a new place by the game
// (the pilot left the ship, or called it): that place is the one that counts, and it is the place
// of the moment before the clock moved (`before`; null when the clock has not moved).
void Game::settleParked(const std::vector<Quat>* before) {
    if (!shipIsHere() || parked_.planet < 0 || parked_.planet >= int(system_.planets.size())) return;
    const Planet& p = system_.planets[size_t(parked_.planet)];
    const Quat now = spin(parked_.planet);
    auto same = [](const Quat& a, const Quat& b) { return a.w == b.w && a.x == b.x && a.y == b.y && a.z == b.z; };
    const bool moved = parked_.posKm.x != parkedSeenKm_.x || parked_.posKm.y != parkedSeenKm_.y || parked_.posKm.z != parkedSeenKm_.z ||
                       !same(parked_.rot, parkedSeenRot_);
    if (moved) {
        const Quat was = (before && before->size() == system_.planets.size() ? (*before)[size_t(parked_.planet)] : now).conjugate();
        parkedBodyKm_ = was.rotate(parked_.posKm - p.posKm);
        parkedBodyRot_ = (was * parked_.rot).normalized();
    }
    parked_.posKm = parkedSeenKm_ = p.posKm + now.rotate(parkedBodyKm_);
    parked_.rot = parkedSeenRot_ = (now * parkedBodyRot_).normalized();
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
    std::printf("place t=%6.1f s  clock=%9.1f  hour=%s  alt=%.4f km  carried=%.2f  pilot moved %.4f m (%.4f %.4f %.4f)", time_, clock_,
                hourText(nearPlanet_, sysKm_).c_str(), altitudeKm_, carried_, length(moved), moved.x, moved.y, moved.z);
    if (nearPlanet_ == sitePlanet_) {
        const dvec3 m = toSiteM(sysKm_);
        std::printf("  site %.3f %.3f %.3f", m.x, m.y, m.z);
    }
    if (ship) std::printf("  ship moved %.4f m", length(shipMoved));
    std::printf("  sun %.3f\n", dot(normalize(sysKm_ - p.posKm), normalize(-p.posKm)));
    std::fflush(stdout);
}

std::string Game::hourText(int planet, const dvec3& posKm) const {
    const Planet& p = system_.planets[size_t(planet)];
    const double hour = solarHour(p, clock_, spin(planet).conjugate().rotate(normalize(posKm - p.posKm)));
    const int minutes = int(std::lround(hour * 60.0)) % (24 * 60);
    return fmt("%02d:%02d", minutes / 60, minutes % 60);
}

// The hour a scene starts at: the one asked with --time-of-day, or the one the scene needs (a city
// by day in the morning, a city by night after midnight). The clock is moved to the next time it is
// that hour at the place: the gate of the scene's world if it has one, the ground under the ship
// otherwise. What stands on the ground turns with it, and so stays where the scene put it.
void Game::setSceneHour() {
    double hour = opt_.timeOfDay;
    if (hour < 0 && opt_.planetType == "nightcity") hour = 0.5;
    const bool footScene = opt_.scene == "city" || opt_.scene == "gate" || opt_.scene == "gatetour" || opt_.scene == "ship" || opt_.scene == "portrait";
    // The scenes on foot in a city have their own light (see placeScene); the others see it in the morning.
    if (hour < 0 && opt_.planetType == "city" && !footScene) hour = 10.0;
    if (hour < 0) return;
    hour = std::fmod(std::fmod(hour, 24.0) + 24.0, 24.0);
    if (tour_ == Tour::Start) {
        // The demonstration has not reached its world yet: the hour is that of its gate. Unless one
        // was asked, it starts early in the morning (or in the evening), so that the minute of
        // flight and the walk to the gate, which are hours on a world that turns fast, all pass by
        // day (or by night).
        const StarSystem sys = generateSystem(*galaxy_, tourStar_.id, tourStar_.star);
        if (tourPlanet_ < 0 || tourPlanet_ >= int(sys.planets.size())) return;
        const Planet& p = sys.planets[size_t(tourPlanet_)];
        const Terrain there(p);
        if (!there.hasSite()) return;
        const double start = opt_.timeOfDay >= 0 ? hour : (opt_.planetType == "nightcity" ? 19.5 : 7.5);
        clock_ = clockAtSolarHour(p, there.siteDir(), start, clock_);
        planets_->setClock(clock_);
        return;
    }
    if (!inSystem_) return;
    const int planet = nearPlanet_ >= 0 ? nearPlanet_ : sitePlanet_;
    if (planet < 0) return;
    const Planet& p = system_.planets[size_t(planet)];
    const Terrain* there = planets_->terrain(planet);
    const dvec3 place = there->hasSite() ? there->siteDir() : spin(planet).conjugate().rotate(normalize(sysKm_ - p.posKm));
    carried_ = -1;
    setClock(clockAtSolarHour(p, place, hour, clock_));
}

}  // namespace wx
