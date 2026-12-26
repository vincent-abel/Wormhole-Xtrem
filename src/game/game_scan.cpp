// What the pilot knows, and the game seen from the scanner (game/scanner.h).
#include "game/game.h"

namespace wx {

// ---- What the pilot knows ----------------------------------------------------------------------

bool Game::placeKnown(const GalaxyCell& galaxy, const StarId& star, int planet) const {
    if (galaxy == GalaxyCell{0, 0, 0} && star == kSolStarId) {
        if (!findEarth().active || findEarth().earthFound) return true;
    }
    const uint64_t seed = universe_.seed();
    if (planet < 0 ? known_.knowsSystem(seed, galaxy, star) : known_.knowsPlanet(seed, galaxy, star, planet)) return true;
    // A bookmark was taken there, or shared: its place is known.
    return bookmarks_.marks(seed, galaxy, star, planet);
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
    checkFindEarthCompletion();
}

// ---- The scanner -------------------------------------------------------------------------------

ScanSituation Game::scanSituation() const {
    ScanSituation at;
    at.seed = universe_.seed();
    at.galaxy = frame_.cell;
    at.galaxyModel = galaxy_.get();
    at.system = inSystem_ ? &system_ : nullptr;
    at.resources = inSystem_ ? &gathering_.left() : nullptr;
    at.outpostPlanets = systemOutpostPlanets();
    at.galLy = gal_;
    at.sysKm = sysKm_;
    at.hub = hubPlanetKey();
    at.inWorld = inWorld_;
    at.onFoot = onFoot_;
    at.normalSpace = hyperdrive_.phase() == Drive::Normal;
    at.time = time_;
    at.frame = frameCount_;
    at.scanCooldownMult = scanCooldownMultiplier(upgrades());
    return at;
}

bool Game::ScanLink::knows(const PlanetKey& place) const { return game_.placeKnown(place.galaxy, place.star, place.planet); }

bool Game::ScanLink::learn(const PlanetKey& place) { return game_.markKnown(place.galaxy, place.star, place.planet); }

// Online, a discovery goes to the public directory; offline it stays the pilot's own. Without a name,
// it is proposed to give it one.
void Game::ScanLink::discovered(const PlanetKey& place) {
    game_.net_.publishScan(place);
    game_.naming_.propose(place);
    if (game_.findEarth().active && !game_.findEarth().earthFound && place.galaxy == GalaxyCell{0, 0, 0} && game_.galaxy_) {
        const std::vector<Star> stars = game_.galaxy_->generateCell(place.star.cell);
        if (place.star.index < stars.size()) {
            const Star& s = stars[place.star.index];
            const StarSystem sys = generateSystem(*game_.galaxy_, place.star, s);
            if (place.planet >= 0 && place.planet < int(sys.planets.size())) {
                const Planet& p = sys.planets[size_t(place.planet)];
                const CivilizationProfile civ = classifyPlanet(p, place == game_.hubPlanetKey());
                if (isClueEligibleWorld(civ, p.gate)) {
                    game_.recordEarthClue(place, Galaxy::starPosition(place.star.cell, s), sys.name);
                }
            }
        }
    }
}

const std::vector<ScanLock>& Game::ScanLink::locks(ScanScale scale) const { return game_.progress_.here().locks[size_t(scale)]; }

void Game::ScanLink::keepLocks(ScanScale scale, std::vector<ScanLock> locks) {
    game_.progress_.here().locks[size_t(scale)] = std::move(locks);
    game_.progress_.touch();
}

// What a scan has just locked is targeted: the jump key goes there, the bookmark key keeps it.
void Game::ScanLink::lockedFirst(const ScanResult& result) {
    if (game_.hyperdrive_.phase() != Drive::Normal) return;
    if (result.sig.category == SignatureCategory::Wormhole && game_.inSystem_ && game_.system_.wormhole) {
        Target t;
        t.kind = Target::Kind::Wormhole;
        t.name = "Wormhole -> " + game_.system_.wormhole->destName;
        game_.target_ = t;
        return;
    }
    if (result.sig.category == SignatureCategory::Anomaly) return;
    game_.targetPlace(game_.scanPlace(result));
}

CivilizationProfile Game::ScanLink::civilization(int planetIndex) const { return game_.planetCivilization(planetIndex); }

std::string Game::ScanLink::keyName(Action action) const { return wx::keyName(game_.settings_.key[int(action)]); }

void Game::ScanLink::notify(const std::string& text) { game_.notify(text); }

void Game::ScanLink::sound(Sound sound) { game_.synth_->trigger(sound); }

}  // namespace wx
