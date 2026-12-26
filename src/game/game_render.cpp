// Drawing a frame: render targets, the backdrop kept behind menus, exposure and the whole render pass.
#include "game/game.h"
#include "game/post_shaders.h"

namespace wx {

namespace {
constexpr double kOverDrawnGroundKm = 0.001;    // the least the camera keeps over the ground as drawn
}  // namespace

int Game::wantedSamples() const {
    const int n = opt_.antialiasing > 0 ? opt_.antialiasing : settings_.antialiasing;
    GLint most = 1;
    glGetIntegerv(GL_MAX_SAMPLES, &most);
    return std::clamp(n, 1, std::max(1, int(most)));
}

void Game::createTargets(int w, int h) {
    releaseBackdrop();
    if (hdrFbo_) {
        const GLuint fbos[] = {hdrFbo_, ldrFbo_, lensFbo_, resolveFbo_, outFbo_ != ldrFbo_ ? outFbo_ : 0, motionFbo_};
        for (GLuint f : fbos)
            if (f) glDeleteFramebuffers(1, &f);
        const GLuint textures[] = {hdrColor_, hdrDepth_, ldrColor_, lensColor_, msColor_, msDepth_, msLdrColor_, motionColor_};
        for (GLuint t : textures)
            if (t) glDeleteTextures(1, &t);
        resolveFbo_ = outFbo_ = msColor_ = msDepth_ = msLdrColor_ = motionFbo_ = motionColor_ = 0;
    }
    if (heldFbo_) {
        glDeleteFramebuffers(1, &heldFbo_);
        glDeleteTextures(1, &heldColor_);
        heldFbo_ = heldColor_ = 0;
    }
    samples_ = wantedSamples();
    auto makeTexture = [&](GLenum internal) {
        GLuint t;
        glGenTextures(1, &t);
        glBindTexture(GL_TEXTURE_2D, t);
        glTexStorage2D(GL_TEXTURE_2D, 1, internal, w, h);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        return t;
    };
    auto makeMultisampled = [&](GLenum internal) {
        GLuint t;
        glGenTextures(1, &t);
        glBindTexture(GL_TEXTURE_2D_MULTISAMPLE, t);
        glTexStorage2DMultisample(GL_TEXTURE_2D_MULTISAMPLE, samples_, internal, w, h, GL_TRUE);
        return t;
    };
    auto makeFbo = [](GLenum target, GLuint color, GLuint depth, const char* what) {
        GLuint f;
        glGenFramebuffers(1, &f);
        glBindFramebuffer(GL_FRAMEBUFFER, f);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, target, color, 0);
        if (depth) glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, target, depth, 0);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) throw std::runtime_error(std::string(what) + " framebuffer is incomplete");
        return f;
    };
    hdrColor_ = makeTexture(GL_RGBA16F);
    hdrDepth_ = makeTexture(GL_DEPTH_COMPONENT32F);
    ldrColor_ = makeTexture(GL_RGBA8);
    lensColor_ = makeTexture(GL_RGBA16F);
    lensFbo_ = makeFbo(GL_TEXTURE_2D, lensColor_, 0, "lensing");
    motionColor_ = makeTexture(GL_RG16F);
    motionFbo_ = makeFbo(GL_TEXTURE_2D, motionColor_, hdrDepth_, "motion");
    if (samples_ > 1) {
        msColor_ = makeMultisampled(GL_RGBA16F);
        msDepth_ = makeMultisampled(GL_DEPTH_COMPONENT32F);
        msLdrColor_ = makeMultisampled(GL_RGBA8);
        hdrFbo_ = makeFbo(GL_TEXTURE_2D_MULTISAMPLE, msColor_, msDepth_, "HDR");
        resolveFbo_ = makeFbo(GL_TEXTURE_2D, hdrColor_, hdrDepth_, "resolved HDR");
        // The ship is drawn over the finished picture and still needs the scene's depth.
        ldrFbo_ = makeFbo(GL_TEXTURE_2D_MULTISAMPLE, msLdrColor_, msDepth_, "output");
        outFbo_ = makeFbo(GL_TEXTURE_2D, ldrColor_, 0, "resolved output");
    } else {
        hdrFbo_ = makeFbo(GL_TEXTURE_2D, hdrColor_, hdrDepth_, "HDR");
        ldrFbo_ = makeFbo(GL_TEXTURE_2D, ldrColor_, hdrDepth_, "output");
        outFbo_ = ldrFbo_;
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

// With antialiasing, averages the samples of the scene into the textures the post passes read; the
// depth, wanted only by the ambient occlusion, keeps one sample per pixel. Leaves the HDR target bound.
void Game::resolveHdr(bool depth) {
    if (samples_ <= 1) return;
    const bool color = !hdrResolved_;
    depth = depth && !depthResolved_;
    if (!color && !depth) return;
    hdrResolved_ = true;
    depthResolved_ = depthResolved_ || depth;
    glBindFramebuffer(GL_READ_FRAMEBUFFER, hdrFbo_);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, resolveFbo_);
    if (color) glBlitFramebuffer(0, 0, fbW_, fbH_, 0, 0, fbW_, fbH_, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    if (depth) glBlitFramebuffer(0, 0, fbW_, fbH_, 0, 0, fbW_, fbH_, GL_DEPTH_BUFFER_BIT, GL_NEAREST);
    glBindFramebuffer(GL_FRAMEBUFFER, hdrFbo_);
}

// Nothing is being loaded or generated: the world drawn now is the one drawn next frame.
bool Game::worldSettled() const {
    return stars_->idle() && planets_->idle() && far_->idle() && !loading_ && jobs_->pending() == 0 && modelsReady();
}

bool Game::canKeepBackdrop() const { return menu_.isOpen() && !net_.active() && worldSettled(); }

// Copies the finished picture of the world, before the menu is drawn over it, sample for sample.
void Game::keepBackdrop() {
    if (!backdropFbo_) {
        glGenTextures(1, &backdropColor_);
        if (samples_ > 1) {
            glBindTexture(GL_TEXTURE_2D_MULTISAMPLE, backdropColor_);
            glTexStorage2DMultisample(GL_TEXTURE_2D_MULTISAMPLE, samples_, GL_RGBA8, fbW_, fbH_, GL_TRUE);
        } else {
            glBindTexture(GL_TEXTURE_2D, backdropColor_);
            glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, fbW_, fbH_);
        }
        glGenFramebuffers(1, &backdropFbo_);
        glBindFramebuffer(GL_FRAMEBUFFER, backdropFbo_);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, samples_ > 1 ? GL_TEXTURE_2D_MULTISAMPLE : GL_TEXTURE_2D, backdropColor_, 0);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) throw std::runtime_error("menu backdrop framebuffer is incomplete");
    }
    glBindFramebuffer(GL_READ_FRAMEBUFFER, ldrFbo_);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, backdropFbo_);
    glBlitFramebuffer(0, 0, fbW_, fbH_, 0, 0, fbW_, fbH_, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    glBindFramebuffer(GL_FRAMEBUFFER, ldrFbo_);
    backdropKept_ = true;
    backdropCursorX_ = cursorX_;
    backdropCursorY_ = cursorY_;
    backdropInputs_ = inputEvents_;
}

void Game::releaseBackdrop() {
    if (backdropFbo_) {
        glDeleteFramebuffers(1, &backdropFbo_);
        glDeleteTextures(1, &backdropColor_);
    }
    backdropFbo_ = backdropColor_ = 0;
    backdropKept_ = false;
}

// Copies the picture just tonemapped, before anything is drawn over it.
void Game::keepGateView() {
    if (!heldFbo_) {
        glGenTextures(1, &heldColor_);
        glBindTexture(GL_TEXTURE_2D, heldColor_);
        glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, fbW_, fbH_);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glGenFramebuffers(1, &heldFbo_);
        glBindFramebuffer(GL_FRAMEBUFFER, heldFbo_);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, heldColor_, 0);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) throw std::runtime_error("gate view framebuffer is incomplete");
    }
    glBindFramebuffer(GL_READ_FRAMEBUFFER, ldrFbo_);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, heldFbo_);
    glBlitFramebuffer(0, 0, fbW_, fbH_, 0, 0, fbW_, fbH_, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    glBindFramebuffer(GL_FRAMEBUFFER, ldrFbo_);
}

// The kept picture of the world, the menu over it, shown.
void Game::drawMenuOverBackdrop() {
    glBindFramebuffer(GL_READ_FRAMEBUFFER, backdropFbo_);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, ldrFbo_);
    glBlitFramebuffer(0, 0, fbW_, fbH_, 0, 0, fbW_, fbH_, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    glBindFramebuffer(GL_FRAMEBUFFER, ldrFbo_);
    glViewport(0, 0, fbW_, fbH_);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    drawMenu();
    showPicture();
}

// Resolves the finished picture into the one that is saved, and puts it in the window.
void Game::showPicture() {
    if (outFbo_ != ldrFbo_) {
        glBindFramebuffer(GL_READ_FRAMEBUFFER, ldrFbo_);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, outFbo_);
        glBlitFramebuffer(0, 0, fbW_, fbH_, 0, 0, fbW_, fbH_, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    }
    glBindFramebuffer(GL_READ_FRAMEBUFFER, outFbo_);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    glBlitFramebuffer(0, 0, fbW_, fbH_, 0, 0, fbW_, fbH_, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

// 0 to 9: in a system, takes its star (0) or one of its planets (1 for the first, b) as the target,
// so that J jumps to it without having to find it and click it.
void Game::targetBody(int number) {
    if (!inSystem_) {
        notify("No system here: click a star, then J to jump to it");
        return;
    }
    Target t;
    if (number == 0) {
        t.kind = Target::Kind::Star;
        const std::vector<Star> cell = galaxy_->generateCell(system_.id.cell);
        if (system_.id.index >= cell.size()) return;
        t.star = {system_.id, cell[system_.id.index], system_.starPos, length(sysKm_) / kLyKm, 0.0};
        t.name = system_.name;
    } else {
        if (number > int(system_.planets.size())) {
            notify(fmt("This system has %d planet%s", int(system_.planets.size()), system_.planets.size() == 1 ? "" : "s"));
            return;
        }
        t.kind = Target::Kind::Planet;
        t.planetIndex = number - 1;
        t.name = planetDisplayName(system_.planets[size_t(number - 1)]);
    }
    target_ = t;
    synth_->trigger(Sound::Target);
    notify("Target: " + t.name + "  -  J to jump");
}

// G: takes the black hole at the centre of the galaxy as the target, wherever the ship is. It is hard
// to find by eye, in the middle of the densest crowd of stars there is.
void Game::targetGalacticCentre() {
    const StarId id{{kLevels - 1, 0, 0, 0}, 0};
    Star hole{};
    if (!galaxy_->isCentralBlackHole(id) || !stars_->find(id, hole)) {
        notify("This galaxy has no black hole at its centre");
        return;
    }
    Target t;
    t.kind = Target::Kind::Star;
    const dvec3 pos = Galaxy::starPosition(id.cell, hole);
    t.star = {id, hole, pos, length(pos - gal_), 0.0};
    t.name = galaxy_->starName(id);
    target_ = t;
    synth_->trigger(Sound::Target);
    notify("Target: the black hole at the centre of the galaxy  -  J to jump");
}

// What the star of the current system sends to the ship, 1 being the Sun seen from the Earth; 0
// between the stars, and near a black hole.
double Game::starLight() const {
    if (!inSystem_ || system_.star.cls == StarClass::BlackHole) return 0.0;
    const double au = std::max(length(sysKm_) / kAuKm, 1e-6);
    return double(system_.star.lum) / (au * au);
}

// How much of the faint sky is left to see with a sun in the view: near a star the eye closes down, and
// the other stars, the nebulae and the galaxies fade, as they do by day. Behind a planet, in its
// shadow, the eye opens again: that is the night.
double Game::eyeTarget() const {
    const double light = starLight();
    double base = 1.0;
    if (light > 0.0) {
        bool shadowed = false;
        if (nearPlanet_ >= 0) {
            const Planet& p = system_.planets[size_t(nearPlanet_)];
            const dvec3 toStar = normalize(-sysKm_), toPlanet = p.posKm - sysKm_;
            const double along = dot(toPlanet, toStar);
            if (along > 0 && length(toPlanet - toStar * along) < p.radiusKm) shadowed = true;
        }
        if (!shadowed) base = 1.0 / (1.0 + 19.0 * std::pow(light, 0.75));
    }
    if (inSystem_ && nearPlanet_ >= 0) {
        const Planet& p = system_.planets[size_t(nearPlanet_)];
        const dvec3 up = normalize(sysKm_ - p.posKm);
        const double night = 1.0 - smoothstep(-0.15, 0.12, dot(up, normalize(-p.posKm)));
        if (night > 0.01) {
            const CivilizationProfile civ = planetCivilization(nearPlanet_);
            if (civ.lightPollution > 0.01f) {
                double distFromCityM = 1e9;
                if (nearPlanet_ == sitePlanet_) {
                    const dvec3 m = toSiteM(sysKm_);
                    distFromCityM = std::hypot(m.x, m.z);
                } else if (civ.state == SettlementState::Outpost || civ.state == SettlementState::Metropolis) {
                    distFromCityM = 0.0;
                }
                const double glow = localUrbanGlow(civ, distFromCityM, std::max(0.0, altitudeKm_), night);
                base = std::min(base, 1.0 / (1.0 + 14.0 * glow));
            }
        }
    }
    return base;
}

// The eye adapts to where it is. Where stars crowd, near the heart of a galaxy, the exposure drops so
// that the sky stays dark between them; outside a galaxy it rises, so that its whole body stays visible.
double Game::crowdDimming() const {
    constexpr double kSunNeighbourhood = 0.0037;     // stars per cubic light-year round the Sun
    return std::pow(std::max(galaxy_->density(gal_) / kSunNeighbourhood, 1.0), -0.55);
}
double Game::starExposure() const {
    const double outside = galaxy_->distanceOutside(gal_) / galaxy_->exposureScale();
    return 100.0 * exposureGain_ * (1.0 + outside * outside) * crowdDimming() * eye_;
}
// The glow of the galaxy's body: full from outside, a faint band from within, where it would
// otherwise veil the other galaxies and everything near.
double Game::glowGain() const {
    const double outside = galaxy_->distanceOutside(gal_) / galaxy_->exposureScale();
    return (0.28 + 0.72 * smoothstep(0.0, 3.0, outside)) * crowdDimming() * std::min(exposureGain_, 4.0) * eye_;
}

// What the screens of the cockpit show: the same flight data as the instruments of the picture.
CockpitInstruments Game::cockpitInstruments() const {
    CockpitInstruments c;
    c.speedText = formatSpeedKmS(speedKmS_);
    c.speedFraction = std::log10(std::max(speedKmS_, 1e-3) / 1e-3) / std::log10(kLightSpeedKmS / 1e-3);
    c.speedAlert = speedKmS_ > kLightSpeedKmS * 1.001;
    c.throttle = throttle_;
    c.thrust = hyperdrive_.phase() == Drive::Hyper ? 1.0 : thrust_;
    const Planet* world = inSystem_ && nearPlanet_ >= 0 ? &system_.planets[size_t(nearPlanet_)] : nullptr;
    const bool nearGround = world && altitudeKm_ < world->radiusKm * 4.0;
    const double rangeKm = nearGround ? altitudeKm_ : inSystem_ ? length(sysKm_) : nearestStar_ ? nearestStar_->distance * kLyKm : kLyKm * 1e6;
    c.rangeTitle = nearGround ? "ALT" : "RANGE";
    // Near the ground it is the height left under the legs, or under the hull where water would carry it.
    c.rangeText = nearGround && rangeKm < 1.0 ? fmt(rangeKm < 0.0118 ? "%.1f m" : "%.0f m", landed_ && onStructure_ ? 0.0 : std::max(rangeKm - kEyeHeightKm, 0.0) * 1000.0) : formatDistanceKm(rangeKm);
    c.rangeFraction = std::log10(std::max(rangeKm, 1e-3) / 1e-3) / std::log10(kLyKm / 1e-3);
    c.rangeAlert = nearGround && altitudeKm_ < 0.05 && !landed_;
    if (hole_.falling()) c.driveText = "DRIVES OFFLINE";
    else if (hyperdrive_.phase() == Drive::Charging) { c.driveText = "CHARGING  " + hyperdrive_.label(); c.driveProgress = hyperdrive_.progress(); }
    else if (hyperdrive_.phase() == Drive::Hyper) { c.driveText = std::string(hyperdrive_.forced() ? "WORMHOLE  " : "HYPERSPACE  ") + hyperdrive_.label(); c.driveProgress = hyperdrive_.progress(); }
    const JumpPlan plan = hyperdrive_.phase() == Drive::Normal && !hole_.falling() ? planJump() : JumpPlan{};
    if (c.driveText.empty()) c.driveText = !plan.possible ? "NOT ENOUGH FUEL" : plan.coil ? "TANK TOO LOW" : "HYPERDRIVE READY";
    // What the bottom panel of the HUD says beside the drive, which the cockpit view does not show.
    const std::string jump = keyName(settings_.key[int(Action::Jump)]);
    if (hyperdrive_.phase() == Drive::Hyper && hyperdrive_.destinationGalaxy() && !loadReady()) c.driveHint = "GENERATING GALAXY";
    else if (hyperdrive_.phase() == Drive::Normal && !hole_.falling())
        c.driveHint = jump + "  " + (target_ ? std::string("JUMP TO TARGET") : "JUMP " + formatDistanceKm(hyperdrive_.freeJumpLy() * kLyKm) + " AHEAD");
    if (rulesHold() && hyperdrive_.phase() == Drive::Normal && !hole_.falling()) {
        std::string cost = planText(plan);
        for (char& letter : cost) letter = char(std::toupper(static_cast<unsigned char>(letter)));
        c.driveText += "  " + cost;
    }
    c.driveBusy = hole_.falling() || hyperdrive_.phase() != Drive::Normal;
    c.hasTarget = target_.has_value();
    c.targetText = target_ ? "TGT " + target_->name + "  " + formatDistanceKm(length(targetOffsetLy(*target_)) * kLyKm) : "NO TARGET";
    // The horizon is the ground's near a world, the plane of the galaxy elsewhere.
    const Basis ship = basisFromQuat(restLean(rot_));      // as it stands, leaning along a slope
    dvec3 up(0, 1, 0), north(0, 0, -1);
    c.ground = nearGround;
    if (nearGround) {
        up = normalize(sysKm_ - world->posKm);
        const dvec3 pole = dvec3(0, 1, 0) - up * up.y;
        if (length(pole) > 1e-6) north = normalize(pole);
    }
    const dvec3 east = cross(north, up);
    c.pitch = std::asin(clampd(dot(ship.fwd, up), -1.0, 1.0));
    c.roll = std::atan2(dot(up, ship.right), dot(up, ship.up));
    c.heading = std::atan2(dot(ship.fwd, east), dot(ship.fwd, north));
    c.gearDown = world && shipGear() > 0.5;
    c.landed = landed_;
    c.warning = hole_.falling() || hole_.danger() || c.rangeAlert;
    c.time = time_;
    return c;
}

// The pilot's head is not bolted to the ship: it is pressed back when the engines push, swings to the
// outside of a turn, and shakes with the engines, the air and the tunnel. Metres, in the ship's axes
// (x right, y up, z aft).
dvec3 Game::cockpitHeadM() const {
    const double shake = 0.0012 * thrust_ + 0.004 * shipHeat_ + (hyperdrive_.phase() == Drive::Hyper ? 0.0025 : 0.0);
    return dvec3(0.012 * camSwayM_.x + shake * std::sin(time_ * 61.0), 0.012 * camSwayM_.y + shake * std::sin(time_ * 47.0 + 1.3), 0.010 * camSwayM_.z);
}

// While a coarse chunk stands over the eyes of the walker on foot, the picture waits for the line of
// chunks under the eye to come in (see holdForGround in game.h): the last picture stays on the screen,
// the chunks keep uploading, and at most a moment passes before the world is drawn again as it is.
bool Game::holdForGround() {
    if (!inSystem_ || nearPlanet_ < 0 || !onFoot_) {
        holdSince_.reset();
        holdGaveUp_ = false;
        return false;
    }
    const dvec3 eyeKm = sysKm_ + cameraOffsetKm_;
    const double altKm = planets_->altitude(nearPlanet_, eyeKm);
    const double aboveKm = planets_->drawnAboveKm(nearPlanet_, eyeKm);
    if (altKm > 0.02 || !(aboveKm > altKm + 0.01)) {
        holdSince_.reset();
        holdGaveUp_ = false;
        return false;
    }
    const auto now = std::chrono::steady_clock::now();
    if (!holdSince_) {
        if (holdGaveUp_) return false;      // the wait ran out once: draw as it is until the ground clears
        holdSince_ = now;
    }
    const double waited = std::chrono::duration<double>(now - *holdSince_).count();
    if (waited < 3.0) return true;
    holdGaveUp_ = true;
    return false;
}

void Game::render() {
    trackPilots();
    const Basis basis = viewBasis();                 // the camera's axes
    // The ship's own; seen from the pilot's seat, leant along the slope it stands on, as the view is.
    const Basis shipBasis = basisFromQuat(!chaseView_ && !onFoot_ ? restLean(rot_) : rot_);
    const double aspect = double(fbW_) / fbH_;
    const double tanHalf = std::tan(fovY() * 0.5);
    const double pixelsPerRadian = fbH_ / (2.0 * tanHalf);
    // The view as it is; the scene may be drawn through one moved a fraction of a pixel aside (below).
    const Mat4 steadyViewProj = viewProjection(basis, fovY(), aspect, nearPlaneKm());

    // The eye takes about a second to close down in front of a sun, and longer to open again.
    {
        const double step = clampd(time_ - eyeTime_, 0.0, 0.25), target = eyeTarget();
        eyeTime_ = time_;
        eye_ += (target - eye_) * std::min(1.0, step * (target < eye_ ? 3.0 : 1.2));
        if (opt_.hidden && frameCount_ < 3) eye_ = target;       // a screenshot starts adapted
    }
    const double exposure = starExposure();
    if (modelGpu_) modelGpu_->pump();

    hdrResolved_ = depthResolved_ = false;
    // A black hole bends the light of the whole sky, also of what is off the screen: the background is
    // drawn all round the camera into a cube map. The far sky hardly changes: after the first picture,
    // one face is drawn again every quarter of a second, so each is fresh every second and a half (for
    // the stars that have come in and the eye that has adapted since) and the cost of a face, a
    // millisecond or two, is spread out instead of coming in a burst of six frames.
    const bool hole = inSystem_ && system_.star.cls == StarClass::BlackHole;
    const bool orbitalWh = !hole && inSystem_ && system_.wormhole.has_value();
    const bool cityWh = orbitalWh && system_.wormhole->cityOrbital;
    const dvec3 lensPosKm = orbitalWh ? wormholePosKm() : dvec3{};
    const double lensRsKm = orbitalWh ? system_.wormhole->radiusKm * (cityWh ? 0.38 : 0.15) : (hole ? blackHoleRadiusKm() : 1.0);
    const double holeDistRs = (hole || orbitalWh) ? length(sysKm_ - lensPosKm) / lensRsKm : 0.0;
    const double discOuterRs = orbitalWh ? (cityWh ? 6.5 : 4.5) : (hole ? blackHole().discOuter : 0.0);
    const bool lensing = (hole || orbitalWh) && (einsteinAngle(holeDistRs) * pixelsPerRadian > 0.4 || discOuterRs / std::max(holeDistRs, 1e-6) * pixelsPerRadian > 1.0);
    if (lensing && (!holeSkyReady_ || time_ - holeSkyTime_ > 0.25)) {
        holeSkyTime_ = time_;
        blackHole_->updateSky(BlackHoleRenderer::skySizeFor(pixelsPerRadian), !holeSkyReady_, [&](const Basis& face, const Mat4& vp, double tanHalfFace, double ppr, int size) {
            far_->draw(frame_, gal_, vp, ppr, eye_);
            stars_->draw(gal_, vp, exposure, ppr, &system_.id, glowGain());
            nebulaRenderer_->draw(stars_->nebulae(), gal_, face, tanHalfFace, 1.0, ppr, size, size, 0.45 * eye_);
        });
    }
    holeSkyReady_ = lensing;
    // Near the ground of a world, in a plain view (not remade by a black hole, a jump or a gate's
    // tunnel), the scene is drawn a fraction of a pixel aside each frame and blended with the frames
    // before it (TemporalAntialiasing): the far houses of a city and the thin edges stop shimmering.
    // The sky, the ships and what is drawn over the finished picture keep the steady view.
    bool temporal = false;
    if (temporalWanted() && inSystem_ && nearPlanet_ >= 0 && !lensing && gate_.transit() <= 0 && !hole_.falling() &&
        hyperdrive_.phase() == Drive::Normal && lastDrive_ != Drive::Hyper && time_ - hyperExitTime_ >= 1.5)
        temporal = planets_->altitude(nearPlanet_, sysKm_) < 120.0;
    const dvec3 jitterPx = temporal ? TemporalAntialiasing::jitter(temporalDraws_++) : dvec3();
    const Mat4 viewProj = temporal ? TemporalAntialiasing::applyJitter(steadyViewProj, jitterPx, fbW_, fbH_) : steadyViewProj;
    environment_->bind(dvec3(0, 1, 0), 0.0, 0.0);
    glBindFramebuffer(GL_FRAMEBUFFER, hdrFbo_);
    glViewport(0, 0, fbW_, fbH_);
    glDepthMask(GL_TRUE);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    {
        WX_TRACE("sky");
        far_->draw(frame_, gal_, steadyViewProj, pixelsPerRadian, eye_);
        stars_->draw(gal_, steadyViewProj, exposure, pixelsPerRadian, inSystem_ ? &system_.id : nullptr, glowGain());
        nebulaRenderer_->draw(stars_->nebulae(), gal_, basis, tanHalf, aspect, pixelsPerRadian, fbW_, fbH_, 0.45 * eye_);
    }

    // Chase view: the camera sits behind and above the ship, and never below the ground.
    dvec3 cameraOffsetKm;
    if (onFoot_) {
        // The eyes dip and sway with each step.
        const double step = std::sin(footBob_);
        cameraOffsetKm = (basis.up * (-0.030 * step * step) + basis.right * (0.012 * std::sin(footBob_ * 0.5 + 0.4))) * (footBobAmount_ / 1000.0);
        // In the water they ride on it with the strokes, and go under after a fall.
        if (inSystem_ && nearPlanet_ >= 0) cameraOffsetKm += normalize(sysKm_ - system_.planets[size_t(nearPlanet_)].posKm) * (wader_.bobM() / 1000.0);
    } else if (chaseView_) {
        // Behind and above the ship along the view, so a free look turns round the ship; then the lag.
        cameraOffsetKm = basis.up * (camBackKm_ * kChaseUpKm / kChaseBackKm) - basis.fwd * camBackKm_ +
                         (shipBasis.right * camSwayM_.x + shipBasis.up * camSwayM_.y - shipBasis.fwd * camSwayM_.z) / 1000.0;
        if (inSystem_ && nearPlanet_ >= 0 && altitudeKm_ < 1.0) {
            const dvec3 up = normalize(sysKm_ - system_.planets[size_t(nearPlanet_)].posKm);
            const double clearance = planets_->altitude(nearPlanet_, sysKm_ + cameraOffsetKm);
            if (clearance < 0.003) cameraOffsetKm += up * (0.003 - clearance);
            // Nor inside a building: it comes nearer to the ship when something is in the way.
            double keepClear = 1.0;
            if (nearPlanet_ == sitePlanet_ && altitudeKm_ < 0.7) {
                const dvec3 from = toSiteM(sysKm_ + up * 0.006), to = toSiteM(sysKm_ + cameraOffsetKm);
                if (std::hypot(from.x, from.z) < double(site_.cityRadius) + 200.0) {
                    keepClear = std::min(keepClear, solid_.freeFraction(from, to, 1.5));
                }
            }
            if (altitudeKm_ < 0.7 && !builder_.parcels().empty()) {
                const dvec3 pCentre = system_.planets[size_t(nearPlanet_)].posKm;
                for (const ActiveParcel& ap : builder_.parcels()) {
                    if (ap.collision.boxCount() == 0) continue;
                    const dvec3 from = build::worldKmToParcel(ap.frame, sysKm_ + up * 0.006 - pCentre);
                    if (std::hypot(from.x, from.z) > double(ap.record.radiusM) + 80.0) continue;
                    const dvec3 to = build::worldKmToParcel(ap.frame, sysKm_ + cameraOffsetKm - pCentre);
                    keepClear = std::min(keepClear, ap.collision.freeFraction(from, to, 1.5));
                }
            }
            if (keepClear < 1.0) {
                const double keep = std::max(keepClear - 0.04, 0.0);
                cameraOffsetKm = up * 0.006 + (cameraOffsetKm - up * 0.006) * keep;
            }
        }
    } else {
        // Cockpit view: the eyes are under the canopy on the hull's back, a little off their
        // place of rest when the ship pushes or turns.
        const dvec3 eye = dvec3(kCockpitEyeX, kCockpitEyeY, kCockpitEyeZ) + cockpitHeadM();
        cameraOffsetKm = (shipBasis.right * eye.x + shipBasis.up * eye.y - shipBasis.fwd * eye.z) / 1000.0;
        if (afloat_ > 0 && nearPlanet_ >= 0) cameraOffsetKm += shipBobKm(normalize(sysKm_ - system_.planets[size_t(nearPlanet_)].posKm));
    }

    // Nor under the ground as it is drawn: until the finer chunks of the terrain under the camera come
    // in (on a busy machine, after a landing or a fast walk), a coarse one stands for them and may pass
    // over the real ground by more than the height of the eyes. The camera rises over it meanwhile,
    // and comes down again as the finer ones replace it.
    if (inSystem_ && nearPlanet_ >= 0 && altitudeKm_ < 2.0) {
        const dvec3 eyeKm = sysKm_ + cameraOffsetKm;
        const double above = planets_->drawnAboveKm(nearPlanet_, eyeKm);
        const double clearance = planets_->altitude(nearPlanet_, eyeKm) - above;
        if (above > 0.0 && clearance < kOverDrawnGroundKm)
            cameraOffsetKm += normalize(eyeKm - system_.planets[size_t(nearPlanet_)].posKm) * (kOverDrawnGroundKm - clearance);
    }
    cameraOffsetKm_ = cameraOffsetKm;

    shadowTex_ = 0;
    GLuint scene = hdrColor_;
    const bool parkedInSight = onFoot_ && shipIsHere();
    // The player's ship as it is drawn this frame, if it is: in front of the chase camera, round the
    // cockpit, or parked. `always` gives it even when it is not drawn, for the light that falls on it.
    auto shipView = [&](bool always = false) -> std::optional<ShipView> {
        if (!always && !((!hole_.falling() && !onFoot_) || parkedInSight)) return std::nullopt;
        ShipView ship;
        ship.design = shipDesign_;
        ship.cityHeightTex = shadowTex_;
        if (shadowTex_) {
            ship.siteOriginKm = shadowSite_.originKm;
            ship.siteEast = shadowSite_.east;
            ship.siteUp = shadowSite_.up;
            ship.siteNorth = shadowSite_.north;
        }
        ship.positionKm = parkedInSight ? parked_.posKm - sysKm_ - cameraOffsetKm : -cameraOffsetKm;
        if (afloat_ > 0 && nearPlanet_ >= 0) ship.positionKm += shipBobKm(normalize(sysKm_ - system_.planets[size_t(nearPlanet_)].posKm));
        ship.ship = parkedInSight ? basisFromQuat(restLean(parked_.rot)) : shipBasis;
        ship.viewProj = steadyViewProj;
        // Lit by the star of the system; between the stars, by the glow of the galaxy's centre.
        float rgb[3] = {1.0f, 0.93f, 0.85f};
        if (inSystem_) temperatureToRgb(system_.star.temp, rgb);
        const double light = inSystem_ ? 1.0 : 0.45;
        for (int i = 0; i < 3; ++i) ship.sunColor[i] = float(light * (0.5 + 0.5 * rgb[i]));
        ship.sunDir = inSystem_ ? normalize(-sysKm_) : normalize(length(gal_) > 1.0 ? -gal_ : dvec3(0.3, 1.0, 0.2));
        // A parked ship's engines are out, unless it is flying in by itself.
        const bool flyingIn = parkedInSight && shipArriving_ > 0;
        ship.thrust = flyingIn ? 0.75 * smoothstep(0.0, 0.6, shipArriving_) : (parkedInSight ? 0.0 : thrust_);
        ship.enginesOn = !parkedInSight || flyingIn;
        if (inSystem_ && nearPlanet_ >= 0 && system_.planets[size_t(nearPlanet_)].atmosphere)
            ship.air = std::exp(-std::max(parkedInSight ? 0.0 : altitudeKm_, 0.0) / 12.0);
        ship.hyperspace = !parkedInSight && hyperdrive_.phase() == Drive::Hyper;
        ship.gear = shipGear();
        ship.ramp = parkedInSight ? rampDown_ : 0.0;
        for (int i = 0; i < kMostFeet; ++i) ship.legM[i] = restLegs_[i];
        ship.time = time_;
        ship.heat = parkedInSight ? 0.0 : shipHeat_;
        ship.velDir = shipVelDir_;
        // What the hull mirrors: near a world with air, its sky above and its ground below; elsewhere
        // the dim glow of space, a little brighter towards the lit side of a nearby world.
        if (inSystem_ && nearPlanet_ >= 0) {
            const Planet& world = system_.planets[size_t(nearPlanet_)];
            const dvec3 at = parkedInSight ? parked_.posKm : sysKm_;
            const dvec3 up = normalize(at - world.posKm);
            const double day = smoothstep(-0.15, 0.25, dot(up, normalize(-world.posKm)));
            const double air = world.atmosphere ? std::exp(-std::max(altitudeKm_, 0.0) / 30.0) : 0.0;
            const double close = std::exp(-std::max(altitudeKm_, 0.0) / (2.0 * world.radiusKm));
            const bool dusty = world.type == PlanetType::Desert || world.type == PlanetType::Lava;
            const float sky[3] = {dusty ? 0.85f : 0.35f, dusty ? 0.62f : 0.55f, dusty ? 0.45f : 1.0f};
            ship.skyUp = up;
            // The same light as the ground round it (render/site_common.h skyAbove / skyBelow): cool from
            // the sky above, warm from the ground below; away from air the dim glow of space stays.
            const float kDay = 0.08 + 0.92 * day;
            const float bounce[3] = {0.34f, 0.24f, 0.15f};
            const float skyAir[3] = {float(world.atmosphere ? sky[0] * kDay * air : 0.03),
                                     float(world.atmosphere ? sky[1] * kDay * air : 0.03),
                                     float(world.atmosphere ? sky[2] * kDay * air : 0.03)};
            const float luma = skyAir[0] * 0.3 + skyAir[1] * 0.5 + skyAir[2] * 0.2;
            for (int i = 0; i < 3; ++i) {
                ship.skyAbove[i] = float(skyAir[i] * 0.62 + 0.008 + 0.014 * day * (1.0 - air));
                ship.skyBelow[i] = float(bounce[i] * (luma * 1.05 + 0.02) * close + 0.02 * day);
            }
        }
        ship.cockpitOpen = !chaseView_ && !parkedInSight;
        if (!parkedInSight && chaseView_) {
            // The hull leans into its turns and noses up or down a little ahead of the camera.
            // On a slope it also leans along the ground its feet stand on.
            const Quat lean = Quat::axisAngle(shipBasis.fwd, leanRoll_ + restRoll_) * Quat::axisAngle(shipBasis.right, leanPitch_ + restPitch_);
            ship.ship = {lean.rotate(shipBasis.right), lean.rotate(shipBasis.up), lean.rotate(shipBasis.fwd)};
        }
        else if (parkedInSight && afloat_ > 0) {
            const Basis still = ship.ship;
            const Quat lean = Quat::axisAngle(still.fwd, afloat_ * bobRoll_) * Quat::axisAngle(still.right, afloat_ * bobPitch_);
            ship.ship = {lean.rotate(still.right), lean.rotate(still.up), lean.rotate(still.fwd)};
        }
        return ship;
    };
    if (!inSystem_) sunShadows_->off();
    if (inSystem_) {
        FrameView view{sysKm_ + cameraOffsetKm, basis, viewProj, tanHalf, aspect, pixelsPerRadian, time_};
        std::optional<SiteView> siteView;
        if (sitePlanet_ >= 0) {
            const SiteFrame f = siteFrame();
            const dvec3 origin = f.originKm - view.camKm;
            if (length(origin) < kSiteWithinKm) {
                const Planet& p = system_.planets[size_t(sitePlanet_)];
                SiteView sv;
                sv.originKm = origin;
                sv.east = f.east; sv.up = f.up; sv.north = f.north;
                sv.viewProj = viewProj;
                sv.sunDir = normalize(-p.posKm);
                float rgb[3];
                temperatureToRgb(system_.star.temp, rgb);
                for (int i = 0; i < 3; ++i) sv.sunColor[i] = 0.6f + 0.4f * rgb[i];
                // The colour of the air lights the shadows; none without an atmosphere.
                airHazeColor(p.type, p.atmosphere, dot(f.up, sv.sunDir), sv.skyColor);
                // Its streets in a light haze near by; from the sky or far across the country no more than the land
                // round it. Light enough that its far quarters keep their colours seen from its middle.
                const CivilizationProfile civ = planetCivilization(sitePlanet_);
                // A village of huts or a walled town has the clear air of the country round it.
                const bool rural = civ.era == CivilizationEra::Prehistoric || civ.era == CivilizationEra::Medieval;
                sv.hazeKm = float(lerp(8.0, p.radiusKm * 0.014 * 0.12, rural ? 1.0 : smoothstep(0.8, 5.0, length(origin))));
                sv.afar = smoothstep(11.0, 36.0, length(origin));
                sv.cityKm = double(site_.cityRadius) / 1000.0;
                sv.pixelM = site_.city ? 1000.0 / pixelsPerRadian : 0.0;
                sv.steady = temporal ? 1.0 : 0.0;
                sv.era = int(civ.era);
                sv.gateStyle = opt_.gateStyle == "relay" ? GateStyle::WormholeRelay
                             : opt_.gateStyle == "arch"  ? GateStyle::PrismaticArch
                                                         : siteGateStyle(site_);
                sv.lampEra = civ.state == SettlementState::Ruins || civ.state == SettlementState::Wild ? 0 : int(civ.era);
                sv.lampPeople = int(civ.people);
                sv.time = time_;
                // The surface is there a quarter of a second after the last lock; it fades as it tears up.
                sv.gateOpen = gate_.closing() ? gate_.open() : (gate_.state() == GateRing::State::Open ? saturate(gate_.age() / 0.25) : 0.0);
                sv.gateClosing = gate_.closing() ? 1.0 - gate_.open() : 0.0;
                sv.gateAge = gate_.age();
                sv.rippleAge = gate_.rippleAge();
                sv.rippleAt[0] = gate_.rippleAt()[0];
                sv.rippleAt[1] = gate_.rippleAt()[1];
                sv.bandTurn = gate_.bandTurn();
                for (int i = 0; i < kGateLength; ++i) sv.lockMove[i] = gate_.lockMove()[size_t(i)];
                // Keys stay down from the moment they are pressed until the gate closes.
                const std::vector<uint8_t>& pressed = gate_.state() == GateRing::State::Idle ? gate_.dialled() : gate_.shownAddress();
                for (int i = 0; i < kGateLength; ++i) sv.keys[i] = i < int(pressed.size()) ? int(pressed[size_t(i)]) : -1;
                sv.dome = gate_.state() == GateRing::State::Open ? 1.0 : gate_.state() == GateRing::State::Dialling ? 0.5 : 0.05 * double(gate_.dialled().size());
                sv.locks = gate_.locks();
                // A dormant gate is dark; once it holds its cores its lamps come on one by one.
                // Called from a lit gate it lives on the power of that one, as long as the way is open.
                sv.power = siteLit() || gate_.locks() > 0 || gate_.state() != GateRing::State::Idle ? 1.0 : gate_.closing() ? gate_.open() : 0.0;
                if (wakeAge_ < kWakeSeconds) {
                    const double fade = smoothstep(kWakeSeconds, kWakeSeconds - 1.2, wakeAge_), lamp = wakeAge_ / kWakeStep;
                    sv.power = smoothstep(0.0, 1.0, wakeAge_);
                    sv.locks = fade > 0.5 ? wakeLocks(wakeAge_) : 0;
                    sv.dial = fade;
                    sv.dome = 0.8 * sv.power * fade;
                    if (lamp >= 1.0 && lamp < 8.0) sv.wakeFlash = std::exp(-4.0 * (lamp - std::floor(lamp)) * kWakeStep * 2.0);
                }
                // From far above it dissolves into its patch of ground (drawSettlements).
                sv.fade = 1.0 - smoothstep(kSiteWithinKm * 0.86, kSiteWithinKm * 0.99, length(sv.originKm));
                sv.planetRadiusM = (p.radiusKm + planets_->terrain(sitePlanet_)->siteHeightKm()) * 1000.0;
                sv.dial = gate_.state() == GateRing::State::Dialling ? 1.0 : 0.0;
                sv.lockFlash = std::max(gate_.lockFlash(), sv.wakeFlash);
                // The signs of the address light up one after the other, each with its lamp.
                for (int i = 0; i < kGateLength; ++i) sv.dialled[i] = i < gate_.locks() && i < int(gate_.shownAddress().size()) ? int(gate_.shownAddress()[size_t(i)]) : -1;
                const float lawn[3][3] = {{0.16f, 0.30f, 0.10f}, {0.50f, 0.39f, 0.26f}, {0.72f, 0.76f, 0.80f}};
                const int ground = p.type == PlanetType::Desert ? 1 : (p.type == PlanetType::Ice ? 2 : 0);
                for (int i = 0; i < 3; ++i) sv.lawn[i] = lawn[ground][i];
                // Tended gardens among its streets; from the sky, the green of the country it lies in.
                if (ground == 0) {
                    const float country[3] = {0.17f, 0.21f, 0.095f};
                    float soil[3];
                    const Terrain* land = planets_->terrain(sitePlanet_);
                    land->color(land->siteDir(), land->siteHeightKm(), 0.0, soil);
                    const float away = rural ? 1.0f : float(smoothstep(0.6, 4.0, length(origin)));
                    for (int i = 0; i < 3; ++i) sv.lawn[i] = lerp(sv.lawn[i], lerp(country[i], soil[i], 0.4f), away);
                    sv.lawn[1] = std::max(sv.lawn[1], sv.lawn[0] * 1.21f);      // still green, so still planted with trees
                }
                // The ship's shadow: under the parked ship, or under the one in flight when it is low.
                if (onFoot_ ? shipIsHere() : nearPlanet_ == sitePlanet_) {
                    const dvec3 at = onFoot_ ? parked_.posKm : sysKm_;
                    const Basis hull = basisFromQuat(onFoot_ ? parked_.rot : rot_);
                    sv.shipM = toSiteM(at);
                    sv.shipDir = {dot(hull.fwd, f.east), 0.0, dot(hull.fwd, f.north)};
                    sv.shipShadow = smoothstep(-0.15, 0.25, dot(f.up, sv.sunDir)) * (1.0 - smoothstep(4.0, 60.0, sv.shipM.y));
                    sv.shipHere = true;
                }
                sv.cameraM = toSiteM(view.camKm);
                sv.portrait = portrait_;
                sv.pilots = pilotsOnSite(sv);
                siteView = sv;
            }
        }
        // The settlement the ship is at, drawn in full.
        // The settlements drawn in full: the one nearest the ship first; its view sets the light.
        std::vector<std::pair<Town*, SiteView>> towns = settlementViews(view);
        std::optional<SiteView> townView;
        if (!towns.empty()) townView = towns.front().second;
        // The parcels near enough to be seen, each with the view it is drawn with.
        std::vector<std::pair<size_t, build::BuildView>> parcelViews;
        if (nearPlanet_ >= 0 && !builder_.parcels().empty()) {
            const Planet& p = system_.planets[size_t(nearPlanet_)];
            for (size_t idx = 0; idx < builder_.parcels().size(); ++idx) {
                const ActiveParcel& ap = builder_.parcels()[idx];
                const dvec3 origin = p.posKm + ap.frame.originKm - view.camKm;
                if (length(origin) >= 40.0) continue;
                const build::PlacementPreview* ghost = builder_.ghost(idx);
                if (ap.structures.empty() && !ghost) continue;

                build::BuildView bv;
                bv.originKm = origin;
                bv.east = ap.frame.east;
                bv.up = ap.frame.up;
                bv.north = ap.frame.north;
                bv.viewProj = viewProj;
                bv.sunDir = normalize(-p.posKm);
                float rgb[3];
                temperatureToRgb(system_.star.temp, rgb);
                for (int i = 0; i < 3; ++i) bv.sunColor[i] = 0.6f + 0.4f * rgb[i];
                airHazeColor(p.type, p.atmosphere, dot(ap.frame.up, bv.sunDir), bv.skyColor);
                bv.time = time_;
                bv.cityHeightTex = 0;
                parcelViews.emplace_back(idx, bv);
            }
        }
        // What lies on the ground to be taken.
        std::vector<ResourceItem> resources;
        std::optional<SiteView> resourceView = this->resourceView(view.camKm, viewProj, siteView, resources);
        auto drawParcels = [&](const Mat4* caster) {
            if (parcelViews.empty()) return;
            glEnable(GL_DEPTH_TEST);
            glDepthFunc(GL_GREATER);
            glDepthMask(GL_TRUE);
            glDisable(GL_CULL_FACE);
            for (auto [idx, bv] : parcelViews) {
                const ActiveParcel& ap = builder_.parcels()[idx];
                const build::PlacementPreview* ghost = builder_.ghost(idx);
                const build::OutpostStyle parcelStyle = build::sanitizeOutpostStyle(ap.record.style);
                if (renderedParcelId_ != ap.record.id || renderedParcelVersion_ != builder_.version() || buildRenderer_->style() != parcelStyle) {
                    buildRenderer_->setStructures(ap.structures, parcelStyle);
                    renderedParcelId_ = ap.record.id;
                    renderedParcelVersion_ = builder_.version();
                }
                if (caster) {
                    bv.viewProj = *caster;
                    ghost = nullptr;            // a structure not yet built casts no shadow
                }
                buildRenderer_->draw(bv, ghost);
            }
            glDisable(GL_DEPTH_TEST);
        };

        // The photographed sky, turned to the sun as seen in the frame of the site or of the nearest parcel.
        {
            double strength = 0.0, night = 0.0;
            dvec3 sunSite(0, 1, 0);
            auto frameSun = [&](const dvec3& sun, const dvec3& east, const dvec3& up, const dvec3& north) {
                sunSite = {dot(sun, east), dot(sun, up), dot(sun, north)};
            };
            if (siteView) frameSun(siteView->sunDir, siteView->east, siteView->up, siteView->north);
            else if (townView) frameSun(townView->sunDir, townView->east, townView->up, townView->north);
            else if (!parcelViews.empty()) {
                const build::BuildView& bv = parcelViews.front().second;
                frameSun(bv.sunDir, bv.east, bv.up, bv.north);
            } else if (resourceView) frameSun(resourceView->sunDir, resourceView->east, resourceView->up, resourceView->north);
            if ((siteView || townView || !parcelViews.empty() || resourceView) && nearPlanet_ >= 0 && system_.planets[size_t(nearPlanet_)].atmosphere) {
                strength = 1.0;
                night = 1.0 - smoothstep(-0.10, 0.15, sunSite.y);
            }
            environment_->bind(sunSite, night, strength);
        }
        // The sun's shadows: what stands near the camera is drawn as seen from the sun, in the frame of
        // the site, or else of the nearest parcel.
        sunShadows_->off();
        const std::optional<SettlementView> places = settlementView(view);
        const Bridge::Frame* bridge = places ? bridgeRenderer_->casting(*places) : nullptr;
        // The trees, plants and animals of the open country cast theirs too, and alone call for the maps
        // when nothing else does.
        prepareWild(view.camKm, viewProj);
        wildFrame_.view.steady = temporal ? 1.0 : 0.0;
        const bool wildCasts = shadowsWanted() && wildCastsShadows();
        if (shadowsWanted() && (siteView || townView || !parcelViews.empty() || bridge || wildCasts)) {
            SunShadowMaps::Fit fit;
            if (siteView || townView) {
                const SiteView& sv = siteView ? *siteView : *townView;
                fit.originKm = sv.originKm;
                fit.east = sv.east; fit.up = sv.up; fit.north = sv.north;
                fit.sunDir = sv.sunDir;
            } else if (parcelViews.empty() && !bridge) {
                const SiteView& wv = wildFrame_.view;
                fit.originKm = wv.originKm;
                fit.east = wv.east; fit.up = wv.up; fit.north = wv.north;
                fit.sunDir = wv.sunDir;
            } else if (parcelViews.empty()) {
                fit.originKm = places->centreKm + places->spin.rotate(bridge->origin);
                fit.east = places->spin.rotate(bridge->x); fit.up = places->spin.rotate(bridge->y); fit.north = places->spin.rotate(bridge->z);
                fit.sunDir = places->sunDir;
            } else {
                const build::BuildView& bv = parcelViews.front().second;
                fit.originKm = bv.originKm;
                fit.east = bv.east; fit.up = bv.up; fit.north = bv.north;
                fit.sunDir = bv.sunDir;
            }
            fit.camera = basis;
            fit.fovY = fovY();
            fit.aspect = aspect;
            if (sunShadows_->fit(fit)) {
                WX_TRACE("shadows");
                std::optional<ShipView> ship = shipView();
                for (int i = 0; i < kSunCascades; ++i) {
                    sunShadows_->begin(i);
                    if (siteView) {
                        SiteView sv = *siteView;
                        sv.viewProj = sunShadows_->caster(i);
                        siteRenderer_->draw(sv);
                    }
                    if (townView) {
                        for (const auto& [town, seen] : towns) {
                            if (!castsShadows(*town, seen)) continue;
                            SiteView tv = seen;
                            tv.viewProj = sunShadows_->caster(i);
                            town->renderer->draw(tv);
                        }
                    }
                    drawParcels(&sunShadows_->caster(i));
                    if (bridge) {
                        SettlementView bv = *places;
                        bv.viewProj = sunShadows_->caster(i);
                        bridgeRenderer_->draw(bv);
                    }
                    if (resourceView) {
                        SiteView rv = *resourceView;
                        rv.viewProj = sunShadows_->caster(i);
                        resourceRenderer_->draw(rv, resources, false);
                    }
                    if (ship) {
                        ship->viewProj = sunShadows_->caster(i);
                        ship_->draw(*ship);
                    }
                    if (wildCasts) drawWildShadows(sunShadows_->caster(i));
                }
                sunShadows_->end();
                // The parked ship is in the maps: no need for the patch of shade painted under it.
                if (siteView && ship) siteView->shipShadow = 0.0;
                if (townView && ship) townView->shipShadow = 0.0;
                glBindFramebuffer(GL_FRAMEBUFFER, hdrFbo_);
                glViewport(0, 0, fbW_, fbH_);
            }
        }
        {
            WX_TRACE("planets");
            // The lamps of the bridges and of the places by the water, mirrored in it.
            WaterLights lights;
            if (places) {
                bridgeRenderer_->waterLights(*places, lights);
                const CivilizationProfile civ = planetCivilization(nearPlanet_);
                const Terrain& terrain = *planets_->terrain(nearPlanet_);
                shoreLights_.collect(*places, terrain, civ.era, civ.state, lights.lights);
                hideBehindBridges(lights);
                keepNearestWaterLights(lights.lights);
                waterLightShade_.apply(*places, terrain, lights.lights);
            }
            planets_->setWaterLights(places ? nearPlanet_ : -1, std::move(lights));
            planets_->draw(view);
        }
        if (places) drawSettlements(*places);
        if (townView) {
            WX_TRACE("settlement");
            towns.front().second = *townView;
            for (const auto& [town, seen] : towns) {
                const bool peopled = town->planet == crowdPlanet_ && town->index == crowdIndex_;
                town->renderer->draw(seen, peopled ? townCrowd_.get() : nullptr);
            }
        }
        if (siteView) {
            WX_TRACE("site");
            siteRenderer_->draw(*siteView);
            // Kept for the ship, on which the same towers throw their shadows.
            shadowSite_ = *siteView;
            shadowTex_ = siteRenderer_->cityHeightTex();
        }
        drawParcels(nullptr);
        if (resourceView) {
            // The ground of a site takes shadows from the maps, when they are on.
            const bool onSite = siteView && length(siteView->originKm - resourceView->originKm) < 1e-9;
            if (onSite) resourceView->cityHeightTex = siteRenderer_->cityHeightTex();
            resourceRenderer_->draw(*resourceView, resources, !onSite || !sunShadowState().on);
        }
        drawWild();
        drawPilotsInTheWild(view.camKm, viewProj, siteView);
        drawRipples(view.camKm, basis, viewProj);
        // A black hole near enough to bend the light of the stars behind it by a part of a pixel is drawn
        // by following the light round it; from further, like any star, as a point of light with its glare.
        const dvec3 toStar = -(sysKm_ + cameraOffsetKm);
        if (lensing) {
            resolveHdr(true);
            glBindFramebuffer(GL_FRAMEBUFFER, lensFbo_);
            const dvec3 toLens = lensPosKm - (sysKm_ + cameraOffsetKm);
            BlackHoleView v;
            v.camRs = -toLens / lensRsKm;
            v.basis = basis;
            v.tanHalfFovY = tanHalf;
            v.aspect = aspect;
            v.pixelsPerRadian = pixelsPerRadian;
            if (hole) {
                const BlackHoleModel model = blackHole();
                v.diskNormal = blackHoleDiskNormal();
                v.discInner = model.discInner;
                v.discOuter = model.discOuter;
                v.discTemp = model.discTemp;
                v.jets = model.jets;
                v.spin = model.spin;
                v.discTime = time_ * std::min(60.0 * kLightSpeedKmS / lensRsKm, 23.0);
                v.fallSpeed = fallSpeed();
                v.whiteout = hole_.falling() ? hole_.flash() : 0.0;
                v.foregroundKm = std::max(length(toLens) - model.discOuter * lensRsKm, 0.0);
            } else {
                v.diskNormal = normalize(dvec3(0.2, 1.0, 0.3));
                v.discInner = 2.5;
                v.discOuter = cityWh ? 6.5 : 4.5;
                v.discTemp = 18000.0;
                v.jets = false;
                v.spin = 0.6;
                v.discTime = time_ * (cityWh ? 4.0 : 8.0);
                v.fallSpeed = 0.0;
                v.whiteout = 0.0;
                v.foregroundKm = std::max(length(toLens) - (cityWh ? 6.5 : 4.5) * lensRsKm, 0.0);
                v.cityWormhole = cityWh;
            }
            v.nearKm = nearPlaneKm();
            blackHole_->apply(hdrColor_, hdrDepth_, v);
            scene = lensColor_;
        }
        if (hole) {
            // The light of its disc while it is a point, too bright to look at, in a glare that is gone once
            // the hot inner disc (a dozen radii) is a few pixels wide. Most of that light is ultraviolet and
            // X-rays: a tenth of it is seen.
            const BlackHoleModel model = blackHole();
            const double au = std::max(length(toStar) / kAuKm, 1e-9);
            const double inner = starDiscHalf(12.0 * blackHoleRadiusKm(), length(toStar), tanHalf);
            const double light = 0.1 * double(system_.star.lum) / (au * au) * (1.0 - smoothstep(0.01, 0.08, inner));
            if (light > 0.0) stars_->drawGlare(toStar, model.discTemp, light, steadyViewProj, aspect, inner);
        } else {
            stars_->drawGlare(toStar, system_.star.temp, starLight(), steadyViewProj, aspect,
                              starDiscHalf(system_.star.radius * kSolarRadiusKm, length(toStar), tanHalf));
        }
    }

    // Near the ground of a world: the darkening of corners, and the glow of bright lights, stronger at
    // night when the lights are what shows.
    double surfaceDay = 1.0, nearGround = 0.0, lowAir = 0.0;
    if (inSystem_ && nearPlanet_ >= 0) {
        const Planet& p = system_.planets[size_t(nearPlanet_)];
        const dvec3 camKm = sysKm_ + cameraOffsetKm;
        const double altKm = planets_->altitude(nearPlanet_, camKm);
        surfaceDay = smoothstep(-0.10, 0.20, dot(normalize(camKm - p.posKm), normalize(-p.posKm)));
        nearGround = 1.0 - smoothstep(2.0, 6.0, altKm);
        lowAir = 1.0 - smoothstep(20.0, 120.0, altKm);
    }
    double bloomGain = settings_.bloom && !opt_.noBloom ? lowAir * (0.09 + 0.10 * (1.0 - surfaceDay)) : 0.0;
    double bloomThreshold = 1.2 + 1.0 * surfaceDay;
    // The hot inner disc of a black hole or stabilized orbital wormhole glows into its surroundings.
    if (lensing && settings_.bloom && !opt_.noBloom) {
        bloomGain = std::max(bloomGain, cityWh ? 0.09 : 0.07);
        bloomThreshold = cityWh ? std::min(bloomThreshold, 1.8) : 2.5;
    }

    // The player's ship and the other players': into the HDR picture like the rest of the scene, so that
    // they take its exposure and their flames and lights its bloom. When the picture is remade round
    // them (the light bent by a black hole, the window on hyperspace and the streaks of a jump), they
    // are drawn over the finished picture instead. In the tunnel between two gates nothing of the world
    // left behind is drawn: the ship parked by the gate, the other players' ships and their exhaust
    // would seem to follow the traveller into it.
    const bool inTunnel = gate_.transit() > 0;
    const bool shipsOver = lensing || hyperdrive_.phase() != Drive::Normal || lastDrive_ == Drive::Hyper || time_ - hyperExitTime_ < 1.5;
    auto drawShips = [&](bool over) {
        if (inTunnel) return;
        const double bloom = over ? 0.0 : saturate(bloomGain / 0.12);
        if (std::optional<ShipView> ship = shipView()) {
            ship->overPicture = over;
            ship->bloom = bloom;
            ship_->draw(*ship);
        }
        for (const OtherPlayer& other : otherPlayers()) {
            const RemotePlayerState& rp = other.state;
            const dvec3& rpSysKm = other.shipKm;
            const dvec3 relKm = rpSysKm - (sysKm_ + cameraOffsetKm);
            if (!other.hasShip || length(relKm) >= 50000.0) continue;
            ShipView rship;
            // In the design he chose; one this build does not know is seen as the first.
            rship.design = rp.shipDesign < kShipDesignCount ? ShipDesign(rp.shipDesign) : ShipDesign::Modern;
            rship.positionKm = relKm;
            rship.ship = basisFromQuat(other.shipRot);
            rship.viewProj = steadyViewProj;
            float rgb[3] = {1.0f, 0.93f, 0.85f};
            temperatureToRgb(system_.star.temp, rgb);
            for (int i = 0; i < 3; ++i) rship.sunColor[i] = float(0.5 + 0.5 * rgb[i]);
            rship.sunDir = normalize(-rpSysKm);
            rship.thrust = rp.onFoot ? 0.0f : rp.thrust;
            rship.hyperspace = false;
            rship.gear = rp.gear;
            for (int i = 0; i < kMostFeet; ++i) rship.legM[i] = rp.legM[i];
            rship.ramp = rp.onFoot ? 1.0 : 0.0;
            rship.enginesOn = !rp.onFoot;
            if (rp.zone.planet >= 0 && rp.zone.planet < int(system_.planets.size()) && system_.planets[size_t(rp.zone.planet)].atmosphere)
                rship.air = std::exp(-std::max(planets_->altitude(rp.zone.planet, rpSysKm), 0.0) / 12.0);
            rship.time = time_;
            rship.overPicture = over;
            rship.bloom = bloom;
            ship_->draw(rship);
        }
    };
    const bool occlude = settings_.ambientOcclusion && !opt_.noAmbientOcclusion && nearGround > 0.0 && (scene == hdrColor_ || cityWh);
    temporal = temporal && !shipsOver && !inTunnel && scene == hdrColor_;
    if (!shipsOver && !occlude && !temporal) {
        glBindFramebuffer(GL_FRAMEBUFFER, hdrFbo_);
        glViewport(0, 0, fbW_, fbH_);
        drawShips(false);
    }
    resolveHdr(occlude || temporal);
    if (occlude) {
        AmbientOcclusion::View ao;
        ao.camera = basis;
        ao.tanHalf = tanHalf;
        ao.aspect = aspect;
        ao.nearKm = nearPlaneKm();
        ao.sunDir = inSystem_ ? normalize(-(sysKm_ + cameraOffsetKm)) : dvec3(0, 1, 0);
        ao.day = surfaceDay;
        ao.strength = nearGround;
        occlusion_->compute(hdrDepth_, fbW_, fbH_, ao);
        occlusion_->apply(scene, hdrDepth_, fbW_, fbH_);
        // The darkening of corners is for the ground and what is built on it, whose depth it reads: the
        // ships come after it, so that their smooth hulls keep no smudges of it. With antialiasing the
        // darkened picture goes back into every sample of the scene's target first, the ships are drawn
        // there against the scene's depth, and the whole is averaged again.
        if (!shipsOver && !temporal) {
            glBindFramebuffer(GL_FRAMEBUFFER, hdrFbo_);
            glViewport(0, 0, fbW_, fbH_);
            if (samples_ > 1) {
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
            drawShips(false);
            hdrResolved_ = false;
            resolveHdr(false);
        }
    }
    if (temporal) {
        // The scene blended with the frames before it, followed back through the planet's own frame,
        // which the camera is carried in; then the ships, on the steady view, into the result.
        const Planet& p = system_.planets[size_t(nearPlanet_)];
        const Quat spinNow = spin(nearPlanet_);
        const dvec3 cameraBodyKm = spinNow.conjugate().rotate(sysKm_ + cameraOffsetKm - p.posKm);
        TemporalAntialiasing::View tv;
        tv.camera = basis;
        tv.tanHalf = tanHalf;
        tv.aspect = aspect;
        tv.nearKm = nearPlaneKm();
        tv.previousViewProj = temporalPast_.viewProj;
        tv.jitter = jitterPx;
        tv.reset = !temporalPast_.valid || temporalPast_.planet != nearPlanet_;
        if (!tv.reset) {
            // A point relative to the camera now, then on the planet, then relative to the camera before.
            const Quat turn = temporalPast_.spin * spinNow.conjugate();
            const dvec3 cols[3] = {turn.rotate({1, 0, 0}), turn.rotate({0, 1, 0}), turn.rotate({0, 0, 1})};
            for (int c = 0; c < 3; ++c) {
                tv.turn[0 * 3 + c] = cols[c].x;
                tv.turn[1 * 3 + c] = cols[c].y;
                tv.turn[2 * 3 + c] = cols[c].z;
            }
            tv.shiftM = temporalPast_.spin.rotate(cameraBodyKm - temporalPast_.cameraBodyKm) * 1000.0;
            tv.reset = length(tv.shiftM) > 400.0;      // a jump to another place, not a motion
        }
        {
            // The walking people's own motion, which the camera's does not tell: drawn again over the
            // resolved depth, a little nearer so that they pass where they were drawn.
            glBindFramebuffer(GL_FRAMEBUFFER, motionFbo_);
            glViewport(0, 0, fbW_, fbH_);
            const float none[4] = {0, 0, 0, 0};
            glClearBufferfv(GL_COLOR, 0, none);
            glEnable(GL_DEPTH_TEST);
            glDepthFunc(GL_GEQUAL);
            glDepthMask(GL_FALSE);
            glEnable(GL_POLYGON_OFFSET_FILL);
            glPolygonOffset(1.0f, 64.0f);
            if (siteRenderer_) siteRenderer_->drawMotion();
            if (townCrowd_) townCrowd_->drawMotion();
            if (wildLife_) wildLife_->drawAnimalsMotion();
            glDisable(GL_POLYGON_OFFSET_FILL);
            glDepthFunc(GL_GREATER);
            glDepthMask(GL_TRUE);
            tv.objectMotion = motionColor_;
        }
        temporal_->resolve(hdrColor_, hdrDepth_, fbW_, fbH_, tv);
        temporalPast_ = {true, nearPlanet_, spinNow, cameraBodyKm, steadyViewProj};
        glBindFramebuffer(GL_FRAMEBUFFER, hdrFbo_);
        glViewport(0, 0, fbW_, fbH_);
        temporal_->present(0.7);
        drawShips(false);
        hdrResolved_ = false;
        resolveHdr(false);
    } else {
        temporalPast_.valid = false;
    }
    if (bloomGain > 0.0) bloom_->compute(scene, fbW_, fbH_, bloomThreshold);

    glBindFramebuffer(GL_FRAMEBUFFER, ldrFbo_);
    glViewport(0, 0, fbW_, fbH_);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glUseProgram(tonemapProgram_);
    glActiveTexture(GL_TEXTURE4);
    glBindTexture(GL_TEXTURE_2D, bloomGain > 0.0 ? bloom_->result() : 0);
    setInt(tonemapProgram_, "uBloom", 4);
    setFloat(tonemapProgram_, "uBloomGain", bloomGain);
    setFloat(tonemapProgram_, "uFilm", lowAir);
    // The eye opens at night: the dim plaza under its lamps is shown brighter than it is.
    setFloat(tonemapProgram_, "uFilmExposure", 0.9 + 0.8 * (1.0 - surfaceDay));
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, scene);
    setInt(tonemapProgram_, "uHdr", 0);
    setFloat(tonemapProgram_, "uFlash", hole_.falling() ? 0.0 : hole_.flash());
    setFloat(tonemapProgram_, "uDither", lensing ? 1.0 : 0.0);
    // The passage between normal space and hyperspace. While the drive charges, a window on the tunnel
    // opens ahead; the ship then lunges into it, and the window sweeps over the whole view. At the end
    // of the tunnel a window on normal space opens in the same way, and its glare fades once through.
    int portalMode = 0;
    double portal = 0.0, stretch = 0.0, burst = 0.0;
    if (hyperdrive_.phase() == Drive::Charging) {
        const double u = hyperdrive_.progress();
        portalMode = 1;
        portal = kWindowOpen * u * u * (3.0 - 2.0 * u);
        stretch = 0.15 * u;
    } else if (hyperdrive_.phase() == Drive::Hyper) {
        portalMode = 1;
        portal = 3.0;
        if (const std::optional<double> entering = hyperdrive_.entering()) {
            const double e = *entering;
            portal = kWindowOpen * std::pow(3.0 / kWindowOpen, e);
            stretch = 0.15 + 0.85 * e;
            burst = 0.75 * std::exp(-std::pow((e - 0.80) / 0.22, 2.0));
        } else if (const std::optional<double> leaving = hyperdrive_.leaving()) {
            const double e = *leaving;
            portalMode = 2;
            portal = 0.012 * std::pow(3.0 / 0.012, e);
            stretch = 1.0 - 0.6 * e;
            burst = 0.55 * std::exp(-std::pow((e - 0.85) / 0.20, 2.0));
        }
    }
    if (hyperdrive_.phase() != Drive::Hyper && lastDrive_ == Drive::Hyper) hyperExitTime_ = time_;
    lastDrive_ = hyperdrive_.phase();
    if (hyperdrive_.phase() == Drive::Normal) {
        const double since = time_ - hyperExitTime_;
        burst = 0.45 * std::exp(-since * 3.5);
        stretch = 0.4 * std::exp(-since * 3.0);
    }
    // Between two gates the same tunnel is crossed in a rush: the traveller steps into the light of the
    // surface, which fades on the tunnel all round, and a window opens on the far world at the end.
    // Nothing of the world left behind shows: past the surface it is the plaza behind the ring.
    // The surface that filled the view on stepping in is kept on screen at first, rushes past and
    // melts into its light, which thins out on the tunnel; the glare of the way out fades on the far
    // world after the last step, rather than stop with the tunnel.
    const double inside = gate_.transit() > 0 ? gate_.transitSeconds() - gate_.transit() : 0.0;   // seconds in the tunnel
    double hold = 0.0;
    if (gate_.transit() > 0) {
        portalMode = 1;
        portal = 3.0;
        if (inside < kTransitEnterSeconds) {
            hold = heldFbo_ ? 1.0 - smoothstep(0.08, 0.42, inside) : 0.0;
            burst = std::max(burst, 0.85 * smoothstep(0.0, 0.20, inside) * (1.0 - smoothstep(0.20, kTransitEnterSeconds, inside)));
        } else if (gate_.transit() < kTransitExitSeconds) {
            portalMode = 2;
            portal = 0.012 * std::pow(3.0 / 0.012, 1.0 - gate_.transit() / kTransitExitSeconds);
        }
    }
    const double outFor = gate_.transit() > 0 ? -gate_.transit() : time_ - gate_.exitTime();   // seconds since the last step out
    if (outFor < 1.5) burst = std::max(burst, 0.5 * std::exp(-std::pow((outFor + 0.225) / 0.45, 2.0)));
    glActiveTexture(GL_TEXTURE5);
    glBindTexture(GL_TEXTURE_2D, heldColor_);
    setInt(tonemapProgram_, "uHeld", 5);
    setFloat(tonemapProgram_, "uHold", hold);
    setFloat(tonemapProgram_, "uHeldZoom", 1.0 + 1.6 * inside * inside);
    setFloat(tonemapProgram_, "uGate", gate_.transit() > 0 ? 1.0 : 0.0);
    setFloat(tonemapProgram_, "uRush", inside * 8.0);
    setTunnelStars(inside);
    setInt(tonemapProgram_, "uPortalMode", portalMode);
    setFloat(tonemapProgram_, "uPortal", portal);
    setFloat(tonemapProgram_, "uStretch", stretch);
    setFloat(tonemapProgram_, "uBurst", burst);
    setFloat(tonemapProgram_, "uTime", time_);
    setFloat(tonemapProgram_, "uAspect", aspect);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_3D, noise_);
    setInt(tonemapProgram_, "uNoise", 1);
    glActiveTexture(GL_TEXTURE0);
    glBindVertexArray(emptyVao_);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    // Before the walker steps into the open gate, the picture is kept for the first instants of the tunnel.
    if (onFoot_ && gate_.state() == GateRing::State::Open && !gate_.incoming() && gate_.transit() <= 0 && nearPlanet_ == sitePlanet_) keepGateView();
    if (shipsOver) drawShips(true);
    // What the ship's motion throws up (exhaust, shimmer, dust, plasma) plus biome atmospheric motes
    // near a planet's surface (on foot or in low flight).
    const bool shipFlyingIn = parkedInSight && shipArriving_ > 0;
    const bool shipEffects = (!onFoot_ && !hole_.falling()) || shipFlyingIn;
    const bool canMotes = !hole_.falling() && inSystem_ && nearPlanet_ >= 0;
    if (!inTunnel && (shipEffects || canMotes)) {
        EffectsView ev;
        ev.viewProj = steadyViewProj;
        ev.camera = basis;
        ev.time = time_;
        ev.pictureFbo = ldrFbo_;
        ev.width = fbW_;
        ev.height = fbH_;
        if (shipEffects) {
            ev.shipKm = shipFlyingIn ? parked_.posKm - sysKm_ - cameraOffsetKm : -cameraOffsetKm;
            ev.ship = shipFlyingIn ? basisFromQuat(parked_.rot) : shipBasis;
            // Where the engines end, in the ship's frame: the exhaust starts there.
            const ShipMeasures& measures = shipMeasures(shipDesign_);
            for (int i = 0; i < measures.engineCount; ++i) ev.nozzleM[i] = {measures.engines[i].x, measures.engines[i].y, measures.engines[i].z};
            ev.nozzles = measures.engineCount;
            ev.thrust = shipFlyingIn ? 0.75 * smoothstep(0.0, 0.6, shipArriving_) : thrust_;
            ev.hyperspace = !shipFlyingIn && hyperdrive_.phase() == Drive::Hyper;
            ev.heat = shipFlyingIn ? 0.0 : shipHeat_;
            ev.velDir = shipVelDir_;
            if (inSystem_ && nearPlanet_ >= 0) {
                const Planet& p = system_.planets[size_t(nearPlanet_)];
                const dvec3 shipAt = shipFlyingIn ? parked_.posKm : sysKm_;
                const double altM = planets_->altitude(nearPlanet_, shipAt) * 1000.0;
                ev.up = normalize(shipAt - p.posKm);
                ev.air = p.atmosphere ? std::exp(-std::max(altM, 0.0) / 12000.0) : 0.0;
                if (isLandable(p.type) && altM < 60.0) {
                    // The engines blow the ground about when they work close to it, and a little while the ship sinks.
                    const double push = std::max(ev.thrust, shipFlyingIn ? 0.0 : 0.6 * saturate(sinkMS_ / 6.0));
                    ev.dust = (1.0 - smoothstep(8.0, 60.0, altM)) * push;
                    ev.groundKm = ev.shipKm - ev.up * (altM / 1000.0);
                    static const float dust[8][3] = {{0.20f, 0.14f, 0.12f}, {0.50f, 0.48f, 0.46f}, {0.72f, 0.58f, 0.40f}, {0.60f, 0.56f, 0.50f},
                                                     {0.80f, 0.84f, 0.86f}, {0.88f, 0.90f, 0.92f}, {0.5f, 0.5f, 0.5f}, {0.5f, 0.5f, 0.5f}};
                    const double day = 0.08 + 0.92 * smoothstep(-0.10, 0.25, dot(ev.up, normalize(-p.posKm)));
                    // Over water it is spray they raise.
                    static const float spray[3] = {0.70f, 0.76f, 0.80f};
                    const bool wet = ev.dust > 0.0 && planets_->ground(nearPlanet_)->waterDepth(ev.up) > 0.0;
                    ev.wet = wet;
                    for (int i = 0; i < 3; ++i) ev.dustColor[i] = float(std::min(1.0f, (wet ? spray : dust[int(p.type) % 8])[i] * 1.2f) * day);
                }
            }
        }
        if (canMotes) {
            const Planet& p = system_.planets[size_t(nearPlanet_)];
            if (p.atmosphere && isLandable(p.type)) {
                const dvec3 camSysKm = sysKm_ + cameraOffsetKm;
                const double camAltM = planets_->altitude(nearPlanet_, camSysKm) * 1000.0;
                if (camAltM > -0.2 && camAltM < 220.0) {
                    switch (p.type) {
                        case PlanetType::Lava: ev.motes = EffectsView::MoteKind::Embers; break;
                        case PlanetType::Desert: ev.motes = EffectsView::MoteKind::Dust; break;
                        case PlanetType::Ice: ev.motes = EffectsView::MoteKind::Snow; break;
                        case PlanetType::Terran: ev.motes = EffectsView::MoteKind::Pollen; break;
                        case PlanetType::Ocean: ev.motes = EffectsView::MoteKind::Mist; break;
                        default: break;
                    }
                    if (ev.motes != EffectsView::MoteKind::None) {
                        ev.moteAmount = 1.0 - smoothstep(45.0, 220.0, camAltM);
                        ev.camWorldKm = camSysKm - p.posKm;
                        ev.moteUp = normalize(ev.camWorldKm);
                        float sunRgb[3];
                        temperatureToRgb(system_.star.temp, sunRgb);
                        const double day = 0.22 + 0.78 * smoothstep(-0.12, 0.28, dot(ev.moteUp, normalize(-p.posKm)));
                        for (int i = 0; i < 3; ++i) ev.moteTint[i] = float((0.65f + 0.35f * sunRgb[i]) * day);
                    }
                }
            }
        }
        WX_TRACE("effects");
        effects_->draw(ev);
    }
    // The scanner's spheres, over the picture and under the cockpit.
    if (!inTunnel && !onFoot_) {
        ScanView view;
        view.viewProj = steadyViewProj;
        view.camera = basis;
        addScanSpheres(scanner_, scanSituation(), cameraOffsetKm, view.spheres);
        if (!view.spheres.empty()) {
            WX_TRACE("scan-spheres");
            scanRenderer_->draw(view);
        }
    }
    // Cockpit view: the room round the pilot, over everything that is outside it.
    if (!chaseView_ && !onFoot_ && !inTunnel) {
        cockpit_->drawInstruments(*text_, cockpitInstruments());
        CockpitView cv;
        cv.ship = *shipView(true);
        cv.camera = basis;
        cv.fovY = fovY();
        cv.aspect = aspect;
        cv.headM = cockpitHeadM();
        // The star's light: none in the shadow of the world the ship is near, little between the stars.
        cv.sunVisible = !inSystem_ ? 0.5 : (system_.star.cls == StarClass::BlackHole ? 0.3 : 1.0);
        if (inSystem_ && nearPlanet_ >= 0) {
            const Planet& p = system_.planets[size_t(nearPlanet_)];
            const dvec3 toStar = normalize(-sysKm_), toPlanet = p.posKm - sysKm_;
            const double along = dot(toPlanet, toStar);
            if (along > 0) cv.sunVisible *= smoothstep(0.997 * p.radiusKm, 1.004 * p.radiusKm, length(toPlanet - toStar * along));
        }
        cv.stickRoll = -leanRoll_ / 0.55;
        cv.stickPitch = -leanTurnPitch_ / 0.22;
        cv.pictureFbo = ldrFbo_;
        cv.width = fbW_;
        cv.height = fbH_;
        WX_TRACE("cockpit");
        cockpit_->draw(cv);
    }
    {
        WX_TRACE("hud");
        drawHud();
    }
    if (menu_.isOpen()) {
        // A few frames after the last load, as some passes use what the frame before them drew.
        settledFrames_ = canKeepBackdrop() ? settledFrames_ + 1 : 0;
        if (settledFrames_ >= 12) keepBackdrop();
        drawMenu();
    }
    showPicture();
}

}  // namespace wx
