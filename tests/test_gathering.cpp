// Gathering on its own: a fake game holds the ledger and records what it is told.
#include <cmath>
#include <cstdio>
#include <set>
#include <string>
#include <vector>

#include "galaxy/galaxy.h"
#include "galaxy/real_stars.h"
#include "galaxy/system.h"
#include "game/gathering.h"
#include "planet/site.h"
#include "world/gameplay.h"
#include "world/gate_state.h"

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

class FakeGame final : public GatherHost {
public:
    const StarSystem* system = nullptr;
    WorldLedger ledger;
    uint64_t now = 1000;
    Hold held = newHold();
    bool coresProbed = false, mineralsProbed = false;
    std::vector<std::string> notices;
    int changes = 0;

    bool taken(const PlanetKey& planet, uint32_t id, uint64_t at) const override { return ledger.taken(planet, id, at); }
    void take(const PlanetKey& planet, uint32_t id) override { CHECK(ledger.take(planet, id, now)); }
    bool probed(const PlanetKey&, bool cores) const override { return cores ? coresProbed : mineralsProbed; }
    GroundSpot stand(const ResourceNode& node, double) const override {
        return {node.dir, system->planets[size_t(node.planet)].radiusKm, node.dir};       // a smooth ball
    }
    NodeNotes kept;
    NodeNotes& notes() override { return kept; }
    Hold& hold() override { return held; }
    void holdChanged() override { ++changes; }
    std::string keyName(Action) const override { return "E"; }
    void notify(const std::string& text) override { notices.push_back(text); }
    void sound(Sound) override {}
    bool lastTold(const std::string& start) const { return !notices.empty() && notices.back().rfind(start, 0) == 0; }
};

// A walker that many metres from the middle of a node.
void standBy(GatherSituation& at, const GroundNode& n, double metres) {
    const dvec3 side = normalize(cross(n.spot.dir, std::fabs(n.spot.dir.y) < 0.9 ? dvec3(0, 1, 0) : dvec3(1, 0, 0)));
    at.nearPlanet = n.node.planet;
    at.pilotKm = n.atKm() + side * (metres / 1000.0);
    at.handsFree = true;
}

int find(const Gathering& g, bool core, int skip = 0) {
    for (size_t i = 0; i < g.nodes().size(); ++i)
        if (g.nodes()[i].node.core() == core && !g.nodes()[i].gone && skip-- == 0) return int(i);
    return -1;
}

}  // namespace

int main() {
    // A system near Sol whose gate is dormant, with cores and with deposits.
    const Galaxy galaxy(42);
    StarSystem system;
    bool found = false;
    for (int x = 1; x < 40 && !found; ++x) {
        GateWorld w;
        if (!gateWorldOfCell(galaxy, CellKey{1, kSolStarId.cell.x + x, 0, kSolStarId.cell.z}, w)) continue;
        system = generateSystem(galaxy, w.star, w.starData);
        if (gateLitAtStart(42, {{}, system.id, w.planet}, kEarthPlanetKey)) continue;
        int cores = 0, deposits = 0;
        for (const ResourceNode& n : systemResources(system, {}, kEarthPlanetKey, false)) ++(n.core() ? cores : deposits);
        found = cores >= 4 && deposits >= 4;
    }
    CHECK(found);
    if (!found) return 1;

    FakeGame game;
    game.system = &system;
    game.ledger.begin(42, kEarthPlanetKey);
    Gathering g(game);
    GatherSituation at;
    at.seed = 42;
    at.system = &system;
    at.hub = kEarthPlanetKey;
    at.now = game.now;

    // A scripted view has nothing on the ground.
    g.update(0.1, at);
    CHECK(g.nodes().empty() && g.left().empty() && !g.interact(at));
    at.rules = true;
    g.update(0.1, at);
    CHECK(!g.nodes().empty() && !g.left().empty());
    int cores = 0, minerals = 0;
    for (const WorldResources& w : g.left()) {
        cores += w.cores;
        minerals += w.minerals;
    }
    CHECK(size_t(cores + minerals) == g.nodes().size() && cores >= 4);
    CHECK(!g.nodes()[0].located);

    // Located by the probes by category, or by coming near.
    game.coresProbed = true;
    g.update(0.1, at);
    for (const GroundNode& n : g.nodes()) CHECK(n.located == n.node.core());
    game.coresProbed = false;
    const int first = find(g, true);
    standBy(at, g.nodes()[size_t(first)], 300.0);
    g.update(0.1, at);
    CHECK(g.nodes()[size_t(first)].seen && g.nodes()[size_t(first)].located);
    at.pilotKm = at.pilotKm * 1.5;
    g.update(0.1, at);
    CHECK(g.nodes()[size_t(first)].located);           // still known from afar

    // Solid: feet put in a node come out of it on the side they were on, and others stay where they are.
    {
        const GroundNode& n = g.nodes()[size_t(first)];
        standBy(at, n, 0.2);
        const dvec3 out = g.pushWalkerOut(at.pilotKm, n.node.planet, 0.4);
        const double away = length(out - n.atKm()) * 1000.0;
        CHECK(away > n.sizeM * 0.8 + 0.4 - 1e-6 && away < play::kReachM && dot(out - n.atKm(), at.pilotKm - n.atKm()) > 0);
        CHECK(length(g.pushWalkerOut(n.atKm(), n.node.planet, 0.4) - n.atKm()) > 0);
        standBy(at, n, 4.0);
        CHECK(length(g.pushWalkerOut(at.pilotKm, n.node.planet, 0.4) - at.pilotKm) == 0);
        CHECK(length(g.pushWalkerOut(n.atKm(), n.node.planet + 1, 0.4) - n.atKm()) == 0);
    }
    // What was seen is in the notes: another session finds it.
    {
        Gathering later(game);
        at.pilotKm = at.pilotKm * 1.5;
        later.update(0.1, at);
        CHECK(later.nodes()[size_t(first)].located);
    }

    // Picking up: in reach only, not when the ship is nearer, and no more than the hold takes.
    standBy(at, g.nodes()[size_t(first)], play::kReachM + g.nodes()[size_t(first)].sizeM + 0.3);
    g.update(0.1, at);
    CHECK(g.prompt(at).empty() && !g.interact(at));
    standBy(at, g.nodes()[size_t(first)], 2.0);
    g.update(0.1, at);
    CHECK(g.prompt(at) == "E: pick up the energy core");
    at.otherM = 0.5;
    CHECK(g.prompt(at).empty() && !g.interact(at));
    at.otherM = 10.0;
    at.handsFree = false;
    CHECK(!g.interact(at));
    at.handsFree = true;
    CHECK(g.interact(at) && game.held.cores == 1 && game.lastTold("Energy core picked up"));
    CHECK(g.nodes()[size_t(first)].gone && !g.interact(at) && game.held.cores == 1);
    for (int i = 0; i < 2; ++i) {
        g.update(0.1, at);
        standBy(at, g.nodes()[size_t(find(g, true))], 1.0);
        CHECK(g.interact(at));
    }
    CHECK(game.held.cores == play::kCoresHeld);
    g.update(0.1, at);
    const int fourth = find(g, true);
    standBy(at, g.nodes()[size_t(fourth)], 1.0);
    CHECK(g.interact(at) && game.lastTold("The hold is full") && game.held.cores == play::kCoresHeld && !g.nodes()[size_t(fourth)].gone);

    // The scanner is told what is left.
    g.update(0.1, at);
    int left = 0;
    for (const WorldResources& w : g.left()) left += w.cores;
    CHECK(left == cores - 3);

    // Mining: only while the key is held, a unit a second; what is left is remembered elsewhere.
    const int ore = find(g, false);
    standBy(at, g.nodes()[size_t(ore)], 1.5);
    at.holding = true;
    g.update(1.0, at);
    CHECK(game.held.materials == 0);                   // the key went down somewhere else
    CHECK(g.interact(at) && g.mining());
    for (int i = 0; i < 130; ++i) g.update(0.1, at);
    CHECK(std::fabs(game.held.materials - 13.0) < 1e-6 && std::fabs(g.nodes()[size_t(ore)].left - 37.0) < 1e-6);
    CHECK(g.prompt(at).find("(37 left)") != std::string::npos && g.prompt(at).rfind("Hold E: ", 0) == 0);
    at.holding = false;
    g.update(1.0, at);
    CHECK(!g.mining() && std::fabs(game.held.materials - 13.0) < 1e-6);
    GatherSituation away = at;
    away.system = nullptr;
    g.update(0.1, away);
    CHECK(g.nodes().empty());
    g.update(0.1, at);
    CHECK(std::fabs(g.nodes()[size_t(ore)].left - 37.0) < 1e-6);

    // Exhausted: taken in the ledger, back whole a day later.
    at.holding = true;
    CHECK(g.interact(at));
    for (int i = 0; i < 400 && !g.nodes()[size_t(ore)].gone; ++i) g.update(0.1, at);
    CHECK(g.nodes()[size_t(ore)].gone && std::fabs(game.held.materials - play::kDeposit) < 1e-6);
    CHECK(game.ledger.taken({{}, system.id, g.nodes()[size_t(ore)].node.planet}, g.nodes()[size_t(ore)].node.id, game.now));
    at.holding = false;
    at.now = game.now + play::kReturnSeconds;
    g.update(0.1, at);
    CHECK(!g.nodes()[size_t(ore)].gone && g.nodes()[size_t(ore)].left == play::kDeposit);
    at.now = game.now;

    // The hold fills up in the middle of a deposit, which keeps the rest.
    g.update(0.1, at);
    const int next = find(g, false);
    game.held.materials = play::kMaterialsHeld - 2.0;
    standBy(at, g.nodes()[size_t(next)], 1.0);
    at.holding = true;
    CHECK(g.interact(at));
    for (int i = 0; i < 50; ++i) g.update(0.1, at);
    CHECK(game.held.materials == play::kMaterialsHeld && !g.mining() && game.lastTold("The hold is full"));
    CHECK(std::fabs(g.nodes()[size_t(next)].left - (play::kDeposit - 2.0)) < 1e-6);
    CHECK(g.interact(at) && !g.mining());
    at.holding = false;

    // Markers: each node from near, one for the cluster from orbit, none from the far side.
    game.mineralsProbed = true;
    const GroundNode by = g.nodes()[size_t(next)];
    int there = 0;
    standBy(at, by, 20.0);
    g.update(0.1, at);
    for (const GroundNode& n : g.nodes()) there += n.cluster == by.cluster && !n.gone;
    auto shown = [&] {
        std::vector<GroundMarker> of;
        for (const GroundMarker& m : g.markers(at))
            if (m.kind == by.node.kind) of.push_back(m);
        return of;
    };
    CHECK(there > 1 && int(shown().size()) == there && shown()[0].count == 1);
    at.handsFree = false;
    at.pilotKm = by.atKm() * 1.2;
    g.update(0.1, at);
    CHECK(shown().size() == 1 && shown()[0].count == there);
    at.pilotKm = by.atKm() * -1.2;
    g.update(0.1, at);
    CHECK(shown().empty());

    if (failures) {
        std::printf("%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("all gathering tests passed (%zu nodes)\n", g.nodes().size());
    return 0;
}
