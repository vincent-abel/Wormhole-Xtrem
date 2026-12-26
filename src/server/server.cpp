#include "server/server.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstring>
#include "galaxy/spin.h"
#include "net/socket_os.h"
#include <unordered_map>

namespace wx::server {

namespace {

template <typename PeerT>
void removePeerFromVec(std::vector<PeerT*>& vec, const PeerT* peer) {
    for (size_t i = 0; i < vec.size(); ++i) {
        if (vec[i] == peer) {
            vec[i] = vec.back();
            vec.pop_back();
            return;
        }
    }
}

}  // namespace

GameServer::~GameServer() { stop(); }

size_t GameServer::zonePeerCount(const ZoneKey& zone) const {
    if (!zone.inSystem) return 0;
    const auto it = zonePeers_.find(systemKeyOf(zone));
    return it == zonePeers_.end() ? 0 : it->second.size();
}

size_t GameServer::planetPeerCount(const PlanetKey& planet) const {
    const auto it = planetPeers_.find(planet);
    return it == planetPeers_.end() ? 0 : it->second.size();
}

void GameServer::setPeerZone(Peer& peer, const ZoneKey& newZone) {
    const bool wasIn = peer.zone.inSystem;
    const bool nowIn = newZone.inSystem;
    const bool sameSys = wasIn && nowIn && peer.zone.sameSystem(newZone);
    if (!sameSys) {
        if (wasIn) {
            const ZoneKey oldKey = systemKeyOf(peer.zone);
            if (auto it = zonePeers_.find(oldKey); it != zonePeers_.end()) {
                removePeerFromVec(it->second, &peer);
                if (it->second.empty()) zonePeers_.erase(it);
            }
        }
        if (nowIn) {
            zonePeers_[systemKeyOf(newZone)].push_back(&peer);
        }
    }
    peer.zone = newZone;
}

void GameServer::setPeerSubscribedPlanet(Peer& peer, const PlanetKey& planet) {
    if (peer.hasSubscribedPlanet && peer.subscribedPlanet == planet) return;
    if (peer.hasSubscribedPlanet) {
        if (auto it = planetPeers_.find(peer.subscribedPlanet); it != planetPeers_.end()) {
            removePeerFromVec(it->second, &peer);
            if (it->second.empty()) planetPeers_.erase(it);
        }
    }
    peer.hasSubscribedPlanet = true;
    peer.subscribedPlanet = planet;
    planetPeers_[planet].push_back(&peer);
}

void GameServer::unindexPeer(Peer& peer) {
    if (peer.zone.inSystem) {
        const ZoneKey key = systemKeyOf(peer.zone);
        if (auto it = zonePeers_.find(key); it != zonePeers_.end()) {
            removePeerFromVec(it->second, &peer);
            if (it->second.empty()) zonePeers_.erase(it);
        }
        peer.zone.inSystem = false;
    }
    if (peer.hasSubscribedPlanet) {
        if (auto it = planetPeers_.find(peer.subscribedPlanet); it != planetPeers_.end()) {
            removePeerFromVec(it->second, &peer);
            if (it->second.empty()) planetPeers_.erase(it);
        }
        peer.hasSubscribedPlanet = false;
    }
}

uint64_t GameServer::nowMs() {
    using namespace std::chrono;
    return uint64_t(duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}

double GameServer::worldClock() {
    using namespace std::chrono;
    return worldClockAtUnixMs(uint64_t(duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count()));
}

uint64_t GameServer::unixNow() {
    using namespace std::chrono;
    return uint64_t(duration_cast<seconds>(system_clock::now().time_since_epoch()).count());
}

bool GameServer::start(const ServerConfig& cfg, std::string& error) {
    stop();
    if (!store_.open(cfg.dbPath, cfg.seed, error)) return false;
    hubPlanet_ = store_.hub();
    purgedAt_ = unixNow();
    store_.purgeTaken(purgedAt_);
    if (!listener_.listen(cfg.bindHost, cfg.port, error)) {
        store_.close();
        return false;
    }
    return true;
}

void GameServer::stop() {
    zonePeers_.clear();
    planetPeers_.clear();
    peers_.clear();
    listener_.close();
    store_.close();
}

void GameServer::step(int pollTimeoutMs) {
    if (listener_.fd() < 0) return;
    if (const uint64_t now = unixNow(); now < purgedAt_ || now - purgedAt_ >= 3600) {
        purgedAt_ = now;
        store_.purgeTaken(now);
    }

    std::vector<pollfd> pfds;
    pfds.reserve(1 + peers_.size());
    pfds.push_back(net::os::pollEntry(listener_.fd(), POLLIN));
    for (const auto& p : peers_) {
        short ev = POLLIN;
        if (p->socket.hasPendingSend()) ev |= POLLOUT;
        pfds.push_back(net::os::pollEntry(p->socket.fd(), ev));
    }

    int rc = 0;
    do {
        rc = net::os::pollSockets(pfds.data(), pfds.size(), pollTimeoutMs);
    } while (rc < 0 && net::os::interrupted(net::os::lastError()));
    if (rc < 0) return;

    if (pfds[0].revents & POLLIN) {
        while (auto sock = listener_.acceptOne()) {
            if (sock->fd() < 0) continue;
            auto p = std::make_unique<Peer>();
            p->socket = std::move(*sock);
            peers_.push_back(std::move(p));
        }
    }

    const size_t existingCount = pfds.size() - 1;
    for (size_t i = 0; i < existingCount; ++i) {
        Peer& peer = *peers_[i];
        const short rev = pfds[i + 1].revents;
        if ((rev & POLLOUT) || peer.socket.hasPendingSend()) {
            if (!peer.socket.flushSend()) peer.dead = true;
        }
        if (!peer.dead && (rev & (POLLIN | POLLHUP | POLLERR))) {
            recvFrames_.clear();
            const bool alive = peer.socket.pumpRecv(recvFrames_);
            for (const net::Frame& f : recvFrames_) {
                if (!peer.dead) handleFrame(peer, f);
            }
            if (!alive) peer.dead = true;
        }
    }

    for (auto& p : peers_) {
        Peer& peer = *p;
        if (!peer.dead && !peer.worldToSend.empty() && !peer.socket.hasPendingSend()) {
            peer.socket.queueFrame(net::MsgType::WorldUpdate, peer.worldToSend.front());
            peer.worldToSend.pop_front();
        }
        if (!peer.dead && peer.socket.hasPendingSend()) {
            if (!peer.socket.flushSend()) peer.dead = true;
        }
    }

    departed_.clear();
    for (auto it = peers_.begin(); it != peers_.end();) {
        Peer& peer = **it;
        if (peer.dead) {
            if (peer.handshaked && peer.zone.inSystem) departed_.emplace_back(peer.playerId, peer.zone);
            unindexPeer(peer);
            it = peers_.erase(it);
        } else {
            ++it;
        }
    }
    for (const auto& [pid, zone] : departed_) {
        broadcastToSystem(zone, net::MsgType::PlayerLeft, net::encodePlayerLeft({pid}), pid);
    }
    for (auto& p : peers_) {
        if (p->socket.hasPendingSend()) p->socket.flushSend();
    }
}

void GameServer::handleFrame(Peer& peer, const net::Frame& frame) {
    const uint8_t* p = frame.payload.data();
    const size_t n = frame.payload.size();

    if (!peer.handshaked) {
        if (frame.type != net::MsgType::Hello) {
            peer.dead = true;
            return;
        }
        net::HelloMsg hello;
        if (!net::decodeHello(p, n, hello) || hello.version != net::kProtoVersion) {
            peer.dead = true;
            return;
        }
        peer.handshaked = true;
        peer.playerId = nextPlayerId_++;
        peer.name = hello.playerName.empty() ? ("Pilot-" + std::to_string(peer.playerId)) : hello.playerName.substr(0, kMaxPlayerNameLen);
        peer.avatarVariant = hello.avatarVariant;

        net::WelcomeMsg welcome;
        welcome.playerId = peer.playerId;
        welcome.seed = store_.seed();
        welcome.hubPlanet = hubPlanet_;
        welcome.serverTimeMs = nowMs();
        welcome.worldClock = worldClock();
        peer.socket.queueFrame(net::MsgType::Welcome, net::encodeWelcome(welcome));
        sendWorld(peer);
        return;
    }

    switch (frame.type) {
        case net::MsgType::PlayerState: {
            RemotePlayerState s;
            if (!net::decodePlayerState(p, n, s)) return;
            const ZoneKey oldZone = peer.zone;
            setPeerZone(peer, s.zone);

            s.id = peer.playerId;
            std::memset(s.name, 0, sizeof(s.name));
            const size_t copyLen = std::min(peer.name.size(), sizeof(s.name) - 1);
            std::memcpy(s.name, peer.name.data(), copyLen);
            s.serverTimeMs = nowMs();

            if (oldZone.inSystem && !oldZone.sameSystem(s.zone)) {
                broadcastToSystem(oldZone, net::MsgType::PlayerLeft, net::encodePlayerLeft({peer.playerId}), peer.playerId);
            }
            if (s.zone.inSystem) {
                net::encodePlayerStateInto(s, payloadBuf_);
                broadcastToSystem(s.zone, net::MsgType::PlayerState, payloadBuf_.data(), payloadBuf_.size(), peer.playerId);
            }
            break;
        }
        case net::MsgType::ChatSend: {
            net::ChatSendMsg req;
            if (!net::decodeChatSend(p, n, req) || req.text.empty()) return;
            ChatMessage msg;
            msg.senderId = peer.playerId;
            msg.senderName = peer.name;
            msg.global = req.global;
            msg.zone = peer.zone.inSystem ? peer.zone : req.zone;
            msg.text = req.text.substr(0, kMaxChatLen);
            msg.timestampMs = nowMs();

            const std::vector<uint8_t> payload = net::encodeChatRecv(msg);
            if (msg.global) {
                net::encodeFrameInto(net::MsgType::ChatRecv, payload.data(), payload.size(), frameBuf_);
                for (auto& other : peers_) {
                    if (!other->dead && other->handshaked) other->socket.queueRawFrame(frameBuf_.data(), frameBuf_.size());
                }
            } else if (msg.zone.inSystem) {
                broadcastToSystem(msg.zone, net::MsgType::ChatRecv, payload, 0);
            }
            break;
        }
        case net::MsgType::GateEvent: {
            // Passed on to everyone in the dialled system, so that its gate shows the call.
            net::GateEventMsg event;
            if (!net::decodeGateEvent(p, n, event) || event.to.planet < 0 || event.to == event.from) return;
            ZoneKey zone;
            zone.galaxy = event.to.galaxy;
            zone.inSystem = true;
            zone.star = event.to.star;
            broadcastToSystem(zone, net::MsgType::GateIncoming, net::encodeGateEvent(event), peer.playerId);
            break;
        }
        case net::MsgType::SubscribePlanet: {
            net::SubscribePlanetMsg req;
            if (!net::decodeSubscribePlanet(p, n, req)) return;
            setPeerSubscribedPlanet(peer, req.planet);
            store_.incrementBeaconVisit(req.planet);
            net::PlanetSnapshotMsg snap;
            std::string err;
            if (store_.loadPlanetSnapshot(req.planet, snap, err)) {
                peer.socket.queueFrame(net::MsgType::PlanetSnapshot, net::encodePlanetSnapshot(snap));
            }
            break;
        }
        case net::MsgType::ClaimPlanet: {
            net::ClaimPlanetMsg req;
            if (!net::decodeClaimPlanet(p, n, req)) return;
            DiscoveryRecord rec;
            std::string msg;
            const ActionError err = store_.claimPlanet(req.planet, req.customName, peer.name, nowMs(), rec, msg);
            peer.socket.queueFrame(net::MsgType::ActionResult, net::encodeActionResult({req.requestId, err, 0, msg}));
            if (err == ActionError::Ok) {
                net::DeltaBroadcastMsg delta;
                delta.planet = req.planet;
                delta.kind = net::DeltaKind::DiscoveryAdded;
                delta.discovery = rec;
                broadcastDelta(req.planet, delta);
                // A world with a name is in the directory, if it gives a signature at all.
                BeaconRecord beacon;
                store_.publishScan(req.planet, hubPlanet_, peer.name, beacon, msg);
            } else if (err == ActionError::AlreadyExists) {
                sendDiscovery(peer, rec);      // the name it has
            }
            break;
        }
        case net::MsgType::ClaimParcel: {
            net::ClaimParcelMsg req;
            if (!net::decodeClaimParcel(p, n, req)) return;
            ParcelRecord rec;
            std::string msg;
            const ActionError err = store_.claimParcel(req.planet, peer.playerId, peer.name, req.title, req.anchorDir,
                                                       req.anchorHeightKm, req.radiusM, req.flags, nowMs(), rec, msg, req.style);
            peer.socket.queueFrame(net::MsgType::ActionResult, net::encodeActionResult({req.requestId, err, rec.id, msg}));
            if (err == ActionError::Ok) {
                net::DeltaBroadcastMsg delta;
                delta.planet = req.planet;
                delta.kind = net::DeltaKind::ParcelAdded;
                delta.parcel = rec;
                broadcastDelta(req.planet, delta);
            }
            break;
        }
        case net::MsgType::SetParcelStyle: {
            net::SetParcelStyleMsg req;
            if (!net::decodeSetParcelStyle(p, n, req)) return;
            std::string msg;
            const ActionError err = store_.setParcelStyle(req.planet, peer.playerId, req.parcelId, req.style, msg);
            peer.socket.queueFrame(net::MsgType::ActionResult, net::encodeActionResult({req.requestId, err, req.parcelId, msg}));
            if (err == ActionError::Ok) {
                net::DeltaBroadcastMsg delta;
                delta.planet = req.planet;
                delta.kind = net::DeltaKind::ParcelStyleUpdated;
                delta.styledParcelId = req.parcelId;
                delta.parcelStyle = req.style;
                broadcastDelta(req.planet, delta);
            }
            break;
        }
        case net::MsgType::PlaceStructure: {
            net::PlaceStructureMsg req;
            if (!net::decodePlaceStructure(p, n, req)) return;
            StructureRecord rec;
            std::string msg;
            const ActionError err = store_.placeStructure(req.planet, peer.playerId, req.structure, rec, msg);
            peer.socket.queueFrame(net::MsgType::ActionResult, net::encodeActionResult({req.requestId, err, rec.id, msg}));
            if (err == ActionError::Ok) {
                net::DeltaBroadcastMsg delta;
                delta.planet = req.planet;
                delta.kind = net::DeltaKind::StructureAdded;
                delta.structure = rec;
                broadcastDelta(req.planet, delta);
            }
            break;
        }
        case net::MsgType::RemoveStructure: {
            net::RemoveStructureMsg req;
            if (!net::decodeRemoveStructure(p, n, req)) return;
            ParcelId parcelId = 0;
            std::string msg;
            const ActionError err = store_.removeStructure(req.planet, peer.playerId, req.structureId, parcelId, msg);
            (void)parcelId;
            peer.socket.queueFrame(net::MsgType::ActionResult, net::encodeActionResult({req.requestId, err, req.structureId, msg}));
            if (err == ActionError::Ok) {
                net::DeltaBroadcastMsg delta;
                delta.planet = req.planet;
                delta.kind = net::DeltaKind::StructureRemoved;
                delta.removedStructureId = req.structureId;
                broadcastDelta(req.planet, delta);
            }
            break;
        }
        case net::MsgType::PublishScan: {
            net::PublishScanMsg req;
            if (!net::decodePublishScan(p, n, req)) return;
            BeaconRecord rec;
            std::string msg;
            const ActionError err = store_.publishScan(req.planet, hubPlanet_, peer.name, rec, msg);
            peer.socket.queueFrame(net::MsgType::ActionResult, net::encodeActionResult({req.requestId, err, 0, msg}));
            // Whoever finds a world that has a name learns it.
            std::optional<DiscoveryRecord> named;
            if (store_.findDiscovery(req.planet, named, msg) && named) sendDiscovery(peer, *named);
            break;
        }
        case net::MsgType::InstallCore: {
            net::InstallCoreMsg req;
            if (!net::decodeInstallCore(p, n, req)) return;
            GateRecord rec;
            std::string msg;
            const ActionError err = store_.installCore(req.gate, peer.name, unixNow(), rec, msg);
            if (err == ActionError::Ok) broadcastWorld({{rec}, {}});
            peer.socket.queueFrame(net::MsgType::ActionResult, net::encodeActionResult({req.requestId, err, 0, msg}));
            break;
        }
        case net::MsgType::TakeResource: {
            net::TakeResourceMsg req;
            if (!net::decodeTakeResource(p, n, req)) return;
            TakenRecord rec;
            std::string msg;
            const ActionError err = store_.takeResource(req.planet, req.resource, peer.name, unixNow(), rec, msg);
            if (err == ActionError::Ok) broadcastWorld({{}, {rec}});
            peer.socket.queueFrame(net::MsgType::ActionResult, net::encodeActionResult({req.requestId, err, 0, msg}));
            break;
        }
        case net::MsgType::LeaderboardRequest: {
            net::LeaderboardRequestMsg req;
            if (!net::decodeLeaderboardRequest(p, n, req)) return;
            peer.socket.queueFrame(net::MsgType::LeaderboardResponse, net::encodeLeaderboardResponse({store_.leaderboard(req.maxEntries)}));
            break;
        }
        case net::MsgType::DirectoryRequest: {
            net::DirectoryRequestMsg req;
            if (!net::decodeDirectoryRequest(p, n, req)) return;
            sendDirectory(peer, req.maxEntries);
            break;
        }
        case net::MsgType::MarketQuery: {
            net::MarketQueryMsg req;
            if (!net::decodeMarketQuery(p, n, req)) return;
            net::MarketSnapshotMsg snap;
            std::string msg;
            if (store_.loadMarketSnapshot(req.planet, unixNow(), snap, msg) == ActionError::Ok) {
                peer.socket.queueFrame(net::MsgType::MarketSnapshot, net::encodeMarketSnapshot(snap));
            }
            break;
        }
        case net::MsgType::MarketTrade: {
            net::MarketTradeMsg req;
            if (!net::decodeMarketTrade(p, n, req)) return;
            net::MarketUpdateMsg upd;
            int64_t unitPrice = 0;
            std::string msg;
            const uint64_t now = unixNow();
            const ActionError err =
                store_.executeMarketTrade(req.planet, req.commodityId, req.quantity, req.isBuy, peer.name, now, upd,
                                          unitPrice, msg);
            if (err == ActionError::Ok) {
                broadcastMarketUpdate(req.planet, upd, &peer);
            } else if (err == ActionError::OutOfBounds) {
                net::MarketSnapshotMsg snap;
                std::string snapMsg;
                if (store_.loadMarketSnapshot(req.planet, now, snap, snapMsg) == ActionError::Ok) {
                    peer.socket.queueFrame(net::MsgType::MarketSnapshot, net::encodeMarketSnapshot(snap));
                }
            }
            peer.socket.queueFrame(net::MsgType::ActionResult,
                                   net::encodeActionResult({req.requestId, err, uint64_t(std::max<int64_t>(0, unitPrice)), msg}));
            break;
        }
        default: break;
    }
}

void GameServer::broadcastToSystem(const ZoneKey& zone, net::MsgType type, const uint8_t* payload, size_t payloadLen, PlayerId excludeId) {
    if (!zone.inSystem) return;
    const auto it = zonePeers_.find(systemKeyOf(zone));
    if (it == zonePeers_.end() || it->second.empty()) return;
    net::encodeFrameInto(type, payload, payloadLen, frameBuf_);
    for (Peer* other : it->second) {
        if (other->dead || !other->handshaked) continue;
        if (excludeId != 0 && other->playerId == excludeId) continue;
        other->socket.queueRawFrame(frameBuf_.data(), frameBuf_.size());
    }
}

void GameServer::broadcastToSystem(const ZoneKey& zone, net::MsgType type, const std::vector<uint8_t>& payload, PlayerId excludeId) {
    broadcastToSystem(zone, type, payload.data(), payload.size(), excludeId);
}

void GameServer::broadcastDelta(const PlanetKey& planet, const net::DeltaBroadcastMsg& delta) {
    const auto it = planetPeers_.find(planet);
    if (it == planetPeers_.end() || it->second.empty()) return;
    const std::vector<uint8_t> payload = net::encodeDeltaBroadcast(delta);
    net::encodeFrameInto(net::MsgType::DeltaBroadcast, payload.data(), payload.size(), frameBuf_);
    for (Peer* other : it->second) {
        if (!other->dead && other->handshaked) {
            other->socket.queueRawFrame(frameBuf_.data(), frameBuf_.size());
        }
    }
}

void GameServer::broadcastMarketUpdate(const PlanetKey& planet, const net::MarketUpdateMsg& update, Peer* ensurePeer) {
    const std::vector<uint8_t> payload = net::encodeMarketUpdate(update);
    net::encodeFrameInto(net::MsgType::MarketUpdate, payload.data(), payload.size(), frameBuf_);
    bool sentToEnsure = false;
    if (const auto it = planetPeers_.find(planet); it != planetPeers_.end()) {
        for (Peer* other : it->second) {
            if (!other->dead && other->handshaked) {
                other->socket.queueRawFrame(frameBuf_.data(), frameBuf_.size());
                if (other == ensurePeer) sentToEnsure = true;
            }
        }
    }
    if (ensurePeer && !sentToEnsure && !ensurePeer->dead && ensurePeer->handshaked) {
        ensurePeer->socket.queueRawFrame(frameBuf_.data(), frameBuf_.size());
    }
}

void GameServer::sendWorld(Peer& peer) {
    const std::vector<GateRecord> gates = store_.ledger().gates();
    const std::vector<TakenRecord> taken = store_.ledger().takenNow(unixNow());
    constexpr size_t kStep = net::kWorldUpdateRecords;
    for (size_t i = 0; i < std::max(gates.size(), taken.size()); i += kStep) {
        net::WorldUpdateMsg m;
        for (size_t k = i; k < std::min(i + kStep, gates.size()); ++k) m.gates.push_back(gates[k]);
        for (size_t k = i; k < std::min(i + kStep, taken.size()); ++k) m.taken.push_back(taken[k]);
        peer.worldToSend.push_back(net::encodeWorldUpdate(m));
    }
}

void GameServer::broadcastWorld(const net::WorldUpdateMsg& update) {
    const std::vector<uint8_t> payload = net::encodeWorldUpdate(update);
    net::encodeFrameInto(net::MsgType::WorldUpdate, payload.data(), payload.size(), frameBuf_);
    for (auto& other : peers_) {
        if (other->dead || !other->handshaked) continue;
        if (other->worldToSend.empty()) other->socket.queueRawFrame(frameBuf_.data(), frameBuf_.size());
        else other->worldToSend.push_back(payload);
    }
}

void GameServer::sendDiscovery(Peer& peer, const DiscoveryRecord& discovery) {
    net::DeltaBroadcastMsg delta;
    delta.planet = discovery.planet;
    delta.kind = net::DeltaKind::DiscoveryAdded;
    delta.discovery = discovery;
    peer.socket.queueFrame(net::MsgType::DeltaBroadcast, net::encodeDeltaBroadcast(delta));
}

void GameServer::sendDirectory(Peer& peer, uint32_t maxEntries) {
    std::unordered_map<PlanetKey, uint32_t, PlanetKeyHash> onlineByPlanet;
    for (const auto& p : peers_) {
        if (!p->dead && p->handshaked && p->zone.inSystem && p->zone.planet >= 0) {
            ++onlineByPlanet[p->zone.planetKey()];
        }
    }

    net::DirectoryResponseMsg resp;
    BeaconRecord hub;
    hub.code = "HUB";
    hub.planet = hubPlanet_;
    hub.title = "Ground Zero Hub";
    hub.ownerName = "Universe";
    if (auto it = onlineByPlanet.find(hubPlanet_); it != onlineByPlanet.end()) hub.onlineCount = it->second;
    resp.entries.push_back(std::move(hub));

    if (maxEntries > 1) {
        std::vector<BeaconRecord> beacons = store_.listBeacons(maxEntries - 1);
        for (BeaconRecord& b : beacons) {
            if (auto it = onlineByPlanet.find(b.planet); it != onlineByPlanet.end()) b.onlineCount = it->second;
            resp.entries.push_back(std::move(b));
        }
        std::sort(resp.entries.begin() + 1, resp.entries.end(), [](const BeaconRecord& a, const BeaconRecord& b) {
            if (a.onlineCount != b.onlineCount) return a.onlineCount > b.onlineCount;
            if (a.visits != b.visits) return a.visits > b.visits;
            return a.code < b.code;
        });
    }

    peer.socket.queueFrame(net::MsgType::DirectoryResponse, net::encodeDirectoryResponse(resp));
}

}  // namespace wx::server
