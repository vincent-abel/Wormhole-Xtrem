// What the pilot knows, and the game seen from the scanner (game/scanner.h).
#include "game/game.h"

namespace wx {

// ---- What the pilot knows ----------------------------------------------------------------------

bool Game::placeKnown(const GalaxyCell& galaxy, const StarId& star, int planet) const {
    if (galaxy == GalaxyCell{0, 0, 0} && star == kSolStarId) return true;
    const uint64_t seed = universe_.seed();
    if (planet < 0 ? known_.knowsSystem(seed, galaxy, star) : known_.knowsPlanet(seed, galaxy, star, planet)) return true;
    // A bookmark was taken there, or shared: its place is known.
    for (const Bookmark& b : bookmarks_)
        if (b.seed == seed && b.galaxy == galaxy && b.star == star && (planet < 0 || b.planet == planet)) return true;
    return false;
}

bool Game::markKnown(const GalaxyCell& galaxy, const StarId& star, int planet) {
    if (!known_.add({universe_.seed(), galaxy, star, planet})) return false;
    if (!knownPath_.empty()) {
        std::string error;
        if (!writeKnownPlaces(knownPath_, known_, error)) notify("Discoveries not saved: " + error);
    }
    return true;
}

// The system the ship is in is known, and so is a world once the ship comes within two of its radii
// of the ground, close enough to see its lights. A scripted scene knows its gate worlds beforehand,
// and so does the demonstration, which goes straight to their cities.
void Game::noteVisits() {
    if (!inWorld_ || !inSystem_) return;
    if (!systemKnown(system_.id)) markKnown(frame_.cell, system_.id, -1);
    if (nearPlanet_ >= 0 && nearPlanet_ < int(system_.planets.size()) &&
        (onFoot_ || altitudeKm_ < 2.0 * system_.planets[size_t(nearPlanet_)].radiusKm) && !planetKnown(nearPlanet_))
        markKnown(frame_.cell, system_.id, nearPlanet_);
    if ((sceneKnowsSites_ || tour_ != Tour::Off) && sitePlanet_ >= 0 && !planetKnown(sitePlanet_)) markKnown(frame_.cell, system_.id, sitePlanet_);
}

// ---- The scanner -------------------------------------------------------------------------------

ScanSituation Game::scanSituation() const {
    ScanSituation at;
    at.seed = universe_.seed();
    at.galaxy = frame_.cell;
    at.galaxyModel = galaxy_.get();
    at.system = inSystem_ ? &system_ : nullptr;
    at.galLy = gal_;
    at.sysKm = sysKm_;
    at.hub = hubPlanetKey();
    at.inWorld = inWorld_;
    at.onFoot = onFoot_;
    at.normalSpace = hyperdrive_.phase() == Drive::Normal;
    at.time = time_;
    at.frame = frameCount_;
    return at;
}

bool Game::ScanLink::knows(const PlanetKey& place) const { return game_.placeKnown(place.galaxy, place.star, place.planet); }

bool Game::ScanLink::learn(const PlanetKey& place) { return game_.markKnown(place.galaxy, place.star, place.planet); }

// Online, a discovery goes to the public directory; offline it stays the pilot's own.
void Game::ScanLink::discovered(const PlanetKey& place) {
    if (game_.netClient_ && game_.netClient_->state() == net::ConnectionState::Connected)
        if (const uint32_t id = game_.netClient_->publishScan(place)) game_.publishRequests_.push_back(id);
}

// What a scan has just locked is targeted: the jump key goes there, the bookmark key keeps it.
void Game::ScanLink::lockedFirst(const ScanResult& result) {
    if (game_.hyperdrive_.phase() == Drive::Normal) game_.targetPlace(game_.scanPlace(result));
}

CivilizationProfile Game::ScanLink::civilization(int planetIndex) const { return game_.planetCivilization(planetIndex); }

std::string Game::ScanLink::keyName(Action action) const { return wx::keyName(game_.settings_.key[int(action)]); }

void Game::ScanLink::notify(const std::string& text) { game_.notify(text); }

void Game::ScanLink::sound(Sound sound) { game_.synth_->trigger(sound); }

}  // namespace wx
