// The game on a server: the connection, the chat, the galactic directory, and what is sent and
// received each frame (where the pilot is, the other players, the planet the ship is near).
//
// The session keeps its own state. What it needs of the game comes in two ways: where the player is,
// given with each call (NetSituation), and what the server reports, told to the game (NetHost). The
// gate's own network events are the game's: the session only sends them and passes on those received.
#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "net/client.h"
#include "net/protocol.h"
#include "world/types.h"

namespace wx {

// Where the player is, as the session needs to know it.
struct NetSituation {
    uint64_t seed = 0;              // of the universe
    ZoneKey zone;                   // the galaxy, and inside a system the star and the planet the ship is near
    std::string playerName;
    RemotePlayerState self;         // what the others see of the player (the session writes the name)

    // The planet the ship is near, when there is one.
    std::optional<PlanetKey> planet() const {
        if (!zone.inSystem || zone.planet < 0) return std::nullopt;
        return PlanetKey{zone.galaxy, zone.star, zone.planet};
    }
};

// What the session tells the game, and asks of it.
class NetHost {
public:
    virtual void notify(const std::string& text) = 0;
    virtual void learn(const PlanetKey& place) = 0;                       // a world the directory lists is known
    virtual void gateEvent(const net::GateEventMsg& event) = 0;           // a call coming in to a gate
    // What the server keeps of the planet the ship is near: all of it on subscribing, then what changes,
    // in order (see applyPlanetDelta).
    virtual void planetSnapshot(const net::PlanetSnapshotMsg& snapshot) = 0;
    virtual void planetDeltas(const std::vector<net::DeltaBroadcastMsg>& deltas) = 0;
    // What travellers have changed in the server's universe (world/gate_state.h). worldBegins(): the
    // server was joined, nothing is known of it yet; all it keeps follows, then each change of anyone,
    // this player included.
    virtual void worldBegins() = 0;
    virtual void gateChanged(const GateRecord& gate) = 0;
    virtual void resourceTaken(const TakenRecord& taken) = 0;
    // The answers to installCore() and takeResource(). What was accepted was told just before by
    // gateChanged() or resourceTaken(); a connection lost before the answer counts as a refusal.
    virtual void coreAnswered(const PlanetKey& gate, bool accepted, const std::string& why) = 0;
    virtual void takeRefused(const PlanetKey& planet, uint32_t resource, const std::string& why) = 0;
    // Offline, the chat's commands act on the game alone: a planet named (/claim), a parcel claimed (/parcel).
    virtual void namePlanet(const DiscoveryRecord& discovery) = 0;
    virtual void claimParcel(const std::string& title) = 0;
    // Shared online commodity market: live snapshot, peer trade deltas, and trade confirmations.
    virtual void marketSnapshot(const net::MarketSnapshotMsg& snapshot) = 0;
    virtual void marketUpdate(const net::MarketUpdateMsg& update) = 0;
    virtual void marketTradeAnswered(const PlanetKey& planet, Commodity commodity, int quantity, bool isBuy,
                                     bool accepted, int64_t unitPrice, const std::string& why) = 0;

protected:
    ~NetHost() = default;
};

// Applies a change the server reports to what is kept of a planet; true when its parcels or
// structures changed (a discovery alone changes nothing built).
bool applyPlanetDelta(const net::DeltaBroadcastMsg& delta, std::optional<DiscoveryRecord>& discovery,
                      std::vector<ParcelRecord>& parcels, std::vector<StructureRecord>& structures);

class NetSession {
public:
    static constexpr size_t kChatKept = 40;            // lines of chat kept
    static constexpr uint32_t kDirectoryEntries = 24;  // beacons asked of the directory
    static constexpr uint32_t kLeaderboardRows = 20;   // discoverers asked of the server

    explicit NetSession(NetHost& host) : host_(host) {}
    ~NetSession() { close(); }
    NetSession(const NetSession&) = delete;
    NetSession& operator=(const NetSession&) = delete;

    // The connection. connect() drops the one there was; disconnect() says so, close() is silent.
    bool connect(const std::string& host, uint16_t port, const std::string& playerName);
    void disconnect();
    void close();
    bool active() const { return client_ != nullptr; }      // a server was asked for, whatever came of it
    bool online() const { return client_ && client_->state() == net::ConnectionState::Connected; }
    net::ConnectionState state() const { return client_ ? client_->state() : net::ConnectionState::Disconnected; }
    std::string status() const;      // for the menu: offline, connecting..., connected, not connected
    // What the server gave on joining (only while online).
    PlayerId localPlayerId() const { return client_->localPlayerId(); }
    PlanetKey hubPlanet() const { return client_->hubPlanet(); }
    uint64_t universeSeed() const { return client_->universeSeed(); }
    double worldClock() const { return client_->worldClock(); }
    std::vector<RemotePlayerState> remotePlayers() const;    // none unless online

    // Each frame: the messages received, the player's place sent (fifteen times a second), and the
    // planet the ship is near subscribed to.
    void update(double dt, const NetSituation& at);
    // The planet is subscribed to again at the next update (a new planet, or a new system).
    void resubscribe();

    // What the game asks of the server, while online. The requests answer through notices.
    void claimParcel(const PlanetKey& planet, const std::string& title, const dvec3& anchorDir, double anchorHeightKm,
                     float radiusM, uint32_t flags, uint8_t style = 0);
    void setParcelStyle(const PlanetKey& planet, ParcelId parcelId, uint8_t style);
    void placeStructure(const PlanetKey& planet, const StructureRecord& structure);
    void removeStructure(const PlanetKey& planet, StructureId id);
    void sendGateEvent(const net::GateEventMsg& event);
    // Lists a world a probe locked in the public directory; that someone was first is no failure.
    void publishScan(const PlanetKey& planet);
    // An energy core set in a gate; answered by NetHost::coreAnswered. False when nothing was sent (not online).
    bool installCore(const PlanetKey& gate);
    // A resource picked up (ResourceNode::id). Someone else may have been quicker: NetHost::takeRefused
    // says so, and no answer is good news. False when nothing was sent (not online).
    bool takeResource(const PlanetKey& planet, uint32_t resource);
    // Shared online commodity market: fetch snapshot, or execute a buy/sell trade (answered by marketTradeAnswered).
    void queryMarket(const PlanetKey& planet);
    bool marketTrade(const PlanetKey& planet, Commodity commodity, int quantity, bool isBuy);

    // The names of the worlds, the first given to each staying. nameOf(): what the server has said of
    // it so far (the worlds flown near, locked by a probe or in the directory); null when it has none.
    void nameWorld(const PlanetKey& planet, const std::string& name);
    const DiscoveryRecord* nameOf(const PlanetKey& planet) const;

    // The chat: a log, and a line being typed. A line starting with /g goes to everyone, /claim names
    // the planet the ship is near, /parcel claims a parcel where the pilot stands.
    bool chatOpen() const { return chatInput_; }
    void openChat();
    void closeChat() { chatInput_ = false; }
    void type(uint32_t codepoint);       // a printable character, while the line has room
    void erase();                        // the last character
    void cancelChat();                   // closes the line, dropping it
    void sendChat(const NetSituation& at);   // sends the line, and closes it
    void addChatLine(const std::string& sender, const std::string& text, bool global);
    const std::vector<ChatMessage>& chatLog() const { return chatLog_; }
    const std::string& chatDraft() const { return chatDraft_; }

    // The galactic directory: the public beacons, and in a second tab the table of the discoverers.
    // Each is asked for again when it is shown.
    enum class DirectoryTab { Worlds, Discoverers };
    bool directoryOpen() const { return directoryOpen_; }
    DirectoryTab directoryTab() const { return directoryTab_; }
    void setDirectoryOpen(bool open, DirectoryTab tab = DirectoryTab::Worlds);
    void nextDirectoryTab();         // closed, the worlds, the discoverers, closed
    const std::vector<BeaconRecord>& directory() const { return directory_; }
    void requestLeaderboard();
    const std::vector<DiscovererRecord>& leaderboard() const { return leaderboard_; }   // the first one first

private:
    void submit(const NetSituation& at);
    void sendState(double dt, const NetSituation& at);
    void receive(const NetSituation& at);
    bool answered(const net::ActionResultMsg& result);      // true when it was to a request kept below
    void dropRequests();                                    // the connection is gone: they are refused

    NetHost& host_;
    std::unique_ptr<net::NetClient> client_;
    std::string serverHost_, playerName_;          // of the last connection
    net::ConnectionState lastState_ = net::ConnectionState::Disconnected;
    double sendAccum_ = 0.0;
    bool subscribed_ = false;
    PlanetKey subscribedPlanet_;
    std::vector<uint32_t> publishRequests_;        // discoveries sent to the directory, waiting for its answer
    std::vector<ChatMessage> chatLog_;
    bool chatInput_ = false;
    std::string chatDraft_;
    // Requests waiting for their answer, by request id.
    struct NameRequest {
        uint32_t id;
        PlanetKey planet;
        std::string name;
    };
    struct TakeRequest {
        uint32_t id;
        PlanetKey planet;
        uint32_t resource;
    };
    struct MarketTradeRequest {
        uint32_t id;
        PlanetKey planet;
        Commodity commodity;
        int quantity;
        bool isBuy;
    };
    std::vector<std::pair<uint32_t, PlanetKey>> coreRequests_;
    std::vector<TakeRequest> takeRequests_;
    std::vector<NameRequest> nameRequests_;
    std::vector<MarketTradeRequest> marketTradeRequests_;
    std::unordered_map<PlanetKey, DiscoveryRecord, PlanetKeyHash> names_;
    bool directoryOpen_ = false;
    DirectoryTab directoryTab_ = DirectoryTab::Worlds;
    std::vector<BeaconRecord> directory_;
    std::vector<DiscovererRecord> leaderboard_;
};

}  // namespace wx
