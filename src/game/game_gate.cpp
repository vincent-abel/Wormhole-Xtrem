// The ring gates: the address book, dialling, the tunnel between two gates and the arrival.
#include "game/game.h"

namespace wx {

// The gate worlds around this one, for the console's address list.
void Game::buildAddressBook() {
    addressBook_.clear();
    const CellKey here = system_.id.cell;
    for (int radius = 1; radius <= 3 && addressBook_.size() < 7; ++radius)
        for (int dx = -radius; dx <= radius && addressBook_.size() < 7; ++dx)
            for (int dz = -radius; dz <= radius && addressBook_.size() < 7; ++dz) {
                if (std::max(std::abs(dx), std::abs(dz)) != radius) continue;
                const CellKey cell{1, here.x + dx, here.y, here.z + dz};
                GateWorld w;
                GateAddress a;
                if (!gateWorldOfCell(*galaxy_, cell, w) || !encodeGateAddress(cell, a)) continue;
                const StarSystem sys = generateSystem(*galaxy_, w.star, w.starData);
                const Planet& planet = sys.planets[size_t(w.planet)];
                // Whether it is day at that gate is told when the list is shown: its world turns.
                addressBook_.push_back({a, planet.name + (planet.city ? "  city" : ""), planet.city, planet, Terrain(planet).siteDir()});
            }
}

// Where the demonstration goes through the gate: the best-looking city within reach, a different
// kind of world from this one if possible.
bool Game::tourDestination(GateAddress& out) const {
    const CellKey here = system_.id.cell;
    const PlanetType now = system_.planets[size_t(sitePlanet_)].type;
    int best = 0;
    for (int dx = -8; dx <= 8; ++dx)
        for (int dz = -8; dz <= 8; ++dz) {
            const CellKey cell{1, here.x + dx, here.y, here.z + dz};
            GateWorld w;
            GateAddress a;
            if ((dx == 0 && dz == 0) || !gateWorldOfCell(*galaxy_, cell, w) || !encodeGateAddress(cell, a)) continue;
            const StarSystem sys = generateSystem(*galaxy_, w.star, w.starData);
            const Planet& planet = sys.planets[size_t(w.planet)];
            const int rank = (planet.city ? 10 : 1) * gateWorldAppeal(planet) + (planet.type != now ? 5 : 0);
            if (rank > best) { best = rank; out = a; }
        }
    return best > 0;
}

void Game::dialSymbol(int symbol) {
    if (!dialUi_ || gate_ != GateState::Idle || int(dialled_.size()) >= kGateLength) return;
    dialled_.push_back(uint8_t(symbol));
    synth_->trigger(Sound::Click);
    if (int(dialled_.size()) < kGateLength) return;
    // Seven symbols: the gate starts locking them one by one.
    dialUi_ = false;
    gate_ = GateState::Dialling;
    shownAddress_ = dialled_;
    locks_ = 0;
    dialTarget_.reset();
    {
        GateAddress address;
        for (int i = 0; i < kGateLength; ++i) address.symbol[size_t(i)] = dialled_[size_t(i)];
        CellKey cell;
        GateWorld world;
        if (decodeGateAddress(address, cell) && gateWorldOfCell(*galaxy_, cell, world) && !(world.star == system_.id))
            dialTarget_ = PlanetKey{frame_.cell, world.star, world.planet};
    }
    startBandTurn();
}

void Game::sendGateEvent(net::GateEventKind kind) {
    if (!dialTarget_ || !netClient_ || netClient_->state() != net::ConnectionState::Connected) return;
    netClient_->sendGateEvent({PlanetKey{frame_.cell, system_.id, sitePlanet_}, *dialTarget_, kind, uint8_t(locks_)});
}

// A call coming in to the gate of this system: its locks close one by one as the far side's do, then
// the surface forms. It only receives: nobody can go back through it.
void Game::receiveGateEvent(const net::GateEventMsg& event) {
    if (!inSystem_ || sitePlanet_ < 0 || event.to != PlanetKey{frame_.cell, system_.id, sitePlanet_}) return;
    if (gate_ == GateState::Dialling || (gate_ == GateState::Open && !gateIncoming_)) return;   // busy dialling out
    switch (event.kind) {
        case net::GateEventKind::Lock:
            gate_ = GateState::Idle;
            locks_ = std::clamp(int(event.locks), 1, kGateLength);
            clamping_ = true;
            lockFlash_ = 1.0;
            shownAddress_.clear();
            synth_->trigger(Sound::GateLock);
            break;
        case net::GateEventKind::Open:
            gate_ = GateState::Open;
            gateIncoming_ = true;
            gateClosing_ = false;
            gateOpen_ = 0;
            gateAge_ = 0;
            gateHold_ = kGateOpenSeconds + 5.0;     // the far side closes it
            locks_ = kGateLength;
            synth_->trigger(Sound::GateOpen);
            break;
        case net::GateEventKind::Close:
            if (gate_ == GateState::Open) {
                gate_ = GateState::Idle;
                gateClosing_ = true;
                synth_->trigger(Sound::GateClose);
            }
            locks_ = 0;
            break;
    }
}

// Sets the band turning to bring the next sign of the address under the next lock.
void Game::startBandTurn() {
    bandFrom_ = bandTurn_ - std::floor(bandTurn_);
    bandTurn_ = bandFrom_;
    bandTravel_ = gateBandTravel(bandFrom_, shownAddress_[size_t(locks_)], locks_);
    turnSeconds_ = 1.1 + 1.8 * std::fabs(bandTravel_);
    clamping_ = false;
    gateTimer_ = 0;
}

// What the traveller sees of the real way through the veil of a gate's tunnel, `inside` seconds into
// it. The way is run at an even pace, so that the far side, reached half-way through the time, is
// also half-way along it. Each star met grows out of the mouth as it nears and sweeps past when the
// traveller goes by it, on its own side of the way; it is seen as it would be in perspective, with the
// distance ahead taken as the time left to it, so that it is seen to come even on a way across the
// galaxy. The far end of the tunnel swings away from a near star, and the galaxy's band lies where the
// plane of the disk is seen from the way.
void Game::setTunnelStars(double inside) {
    constexpr int kMaxShown = 32;   // as many as uPathAt holds
    static_assert(kPathStarCap <= size_t(kMaxShown));
    float at[kMaxShown * 4] = {}, tint[kMaxShown * 3] = {};
    int shown = 0;
    double bendX = 0, bendY = 0;
    const double total = std::max(gateTransitSeconds_, 1e-3);
    const double progress = gateTransit_ > 0 ? clampd(inside / total, 0.0, 1.0) : 0.0;
    if (gateTransit_ > 0) {
        for (const PathStar& star : pathStars_) {
            const double left = star.along * total - inside;   // seconds until the traveller goes by it
            const double sx = dot(star.offset, pathRight_), sy = dot(star.offset, pathUp_);
            const double side = std::max(std::hypot(sx, sy), 1e-9);
            const double near = std::min(side / kPathStarRadiusLy, 1.0);   // 0 on the line .. 1 at the edge
            // A star close to the line comes out of the mouth later and sweeps past faster.
            if (left > 0.02) {
                const double reach = (0.09 + 0.26 * near) / left;   // how far from the centre it is seen
                const double rise = smoothstep(0.012, 0.06, reach);
                if (rise > 0 && reach < 2.5 && shown < kMaxShown) {
                    // Its size grows with its true radius and as it nears; its light with how bright it
                    // would be at its closest, both held within what stays readable.
                    const double size = 0.003 + clampd(0.055 * std::pow(std::max(star.radius, 0.01), 0.3), 0.02, 0.12) * reach;
                    const double light = clampd(1.15 + 0.35 * std::log10(std::max(star.lum, 1e-6) / std::pow(std::max(side, 0.3), 2.0)), 0.45, 2.4);
                    float rgb[3];
                    starLightRgb(star.temp, rgb);
                    at[shown * 4 + 0] = float(sx / side * reach);
                    at[shown * 4 + 1] = float(sy / side * reach);
                    at[shown * 4 + 2] = float(std::min(size, 0.4));
                    at[shown * 4 + 3] = float(light * rise);
                    for (int c = 0; c < 3; ++c) tint[shown * 3 + c] = rgb[c];
                    ++shown;
                }
            }
            // The way bends away from it while it nears, most for a bright star close to the line.
            const double swerve = (1.0 - 0.7 * near) * clampd(0.6 + 0.15 * std::log10(std::max(star.lum, 1e-4)), 0.3, 1.2) *
                                  std::exp(-std::pow((left - 0.7) / 1.0, 2.0));
            bendX -= sx / side * swerve * 0.22;
            bendY -= sy / side * swerve * 0.22;
        }
        // A slow wander of its own, so that the way is never quite straight.
        const double rush = inside * 8.0;
        bendX += 0.08 * std::sin(rush * 0.31) + 0.04 * std::sin(rush * 0.83 + 1.3);
        bendY += 0.06 * std::cos(rush * 0.27 + 0.4) + 0.03 * std::sin(rush * 0.71);
        const double bend = std::hypot(bendX, bendY);
        if (bend > 0.32) {
            bendX *= 0.32 / bend;
            bendY *= 0.32 / bend;
        }
    }
    // The plane of the galaxy (y = 0), seen from the way: its normal in the traveller's frame. Above
    // the disk its band sinks below the way, the more so the higher.
    const dvec3 here = pathFrom_ + (pathTo_ - pathFrom_) * progress;
    const dvec3 normal(0.0, 1.0, 0.0);
    const double height = pathGalaxy_ ? std::tanh(here.y / (2.0 * pathGalaxy_->params().diskScaleHeight)) * 0.5 : 0.0;
    glUniform4f(glGetUniformLocation(tonemapProgram_, "uBand"), float(dot(normal, pathRight_)), float(dot(normal, pathUp_)),
                float(dot(normal, pathFwd_)), float(height));
    // As many streaking stars as the real crowd round the way: as many as near the Sun at one half.
    constexpr double kSunNeighbourhood = 0.0037;   // stars per cubic light-year
    const double crowd = pathGalaxy_ ? clampd(0.5 + 0.18 * std::log2(std::max(pathGalaxy_->density(here), 1e-9) / kSunNeighbourhood), 0.0, 1.0) : 0.5;
    setFloat(tonemapProgram_, "uCrowd", crowd);
    glUniform2f(glGetUniformLocation(tonemapProgram_, "uBend"), float(bendX), float(bendY));
    glUniform1i(glGetUniformLocation(tonemapProgram_, "uPathCount"), shown);
    glUniform4fv(glGetUniformLocation(tonemapProgram_, "uPathAt"), kMaxShown, at);
    glUniform3fv(glGetUniformLocation(tonemapProgram_, "uPathTint"), kMaxShown, tint);
}

// How long the tunnel to a world takes. The longer the way between the two stars, the longer the
// tunnel: the time grows with the logarithm of the distance, from the 64 light-years between
// neighbouring cells to the galaxy's diameter.
double Game::transitSecondsTo(const GateWorld& dest) const {
    const double ly = length(Galaxy::starPosition(dest.star.cell, dest.starData) - system_.starPos);
    const double reach = std::log(std::max(ly, 64.0) / 64.0) / std::log(std::max(2.0 * galaxy_->radius(), 128.0) / 64.0);
    return clampd(kTransitMinSeconds + kTransitSpanSeconds * reach, kTransitMinSeconds, kTransitMaxSeconds);
}

// The search for the stars of the way to the world just dialled: about two for every second of the
// tunnel, so that they come one after another rather than in a crowd.
void Game::startPathStars() {
    pathGalaxy_ = galaxy_;
    pathFrom_ = system_.starPos;
    pathTo_ = Galaxy::starPosition(gateDest_.star.cell, gateDest_.starData);
    const size_t cap = size_t(clampd(std::round(transitSecondsTo(gateDest_) * 2.0), 6.0, double(kPathStarCap)));
    pathSearch_ = PathStarSearch(*pathGalaxy_, pathFrom_, pathTo_, kPathStarRadiusLy, cap);
    pathSearching_ = true;
    pathStars_.clear();
}

// A couple of milliseconds of that search, the first cells being those of the beginning of the way.
void Game::stepPathStars() {
    if (!pathSearching_) return;
    // A gate that closes unused, or a tunnel left, needs it no more.
    if (gateTransit_ <= 0 && (gate_ != GateState::Open || gateIncoming_)) {
        pathSearching_ = false;
        return;
    }
    if (pathSearch_.done()) return;
    const auto start = std::chrono::steady_clock::now();
    while (!pathSearch_.step(1) && std::chrono::steady_clock::now() - start < std::chrono::microseconds(1500)) {}
    pathStars_ = pathSearch_.result();
}

void Game::updateGate(double dt) {
    stepPathStars();
    // In the tunnel between two gates: the far side is reached half-way, and the traveller steps out
    // of it at the end, which sends a ring across the surface.
    if (gateTransit_ > 0) {
        const double before = gateTransit_;
        gateTransit_ = std::max(0.0, gateTransit_ - dt);
        if (before > gateTransitSeconds_ * 0.5 && gateTransit_ <= gateTransitSeconds_ * 0.5) arriveThroughGate();
        if (gateTransit_ <= 0) {
            gateExitTime_ = time_;
            rippleAge_ = 0;
            rippleAt_[0] = 0;
            rippleAt_[1] = float(kGatePlatformM + 1.0 - kGateCentreHeightM);
        }
    }
    if (sitePlanet_ < 0) return;
    if (opt_.hasGateView && onFoot_ && nearPlanet_ == sitePlanet_) {
        // --gate-view: the walker is put where the option says, once.
        opt_.hasGateView = false;
        const SiteFrame f = siteFrame();
        const double yaw = opt_.gateViewYaw * kPi / 180.0;
        sysKm_ = fromSiteM({opt_.gateViewEast, gatePlatformHeightM(opt_.gateViewEast, opt_.gateViewNorth) + kEyeM, opt_.gateViewNorth});
        footHeading_ = normalize(f.north * std::cos(yaw) + f.east * std::sin(yaw));
        footPitch_ = opt_.gateViewPitch * kPi / 180.0;
    }
    gateAge_ += dt;
    rippleAge_ += dt;
    const double bandBefore = bandTurn_;
    if (gate_ == GateState::Dialling) {
        gateTimer_ += dt;
        if (!clamping_) {
            // The band starts slowly, runs, and slows down to stop with the sign under its lock.
            const double u = saturate(gateTimer_ / turnSeconds_);
            bandTurn_ = bandFrom_ + bandTravel_ * (u * u * u * (u * (u * 6.0 - 15.0) + 10.0));
            if (u >= 1.0) {
                clamping_ = true;
                gateTimer_ = 0;
                ++locks_;
                lockFlash_ = 1.0;
                synth_->trigger(Sound::GateLock);
                sendGateEvent(net::GateEventKind::Lock);
            }
        } else if (gateTimer_ >= kClampSeconds) {
            if (locks_ < kGateLength) {
                startBandTurn();
            } else {
                GateAddress address;
                for (int i = 0; i < kGateLength; ++i) address.symbol[size_t(i)] = dialled_[size_t(i)];
                CellKey cell;
                gateValid_ = decodeGateAddress(address, cell) && gateWorldOfCell(*galaxy_, cell, gateDest_) && !(gateDest_.star == system_.id);
                if (gateValid_) {
                    startPathStars();
                    gate_ = GateState::Open;
                    gateIncoming_ = false;
                    gateClosing_ = false;
                    gateOpen_ = 0;
                    gateAge_ = 0;
                    gateHold_ = kGateOpenSeconds;
                    synth_->trigger(Sound::GateOpen);
                    sendGateEvent(net::GateEventKind::Open);
                } else {
                    gate_ = GateState::Idle;
                    locks_ = 0;
                    gateMessage_ = "No lock: this address leads nowhere";
                    gateMessageTime_ = time_;
                    synth_->trigger(Sound::GateFail);
                }
                dialled_.clear();
            }
        }
    } else if (gate_ == GateState::Open) {
        gateHold_ -= dt;
        if (gateHold_ <= 0) {
            if (!gateIncoming_) sendGateEvent(net::GateEventKind::Close);
            gate_ = GateState::Idle;
            locks_ = 0;
            gateClosing_ = true;
            synth_->trigger(Sound::GateClose);
        }
    }
    // The surface takes a little over three seconds to form, erupt and settle, and one to tear up.
    if (gate_ == GateState::Open) gateOpen_ = std::min(1.0, gateOpen_ + dt / kGateSettleSeconds);
    else gateOpen_ = std::max(0.0, gateOpen_ - dt / 1.3);
    if (gateOpen_ <= 0) gateClosing_ = false;
    lockFlash_ = std::max(0.0, lockFlash_ - dt * 2.5);
    // A lock bites on its sign to read it, then eases off so that the band can turn again; when the
    // seventh has read its sign, all seven clamp down and stay so while the gate is open.
    for (int i = 0; i < kGateLength; ++i) {
        const bool biting = gate_ == GateState::Open || (clamping_ && i == locks_ - 1);
        const float wanted = i >= locks_ ? 0.0f : biting ? 1.0f : 0.3f;
        lockMove_[size_t(i)] += float(clampd(double(wanted) - lockMove_[size_t(i)], -dt / 0.6, dt / (kClampSeconds * 0.7)));
    }
    bandSpeed_ = dt > 0 ? std::fabs(bandTurn_ - bandBefore) / dt : 0.0;
}

// Walking into the open gate: the traveller is taken into the tunnel that joins the two gates.
void Game::travelThroughGate() {
    if (gateTransit_ > 0) return;
    gateTransitSeconds_ = transitSecondsTo(gateDest_);
    gateTransit_ = gateTransitSeconds_;
    // The tunnel is seen as the traveller looked on stepping in: straight ahead along the way, the
    // head kept up.
    if (!pathSearching_) startPathStars();
    pathFwd_ = normalize(pathTo_ - pathFrom_);
    pathRight_ = cross(pathFwd_, viewBasis().up);
    if (length(pathRight_) < 1e-6) pathRight_ = cross(pathFwd_, dvec3(1, 0, 0));
    pathRight_ = normalize(pathRight_);
    pathUp_ = cross(pathRight_, pathFwd_);
    const dvec3 at = toSiteM(sysKm_);
    rippleAge_ = 0;
    rippleAt_[0] = float(at.x);
    rippleAt_[1] = float(at.y - 0.7 - kGateCentreHeightM);
    synth_->trigger(Sound::GateTravel);
}

// Steps out of the gate of the world that was dialled.
void Game::arriveThroughGate() {
    const GateWorld dest = gateDest_;
    // A ship called just before stepping in lands where it was going, on the world left behind,
    // rather than go on flying among the coordinates of the new one.
    if (shipArriving_ > 0) {
        shipArriving_ = 0;
        parked_.posKm = arriveToKm_;
        parked_.rot = arriveRot_;
    }
    leaveSystem();
    gal_ = Galaxy::starPosition(dest.star.cell, dest.starData);
    enterSystem({dest.star, dest.starData, gal_, 0.0, 0.0});
    nearPlanet_ = dest.planet;
    syncCurrentPlanetState();
    const SiteFrame f = siteFrame();
    sysKm_ = fromSiteM({0.0, kGatePlatformM + kEyeM, -2.5});
    footHeading_ = -f.north;
    footPitch_ = 0;
    gal_ = system_.starPos + sysKm_ / kLyKm;
    // The gate behind stays open a moment, then closes.
    gate_ = GateState::Open;
    gateIncoming_ = true;
    gateClosing_ = false;
    shownAddress_.clear();      // an incoming traveller dialled from the other side
    gateOpen_ = 1.0;
    gateAge_ = 1e3;             // long open: no eruption on this side
    gateHold_ = 4.0 + gateTransitSeconds_ * 0.5;
    locks_ = kGateLength;
    lockMove_.fill(1.0f);
}

}  // namespace wx
