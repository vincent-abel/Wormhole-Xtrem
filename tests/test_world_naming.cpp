// Tests for the naming of worlds alone, against a fake game: what is proposed and for how long, the
// key near a world, the characters of a name, and a name someone else gives first.
#include <cstdio>
#include <string>
#include <unordered_map>
#include <vector>

#include "game/world_naming.h"
#include "world/gameplay.h"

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

struct FakeGame final : NamingHost {
    std::unordered_map<PlanetKey, NameState, PlanetKeyHash> worlds;
    std::vector<std::string> notices;
    std::vector<std::pair<PlanetKey, std::string>> given;

    NameState nameState(const PlanetKey& w) const override {
        const auto it = worlds.find(w);
        return it == worlds.end() ? NameState::Unknown : it->second;
    }
    void giveName(const PlanetKey& w, const std::string& name) override {
        given.emplace_back(w, name);
        worlds[w] = NameState::Named;
    }
    void notify(const std::string& text) override { notices.push_back(text); }
};

PlanetKey world(int planet) { return {{0, 0, 0}, {{1, 400, 0, 2}, 0}, planet}; }

void typeLine(WorldNaming& n, const std::string& s) {
    for (const char c : s) n.type(uint32_t(uint8_t(c)));
}

}  // namespace

int main() {
    // A world locked by a probe is proposed, if it has no name, and the proposal does not stay for ever.
    {
        FakeGame game;
        game.worlds = {{world(0), NameState::Free}, {world(1), NameState::Named}, {world(2), NameState::Free}, {world(3), NameState::Sol}};
        WorldNaming n(game);
        CHECK(!n.world() && !n.typing());
        for (const int p : {1, 3, 4, -1}) n.propose(world(p));
        CHECK(!n.world());
        n.propose(world(0));
        n.propose(world(0));
        n.propose(world(2));
        CHECK(n.world() && *n.world() == world(0) && !n.typing());
        n.type('x');
        n.confirm();
        n.cancel();                      // not typing: nothing of it counts
        CHECK(n.world() && *n.world() == world(0) && n.draft().empty() && game.given.empty());
        n.update(WorldNaming::kOfferSeconds - 1);
        CHECK(*n.world() == world(0));
        n.update(2);
        CHECK(n.world() && *n.world() == world(2));     // the next one, with its whole time
        n.update(WorldNaming::kOfferSeconds - 1);
        CHECK(n.world());
        n.update(2);
        CHECK(!n.world() && game.notices.empty());
    }
    // The key names the world proposed; only the characters of a name are taken, up to its length.
    {
        FakeGame game;
        game.worlds = {{world(0), NameState::Free}, {world(1), NameState::Free}};
        WorldNaming n(game);
        n.propose(world(0));
        CHECK(n.open(world(1)) && n.typing() && *n.world() == world(0));
        typeLine(n, "  New  Ter!ra_|\n-7 ");
        n.type(0xE9);
        CHECK(n.draft() == "New Terra-7 ");
        n.update(1000);                  // the time of the proposal does not run while typing
        CHECK(n.typing());
        n.erase();
        n.erase();
        n.erase();
        n.confirm();
        CHECK(!n.typing() && !n.world());
        CHECK(game.given.size() == 1 && game.given[0].first == world(0) && game.given[0].second == "New Terra");
        // Then the world the ship is near.
        CHECK(n.open(world(1)) && *n.world() == world(1) && n.draft().empty());
        typeLine(n, std::string(100, 'a'));
        CHECK(int(n.draft().size()) == play::kWorldNameMax);
        n.cancel();
        CHECK(!n.typing() && !n.world() && game.given.size() == 1);
        // Enter on nothing gives no name.
        CHECK(n.open(world(1)));
        n.confirm();
        CHECK(!n.typing() && game.given.size() == 1);
    }
    // What cannot be named says why.
    {
        FakeGame game;
        game.worlds = {{world(0), NameState::Named}, {world(1), NameState::Sol}};
        WorldNaming n(game);
        CHECK(!n.open(std::nullopt) && !n.open(world(0)) && !n.open(world(1)) && !n.open(world(2)));
        CHECK(game.notices.size() == 4 && !n.typing() && !n.world());
    }
    // Someone else was quicker: the proposal leaves, and so does the field.
    {
        FakeGame game;
        game.worlds = {{world(0), NameState::Free}, {world(1), NameState::Free}};
        WorldNaming n(game);
        n.propose(world(0));
        game.worlds[world(0)] = NameState::Named;
        n.update(0.01);
        CHECK(!n.world());
        CHECK(n.open(world(1)));
        typeLine(n, "Eden");
        game.worlds[world(1)] = NameState::Named;
        n.update(0.01);
        CHECK(!n.typing() && game.notices.size() == 1 && game.given.empty());
        game.worlds[world(2)] = NameState::Free;
        n.propose(world(2));
        n.clear();
        CHECK(!n.world());
    }
    if (failures == 0) std::printf("world naming: all checks passed\n");
    return failures == 0 ? 0 : 1;
}
