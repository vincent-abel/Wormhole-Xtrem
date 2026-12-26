// Tests for the network session alone, against a fake game: the chat offline and its commands, the
// planet's changes, and a session joining a local server (the welcome, the subscription, the chat
// heard by another player, the directory and a scan published to it).
#include <cstdio>
#include <ctime>
#include <string>
#include <utility>
#include <vector>

#include "galaxy/real_stars.h"
#include "game/net_session.h"
#include "net/client.h"
#include "planet/site.h"
#include "server/server.h"
#include "world/resources.h"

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
    WorldLedger world;                   // as the game keeps it
    int begun = 0;
    std::vector<std::pair<bool, std::string>> coreAnswers;
    std::vector<uint32_t> refusedTakes;
    std::vector<net::MarketSnapshotMsg> marketSnapshots;
    std::vector<net::MarketUpdateMsg> marketUpdates;
    struct TradeAnswer {
        PlanetKey planet;
        Commodity commodity;
        int quantity;
        bool isBuy;
        bool accepted;
        int64_t unitPrice;
        std::string why;
    };
    std::vector<TradeAnswer> tradeAnswers;

    void notify(const std::string& text) override { notices.push_back(text); }
    void learn(const PlanetKey& place) override { learnt.push_back(place); }
    void gateEvent(const net::GateEventMsg&) override { ++gateEvents; }
    void planetSnapshot(const net::PlanetSnapshotMsg& s) override { snapshots.push_back(s); }
    void planetDeltas(const std::vector<net::DeltaBroadcastMsg>& d) override { deltas.insert(deltas.end(), d.begin(), d.end()); }
    void worldBegins() override {
        ++begun;
        world.begin(kOfficialSeed, kEarthPlanetKey);
    }
    void gateChanged(const GateRecord& g) override { world.put(g); }
    void resourceTaken(const TakenRecord& t) override { world.put(t); }
    void coreAnswered(const PlanetKey&, bool accepted, const std::string& why) override { coreAnswers.emplace_back(accepted, why); }
    void takeRefused(const PlanetKey&, uint32_t resource, const std::string&) override { refusedTakes.push_back(resource); }
    void namePlanet(const DiscoveryRecord& d) override { named.push_back(d); }
    void claimParcel(const std::string& title) override { parcels.push_back(title); }
    void marketSnapshot(const net::MarketSnapshotMsg& s) override { marketSnapshots.push_back(s); }
    void marketUpdate(const net::MarketUpdateMsg& u) override { marketUpdates.push_back(u); }
    void marketTradeAnswered(const PlanetKey& p, Commodity c, int qty, bool isBuy, bool accepted, int64_t unitPrice,
                             const std::string& why) override {
        tradeAnswers.push_back({p, c, qty, isBuy, accepted, unitPrice, why});
    }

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
    CHECK(!net.installCore(planet) && !net.takeResource(planet, 1) && game.coreAnswers.empty() && game.refusedTakes.empty());

    // The key of the directory: the worlds, the discoverers, closed.
    net.nextDirectoryTab();
    CHECK(net.directoryOpen() && net.directoryTab() == NetSession::DirectoryTab::Discoverers && net.leaderboard().empty());
    net.nextDirectoryTab();
    CHECK(!net.directoryOpen());
    net.nextDirectoryTab();
    CHECK(net.directoryOpen() && net.directoryTab() == NetSession::DirectoryTab::Worlds);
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
    d.parcel.style = 1;
    CHECK(applyPlanetDelta(d, discovery, parcels, structures) && parcels.size() == 1 && parcels[0].style == 1);
    CHECK(!applyPlanetDelta(d, discovery, parcels, structures) && parcels.size() == 1);   // known already
    d.kind = net::DeltaKind::ParcelStyleUpdated;
    d.styledParcelId = 7;
    d.parcelStyle = 2;
    CHECK(applyPlanetDelta(d, discovery, parcels, structures) && parcels[0].style == 2);
    CHECK(!applyPlanetDelta(d, discovery, parcels, structures));   // unchanged
    d.styledParcelId = 999;
    CHECK(!applyPlanetDelta(d, discovery, parcels, structures));   // unknown parcel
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

    // A name claimed online goes to the server, and comes back as a change of the planet. The planets
    // of Sol keep theirs.
    typeLine(net, "/claim Hubworld");
    net.sendChat(at);
    CHECK(pump([&] { return game.noticed("Not named: "); }));
    at = nearPlanet({{0, 0, 0}, {{1, 407, 0, 0}, 0}, 0});
    CHECK(pump([&] { return game.snapshots.back().planet == *at.planet(); }));
    typeLine(net, "/claim Hubworld");
    net.sendChat(at);
    CHECK(game.noticed("Claiming planet as Hubworld"));
    CHECK(pump([&] {
        for (const net::DeltaBroadcastMsg& d : game.deltas)
            if (d.kind == net::DeltaKind::DiscoveryAdded && d.discovery.customName == "Hubworld") return true;
        return false;
    }));
    CHECK(game.named.empty());
    CHECK(net.nameOf(*at.planet()) && net.nameOf(*at.planet())->customName == "Hubworld" && net.nameOf(*at.planet())->discovererName == "Ada");

    net.disconnect();
    CHECK(!net.nameOf(hub));
    CHECK(!net.active() && game.notices.back() == "Disconnected");
    bob.disconnect();
    server.stop();
}

// A dormant gate near Sol, and a core that lies in its system.
bool findDormant(PlanetKey& gate, PlanetKey& coreWorld, uint32_t& core) {
    const Galaxy galaxy(Universe(kOfficialSeed).home().params);
    for (int x = 1; x < 40; ++x) {
        GateWorld w;
        if (!gateWorldOfCell(galaxy, CellKey{1, kSolCell.x + x, 0, 2}, w)) continue;
        gate = {{0, 0, 0}, w.star, w.planet};
        if (gateLitAtStart(kOfficialSeed, gate, kEarthPlanetKey)) continue;
        for (const ResourceNode& n : systemResources(generateSystem(galaxy, w.star, w.starData), {}, kEarthPlanetKey, false))
            if (n.core()) {
                coreWorld = {gate.galaxy, gate.star, n.planet};
                core = n.id;
                return true;
            }
    }
    return false;
}

// The loop shared: one pilot sets three cores, another sees the gate lit, wherever he is, and a third
// one who joins later as well; what is taken is gone for all, and the table counts it.
void testGateRelit() {
    PlanetKey gate, coreWorld;
    uint32_t core = 0;
    CHECK(findDormant(gate, coreWorld, core));
    server::GameServer server;
    std::string err;
    CHECK(server.start({"127.0.0.1", 0, kOfficialSeed, ":memory:"}, err));

    FakeGame adaGame, boGame, cyGame;
    NetSession ada(adaGame), bo(boGame), cy(cyGame);
    const NetSituation adaAt = nearPlanet(gate), boAt = nearPlanet(server.hubPlanet(), "Bo"), cyAt = nearPlanet(gate, "Cy");
    auto pump = [&](auto&& cond) {
        for (int i = 0; i < 400 && !cond(); ++i) {
            server.step(2);
            ada.update(0.02, adaAt);
            bo.update(0.02, boAt);
            cy.update(0.02, cyAt);
        }
        return cond();
    };
    CHECK(ada.connect("127.0.0.1", server.localPort(), "Ada") && bo.connect("127.0.0.1", server.localPort(), "Bo"));
    CHECK(pump([&] { return ada.online() && bo.online(); }));
    CHECK(adaGame.begun == 1 && boGame.begun == 1 && !boGame.world.lit(gate));

    for (int i = 1; i <= 3; ++i) {
        CHECK(ada.installCore(gate));
        CHECK(pump([&] { return int(adaGame.coreAnswers.size()) == i; }));
        CHECK(adaGame.coreAnswers.back().first && adaGame.world.coresSet(gate) == i);     // the ledger knows before the answer
        CHECK(pump([&] { return boGame.world.coresSet(gate) == i; }));
    }
    CHECK(adaGame.world.lit(gate) && boGame.world.lit(gate) && boGame.world.record(gate) && boGame.world.record(gate)->litBy == "Ada");
    CHECK(bo.installCore(gate));
    CHECK(pump([&] { return !boGame.coreAnswers.empty(); }));
    CHECK(!boGame.coreAnswers.back().first && !boGame.coreAnswers.back().second.empty());

    // The same core for two pilots: the second is refused.
    const uint64_t now = uint64_t(std::time(nullptr));
    CHECK(ada.takeResource(coreWorld, core));
    CHECK(pump([&] { return boGame.world.taken(coreWorld, core, now); }));
    CHECK(bo.takeResource(coreWorld, core) && bo.takeResource(coreWorld, 9999));
    CHECK(pump([&] { return boGame.refusedTakes.size() == 2; }));
    CHECK(boGame.refusedTakes == (std::vector<uint32_t>{core, 9999}) && adaGame.refusedTakes.empty());

    // Bo, far away, names the world first; Ada is told so, and learns the name.
    bo.nameWorld(gate, "New  Terra");
    CHECK(pump([&] { return boGame.noticed("World named New Terra") && adaGame.deltas.size() == 1; }));
    CHECK(bo.nameOf(gate) && bo.nameOf(gate)->customName == "New Terra" && ada.nameOf(gate));
    ada.nameWorld(gate, "Adaland");
    CHECK(pump([&] { return adaGame.noticed("Not named: Bo named it first"); }));
    CHECK(ada.nameOf(gate) && ada.nameOf(gate)->customName == "New Terra");

    // A third pilot joins.
    CHECK(cy.connect("127.0.0.1", server.localPort(), "Cy"));
    CHECK(pump([&] { return cy.online() && cyGame.world.lit(gate) && cyGame.world.taken(coreWorld, core, now); }));
    CHECK(cyGame.world.record(gate) && cyGame.world.record(gate)->litBy == "Ada" && !cyGame.world.taken(coreWorld, core + 1, now));
    cy.setDirectoryOpen(true, NetSession::DirectoryTab::Discoverers);
    CHECK(pump([&] { return cy.leaderboard().size() == 2; }));
    if (cy.leaderboard().size() == 2) {
        CHECK(cy.leaderboard()[0].name == "Ada" && cy.leaderboard()[0].gates == 1 && cy.leaderboard()[0].worlds == 0);
        CHECK(cy.leaderboard()[1].name == "Bo" && cy.leaderboard()[1].gates == 0 && cy.leaderboard()[1].worlds == 1);
    }
    cy.setDirectoryOpen(true);
    auto listed = [&] {
        for (const BeaconRecord& b : cy.directory())
            if (b.planet == gate) return b.worldName == "New Terra" && b.discoveredBy == "Bo";
        return false;
    };
    CHECK(pump(listed));

    // Shared online commodity market via NetSession: Ada buys on hub -> Bo receives live MarketUpdate,
    // and Ada receives the authoritative unitPrice confirmation.
    const PlanetKey hub = server.hubPlanet();
    NetSession mAda(adaGame), mBo(boGame);
    CHECK(mAda.connect("127.0.0.1", server.localPort(), "MarketAda"));
    CHECK(mBo.connect("127.0.0.1", server.localPort(), "MarketBo"));
    auto pumpMarket = [&](auto done) {
        const NetSituation atAda = nearPlanet(hub, "MarketAda"), atBo = nearPlanet(hub, "MarketBo");
        for (int i = 0; i < 400; ++i) {
            server.step(4);
            mAda.update(1.0 / 60.0, atAda);
            mBo.update(1.0 / 60.0, atBo);
            if (done()) return true;
        }
        return false;
    };
    CHECK(pumpMarket([&] {
        return mAda.online() && mBo.online() && !adaGame.marketSnapshots.empty() && !boGame.marketSnapshots.empty();
    }));
    const int hubInitStock = adaGame.marketSnapshots.back().items[size_t(Commodity::Electronics)].stock;
    CHECK(hubInitStock == boGame.marketSnapshots.back().items[size_t(Commodity::Electronics)].stock);
    CHECK(mAda.marketTrade(hub, Commodity::Electronics, 2, true));
    CHECK(pumpMarket([&] { return !adaGame.tradeAnswers.empty() && !boGame.marketUpdates.empty(); }));
    CHECK(adaGame.tradeAnswers.back().accepted && adaGame.tradeAnswers.back().unitPrice > 0);
    CHECK(boGame.marketUpdates.back().stock == hubInitStock - 2);

    // An unanswered marketTrade is refused when the connection drops.
    const size_t tradeAnswersBefore = adaGame.tradeAnswers.size();
    CHECK(mAda.marketTrade(hub, Commodity::Electronics, 1, true));
    mAda.disconnect();
    CHECK(adaGame.tradeAnswers.size() == tradeAnswersBefore + 1 && !adaGame.tradeAnswers.back().accepted);
    mBo.disconnect();

    // A request the connection did not live to see answered is refused.
    const size_t before = adaGame.coreAnswers.size();
    CHECK(ada.installCore(gate) && ada.takeResource(coreWorld, core));
    ada.disconnect();
    CHECK(adaGame.coreAnswers.size() == before + 1 && !adaGame.coreAnswers.back().first && adaGame.refusedTakes.size() == 1);
    // And joining again begins the world again.
    CHECK(ada.connect("127.0.0.1", server.localPort(), "Ada"));
    CHECK(pump([&] { return adaGame.begun == 2 && adaGame.world.lit(gate); }));
    server.stop();
}

}  // namespace

int main() {
    testOfflineChat();
    testGateRelit();
    testPlanetDelta();
    testOnline();
    if (failures == 0) std::printf("net_session: all tests passed\n");
    return failures == 0 ? 0 : 1;
}
