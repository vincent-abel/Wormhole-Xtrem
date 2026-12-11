// The names of the worlds, seen from the game: which one a world has, whether it may be given one
// (game/world_naming.h), and where it is kept (the server, or the pilot's own file when he plays alone).
#include "game/game.h"
#include "game/world_naming_view.h"

namespace wx {

const DiscoveryRecord* Game::worldName(const PlanetKey& world) const {
    return net_.online() ? net_.nameOf(world) : progress_.name(world);
}

NameState Game::nameState(const PlanetKey& world) const {
    if (isSolPlanet(world)) return NameState::Sol;
    if (world.planet < 0 || !placeKnown(world.galaxy, world.star, world.planet)) return NameState::Unknown;
    return worldName(world) ? NameState::Named : NameState::Free;
}

NameState Game::NamingLink::nameState(const PlanetKey& world) const { return game_.nameState(world); }

// Online the server decides, and answers through the session; alone, the name is kept at once.
void Game::NamingLink::giveName(const PlanetKey& world, const std::string& name) {
    if (game_.net_.online()) {
        game_.net_.nameWorld(world, name);
        return;
    }
    if (!game_.progress_.giveName({world, name, game_.opt_.playerName, game_.unixNow()})) {
        game_.notify("This world has a name already");
        return;
    }
    game_.notify("World named " + name);
    game_.saveProgress(true);
}

void Game::NamingLink::notify(const std::string& text) { game_.notify(text); }

// The key: the world the probes have just locked, or the one the ship is near.
void Game::openNaming() {
    if (!naming_.open(inSystem_ && nearPlanet_ >= 0 ? std::optional<PlanetKey>(currentPlanetKey()) : std::nullopt)) return;
    swallowNextChar_ = settings_.key[int(Action::NameWorld)] < 256;     // the key's own letter is not typed
    if (mouseLook_) setMouseLook(false);
}

void Game::handleNamingKey(int key) {
    if (key == GLFW_KEY_ESCAPE) naming_.cancel();
    else if (key == GLFW_KEY_BACKSPACE) naming_.erase();
    else if (key == GLFW_KEY_ENTER || key == GLFW_KEY_KP_ENTER) naming_.confirm();
}

void Game::drawNaming() {
    const PlanetKey* world = naming_.world();
    if (!world || dialUi_ || gate_.transit() > 0) return;
    std::string code, own;
    encodePlanetCode(*world, frame_.cell, code);
    if (inSystem_ && world->galaxy == frame_.cell && world->star == system_.id && world->planet < int(system_.planets.size()))
        own = system_.planets[size_t(world->planet)].name;
    // Under the notices.
    drawWorldNaming(*ui_, naming_, formatDisplayAddress(own, code), keyName(settings_.key[int(Action::NameWorld)]), time_, std::round(float(fbW_) / 2),
                    std::round(float(fbH_) * 0.16f) + ui_->px(52));
}

}  // namespace wx
