// Binary network framing and message serialization for the persistent universe.
// Pure C++20 codec with no OS socket or graphics dependency (lives in wx_core).
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "world/gate_state.h"
#include "world/trade.h"
#include "world/types.h"

namespace wx::net {

constexpr uint16_t kFrameMagic = 0x5758;  // "WX"
// Version 2: the Welcome carries the world's clock, and a player near a planet is placed in that
// planet's own turning frame. Version 3: the gates lit, the resources taken, the names of the worlds
// in the directory and the table of the discoverers.
// Version 4: a player on foot tells where the ship he left stands.
// Version 5: a player tells the design of his ship, so that the others see it as he does.
// Version 6: and how far each of its legs stretches, so that its feet stand on a slope there too.
// Version 7: each parcel carries its architectural outpost style, which its owner can change live.
// Version 8: shared planet/outpost commodity markets, with live trade updates across peers.
constexpr uint16_t kProtoVersion = 8;
// The legs of a ship travel as one byte each: from kLegShortestM up, in steps of kLegStepM.
constexpr double kLegShortestM = -0.25, kLegStepM = 0.005;
constexpr uint32_t kMaxFrameBytes = 1024u * 1024u;
constexpr size_t kFrameHeaderBytes = 8;

enum class MsgType : uint16_t {
    Hello = 1,
    Welcome = 2,
    PlayerState = 10,
    PlayerLeft = 11,
    ChatSend = 20,
    ChatRecv = 21,
    SubscribePlanet = 30,
    PlanetSnapshot = 31,
    ClaimPlanet = 32,
    ClaimParcel = 33,
    PlaceStructure = 34,
    RemoveStructure = 35,
    DeltaBroadcast = 36,
    ActionResult = 37,
    SetParcelStyle = 38,
    DirectoryRequest = 40,
    DirectoryResponse = 41,
    PublishScan = 42,     // client -> server: a world a probe locked at 100 %, for the public directory
    GateEvent = 50,       // client -> server: what the gate it dials is doing
    GateIncoming = 51,    // server -> clients in the dialled system: the same, to show it there
    WorldUpdate = 60,     // server -> clients: gates someone set cores in, and resources taken
    InstallCore = 61,     // client -> server: an energy core set in a dormant gate
    TakeResource = 62,    // client -> server: a core picked up, or a deposit emptied
    LeaderboardRequest = 63,
    LeaderboardResponse = 64,
    MarketQuery = 70,          // client -> server: fetch shared market snapshot for a planet
    MarketSnapshot = 71,       // server -> client: full shared commodity stock & price multipliers
    MarketTrade = 72,          // client -> server: execute a buy/sell trade on a planet's shared market
    MarketUpdate = 73,         // server -> peers on planet: live commodity stock & price multiplier delta
};

enum class FrameStatus : uint8_t { Ok, NeedMoreData, Invalid };

struct HelloMsg {
    uint16_t version = kProtoVersion;
    std::string playerName;
    uint8_t avatarVariant = 0;
};

struct WelcomeMsg {
    PlayerId playerId = 0;
    uint64_t seed = kOfficialSeed;
    PlanetKey hubPlanet;
    uint64_t serverTimeMs = 0;
    double worldClock = 0;     // the world's clock at that moment, in game seconds: it turns the planets (galaxy/spin.h)
};

struct PlayerLeftMsg {
    PlayerId playerId = 0;
};

struct ChatSendMsg {
    bool global = false;
    ZoneKey zone;
    std::string text;
};

// A gate dialling another: each lock that closes, the opening, the closing. The far gate shows the
// same locks and the same surface, so that someone standing there sees the call come in.
enum class GateEventKind : uint8_t { Lock = 0, Open = 1, Close = 2 };
struct GateEventMsg {
    PlanetKey from;       // the world of the gate that dials
    PlanetKey to;         // the world of the gate dialled
    GateEventKind kind = GateEventKind::Lock;
    uint8_t locks = 0;    // locks closed so far, 1 to 7
};

struct SubscribePlanetMsg {
    PlanetKey planet;
};

struct PlanetSnapshotMsg {
    PlanetKey planet;
    bool hasDiscovery = false;
    DiscoveryRecord discovery;
    std::vector<ParcelRecord> parcels;
    std::vector<StructureRecord> structures;
};

struct ClaimPlanetMsg {
    uint32_t requestId = 0;
    PlanetKey planet;
    std::string customName;
};

struct ClaimParcelMsg {
    uint32_t requestId = 0;
    PlanetKey planet;
    std::string title;
    dvec3 anchorDir{0, 0, 1};
    double anchorHeightKm = 0.0;
    float radiusM = kDefaultParcelRadiusM;
    uint32_t flags = kParcelPublicVisit;
    uint8_t style = 0;
};

struct SetParcelStyleMsg {
    uint32_t requestId = 0;
    PlanetKey planet;
    ParcelId parcelId = 0;
    uint8_t style = 0;
};

struct PlaceStructureMsg {
    uint32_t requestId = 0;
    PlanetKey planet;
    StructureRecord structure;
};

struct RemoveStructureMsg {
    uint32_t requestId = 0;
    PlanetKey planet;
    StructureId structureId = 0;
};

enum class DeltaKind : uint8_t {
    DiscoveryAdded = 1,
    ParcelAdded = 2,
    StructureAdded = 3,
    StructureRemoved = 4,
    ParcelStyleUpdated = 5,
};

struct DeltaBroadcastMsg {
    PlanetKey planet;
    DeltaKind kind = DeltaKind::StructureAdded;
    DiscoveryRecord discovery;
    ParcelRecord parcel;
    StructureRecord structure;
    StructureId removedStructureId = 0;
    ParcelId styledParcelId = 0;
    uint8_t parcelStyle = 0;
};

struct ActionResultMsg {
    uint32_t requestId = 0;
    ActionError error = ActionError::Ok;
    uint64_t createdId = 0;
    std::string message;
};

struct DirectoryRequestMsg {
    uint32_t maxEntries = 32;
};

struct DirectoryResponseMsg {
    std::vector<BeaconRecord> entries;
};

// The server checks that the world gives a signature and names the entry itself (what it is and
// its name), so that a client cannot list what does not exist. The first to publish a world keeps it.
struct PublishScanMsg {
    uint32_t requestId = 0;
    PlanetKey planet;
};

// What travellers have changed (world/gate_state.h): after the Welcome all the server keeps, in as many
// messages as it takes, then each change as it happens, to everyone. An entry replaces the one the
// client had of the same gate or resource.
struct WorldUpdateMsg {
    std::vector<GateRecord> gates;
    std::vector<TakenRecord> taken;
};
constexpr size_t kWorldUpdateRecords = 1000;   // of each kind in one message, about 150 KB at most

// Both are answered by an ActionResult, which comes after the WorldUpdate of what they changed.
struct InstallCoreMsg {
    uint32_t requestId = 0;
    PlanetKey gate;
};

struct TakeResourceMsg {
    uint32_t requestId = 0;
    PlanetKey planet;
    uint32_t resource = 0;     // ResourceNode::id
};

struct LeaderboardRequestMsg {
    uint32_t maxEntries = 32;
};

struct LeaderboardResponseMsg {
    std::vector<DiscovererRecord> rows;    // the first one first
};

struct MarketItemWire {
    uint8_t commodityId = 0;   // Commodity enum value (0..kCommodityCount-1)
    int32_t stock = 0;
    int32_t targetStock = 0;
    double priceFactor = 1.0;  // dynamic supply/demand multiplier in [kMinPriceFactor, kMaxPriceFactor]
};

struct MarketQueryMsg {
    PlanetKey planet;
};

struct MarketSnapshotMsg {
    PlanetKey planet;
    uint8_t profile = uint8_t(MarketProfile::PlayerOutpost);
    int32_t outpostModules = 0;
    std::string marketName;
    uint64_t updatedAt = 0;    // unix seconds
    std::vector<MarketItemWire> items;
};

struct MarketTradeMsg {
    uint32_t requestId = 0;
    PlanetKey planet;
    uint8_t commodityId = 0;   // Commodity enum value (0..kCommodityCount-1)
    int32_t quantity = 0;      // positive quantity to buy or sell
    bool isBuy = true;         // true = buy from market, false = sell to market
};

struct MarketUpdateMsg {
    PlanetKey planet;
    uint8_t commodityId = 0;
    int32_t stock = 0;
    int32_t targetStock = 0;
    double priceFactor = 1.0;
    uint64_t updatedAt = 0;    // unix seconds
    std::string traderName;
};

// Frame codec: 8-byte header [magic:u16][type:u16][len:u32] + payload.
std::vector<uint8_t> encodeFrame(MsgType type, const std::vector<uint8_t>& payload);
void encodeFrameInto(MsgType type, const uint8_t* payload, size_t payloadLen, std::vector<uint8_t>& out);
FrameStatus tryDecodeFrame(const uint8_t* data, size_t len, MsgType& outType, std::vector<uint8_t>& outPayload, size_t& consumed);

// Message encoders and decoders (return false if malformed or out-of-bounds).
std::vector<uint8_t> encodeHello(const HelloMsg& m);
bool decodeHello(const uint8_t* data, size_t len, HelloMsg& out);

std::vector<uint8_t> encodeWelcome(const WelcomeMsg& m);
bool decodeWelcome(const uint8_t* data, size_t len, WelcomeMsg& out);

std::vector<uint8_t> encodePlayerState(const RemotePlayerState& m);
void encodePlayerStateInto(const RemotePlayerState& m, std::vector<uint8_t>& out);
bool decodePlayerState(const uint8_t* data, size_t len, RemotePlayerState& out);

std::vector<uint8_t> encodePlayerLeft(const PlayerLeftMsg& m);
bool decodePlayerLeft(const uint8_t* data, size_t len, PlayerLeftMsg& out);

std::vector<uint8_t> encodeChatSend(const ChatSendMsg& m);
bool decodeChatSend(const uint8_t* data, size_t len, ChatSendMsg& out);

std::vector<uint8_t> encodeChatRecv(const ChatMessage& m);
bool decodeChatRecv(const uint8_t* data, size_t len, ChatMessage& out);

std::vector<uint8_t> encodeGateEvent(const GateEventMsg& m);
bool decodeGateEvent(const uint8_t* data, size_t len, GateEventMsg& out);

std::vector<uint8_t> encodeSubscribePlanet(const SubscribePlanetMsg& m);
bool decodeSubscribePlanet(const uint8_t* data, size_t len, SubscribePlanetMsg& out);

std::vector<uint8_t> encodePlanetSnapshot(const PlanetSnapshotMsg& m);
bool decodePlanetSnapshot(const uint8_t* data, size_t len, PlanetSnapshotMsg& out);

std::vector<uint8_t> encodeClaimPlanet(const ClaimPlanetMsg& m);
bool decodeClaimPlanet(const uint8_t* data, size_t len, ClaimPlanetMsg& out);

std::vector<uint8_t> encodeClaimParcel(const ClaimParcelMsg& m);
bool decodeClaimParcel(const uint8_t* data, size_t len, ClaimParcelMsg& out);

std::vector<uint8_t> encodeSetParcelStyle(const SetParcelStyleMsg& m);
bool decodeSetParcelStyle(const uint8_t* data, size_t len, SetParcelStyleMsg& out);

std::vector<uint8_t> encodePlaceStructure(const PlaceStructureMsg& m);
bool decodePlaceStructure(const uint8_t* data, size_t len, PlaceStructureMsg& out);

std::vector<uint8_t> encodeRemoveStructure(const RemoveStructureMsg& m);
bool decodeRemoveStructure(const uint8_t* data, size_t len, RemoveStructureMsg& out);

std::vector<uint8_t> encodeDeltaBroadcast(const DeltaBroadcastMsg& m);
bool decodeDeltaBroadcast(const uint8_t* data, size_t len, DeltaBroadcastMsg& out);

std::vector<uint8_t> encodeActionResult(const ActionResultMsg& m);
bool decodeActionResult(const uint8_t* data, size_t len, ActionResultMsg& out);

std::vector<uint8_t> encodeDirectoryRequest(const DirectoryRequestMsg& m);
bool decodeDirectoryRequest(const uint8_t* data, size_t len, DirectoryRequestMsg& out);

std::vector<uint8_t> encodeDirectoryResponse(const DirectoryResponseMsg& m);
bool decodeDirectoryResponse(const uint8_t* data, size_t len, DirectoryResponseMsg& out);

std::vector<uint8_t> encodePublishScan(const PublishScanMsg& m);
bool decodePublishScan(const uint8_t* data, size_t len, PublishScanMsg& out);

std::vector<uint8_t> encodeWorldUpdate(const WorldUpdateMsg& m);
bool decodeWorldUpdate(const uint8_t* data, size_t len, WorldUpdateMsg& out);

std::vector<uint8_t> encodeInstallCore(const InstallCoreMsg& m);
bool decodeInstallCore(const uint8_t* data, size_t len, InstallCoreMsg& out);

std::vector<uint8_t> encodeTakeResource(const TakeResourceMsg& m);
bool decodeTakeResource(const uint8_t* data, size_t len, TakeResourceMsg& out);

std::vector<uint8_t> encodeLeaderboardRequest(const LeaderboardRequestMsg& m);
bool decodeLeaderboardRequest(const uint8_t* data, size_t len, LeaderboardRequestMsg& out);

std::vector<uint8_t> encodeLeaderboardResponse(const LeaderboardResponseMsg& m);
bool decodeLeaderboardResponse(const uint8_t* data, size_t len, LeaderboardResponseMsg& out);

std::vector<uint8_t> encodeMarketQuery(const MarketQueryMsg& m);
bool decodeMarketQuery(const uint8_t* data, size_t len, MarketQueryMsg& out);

std::vector<uint8_t> encodeMarketSnapshot(const MarketSnapshotMsg& m);
bool decodeMarketSnapshot(const uint8_t* data, size_t len, MarketSnapshotMsg& out);

std::vector<uint8_t> encodeMarketTrade(const MarketTradeMsg& m);
bool decodeMarketTrade(const uint8_t* data, size_t len, MarketTradeMsg& out);

std::vector<uint8_t> encodeMarketUpdate(const MarketUpdateMsg& m);
bool decodeMarketUpdate(const uint8_t* data, size_t len, MarketUpdateMsg& out);

}  // namespace wx::net
