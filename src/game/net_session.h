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
    // Offline, the chat's commands act on the game alone: a planet named (/claim), a parcel claimed (/parcel).
    virtual void namePlanet(const DiscoveryRecord& discovery) = 0;
    virtual void claimParcel(const std::string& title) = 0;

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
    double worldClock() const { return client_->worldClock(); }
    std::vector<RemotePlayerState> remotePlayers() const;    // none unless online

    // Each frame: the messages received, the player's place sent (fifteen times a second), and the
    // planet the ship is near subscribed to.
    void update(double dt, const NetSituation& at);
    // The planet is subscribed to again at the next update (a new planet, or a new system).
    void resubscribe();

    // What the game asks of the server, while online. The requests answer through notices.
    void claimParcel(const PlanetKey& planet, const std::string& title, const dvec3& anchorDir, double anchorHeightKm,
                     float radiusM, uint32_t flags);
    void placeStructure(const PlanetKey& planet, const StructureRecord& structure);
    void removeStructure(const PlanetKey& planet, StructureId id);
    void sendGateEvent(const net::GateEventMsg& event);
    // Lists a world a probe locked in the public directory; that someone was first is no failure.
    void publishScan(const PlanetKey& planet);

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

    // The galactic directory: the public beacons, asked for again each time it opens.
    bool directoryOpen() const { return directoryOpen_; }
    void setDirectoryOpen(bool open);
    const std::vector<BeaconRecord>& directory() const { return directory_; }

private:
    void submit(const NetSituation& at);
    void sendState(double dt, const NetSituation& at);
    void receive(const NetSituation& at);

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
    bool directoryOpen_ = false;
    std::vector<BeaconRecord> directory_;
};

}  // namespace wx
