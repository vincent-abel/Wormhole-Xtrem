// The gate modules on their own: the ring's dialling, opening, closing, incoming calls and tunnel,
// against a fake game, and the tunnel's view of the way's stars.
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

#include "galaxy/galaxy.h"
#include "galaxy/real_stars.h"
#include "game/gate_ring.h"
#include "game/gate_tunnel.h"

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

struct FakeGame final : GateHost {
    std::vector<Sound> sounds;
    std::vector<net::GateEventKind> sent;
    std::vector<std::string> messages;
    int opens = 0, arrivals = 0;
    bool lit = true;           // the gate at the other end
    GateRing* ring = nullptr;
    void sound(Sound s) override { sounds.push_back(s); }
    bool answers(const GateWorld&) const override { return lit; }
    void sendEvent(const PlanetKey&, net::GateEventKind kind, int) override { sent.push_back(kind); }
    void message(const std::string& text) override { messages.push_back(text); }
    void opened(const GateWorld&) override { ++opens; }
    void arrive(const GateWorld&) override {
        ++arrivals;
        ring->reset();      // as the game does: the system changes under the traveller
        ring->arrived();
    }
    int count(Sound s) const {
        int n = 0;
        for (Sound x : sounds) n += x == s;
        return n;
    }
};

// A gate world near Sol and its address, and the system the ring stands in.
bool neighbour(const Galaxy& galaxy, GateAddress& address, GateWorld& world) {
    for (int dx = -3; dx <= 3; ++dx)
        for (int dz = -3; dz <= 3; ++dz) {
            if (dx == 0 && dz == 0) continue;
            const CellKey cell{1, kSolStarId.cell.x + dx, kSolStarId.cell.y, kSolStarId.cell.z + dz};
            if (gateWorldOfCell(galaxy, cell, world) && encodeGateAddress(cell, address)) return true;
        }
    return false;
}

void run(GateRing& ring, const GateSituation& at, double seconds, double dt = 1.0 / 30.0) {
    for (double t = 0; t < seconds; t += dt) {
        ring.updateTunnel(dt, at.time);
        ring.update(dt, at);
    }
}

}  // namespace

void testDialAndTravel() {
    const Galaxy galaxy(42);
    GateAddress address;
    GateWorld dest;
    CHECK(neighbour(galaxy, address, dest));
    FakeGame game;
    GateRing ring(game);
    game.ring = &ring;
    const GateSituation at{&galaxy, {0, 0, 0}, kSolStarId, 0.0};
    for (int i = 0; i < kGateLength - 1; ++i) CHECK(!ring.dial(address.symbol[size_t(i)], at));
    CHECK(ring.dialled().size() == size_t(kGateLength - 1) && ring.state() == GateRing::State::Idle);
    CHECK(ring.dial(address.symbol[size_t(kGateLength - 1)], at));
    CHECK(ring.state() == GateRing::State::Dialling && game.count(Sound::Click) == kGateLength);
    // Seven locks, then the surface forms and settles.
    run(ring, at, 30.0);
    CHECK(game.count(Sound::GateLock) == kGateLength);
    CHECK(ring.state() == GateRing::State::Open && !ring.incoming() && ring.open() == 1.0 && ring.locks() == kGateLength);
    CHECK(game.opens == 1 && game.count(Sound::GateOpen) == 1);
    CHECK(game.sent.size() == size_t(kGateLength + 1) && game.sent.back() == net::GateEventKind::Open);
    CHECK(ring.dialled().empty());
    // Through the surface: the far side half-way, then out.
    const double seconds = gateTransitSeconds(galaxy, kSolGalacticPos, dest);
    CHECK(seconds >= kTransitMinSeconds && seconds <= kTransitMaxSeconds);
    ring.enter(seconds, 0.0f, 0.0f);
    CHECK(ring.transit() == seconds && game.count(Sound::GateTravel) == 1);
    run(ring, at, seconds * 0.6);
    CHECK(game.arrivals == 1 && ring.state() == GateRing::State::Open && ring.incoming());
    run(ring, at, seconds);
    CHECK(ring.transit() == 0 && ring.rippleAge() < seconds);
    // The gate behind closes on its own.
    run(ring, at, 20.0);
    CHECK(ring.state() == GateRing::State::Idle && ring.open() == 0.0 && game.count(Sound::GateClose) == 1);
}

// A gate nobody lit does not answer: the seven signs lock, and nothing opens.
void testDormantDestination() {
    const Galaxy galaxy(42);
    GateAddress address;
    GateWorld dest;
    CHECK(neighbour(galaxy, address, dest));
    FakeGame game;
    game.lit = false;
    GateRing ring(game);
    const GateSituation at{&galaxy, {0, 0, 0}, kSolStarId, 0.0};
    for (uint8_t symbol : address.symbol) ring.dial(symbol, at);
    run(ring, at, 30.0);
    CHECK(ring.state() == GateRing::State::Idle && game.opens == 0 && game.count(Sound::GateFail) == 1);
    CHECK(!game.messages.empty() && game.messages.back() == "No answer: the gate of that world is dormant");
}

void testNowhere() {
    const Galaxy galaxy(42);
    FakeGame game;
    GateRing ring(game);
    const GateSituation at{&galaxy, {0, 0, 0}, kSolStarId, 0.0};
    // Sol's own address leads back to the gate dialling it: no lock.
    GateAddress home;
    CHECK(encodeGateAddress(kSolStarId.cell, home));
    for (int i = 0; i < kGateLength; ++i) ring.dial(home.symbol[size_t(i)], at);
    run(ring, at, 30.0);
    CHECK(ring.state() == GateRing::State::Idle && ring.locks() == 0);
    CHECK(!game.messages.empty() && game.messages.back() == "No lock: this address leads nowhere");
    CHECK(game.count(Sound::GateFail) == 1 && game.sent.empty());
}

void testIncoming() {
    const Galaxy galaxy(42);
    FakeGame game;
    GateRing ring(game);
    const GateSituation at{&galaxy, {0, 0, 0}, kSolStarId, 0.0};
    ring.receive(net::GateEventKind::Lock, 3);
    CHECK(ring.locks() == 3 && ring.state() == GateRing::State::Idle);
    ring.receive(net::GateEventKind::Open, kGateLength);
    CHECK(ring.state() == GateRing::State::Open && ring.incoming());
    // A gate that receives ignores the console.
    CHECK(!ring.dial(1, at) && ring.dialled().empty());
    ring.receive(net::GateEventKind::Close, 0);
    CHECK(ring.state() == GateRing::State::Idle && ring.closing() && ring.locks() == 0);
}

void testTunnel() {
    auto galaxy = std::make_shared<const Galaxy>(42);
    GateAddress address;
    GateWorld dest;
    CHECK(neighbour(*galaxy, address, dest));
    const dvec3 to = Galaxy::starPosition(dest.star.cell, dest.starData);
    GateTunnel tunnel;
    tunnel.start(galaxy, kSolGalacticPos, to, 6.0);
    for (int i = 0; i < 2000 && tunnel.searching(); ++i) tunnel.step(true);
    std::printf("tunnel from Sol: %zu stars on the way\n", tunnel.stars().size());
    tunnel.enter(dvec3(0, 1, 0));
    const TunnelView none = tunnel.view(0.0, 6.0, false);
    CHECK(none.shown == 0 && none.bend[0] == 0.0f && none.bend[1] == 0.0f);
    int seen = 0;
    for (double t = 0.1; t < 6.0; t += 0.1) seen = std::max(seen, tunnel.view(t, 6.0, true).shown);
    CHECK(seen > 0 && seen <= TunnelView::kMaxShown);
    tunnel.step(false);
    CHECK(!tunnel.searching());
}

int main() {
    testDialAndTravel();
    testNowhere();
    testDormantDestination();
    testIncoming();
    testTunnel();
    if (failures) {
        std::printf("%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("all gate tests passed\n");
    return 0;
}
