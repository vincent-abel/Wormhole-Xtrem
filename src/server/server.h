// Single-threaded non-blocking multiplayer server coordinating presence, chat, persistence, and world directory.
#pragma once
#include <cstdint>
#include <deque>
#include <string>
#include <vector>

#include "net/protocol.h"
#include "net/transport.h"
#include "server/world_store.h"
#include "world/types.h"

namespace wx::server {

struct ServerConfig {
    std::string bindHost = "0.0.0.0";
    uint16_t port = 7777;
    uint64_t seed = kOfficialSeed;
    std::string dbPath = "wormhole-server.db";
};

class GameServer {
public:
    GameServer() = default;
    ~GameServer();
    GameServer(const GameServer&) = delete;
    GameServer& operator=(const GameServer&) = delete;

    bool start(const ServerConfig& cfg, std::string& error);
    void stop();
    void step(int pollTimeoutMs);

    uint16_t localPort() const { return listener_.localPort(); }
    const PlanetKey& hubPlanet() const { return hubPlanet_; }
    WorldStore& store() { return store_; }

private:
    struct Peer {
        net::TcpSocket socket;
        bool handshaked = false;
        PlayerId playerId = 0;
        std::string name;
        uint8_t avatarVariant = 0;
        ZoneKey zone;
        bool hasSubscribedPlanet = false;
        PlanetKey subscribedPlanet;
        // What was changed in the universe, still to be told to someone who has just joined: one message
        // at a time, so that a long history does not fill his buffers. What changes meanwhile waits behind.
        std::deque<std::vector<uint8_t>> worldToSend;
        bool dead = false;
    };

    static uint64_t nowMs();
    // The world's clock, which turns the planets: the same for everyone, and it goes on between two
    // runs of the server, because it is read from the time of day.
    static double worldClock();
    static uint64_t unixNow();      // seconds, for what is kept: gates lit, resources taken
    void handleFrame(Peer& peer, const net::Frame& frame);
    void broadcastToSystem(const ZoneKey& zone, net::MsgType type, const std::vector<uint8_t>& payload, PlayerId excludeId = 0);
    void broadcastDelta(const PlanetKey& planet, const net::DeltaBroadcastMsg& delta);
    void sendDirectory(Peer& peer, uint32_t maxEntries);
    void sendWorld(Peer& peer);                                  // all that was changed, to someone who joins
    void broadcastWorld(const net::WorldUpdateMsg& update);      // a change, to everyone
    void sendDiscovery(Peer& peer, const DiscoveryRecord& discovery);

    net::TcpListener listener_;
    WorldStore store_;
    PlanetKey hubPlanet_;
    std::vector<Peer> peers_;
    PlayerId nextPlayerId_ = 1;
    uint64_t purgedAt_ = 0;         // unix seconds, when the resources that came back were last forgotten
};

}  // namespace wx::server
