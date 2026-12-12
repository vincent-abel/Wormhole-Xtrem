// The old core of a settlement, grown along its lanes rather than laid on a grid: a hamlet, a village,
// the middle of a town. The roads that leave it towards its neighbours wind through it (they are the
// same roads the fields are crossed by, settlements.h); lanes branch off them, and the houses line
// both, each turned to face its lane, round a small square or a crossroads in the middle.
#pragma once
#include "core/hash.h"
#include "planet/site.h"

namespace wx {

// Fills `site.lanes` and `site.organicRadius` and adds the buildings of the core (`site.era`,
// `site.state` and `site.cityRadius` already set). `metro`: a world of metropolises (taller focal
// buildings).
void layOutVillage(Site& site, const SiteShape& shape, bool metro);

// A straight stretch along one of the site's lanes, from 12 to 60 metres long, for a walker; false
// when none was found.
bool laneStretch(const Site& site, Rng& rng, float& ax, float& az, float& bx, float& bz);

}  // namespace wx
