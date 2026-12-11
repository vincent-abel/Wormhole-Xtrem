// The rocks and plants of the open ground: kept round the camera, drawn, and solid for the walker.
#include "game/game.h"
#include "render/prop_models.h"

namespace wx {

namespace {
constexpr double kWildAltitudeKm = 3.0;   // higher, they are too small to see
constexpr int kWildBudget = 1500;         // places worked out in one frame
}  // namespace

void Game::updateWild() {
    const Terrain* terrain = inSystem_ && nearPlanet_ >= 0 && planets_ ? planets_->terrain(nearPlanet_) : nullptr;
    if (!terrain || !terrain->solid() || altitudeKm_ > kWildAltitudeKm) {
        wild_.reset();
        wildTerrain_ = nullptr;
        return;
    }
    if (terrain != wildTerrain_) {
        wild_ = std::make_unique<WildCover>(*terrain, system_.planets[size_t(nearPlanet_)].seed);
        wildTerrain_ = terrain;
    }
    const Planet& p = system_.planets[size_t(nearPlanet_)];
    const dvec3 dir = normalize(spin(nearPlanet_).conjugate().rotate(sysKm_ + cameraOffsetKm_ - p.posKm));
    wild_->update(dir, kWildBudget);
}

void Game::drawWild(const dvec3& camKm, const Mat4& viewProj) {
    if (!wild_ || !wildTerrain_ || nearPlanet_ < 0) return;
    const Planet& p = system_.planets[size_t(nearPlanet_)];
    const Quat turned = spin(nearPlanet_);
    const dvec3 dir = normalize(turned.conjugate().rotate(camKm - p.posKm));
    const dvec3 groundKm = dir * (wildTerrain_->radiusKm() + wildTerrain_->surfaceHeight(dir));
    SiteView v = wildView(nearPlanet_, groundKm, camKm, viewProj);
    std::vector<WildProp> things;
    wild_->visit([&](const WildThing& t) {
        const dvec3 rel = turned.rotate(t.posKm - groundKm) * 1000.0;
        WildProp w;
        w.kind = t.kind == WildKind::Rock ? int(PropKind::Rock) : t.kind == WildKind::Shrub ? int(PropKind::Shrub) : int(PropKind::Tree);
        w.arid = t.arid;
        w.atM = {dot(rel, v.east), dot(rel, v.up), dot(rel, v.north)};
        w.heading = t.heading;
        w.sizeM = t.sizeM;
        w.seed = t.seed;
        things.push_back(w);
    });
    siteRenderer_->drawWild(v, things);
}

}  // namespace wx
