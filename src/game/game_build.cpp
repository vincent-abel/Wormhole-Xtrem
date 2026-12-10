// Parcels and the structures built on them.
#include "game/game.h"

namespace wx {

uint64_t Game::localOwnerId() const {
    if (netClient_ && netClient_->state() == net::ConnectionState::Connected && netClient_->localPlayerId() != 0) {
        return netClient_->localPlayerId();
    }
    return 1;
}

void Game::syncCurrentPlanetState() {
    if (!builder_.follow(inSystem_ ? nearPlanet_ : -1)) return;
    planetDiscovery_.reset();
    netSubscribed_ = false;
}

// The parcels are anchored to the ground, which turns: their frames as they stand now.
void Game::turnParcelFrames() {
    if (builder_.parcels().empty() || !inSystem_ || nearPlanet_ < 0) return;
    builder_.turn(spin(nearPlanet_));
}

// ---- The builder -------------------------------------------------------------------------------

BuildSituation Game::buildSituation() const {
    BuildSituation at;
    at.nearWorld = inSystem_ && nearPlanet_ >= 0 && planets_;
    at.planet = currentPlanetKey();
    if (at.nearWorld) {
        at.terrain = planets_->terrain(nearPlanet_);
        at.spin = spin(nearPlanet_);
        at.relKm = sysKm_ - system_.planets[size_t(nearPlanet_)].posKm;
    }
    at.aim = mouseLook_ ? viewBasis().fwd : cursorRay();
    at.onFoot = onFoot_;
    at.landed = landed_;
    at.ownerId = localOwnerId();
    at.playerName = opt_.playerName;
    return at;
}

// Online, the server decides what is built: the builder's requests go to it.
bool Game::BuildLink::online() const { return game_.netClient_ && game_.netClient_->state() == net::ConnectionState::Connected; }

void Game::BuildLink::requestParcel(const ParcelRecord& c) {
    game_.netClient_->claimParcel(c.planet, c.title, c.anchorDir, c.anchorHeightKm, c.radiusM, c.flags);
}

void Game::BuildLink::requestPlacement(const PlanetKey& planet, const StructureRecord& structure) {
    game_.netClient_->placeStructure(planet, structure);
}

void Game::BuildLink::requestRemoval(const PlanetKey& planet, StructureId structure) { game_.netClient_->removeStructure(planet, structure); }

std::string Game::BuildLink::keyName(Action action) const { return wx::keyName(game_.settings_.key[int(action)]); }

void Game::BuildLink::notify(const std::string& text) { game_.notify(text); }

void Game::BuildLink::sound(Sound sound) { game_.synth_->trigger(sound); }

// The site stands on a planet that turns: its place and its axes in the frame of the system, now.
Game::SiteFrame Game::siteFrame() const { return siteFrame(spin(sitePlanet_)); }
Game::SiteFrame Game::siteFrame(const Quat& turned) const {
    const Planet& p = system_.planets[size_t(sitePlanet_)];
    const SpunTerrain t(planets_->terrain(sitePlanet_), turned);
    return {p.posKm + t.siteDir() * (p.radiusKm + t.siteHeightKm()), t.siteEast(), t.siteDir(), t.siteNorth()};
}

// A position of the current system in the site's metres (x east, y up, z north), and back.
dvec3 Game::toSiteM(const dvec3& posKm) const {
    const SiteFrame f = siteFrame();
    const dvec3 rel = (posKm - f.originKm) * 1000.0;
    return {dot(rel, f.east), dot(rel, f.up), dot(rel, f.north)};
}
dvec3 Game::fromSiteM(const dvec3& m) const {
    const SiteFrame f = siteFrame();
    return f.originKm + (f.east * m.x + f.up * m.y + f.north * m.z) / 1000.0;
}

}  // namespace wx
