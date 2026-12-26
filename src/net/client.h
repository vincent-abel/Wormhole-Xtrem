// Non-blocking multiplayer client driving connection, handshake, presence interpolation, and world events.
#pragma once
#include <chrono>
#include <cstdint>
#include <string>
#include <vector>

#include "net/interpolator.h"
#include "net/protocol.h"
#include "net/transport.h"
#include "world/types.h"

namespace wx::net {

enum class ConnectionState : uint8_t { Disconnected, Connecting, Handshaking, Connected, Failed };

class NetClient {
public:
    NetClient() = default;

    bool connect(const std::string& host, uint16_t port, const std::string& playerName, uint8_t avatarVariant, std::string& error);
    void disconnect();
    void poll(double dtSec);

    ConnectionState state() const { return state_; }
    const std::string& lastError() const { return lastError_; }
    PlayerId localPlayerId() const { return localPlayerId_; }
    uint64_t universeSeed() const { return universeSeed_; }
    const PlanetKey& hubPlanet() const { return hubPlanet_; }
    // The world's clock of the server, in game seconds (galaxy/spin.h): what it read in its welcome,
    // plus the time gone by since. The same for every player, so that they see the same hour.
    double worldClock() const;

    std::vector<RemotePlayerState> remotePlayers() const { return interpolator_.sampleAll(localClockSec_); }

    bool sendPlayerState(const RemotePlayerState& state);
    bool sendChat(bool global, const ZoneKey& zone, const std::string& text);
    bool subscribePlanet(const PlanetKey& planet);
    bool sendGateEvent(const GateEventMsg& event);
    uint32_t claimPlanet(const PlanetKey& planet, const std::string& customName);
    uint32_t claimParcel(const PlanetKey& planet, const std::string& title, const dvec3& anchorDir,
                         double anchorHeightKm, float radiusM, uint32_t flags = kParcelPublicVisit, uint8_t style = 0);
    uint32_t setParcelStyle(const PlanetKey& planet, ParcelId parcelId, uint8_t style);
    uint32_t placeStructure(const PlanetKey& planet, const StructureRecord& structure);
    uint32_t removeStructure(const PlanetKey& planet, StructureId structureId);
    bool requestDirectory(uint32_t maxEntries = 32);
    // Lists a world a probe locked at 100 % in the public directory; returns the request id, 0 when offline.
    uint32_t publishScan(const PlanetKey& planet);
    // A core set in a gate, a resource taken: the request id, 0 when offline.
    uint32_t installCore(const PlanetKey& gate);
    uint32_t takeResource(const PlanetKey& planet, uint32_t resource);
    bool requestLeaderboard(uint32_t maxEntries = 32);
    // Shared planet/outpost commodity market: query live snapshot, or execute a buy/sell trade (0 when offline).
    bool queryMarket(const PlanetKey& planet);
    uint32_t marketTrade(const PlanetKey& planet, uint8_t commodityId, int32_t quantity, bool isBuy);

    std::vector<ChatMessage> drainChat();
    std::vector<PlanetSnapshotMsg> drainSnapshots();
    std::vector<DeltaBroadcastMsg> drainDeltas();
    std::vector<ActionResultMsg> drainActionResults();
    std::vector<DirectoryResponseMsg> drainDirectory();
    std::vector<GateEventMsg> drainGateEvents();     // calls coming in to a gate of this system
    std::vector<WorldUpdateMsg> drainWorldUpdates();
    std::vector<LeaderboardResponseMsg> drainLeaderboards();
    std::vector<MarketSnapshotMsg> drainMarketSnapshots();
    std::vector<MarketUpdateMsg> drainMarketUpdates();

private:
    bool sendHello();
    void handleFrame(const Frame& f);

    TcpSocket socket_;
    ConnectionState state_ = ConnectionState::Disconnected;
    std::string lastError_;
    std::string playerName_ = "Pilot";
    uint8_t avatarVariant_ = 0;

    PlayerId localPlayerId_ = 0;
    uint64_t universeSeed_ = kOfficialSeed;
    PlanetKey hubPlanet_;
    uint32_t nextRequestId_ = 1;
    double localClockSec_ = 0.0;
    double welcomeClock_ = 0.0;
    std::chrono::steady_clock::time_point welcomeAt_{};

    PlayerInterpolator interpolator_;
    std::vector<ChatMessage> chat_;
    std::vector<PlanetSnapshotMsg> snapshots_;
    std::vector<DeltaBroadcastMsg> deltas_;
    std::vector<ActionResultMsg> actionResults_;
    std::vector<DirectoryResponseMsg> directory_;
    std::vector<GateEventMsg> gateEvents_;
    std::vector<WorldUpdateMsg> worldUpdates_;
    std::vector<LeaderboardResponseMsg> leaderboards_;
    std::vector<MarketSnapshotMsg> marketSnapshots_;
    std::vector<MarketUpdateMsg> marketUpdates_;
};

}  // namespace wx::net
