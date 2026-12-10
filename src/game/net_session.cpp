#include "game/net_session.h"

#include <algorithm>
#include <cstdio>

namespace wx {

bool NetSession::connect(const std::string& host, uint16_t port, const std::string& playerName) {
    disconnect();
    serverHost_ = host;
    playerName_ = playerName;
    client_ = std::make_unique<net::NetClient>();
    std::string err;
    if (client_->connect(host, port, playerName, 0, err)) return true;
    host_.notify("Offline: " + err);
    return false;
}

void NetSession::disconnect() {
    if (!client_) return;
    close();
    host_.notify("Disconnected");
}

void NetSession::close() {
    if (!client_) return;
    client_->disconnect();
    client_.reset();
}

std::string NetSession::status() const {
    if (!client_) return "offline";
    switch (client_->state()) {
        case net::ConnectionState::Connected: return "connected";
        case net::ConnectionState::Connecting: return "connecting...";
        default: return "not connected";
    }
}

std::vector<RemotePlayerState> NetSession::remotePlayers() const {
    if (!online()) return {};
    return client_->remotePlayers();
}

void NetSession::resubscribe() {
    subscribed_ = false;
    subscribedPlanet_ = {};
}

// ---- Each frame ----------------------------------------------------------------------------------

void NetSession::update(double dt, const NetSituation& at) {
    if (!client_) return;
    client_->poll(dt);
    const net::ConnectionState st = client_->state();
    if (st != lastState_) {
        if (st == net::ConnectionState::Connected) {
            host_.notify("Connected to " + serverHost_ + " as " + playerName_);
            client_->requestDirectory(kDirectoryEntries);
            subscribed_ = false;
        } else if (st == net::ConnectionState::Failed) {
            host_.notify("Server disconnected: " + client_->lastError());
        }
        lastState_ = st;
    }
    if (st != net::ConnectionState::Connected) return;

    if (const std::optional<PlanetKey> cur = at.planet()) {
        if (!subscribed_ || subscribedPlanet_ != *cur) {
            client_->subscribePlanet(*cur);
            subscribed_ = true;
            subscribedPlanet_ = *cur;
        }
    }
    sendState(dt, at);
    receive(at);
}

// Where the player is, fifteen times a second.
void NetSession::sendState(double dt, const NetSituation& at) {
    sendAccum_ += dt;
    if (sendAccum_ < 1.0 / 15.0) return;
    sendAccum_ = 0.0;
    RemotePlayerState ps = at.self;
    std::snprintf(ps.name, sizeof(ps.name), "%s", at.playerName.c_str());
    client_->sendPlayerState(ps);
}

// GCC 15 reports the copy of a discovery's strings as maybe uninitialized once inlined here (a false
// positive of its inliner); the value is fully built before it is copied.
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized"
#endif
void NetSession::receive(const NetSituation& at) {
    for (const net::GateEventMsg& e : client_->drainGateEvents()) host_.gateEvent(e);
    for (ChatMessage& m : client_->drainChat()) addChatLine(m.senderName, m.text, m.global);
    // What is kept of the planet the ship is near, and nothing of the others (left behind since).
    const std::optional<PlanetKey> planet = at.planet();
    for (const net::PlanetSnapshotMsg& snap : client_->drainSnapshots())
        if (planet && snap.planet == *planet) host_.planetSnapshot(snap);
    std::vector<net::DeltaBroadcastMsg> deltas = client_->drainDeltas();
    std::erase_if(deltas, [&](const net::DeltaBroadcastMsg& d) { return !planet || d.planet != *planet; });
    if (!deltas.empty()) host_.planetDeltas(deltas);
    for (const net::ActionResultMsg& r : client_->drainActionResults()) {
        // A discovery someone else published first is no failure: it is in the directory already.
        if (const auto it = std::find(publishRequests_.begin(), publishRequests_.end(), r.requestId); it != publishRequests_.end()) {
            publishRequests_.erase(it);
            if (r.error == ActionError::Ok) host_.notify(r.message);
            continue;
        }
        if (r.error != ActionError::Ok) host_.notify("Action failed: " + r.message);
        else if (!r.message.empty()) host_.notify(r.message);
    }
    auto dirs = client_->drainDirectory();
    if (!dirs.empty()) {
        directory_ = std::move(dirs.back().entries);
        // What the directory lists was shared: its worlds are known.
        for (const BeaconRecord& b : directory_)
            if (b.planet.planet >= 0 && at.seed == client_->universeSeed()) host_.learn(b.planet);
    }
}

bool applyPlanetDelta(const net::DeltaBroadcastMsg& d, std::optional<DiscoveryRecord>& discovery,
                      std::vector<ParcelRecord>& parcels, std::vector<StructureRecord>& structures) {
    switch (d.kind) {
        case net::DeltaKind::DiscoveryAdded:
            discovery = d.discovery;
            return false;
        case net::DeltaKind::ParcelAdded:
            if (std::any_of(parcels.begin(), parcels.end(), [&](const ParcelRecord& p) { return p.id == d.parcel.id; })) return false;
            parcels.push_back(d.parcel);
            return true;
        case net::DeltaKind::StructureAdded:
            if (std::any_of(structures.begin(), structures.end(), [&](const StructureRecord& s) { return s.id == d.structure.id; })) return false;
            structures.push_back(d.structure);
            return true;
        case net::DeltaKind::StructureRemoved:
            return std::erase_if(structures, [&](const StructureRecord& s) { return s.id == d.removedStructureId; }) != 0;
    }
    return false;
}
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic pop
#endif

// ---- Requests ------------------------------------------------------------------------------------

void NetSession::claimParcel(const PlanetKey& planet, const std::string& title, const dvec3& anchorDir, double anchorHeightKm,
                             float radiusM, uint32_t flags) {
    if (online()) client_->claimParcel(planet, title, anchorDir, anchorHeightKm, radiusM, flags);
}

void NetSession::placeStructure(const PlanetKey& planet, const StructureRecord& structure) {
    if (online()) client_->placeStructure(planet, structure);
}

void NetSession::removeStructure(const PlanetKey& planet, StructureId id) {
    if (online()) client_->removeStructure(planet, id);
}

void NetSession::sendGateEvent(const net::GateEventMsg& event) {
    if (online()) client_->sendGateEvent(event);
}

void NetSession::publishScan(const PlanetKey& planet) {
    if (!online()) return;
    if (const uint32_t id = client_->publishScan(planet)) publishRequests_.push_back(id);
}

// ---- The chat ------------------------------------------------------------------------------------

void NetSession::openChat() {
    chatInput_ = true;
    chatDraft_.clear();
}

void NetSession::type(uint32_t codepoint) {
    if (codepoint >= 32 && codepoint <= 126 && chatDraft_.size() < kMaxChatLen) chatDraft_ += char(codepoint);
}

void NetSession::erase() {
    if (!chatDraft_.empty()) chatDraft_.pop_back();
}

void NetSession::cancelChat() {
    chatInput_ = false;
    chatDraft_.clear();
}

void NetSession::sendChat(const NetSituation& at) {
    submit(at);
    cancelChat();
}

void NetSession::submit(const NetSituation& at) {
    if (chatDraft_.empty()) return;
    const bool on = online();
    if (chatDraft_.rfind("/g ", 0) == 0) {
        const std::string msg = chatDraft_.substr(3);
        if (!msg.empty()) {
            if (on) client_->sendChat(true, at.zone, msg);
            else addChatLine(at.playerName, msg, true);
        }
        return;
    }
    if (chatDraft_.rfind("/claim ", 0) == 0) {
        const std::string name = chatDraft_.substr(7, kMaxTitleLen);
        const std::optional<PlanetKey> planet = at.planet();
        if (!planet) {
            host_.notify("Fly near a planet to claim it");
            return;
        }
        if (name.empty()) {
            host_.notify("Usage: /claim <planet name>");
            return;
        }
        if (on) {
            client_->claimPlanet(*planet, name);
            host_.notify("Claiming planet as " + name);
        } else {
            host_.namePlanet(DiscoveryRecord{*planet, name, at.playerName, 0});
            host_.notify("Named planet: " + name);
        }
        return;
    }
    if (chatDraft_.rfind("/parcel", 0) == 0) {
        std::string title;
        if (chatDraft_.size() > 8 && chatDraft_[7] == ' ') title = chatDraft_.substr(8);
        host_.claimParcel(title);
        return;
    }
    if (on) client_->sendChat(false, at.zone, chatDraft_);
    else addChatLine(at.playerName, chatDraft_, false);
}

void NetSession::addChatLine(const std::string& sender, const std::string& text, bool global) {
    ChatMessage m;
    m.senderName = sender;
    m.text = text;
    m.global = global;
    chatLog_.push_back(std::move(m));
    if (chatLog_.size() > kChatKept) chatLog_.erase(chatLog_.begin(), chatLog_.begin() + ptrdiff_t(chatLog_.size() - kChatKept));
}

// ---- The directory -------------------------------------------------------------------------------

void NetSession::setDirectoryOpen(bool open) {
    directoryOpen_ = open;
    if (open && online()) client_->requestDirectory(kDirectoryEntries);
}

}  // namespace wx
