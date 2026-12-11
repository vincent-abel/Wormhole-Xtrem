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
    net_.close();          // first: what the server did not answer comes back to the pilot
    saveProgress(true);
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

void Game::NetLink::planetSnapshot(const net::PlanetSnapshotMsg& snap) {
    game_.builder_.replace(snap.parcels, snap.structures, game_.buildSituation());
}

void Game::NetLink::planetDeltas(const std::vector<net::DeltaBroadcastMsg>& deltas) {
    bool changed = false;
    for (const net::DeltaBroadcastMsg& d : deltas) {
        switch (d.kind) {
            case net::DeltaKind::DiscoveryAdded: break;      // the session keeps the names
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

// Alone, /claim follows the same rules as the key.
void Game::NetLink::namePlanet(const DiscoveryRecord& discovery) {
    switch (game_.nameState(discovery.planet)) {
        case NameState::Free: game_.namingLink_.giveName(discovery.planet, discovery.customName); break;
        case NameState::Named: game_.notify("This world has a name already"); break;
        case NameState::Unknown: game_.notify("Cannot name a world that is not known: probe it, or fly closer"); break;
        case NameState::Sol: game_.notify("The planets of Sol have their names already"); break;
    }
}

// What travellers have changed in the server's universe: kept in a ledger of its own, apart from the pilot's.
void Game::NetLink::worldBegins() {
    game_.serverLedger_.begin(game_.net_.universeSeed(), game_.net_.hubPlanet());
    game_.serverJoinedAt_ = game_.time_;
}

void Game::NetLink::gateChanged(const GateRecord& gate) {
    game_.serverLedger_.put(gate);
    // Somebody else set a core in the gate the pilot stands at: he sees it.
    if (!game_.coreAsked_ && game_.time_ - game_.serverJoinedAt_ > 3.0) game_.coreInstalled(gate, false);
}

void Game::NetLink::resourceTaken(const TakenRecord& taken) { game_.serverLedger_.put(taken); }

void Game::NetLink::coreAnswered(const PlanetKey& gate, bool accepted, const std::string& why) {
    game_.coreAsked_ = false;
    if (accepted) {
        if (const GateRecord* record = game_.serverLedger_.record(gate)) game_.coreInstalled(*record, true);
        return;
    }
    game_.hold().cores = std::min(game_.hold().cores + 1, play::kCoresHeld);
    game_.keepProgress();
    game_.notify("Core refused: " + why);
}

// Someone was quicker. A core goes back out of the hold; what was mined of a deposit stays mined.
void Game::NetLink::takeRefused(const PlanetKey&, uint32_t resource, const std::string& why) {
    if (resource >= kFirstDepositId) return;
    game_.hold().cores = std::max(0, game_.hold().cores - 1);
    game_.keepProgress();
    game_.notify("Not taken: " + why);
}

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

    if (net_.directoryOpen()) drawDirectory(ui, directoryView(), W, H);
    drawNaming();
}

// The server's directory, or alone the worlds the pilot named and the gates he lit.
DirectoryView Game::directoryView() const {
    DirectoryView v;
    v.online = net_.online();
    v.discoverers = net_.directoryTab() == NetSession::DirectoryTab::Discoverers;
    v.key = keyName(settings_.key[int(Action::Directory)]);
    v.self = opt_.playerName;
    auto relitBy = [&](const PlanetKey& world) {
        const GateRecord* gate = ledger().record(world);
        return gate ? gate->litBy : std::string();
    };
    auto codeOf = [&](const PlanetKey& world) {
        std::string code;
        encodePlanetCode(world, frame_.cell, code);
        return code;
    };
    if (v.online) {
        v.rows = net_.leaderboard();
        for (const BeaconRecord& b : net_.directory()) {
            DirectoryView::World w;
            const bool parcel = b.code.rfind("P-", 0) == 0;
            w.name = formatDisplayAddress(b.worldName.empty() ? b.title : b.worldName, codeOf(b.planet));
            if (parcel) w.about = (b.worldName.empty() ? "parcel" : b.title) + " of " + b.ownerName;
            else if (b.code == "HUB") w.about = "where every pilot starts";
            else if (!b.worldName.empty()) w.about = b.title;
            w.discoveredBy = b.discoveredBy;
            w.relitBy = relitBy(b.planet);
            w.traffic = fmt("%u online   %u visits", unsigned(b.onlineCount), unsigned(b.visits));
            v.worlds.push_back(std::move(w));
        }
        return v;
    }
    const UniverseProgress& mine = progress_.here();
    DiscovererRecord self{opt_.playerName, uint32_t(mine.names.size()), 0};
    std::vector<DiscoveryRecord> names;
    for (const auto& [world, d] : mine.names) names.push_back(d);
    std::sort(names.begin(), names.end(), [](const DiscoveryRecord& a, const DiscoveryRecord& b) {
        return a.discoveredAt != b.discoveredAt ? a.discoveredAt > b.discoveredAt : a.customName < b.customName;
    });
    for (const DiscoveryRecord& d : names) v.worlds.push_back({formatDisplayAddress(d.customName, codeOf(d.planet)), "", d.discovererName, relitBy(d.planet), ""});
    for (const GateRecord& g : mine.world.gates()) {
        if (!g.lit()) continue;
        ++self.gates;
        if (!mine.names.count(g.gate)) v.worlds.push_back({codeOf(g.gate), "", "", g.litBy, ""});
    }
    v.rows = {self};
    return v;
}

}  // namespace wx
