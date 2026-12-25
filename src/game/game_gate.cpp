// The ring gate seen from the game: the address book, the console, the network calls, the tunnel
// drawn, the traveller taken through and the arrival (game/gate_ring.h, game/gate_tunnel.h).
#include "game/game.h"

namespace wx {

// The gate worlds around this one, for the console's address list.
void Game::buildAddressBook() {
    addressBook_.clear();
    if (rulesHold()) {
        // The gates the pilot has found in this galaxy, the nearest first, lit or dormant: a lit gate
        // reaches them all. One he has not found answers too, to whoever types its address.
        std::vector<std::pair<double, KnownGate>> found;
        auto consider = [&](const StarId& star, int planet) {
            if (star == system_.id) return;
            GateWorld w;
            GateAddress a;
            if (!gateWorldOfCell(*galaxy_, star.cell, w) || !(w.star == star) || w.planet != planet || !encodeGateAddress(star.cell, a)) return;
            const StarSystem sys = generateSystem(*galaxy_, w.star, w.starData);
            const Planet& world = sys.planets[size_t(w.planet)];
            const DiscoveryRecord* given = worldName({frame_.cell, star, planet});
            found.push_back({length(sys.starPos - system_.starPos), {a, (given ? given->customName : world.name) + (world.city ? "  city" : ""), world.city, gateLit({frame_.cell, star, planet}), world, Terrain(world).siteDir()}});
        };
        const PlanetKey hub = hubPlanetKey();
        const bool hideHub = findEarth().active && !findEarth().earthFound;
        if (!hideHub && hub.planet >= 0 && hub.galaxy == frame_.cell) consider(hub.star, hub.planet);
        for (const KnownPlace& k : known_.places())
            if (k.seed == universe_.seed() && k.galaxy == frame_.cell && k.planet >= 0 && !(hub == PlanetKey{k.galaxy, k.star, k.planet})) consider(k.star, k.planet);
        std::sort(found.begin(), found.end(), [](const auto& x, const auto& y) { return x.first < y.first; });
        for (size_t i = 0; i < found.size() && i < 7; ++i) addressBook_.push_back(std::move(found[i].second));
        return;
    }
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
                addressBook_.push_back({a, planet.name + (planet.city ? "  city" : ""), planet.city, true, planet, Terrain(planet).siteDir()});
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

GateSituation Game::gateSituation() const { return {galaxy_.get(), frame_.cell, system_.id, time_}; }

void Game::dialSymbol(int symbol) {
    if (!dialUi_ || !siteLit()) return;
    if (gate_.dial(symbol, gateSituation())) dialUi_ = false;   // the seventh sign: the gate starts dialling
}

void Game::GateLink::sound(Sound sound) { game_.synth_->trigger(sound); }

void Game::GateLink::sendEvent(const PlanetKey& to, net::GateEventKind kind, int locks) {
    if (!game_.net_.online()) return;
    game_.net_.sendGateEvent({PlanetKey{game_.frame_.cell, game_.system_.id, game_.sitePlanet_}, to, kind, uint8_t(locks)});
}

void Game::GateLink::message(const std::string& text) {
    game_.gateMessage_ = text;
    game_.gateMessageTime_ = game_.time_;
}

// The search for the stars of the way to the world just dialled starts as the surface forms.
void Game::GateLink::opened(const GateWorld& dest) {
    game_.tunnel_.start(game_.galaxy_, game_.system_.starPos, Galaxy::starPosition(dest.star.cell, dest.starData),
                        gateTransitSeconds(*game_.galaxy_, game_.system_.starPos, dest));
}

void Game::GateLink::arrive(const GateWorld& dest) { game_.arriveThroughGate(dest); }

// A call coming in to the gate of this system, through the server.
void Game::receiveGateEvent(const net::GateEventMsg& event) {
    if (!inSystem_ || sitePlanet_ < 0 || event.to != PlanetKey{frame_.cell, system_.id, sitePlanet_}) return;
    gate_.receive(event.kind, int(event.locks));
}

// What the traveller sees of the real way through the veil of a gate's tunnel, `inside` seconds into it.
void Game::setTunnelStars(double inside) {
    const TunnelView v = tunnel_.view(inside, gate_.transitSeconds(), gate_.transit() > 0);
    glUniform4f(glGetUniformLocation(tonemapProgram_, "uBand"), v.band[0], v.band[1], v.band[2], v.band[3]);
    glUniform1f(glGetUniformLocation(tonemapProgram_, "uCrowd"), v.crowd);
    glUniform2f(glGetUniformLocation(tonemapProgram_, "uBend"), v.bend[0], v.bend[1]);
    glUniform1i(glGetUniformLocation(tonemapProgram_, "uPathCount"), v.shown);
    glUniform4fv(glGetUniformLocation(tonemapProgram_, "uPathAt"), TunnelView::kMaxShown, v.at);
    glUniform3fv(glGetUniformLocation(tonemapProgram_, "uPathTint"), TunnelView::kMaxShown, v.tint);
}

void Game::updateGate(double dt) {
    // A gate that closes unused, or a tunnel left, needs the search for its way's stars no more.
    tunnel_.step(gate_.transit() > 0 || (gate_.state() == GateRing::State::Open && !gate_.incoming()));
    gate_.updateTunnel(dt, time_);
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
    gate_.update(dt, gateSituation());
    wakeGate(dt);
}

// ---- A dormant gate ----------------------------------------------------------------------------

void Game::openConsole() {
    builder_.stopBuilding();
    buildAddressBook();         // what the pilot knows, and what is lit, may have changed since
    dialUi_ = true;
    gate_.clearDialled();
    synth_->trigger(Sound::Click);
}

// Sets one of the cores of the hold in the gate of this world. The third one wakes it.
void Game::installCore() {
    if (sitePlanet_ < 0 || siteLit()) return;
    if (hold().cores <= 0) {
        notify("No energy core in the hold: the probes find their signature in this system");
        synth_->trigger(Sound::GateFail);
        return;
    }
    const PlanetKey gate = siteKey();
    if (net_.online()) {
        // The server decides; what it refuses goes back to the hold (NetLink::coreAnswered).
        if (coreAsked_ || !net_.installCore(gate)) return;
        coreAsked_ = true;
        --hold().cores;
        keepProgress();
        return;
    }
    if (ledger().install(gate, opt_.playerName.empty() ? "Pilot" : opt_.playerName, unixNow()) == InstallResult::AlreadyLit) return;
    --hold().cores;
    keepProgress();
    coreInstalled(*ledger().record(gate), true);
}

void Game::coreInstalled(const GateRecord& gate, bool mine) {
    if (!inSystem_ || sitePlanet_ < 0 || !(gate.gate == siteKey())) return;
    synth_->trigger(Sound::GateLock);
    if (!gate.lit()) {
        if (mine) notify(fmt("Energy core set: %d of %d", gate.cores, play::kCoresPerGate));
        return;
    }
    wakeAge_ = 0;
    dialUi_ = false;            // the ring is what there is to see
    notify(mine ? "The gate wakes: you lit it" : "The gate wakes: lit by " + gate.litBy);
    if (mine && findEarth().active && !findEarth().earthFound) {
        ++findEarth().gatesRelit;
        progress_.touch();
        if (frame_.cell == GalaxyCell{0, 0, 0}) {
            recordEarthClue(gate.gate, system_.starPos, system_.name);
        }
        keepProgress();
    }
}

// The lamps of the ring come on one after the other, each with the sound of a lock.
void Game::wakeGate(double dt) {
    if (wakeAge_ >= kWakeSeconds) return;
    const int before = wakeLocks(wakeAge_);
    wakeAge_ += dt;
    if (wakeLocks(wakeAge_) > before) synth_->trigger(Sound::GateLock);
}

// Walking into the open gate: the traveller is taken into the tunnel that joins the two gates.
void Game::travelThroughGate() {
    if (gate_.transit() > 0) return;
    const GateWorld& dest = gate_.dest();
    const double seconds = gateTransitSeconds(*galaxy_, system_.starPos, dest);
    if (!tunnel_.searching()) tunnel_.start(galaxy_, system_.starPos, Galaxy::starPosition(dest.star.cell, dest.starData), seconds);
    tunnel_.enter(viewBasis().up);
    const dvec3 at = toSiteM(sysKm_);
    gate_.enter(seconds, float(at.x), float(at.y - 0.7 - kGateCentreHeightM));
}

// Steps out of the gate of the world that was dialled.
void Game::arriveThroughGate(GateWorld dest) {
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
    gate_.arrived();
}

}  // namespace wx
