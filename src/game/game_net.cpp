// The game on a server: connecting, what the session reports (game/net_session.h), and the
// multiplayer overlay.
#include "game/game.h"

namespace wx {

void Game::connectToServer(bool fromCommandLine) {
    if (opt_.hidden && !fromCommandLine) return;
    std::string host = settings_.server;
    uint16_t port = 7777;
    const size_t colon = host.rfind(':');
    if (colon != std::string::npos) {
        port = uint16_t(std::strtoul(host.c_str() + colon + 1, nullptr, 10));
        host.resize(colon);
    }
    if (host.empty() || port == 0) {
        notify("No server address");
        return;
    }
    net_.disconnect();
    opt_.serverHost = host;
    opt_.serverPort = port;
    opt_.playerName = settings_.playerName.empty() ? std::string("Pilot") : settings_.playerName;
    net_.connect(opt_.serverHost, opt_.serverPort, opt_.playerName);
}

void Game::disconnectFromServer() { net_.disconnect(); }

Game::~Game() {
    saveProgress(true);
    net_.close();
    loading_.reset();      // waits for the worker threads of a galaxy still being generated
    abandoned_.clear();
    audio_.reset();
    buildRenderer_.reset();
    siteRenderer_.reset();
    modelGpu_.reset();
    cockpit_.reset();
    ship_.reset();
    sunShadows_.reset();
    occlusion_.reset();
    bloom_.reset();
    environment_.reset();
    effects_.reset();
    scanRenderer_.reset();
    blackHole_.reset();
    nebulaRenderer_.reset();
    far_.reset();
    planets_.reset();
    stars_.reset();
    text_.reset();
    jobs_.reset();
    glfwDestroyWindow(window_);
    glfwTerminate();
}


NetSituation Game::netSituation() const {
    NetSituation at;
    at.seed = universe_.seed();
    at.zone = {frame_.cell, inSystem_, inSystem_ ? system_.id : StarId{}, inSystem_ ? nearPlanet_ : -1};
    at.playerName = opt_.playerName;
    RemotePlayerState& ps = at.self;
    ps.zone = at.zone;
    ps.rot = rot_;
    ps.velKmS = shipVelDir_ * speedKmS_;
    if (inSystem_ && nearPlanet_ >= 0) {
        // Near a planet: in that planet's own frame, which turns with it, so that the others see
        // this player on the same ground whatever their clock reads.
        const Quat toBody = spin(nearPlanet_).conjugate();
        ps.posKm = toBody.rotate(sysKm_ - system_.planets[size_t(nearPlanet_)].posKm);
        ps.rot = (toBody * rot_).normalized();
        ps.velKmS = toBody.rotate(ps.velKmS);
    } else if (inSystem_) {
        ps.posKm = sysKm_;
    } else {
        ps.posKm = dvec3();
    }
    ps.onFoot = onFoot_;
    ps.thrust = float(thrust_);
    ps.gear = float(onFoot_ ? 1.0 : (inSystem_ && nearPlanet_ >= 0 ? 1.0 - smoothstep(0.02, 0.08, altitudeKm_) : 0.0));
    ps.walked = float(stepDistance_);
    return at;
}

void Game::handleChatKey(int key) {
    if (key == GLFW_KEY_ESCAPE) net_.cancelChat();
    else if (key == GLFW_KEY_BACKSPACE) net_.erase();
    else if (key == GLFW_KEY_ENTER || key == GLFW_KEY_KP_ENTER) net_.sendChat(netSituation());
}

void Game::NetLink::notify(const std::string& text) { game_.notify(text); }

void Game::NetLink::learn(const PlanetKey& place) { game_.markKnown(place.galaxy, place.star, place.planet); }

void Game::NetLink::gateEvent(const net::GateEventMsg& event) { game_.receiveGateEvent(event); }

// GCC 15 reports this copy of an optional's strings as maybe uninitialized once the file is compiled
// on its own (a false positive of its inliner); the value is fully built before it is copied.
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized"
#endif
void Game::NetLink::planetSnapshot(const net::PlanetSnapshotMsg& snap) {
    game_.planetDiscovery_.reset();
    if (snap.hasDiscovery) game_.planetDiscovery_ = snap.discovery;
    game_.builder_.replace(snap.parcels, snap.structures, game_.buildSituation());
}

void Game::NetLink::planetDeltas(const std::vector<net::DeltaBroadcastMsg>& deltas) {
    bool changed = false;
    for (const net::DeltaBroadcastMsg& d : deltas) {
        switch (d.kind) {
            case net::DeltaKind::DiscoveryAdded: game_.planetDiscovery_ = d.discovery; break;
            case net::DeltaKind::ParcelAdded: changed |= game_.builder_.addParcel(d.parcel); break;
            case net::DeltaKind::StructureAdded: 
                // What one builds is paid for once the server has accepted it.
                if (game_.builder_.addStructure(d.structure)) {
                    changed = true;
                    if (d.structure.ownerId == game_.localOwnerId()) game_.buildLink_.useMaterials(moduleCost(d.structure.prefabId));
                }
                break;
            case net::DeltaKind::StructureRemoved: 
                if (const StructureRecord* gone = game_.builder_.structure(d.removedStructureId); gone && gone->ownerId == game_.localOwnerId())
                    game_.buildLink_.useMaterials(-moduleRefund(gone->prefabId));
                changed |= game_.builder_.removeStructure(d.removedStructureId);
                break;
        }
    }
    if (changed) game_.builder_.refresh(game_.buildSituation());
}

void Game::NetLink::namePlanet(const DiscoveryRecord& discovery) { game_.planetDiscovery_ = discovery; }
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic pop
#endif

void Game::NetLink::claimParcel(const std::string& title) { game_.builder_.claim(title, game_.buildSituation()); }

void Game::drawMultiplayerOverlay() {
    ui::Canvas& ui = *ui_;
    using ui::Tone;
    using ui::Type;
    const float W = float(fbW_), H = float(fbH_), lh = ui.lineHeight();

    if (net_.online() && inSystem_) {
        for (const RemotePlayerState& rp : net_.remotePlayers()) {
            if (rp.zone.galaxy != frame_.cell || !rp.zone.inSystem || !(rp.zone.star == system_.id)) continue;
            dvec3 rpSysKm = rp.posKm;
            if (rp.zone.planet >= 0 && rp.zone.planet < int(system_.planets.size())) {
                rpSysKm = system_.planets[size_t(rp.zone.planet)].posKm + spin(rp.zone.planet).rotate(rp.posKm);
            }
            const dvec3 relKm = rpSysKm - sysKm_;
            const double distKm = length(relKm);
            if (distKm > 50000.0) continue;
            float x = 0, y = 0;
            if (project(relKm, x, y) && x > 0 && x < W && y > 0 && y < H) {
                // The name of another player, over them, with a small figure in front.
                const std::string distance = formatDistanceKm(distKm);
                const float size = ui.px(15), w = size + ui.px(6) + ui.tagWidth(rp.name, distance), left = std::round(x - w / 2), top = y - ui.px(38);
                ui.icon(ui::Icon::Walker, left + size / 2, top + lh / 2, size, ui.tone(Tone::Accent));
                ui.tag(left + size + ui.px(6), top, rp.name, distance, Tone::Accent);
            }
        }
    }

    drawChat(ui, net_, time_, H, onFoot_ ? ui.lineHeight(Type::Small) + ui.px(30) : 0.0f);   // on foot, above the bar of prompts

    if (net_.directoryOpen()) {
        std::string pcode, currentWorld;
        if (!net_.online() && inSystem_ && nearPlanet_ >= 0 && planetKnown(nearPlanet_) && encodePlanetCode(currentPlanetKey(), frame_.cell, pcode))
            currentWorld = formatDisplayAddress(planetDisplayName(system_.planets[size_t(nearPlanet_)]), pcode);
        drawDirectory(ui, net_, keyName(settings_.key[int(Action::Directory)]), frame_.cell, currentWorld, W);
    }
}

}  // namespace wx
