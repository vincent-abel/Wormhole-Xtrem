// A planet's ground as it stands at this moment in the frame of the system: the terrain, which is
// given in the planet's own frame, turned by how far the planet has spun. It answers the same
// questions as Terrain with directions of the system frame, so that what flies, walks and looks at
// the ground need not know that the planet turns.
#pragma once
#include "planet/terrain.h"

namespace wx {

class SpunTerrain {
public:
    SpunTerrain() = default;
    SpunTerrain(const Terrain* terrain, const Quat& spin) : terrain_(terrain), spin_(spin), unspin_(spin.conjugate()) {}

    // Used like the pointer to a Terrain it stands for.
    explicit operator bool() const { return terrain_ != nullptr; }
    const SpunTerrain* operator->() const { return this; }

    // The terrain in the planet's own frame, and directions taken into that frame and out of it.
    const Terrain& body() const { return *terrain_; }
    dvec3 toBody(const dvec3& v) const { return unspin_.rotate(v); }
    dvec3 fromBody(const dvec3& v) const { return spin_.rotate(v); }

    double radiusKm() const { return terrain_->radiusKm(); }
    PlanetType type() const { return terrain_->type(); }
    bool hasSea() const { return terrain_->hasSea(); }
    bool solid() const { return terrain_->solid(); }
    bool hasSite() const { return terrain_->hasSite(); }
    double siteHeightKm() const { return terrain_->siteHeightKm(); }
    dvec3 siteDir() const { return fromBody(terrain_->siteDir()); }
    dvec3 siteEast() const { return fromBody(terrain_->siteEast()); }
    dvec3 siteNorth() const { return fromBody(terrain_->siteNorth()); }
    double rawHeight(const dvec3& dir, int octaves) const { return terrain_->rawHeight(toBody(dir), octaves); }
    bool nearWater(const dvec3& dir, double withinKm) const { return terrain_->nearWater(toBody(dir), withinKm); }
    double surfaceHeight(const dvec3& dir, int octaves = kMaxOctaves) const { return terrain_->surfaceHeight(toBody(dir), octaves); }
    double waterDepth(const dvec3& dir) const { return terrain_->waterDepth(toBody(dir)); }

private:
    const Terrain* terrain_ = nullptr;
    Quat spin_, unspin_;
};

}  // namespace wx
