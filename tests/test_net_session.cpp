// Tests for the network session alone, against a fake game: the chat offline and its commands, the
// planet's changes, and a session joining a local server (the welcome, the subscription, the chat
// heard by another player, the directory and a scan published to it).
#include <cstdio>
#include <string>
#include <vector>

#include "game/net_session.h"
#include "net/client.h"
#include "server/server.h"

using namespace wx;

static int failures = 0;
#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);          \
            ++failures;                                                          \
        }                                                                        \
    } while (0)

namespace {

struct FakeGame final : NetHost {
    std::vector<std::string> notices;
    std::vector<PlanetKey> learnt;
    std::vector<net::PlanetSnapshotMsg> snapshots;
    std::vector<net::DeltaBroadcastMsg> deltas;
    std::vector<DiscoveryRecord> named;
    std::vector<std::string> parcels;
    int gateEvents = 0;

    void notify(const std::string& text) override { notices.push_back(text); }
    void learn(const PlanetKey& place) override { learnt.push_back(place); }
    void gateEvent(const net::GateEventMsg&) override { ++gateEvents; }
    void planetSnapshot(const net::PlanetSnapshotMsg& s) override { snapshots.push_back(s); }
    void planetDeltas(const std::vector<net::DeltaBroadcastMsg>& d) override { deltas.insert(deltas.end(), d.begin(), d.end()); }
    void namePlanet(const DiscoveryRecord& d) override { named.push_back(d); }
    void claimParcel(const std::string& title) override { parcels.push_back(title); }

    bool noticed(const std::string& start) const {
        for (const std::string& n : notices)
            if (n.rfind(start, 0) == 0) return true;
        return false;
    }
};

NetSituation nearPlanet(const PlanetKey& p, const std::string& name = "Ada") {
    NetSituation at;
    at.seed = kOfficialSeed;
    at.zone = {p.galaxy, true, p.star, p.planet};
    at.playerName = name;
    at.self.zone = at.zone;
    return at;
}

void typeLine(NetSession& net, const std::string& line) {
    net.openChat();
    for (char c : line) net.type(uint32_t(uint8_t(c)));
}

void testOfflineChat() {
    FakeGame game;
    NetSession net(game);
    const PlanetKey planet{{0, 0, 0}, {{1, 398, 0, 0}, 0}, 2};
    const NetSituation at = nearPlanet(planet);
    CHECK(!net.active() && !net.online() && net.status() == "offline");

    typeLine(net, "hello");
    net.type(7);                         // not printable
    CHECK(net.chatOpen() && net.chatDraft() == "hello");
    net.erase();
    net.sendChat(at);
    CHECK(!net.chatOpen() && net.chatDraft().empty());
    CHECK(net.chatLog().size() == 1 && net.chatLog()[0].text == "hell" && net.chatLog()[0].senderName == "Ada" && !net.chatLog()[0].global);

    typeLine(net, "/g everyone");
    net.sendChat(at);
    CHECK(net.chatLog().size() == 2 && net.chatLog()[1].text == "everyone" && net.chatLog()[1].global);

    typeLine(net, "dropped");
    net.cancelChat();
    CHECK(net.chatLog().size() == 2);

    // Commands: a planet named, a parcel claimed, both on the game alone.
    typeLine(net, "/claim New Eden");
    net.sendChat(at);
    CHECK(game.named.size() == 1 && game.named[0].planet == planet && game.named[0].customName == "New Eden" && game.named[0].discovererName == "Ada");
    typeLine(net, "/claim New Eden");
    net.sendChat(NetSituation{});        // between the stars
    CHECK(game.named.size() == 1 && game.noticed("Fly near a planet"));
    typeLine(net, "/parcel Port Alpha");
    net.sendChat(at);
    typeLine(net, "/parcel");
    net.sendChat(at);
    CHECK(game.parcels == (std::vector<std::string>{"Port Alpha", ""}));
    CHECK(net.chatLog().size() == 2);

    // The log keeps its last lines.
    for (int i = 0; i < 50; ++i) net.addChatLine("Bob", std::to_string(i), false);
    CHECK(net.chatLog().size() == NetSession::kChatKept && net.chatLog().back().text == "49");

    // The draft has a length.
    net.openChat();
    for (size_t i = 0; i < kMaxChatLen + 10; ++i) net.type('a');
    CHECK(net.chatDraft().size() == kMaxChatLen);
    net.closeChat();
    CHECK(!net.chatOpen());

    // Offline, nothing is sent and nothing breaks.
    net.update(0.1, at);
    net.publishScan(planet);
    net.setDirectoryOpen(true);
    CHECK(net.directoryOpen() && net.directory().empty() && net.remotePlayers().empty());
}

void testPlanetDelta() {
    std::optional<DiscoveryRecord> discovery;
    std::vector<ParcelRecord> parcels;
    std::vector<StructureRecord> structures;
    net::DeltaBroadcastMsg d;
    d.kind = net::DeltaKind::DiscoveryAdded;
    d.discovery.customName = "Eden";
    CHECK(!applyPlanetDelta(d, discovery, parcels, structures) && discovery && discovery->customName == "Eden");
    d.kind = net::DeltaKind::ParcelAdded;
    d.parcel.id = 7;
    CHECK(applyPlanetDelta(d, discovery, parcels, structures) && parcels.size() == 1);
    CHECK(!applyPlanetDelta(d, discovery, parcels, structures) && parcels.size() == 1);   // known already
    d.kind = net::DeltaKind::StructureAdded;
    d.structure.id = 9;
    CHECK(applyPlanetDelta(d, discovery, parcels, structures) && structures.size() == 1);
    d.kind = net::DeltaKind::StructureRemoved;
    d.removedStructureId = 8;
    CHECK(!applyPlanetDelta(d, discovery, parcels, structures) && structures.size() == 1);
    d.removedStructureId = 9;
    CHECK(applyPlanetDelta(d, discovery, parcels, structures) && structures.empty());
}

void testOnline() {
    server::GameServer server;
    std::string err;
    CHECK(server.start({"127.0.0.1", 0, kOfficialSeed, ":memory:"}, err));
    const uint16_t port = server.localPort();
    const PlanetKey hub = server.hubPlanet();

    FakeGame game;
    NetSession net(game);
    NetSituation at = nearPlanet(hub);
    net::NetClient bob;
    CHECK(net.connect("127.0.0.1", port, "Ada"));
    CHECK(bob.connect("127.0.0.1", port, "Bob", 0, err));
    CHECK(net.active() && net.status() == "connecting...");

    std::vector<ChatMessage> bobHeard;
    auto pump = [&](auto&& cond) {
        for (int i = 0; i < 400 && !cond(); ++i) {
            server.step(2);
            net.update(0.02, at);
            bob.poll(0.02);
            for (ChatMessage& m : bob.drainChat()) bobHeard.push_back(m);
        }
        return cond();
    };
    CHECK(pump([&] { return net.online() && bob.state() == net::ConnectionState::Connected; }));
    CHECK(net.status() == "connected" && net.localPlayerId() != 0 && net.hubPlanet() == hub);
    CHECK(game.noticed("Connected to 127.0.0.1 as Ada"));

    // On subscribing, what the server keeps of the planet the ship is near.
    CHECK(pump([&] { return !game.snapshots.empty(); }));
    CHECK(game.snapshots[0].planet == hub);

    // The other player is seen once they have said where they are, and hears a chat line of the
    // same system, which comes back to its sender as well.
    RemotePlayerState bobState;
    bobState.zone = at.zone;
    CHECK(pump([&] {
        bob.sendPlayerState(bobState);
        return !net.remotePlayers().empty();
    }));
    typeLine(net, "hello Bob");
    net.sendChat(at);
    CHECK(pump([&] { return !bobHeard.empty() && !net.chatLog().empty(); }));
    CHECK(!bobHeard.empty() && bobHeard[0].text == "hello Bob" && bobHeard[0].senderName == "Ada");
    CHECK(!net.chatLog().empty() && net.chatLog()[0].text == "hello Bob");

    // A world published to the directory (whoever was first, no failure is reported) is listed when
    // the directory opens again, and what it lists becomes known to the game.
    net.publishScan(hub);
    pump([&] { return false; });
    CHECK(!game.noticed("Action failed"));
    net.setDirectoryOpen(true);
    CHECK(net.directoryOpen());
    CHECK(pump([&] { return !net.directory().empty(); }));
    CHECK(!game.learnt.empty() && game.learnt.size() >= net.directory().size());

    // A name claimed online goes to the server, and comes back as a change of the planet.
    typeLine(net, "/claim Hubworld");
    net.sendChat(at);
    CHECK(game.noticed("Claiming planet as Hubworld"));
    CHECK(pump([&] {
        for (const net::DeltaBroadcastMsg& d : game.deltas)
            if (d.kind == net::DeltaKind::DiscoveryAdded && d.discovery.customName == "Hubworld") return true;
        return false;
    }));
    CHECK(game.named.empty());

    net.disconnect();
    CHECK(!net.active() && game.notices.back() == "Disconnected");
    bob.disconnect();
    server.stop();
}

}  // namespace

int main() {
    testOfflineChat();
    testPlanetDelta();
    testOnline();
    if (failures == 0) std::printf("net_session: all tests passed\n");
    return failures == 0 ? 0 : 1;
}
