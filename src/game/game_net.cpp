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
    endTutorial();
    net_.disconnect();
    opt_.serverHost = host;
    opt_.serverPort = port;
    opt_.playerName = settings_.playerName.empty() ? std::string("Pilot") : settings_.playerName;
    net_.connect(opt_.serverHost, opt_.serverPort, opt_.playerName);
}

void Game::disconnectFromServer() { net_.disconnect(); }

Game::~Game() {
    net_.close();          // first: what the server did not answer comes back to the pilot
    if (farLightsCancel_) farLightsCancel_->store(true);   // it stops while the rest is put away
    saveProgress(true);
    loading_.reset();      // waits for the worker threads of a galaxy still being generated
    abandoned_.clear();
    audio_.reset();
    buildRenderer_.reset();
    siteRenderer_.reset();
    if (settlementLoading_.valid()) settlementLoading_.wait();
    if (placesLoading_.valid()) placesLoading_.wait();
    if (farLightsLoading_.valid()) farLightsLoading_.wait();
    towns_.clear();
    townPool_.clear();
    townCrowd_.reset();
    farSettlements_.reset();
    bridgeRenderer_.reset();
    modelGpu_.reset();
    cockpit_.reset();
    ship_.reset();
    sunShadows_.reset();
    occlusion_.reset();
    bloom_.reset();
    temporal_.reset();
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
    // The other members go now, the window and its context last (windowSystem_).
}


NetSituation Game::netSituation() const {
    NetSituation at;
    at.seed = universe_.seed();
    at.zone = {frame_.cell, inSystem_, inSystem_ ? system_.id : StarId{}, inSystem_ ? nearPlanet_ : -1};
    at.playerName = opt_.playerName;
    RemotePlayerState& ps = at.self;
    ps.zone = at.zone;
    // A ship standing on a slope is seen leaning along it.
    const Quat seenRot = onFoot_ ? rot_ : restLean(rot_);
    ps.rot = seenRot;
    ps.velKmS = onFoot_ ? footVelKmS_ : shipVelDir_ * speedKmS_;
    if (inSystem_ && nearPlanet_ >= 0) {
        // Near a planet: in that planet's own frame, which turns with it, so that the others see
        // this player on the same ground whatever their clock reads.
        const Quat toBody = spin(nearPlanet_).conjugate();
        ps.posKm = toBody.rotate(sysKm_ - system_.planets[size_t(nearPlanet_)].posKm);
        ps.rot = (toBody * seenRot).normalized();
        ps.velKmS = toBody.rotate(ps.velKmS);
    } else if (inSystem_) {
        ps.posKm = sysKm_;
    } else {
        ps.posKm = dvec3();
    }
    ps.onFoot = onFoot_;
    ps.shipDesign = uint8_t(shipDesign_);
    ps.thrust = float(thrust_);
    ps.gear = float(shipGear());
    ps.walked = float(std::fmod(walkedM_, 100000.0));
    // The legs of the ship he stands by or sits in, stretched to the slope under it.
    static_assert(kNetShipFeet == kMostFeet, "every foot of a ship is sent");
    for (int i = 0; i < kMostFeet; ++i) ps.legM[i] = float(restLegs_[i]);
    if (onFoot_ && shipIsHere() && nearPlanet_ >= 0 && parked_.planet == nearPlanet_) {
        const Quat toBody = spin(nearPlanet_).conjugate();
        ps.shipHere = true;
        ps.shipKm = toBody.rotate(parked_.posKm - system_.planets[size_t(nearPlanet_)].posKm);
        ps.shipRot = (toBody * restLean(parked_.rot)).normalized();
    }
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
            case net::DeltaKind::ParcelStyleUpdated:
                changed |= game_.builder_.updateParcelStyle(d.styledParcelId, d.parcelStyle);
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

void Game::NetLink::marketSnapshot(const net::MarketSnapshotMsg& snapshot) {
    game_.applyOnlineMarketSnapshot(snapshot);
}

void Game::NetLink::marketUpdate(const net::MarketUpdateMsg& update) {
    game_.applyOnlineMarketUpdate(update);
}

void Game::NetLink::marketTradeAnswered(const PlanetKey& planet, Commodity commodity, int quantity, bool isBuy,
                                        bool accepted, int64_t unitPrice, const std::string& why) {
    game_.onOnlineTradeAnswered(planet, commodity, quantity, isBuy, accepted, unitPrice, why);
}

std::vector<Game::OtherPlayer> Game::otherPlayers() const {
    std::vector<OtherPlayer> out;
    if (!net_.online() || !inSystem_) return out;
    for (const RemotePlayerState& rp : net_.remotePlayers()) {
        if (rp.zone.galaxy != frame_.cell || !rp.zone.inSystem || !(rp.zone.star == system_.id)) continue;
        OtherPlayer o;
        o.state = rp;
        o.posKm = rp.posKm;
        o.rot = rp.rot;
        o.shipKm = rp.onFoot ? rp.shipKm : rp.posKm;
        o.shipRot = rp.onFoot ? rp.shipRot : rp.rot;
        o.hasShip = !rp.onFoot || rp.shipHere;
        if (rp.zone.planet >= 0 && rp.zone.planet < int(system_.planets.size())) {
            // Near a planet a player is placed in that planet's own frame: out of it, as it stands now.
            const Quat turned = spin(rp.zone.planet);
            const dvec3& centre = system_.planets[size_t(rp.zone.planet)].posKm;
            o.posKm = centre + turned.rotate(o.posKm);
            o.rot = (turned * o.rot).normalized();
            o.shipKm = centre + turned.rotate(o.shipKm);
            o.shipRot = (turned * o.shipRot).normalized();
        }
        out.push_back(o);
    }
    return out;
}

namespace {

constexpr double kOnSiteKm = 3.0;        // nearer than this to a gate a player on foot is drawn with its site
constexpr double kPilotSeenKm = 0.45;    // further, a person is too small to see

// A player on foot as a person standing in a view, from where his eyes are from the camera, and how
// far he went since the last frame (km, system frame).
PilotFigure figureOf(const RemotePlayerState& s, const dvec3& eyesKm, const Quat& rot, const dvec3& movedKm, const SiteView& v) {
    const dvec3 m = (eyesKm - v.originKm) * 1000.0, fwd = basisFromQuat(rot).fwd, moved = movedKm * 1000.0;
    PilotFigure f;
    f.movedM = {dot(moved, v.east), dot(moved, v.up), dot(moved, v.north)};
    f.atM = {dot(m, v.east), dot(m, v.up) - kEyeM, dot(m, v.north)};
    f.heading = std::atan2(dot(fwd, v.east), dot(fwd, v.north));
    f.lookPitch = std::asin(clampd(dot(fwd, v.up), -1.0, 1.0));
    f.walked = s.walked;
    f.paceMS = length(s.velKmS) * 1000.0;
    for (const char* c = s.name; *c && c < s.name + sizeof(s.name); ++c) f.seed = uint32_t(hashCombine(uint64_t(f.seed), uint64_t(uint8_t(*c))));
    return f;
}

}  // namespace

void Game::trackPilots() {
    std::unordered_map<PlayerId, PilotTrack> now;
    for (const OtherPlayer& o : otherPlayers()) {
        const int planet = o.state.zone.planet;
        if (!o.state.onFoot || planet < 0 || planet >= int(system_.planets.size())) continue;
        PilotTrack t{planet, o.state.posKm, time_, {}};
        const auto was = pilotTracks_.find(o.state.id);
        // None after a pause, a jump in time or a move to another world.
        if (was != pilotTracks_.end() && was->second.planet == planet && time_ > was->second.time && time_ - was->second.time < 0.25) {
            const dvec3 moved = spin(planet).rotate(t.bodyKm - was->second.bodyKm);
            if (length(moved) < 0.03) t.movedKm = moved;
        }
        now.emplace(o.state.id, t);
    }
    pilotTracks_.swap(now);
}

dvec3 Game::pilotMovedKm(PlayerId id) const {
    const auto it = pilotTracks_.find(id);
    return it != pilotTracks_.end() ? it->second.movedKm : dvec3();
}

std::vector<PilotFigure> Game::pilotsOnSite(const SiteView& site) const {
    std::vector<PilotFigure> out;
    const dvec3 camKm = sysKm_ + cameraOffsetKm_;
    for (const OtherPlayer& o : otherPlayers())
        if (o.state.onFoot && o.state.zone.planet == sitePlanet_ && length(o.posKm - camKm - site.originKm) < kOnSiteKm) {
            out.push_back(figureOf(o.state, o.posKm - camKm, o.rot, pilotMovedKm(o.state.id), site));
            putInWater(out.back(), o.state.id);
        }
    return out;
}

// Those far from any gate, each in a view of his own.
void Game::drawPilotsInTheWild(const dvec3& camKm, const Mat4& viewProj, const std::optional<SiteView>& site) {
    for (const OtherPlayer& o : otherPlayers()) {
        const int planet = o.state.zone.planet;
        if (!o.state.onFoot || planet < 0 || planet >= int(system_.planets.size())) continue;
        if (length(o.posKm - camKm) > kPilotSeenKm) continue;
        if (site && planet == sitePlanet_ && length(o.posKm - camKm - site->originKm) < kOnSiteKm) continue;
        dvec3 feet = spin(planet).conjugate().rotate(o.posKm - system_.planets[size_t(planet)].posKm);
        feet -= normalize(feet) * (kEyeM / 1000.0);
        SiteView v = wildView(planet, feet, camKm, viewProj);
        v.pilots.push_back(figureOf(o.state, o.posKm - camKm, o.rot, pilotMovedKm(o.state.id), v));
        putInWater(v.pilots.back(), o.state.id);
        siteRenderer_->drawPilots(v);
    }
}

void Game::drawMultiplayerOverlay() {
    ui::Canvas& ui = *ui_;
    using ui::Tone;
    using ui::Type;
    const float W = float(fbW_), H = float(fbH_), lh = ui.lineHeight();

    if (gate_.transit() <= 0) {
        for (const OtherPlayer& other : otherPlayers()) {
            const RemotePlayerState& rp = other.state;
            const dvec3 relKm = other.posKm - sysKm_ - cameraOffsetKm_;
            const double distKm = length(relKm);
            if (distKm > 50000.0) continue;
            float x = 0, y = 0;
            if (project(relKm, x, y) && x > 0 && x < W && y > 0 && y < H) {
                // The name of another player, over them, after a small figure or a ship.
                const std::string distance = formatDistanceKm(distKm);
                const float size = ui.px(15), w = size + ui.px(6) + ui.tagWidth(rp.name, distance), left = std::round(x - w / 2), top = y - ui.px(38);
                ui.icon(rp.onFoot ? ui::Icon::Walker : ui::Icon::Ship, left + size / 2, top + lh / 2, size, ui.tone(Tone::Accent));
                ui.tag(left + size + ui.px(6), top, rp.name, distance, Tone::Accent);
            }
        }
    }

    drawChat(ui, net_, time_, H, onFoot_ ? ui.lineHeight(Type::Small) + ui.px(30) : 0.0f);   // on foot, above the bar of prompts

    if (net_.directoryOpen()) drawDirectory(ui, directoryView(), W, H);
    drawNaming();
    drawTutorial();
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
            if (parcel) w.about = (b.worldName.empty() ? "trade outpost" : b.title) + " of " + b.ownerName;
            else if (b.code == "HUB") w.about = "shared trade hub & starting world";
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
