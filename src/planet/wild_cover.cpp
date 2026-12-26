#include "planet/wild_cover.h"

#include <algorithm>
#include <cmath>
#include <optional>

#include "core/hash.h"
#include "planet/drawn_ground.h"
#include "planet/terrain.h"

namespace wx {

namespace {

constexpr WildTier kTiers[kWildTiers + 1] = {{6.0, 160.0}, {28.0, 900.0}, {3.0, 86.0}, {11.0, 420.0}, {24.0, 3000.0}};

// The tree line at a place: no tree grows above it (km).
double treeLine(const Terrain::SurfaceLayers& layers, double latitude) {
    double line = 2.6;
    if (layers.snowWidthKm > 0) line = std::min(line, double(layers.snowLineKm) - latitude * latitude * layers.snowLineLatitude - 0.3);
    return line;
}

uint64_t placeKey(int face, int64_t i, int64_t j) {
    return (uint64_t(face) << 60) | (uint64_t(i + (int64_t(1) << 29)) << 30) | uint64_t(j + (int64_t(1) << 29));
}

double unitOf(uint64_t& k) {
    k = mix64(k + 0x9E3779B97F4A7C15ull);
    return double(k >> 11) * (1.0 / 9007199254740992.0);
}

// Smooth noise from 0 to 1, from the seed alone: patches `scaleKm` across.
double patches(uint64_t seed, const dvec3& posKm, double scaleKm) {
    const dvec3 q = posKm / scaleKm;
    const double fx = std::floor(q.x), fy = std::floor(q.y), fz = std::floor(q.z);
    auto s = [](double t) { return t * t * (3.0 - 2.0 * t); };
    const double tx = s(q.x - fx), ty = s(q.y - fy), tz = s(q.z - fz);
    auto at = [&](int dx, int dy, int dz) {
        uint64_t k = hashCombine(seed, 0x50415443ull, uint64_t(int64_t(fx) + dx), uint64_t(int64_t(fy) + dy), uint64_t(int64_t(fz) + dz));
        return unitOf(k);
    };
    double c[2][2];
    for (int dz = 0; dz < 2; ++dz)
        for (int dy = 0; dy < 2; ++dy) c[dz][dy] = lerp(at(0, dy, dz), at(1, dy, dz), tx);
    return lerp(lerp(c[0][0], c[0][1], ty), lerp(c[1][0], c[1][1], ty), tz);
}

// A tree of the far forest stands on the ground as the terrain's mesh is drawn there, which leaves out
// the small relief from afar: how much higher than its foot that is at each level of detail it is drawn
// at, from the nearest it is shown (some hundreds of metres) to the edge of its reach. A level is
// drawn from half as far as the one before it (DrawnGround::coarsestKm), and the next one is blended in
// where they meet (as the roads do, settlement_renderer.cpp).
void groundAsDrawn(DrawnGround& drawn, WildThing& t) {
    static_assert(kWildDrawnLevels == kDrawnLevels);
    const double coarsest = drawn.coarsestKm(t.up);
    auto levelAt = [&](double km) { return std::clamp(int(std::floor(std::log2(coarsest / km) + 0.5)), 0, kDrawnLevels - 1); };
    const int from = levelAt(kTiers[kFarTreeTier].rangeM / 1000.0), to = std::min(levelAt(0.3) + 1, kDrawnLevels - 1);
    double offsets[kDrawnLevels] = {};
    drawn.offsets(t.up, offsets, from, to);
    for (int k = 0; k < kDrawnLevels; ++k) t.drawnM[k] = float(offsets[std::clamp(k, from, to)] * 1000.0);
}

// Natural undergrowth clustered around a living tree's trunk base and root flare: grass tussocks,
// woodland ferns, low leafy shrubs, and small mossy stones that ground every tree into the landscape.
void populateTreeCluster(const Terrain& terrain, uint64_t planetSeed, int tier, int face, int64_t i, int64_t j, const WildThing& tree,
                         std::vector<WildThing>& out) {
    if (tree.kind != WildKind::Tree || tree.arid) return;
    if (terrain.type() != PlanetType::Terran && terrain.type() != PlanetType::Ocean) return;
    const double radiusKm = terrain.radiusKm(), radiusM = radiusKm * 1000.0;
    uint64_t k = hashCombine(planetSeed, 0x554E4445ull, uint64_t(tier), uint64_t(face), uint64_t(i), uint64_t(j));
    const dvec3 ref = std::fabs(tree.up.y) < 0.9 ? dvec3(0, 1, 0) : dvec3(1, 0, 0);
    const dvec3 east = normalize(cross(ref, tree.up)), north = cross(tree.up, east);
    const double trunkR = std::max(tree.solidRadiusM(), 0.35);
    const Terrain::SurfaceLayers layers = terrain.layers();
    const bool alienTree = speciesAlien(tree.species);
    const double baseAng = unitOf(k) * 2.0 * kPi;

    auto addItem = [&](WildKind kind, Species species, double distM, double ang, float sizeM) {
        const dvec3 dir = normalize(tree.up + (east * std::cos(ang) + north * std::sin(ang)) * (distM / radiusM));
        if (terrain.hasSite() && length(dir - terrain.siteDir()) * radiusKm < terrain.siteFlatKm() + 0.1) return;
        if (terrain.settlements().under(dir)) return;
        const SettlementGround claimed = terrain.settlements().groundAt(dir);
        if (claimed != SettlementGround::Wild && claimed != SettlementGround::Hedge) return;
        if (claimed == SettlementGround::Hedge && kind == WildKind::Rock) return;
        if (length(dir - terrain.vista().dir) * radiusKm < 0.06) return;
        double h, water;
        const Terrain::Cover cov = terrain.cover(dir, kMaxOctaves, h, water);
        if (h < water + 0.004 || cov.bare > 0.75) return;
        const double lat = std::fabs(dir.y);
        const bool snow = (layers.snowWidthKm > 0 && h > layers.snowLineKm - lat * lat * layers.snowLineLatitude - 0.3) ||
                          lat > layers.polarSnowLatitude;
        if (snow && kind != WildKind::Rock) return;
        WildThing w;
        w.kind = kind;
        w.arid = false;
        w.species = species;
        w.sizeM = sizeM;
        w.heading = float(unitOf(k) * 2.0 * kPi);
        w.seed = float(unitOf(k));
        w.tier = tree.tier;
        w.up = dir;
        const double sinkM = kind == WildKind::Rock ? 0.16 * sizeM : 0.05;
        w.posKm = dir * (radiusKm + h - sinkM / 1000.0);
        out.push_back(w);
    };

    // 3-4 organic grass tussocks hugging the root flare and trunk collar.
    const int tussocks = 3 + (unitOf(k) < 0.65 ? 1 : 0);
    for (int n = 0; n < tussocks; ++n) {
        const double ang = baseAng + n * (2.0 * kPi / tussocks) + (unitOf(k) - 0.5) * 0.8;
        const double dist = trunkR + 0.25 + 1.95 * unitOf(k);
        const float sz = float(1.05 + 0.55 * unitOf(k));
        addItem(WildKind::Cover, alienTree ? Species::AlienGrass : Species::Grass, dist, ang, sz);
    }
    // 2-3 lush woodland fern clusters tucked under the canopy base.
    const int ferns = 2 + (unitOf(k) < 0.65 ? 1 : 0);
    for (int n = 0; n < ferns; ++n) {
        const double ang = baseAng + 0.6 + n * (2.0 * kPi / ferns) + (unitOf(k) - 0.5) * 0.7;
        const double dist = trunkR + 0.60 + 2.65 * unitOf(k);
        const float sz = float(0.95 + 0.65 * unitOf(k));
        addItem(WildKind::Cover, Species::Fern, dist, ang, sz);
    }
    // 1-2 low leafy undergrowth bushes nestled beside ~85% of trees.
    if (!alienTree && unitOf(k) < 0.85) {
        const int bushes = 1 + (unitOf(k) < 0.45 ? 1 : 0);
        for (int n = 0; n < bushes; ++n) {
            const double ang = baseAng + 1.8 + n * 2.6 + (unitOf(k) - 0.5) * 1.1;
            const double dist = trunkR + 0.90 + 2.85 * unitOf(k);
            const float sz = float(0.75 + 0.70 * unitOf(k));
            addItem(WildKind::Shrub, Species::Shrub, dist, ang, sz);
        }
    }
    // Small mossy pebble/boulder tucked near the roots of ~65% of trees (non-blocking, sizeM <= 0.58).
    if (unitOf(k) < 0.65) {
        const double ang = baseAng + 3.5 + (unitOf(k) - 0.5) * 1.5;
        const double dist = trunkR + 0.35 + 1.90 * unitOf(k);
        const float sz = float(0.26 + 0.32 * unitOf(k));
        addItem(WildKind::Rock, Species::Stone, dist, ang, sz);
    }
}

}  // namespace

double WildThing::solidRadiusM() const {
    switch (kind) {
        case WildKind::Rock: return sizeM > 0.6f ? 0.42 * sizeM : 0.0;
        case WildKind::Tree: return species == Species::Spire ? 0.3 + 0.05 * sizeM : 0.1 + 0.035 * sizeM;
        default: return 0.0;
    }
}

// Which face of the cube a direction falls on, and its angles there (each from -pi/4 to pi/4): a grid
// even in angle keeps its cells about the same size over the whole face.
void wildFaceAngles(const dvec3& d, int& face, double& a, double& b) {
    const double ax = std::fabs(d.x), ay = std::fabs(d.y), az = std::fabs(d.z);
    double u, v;
    if (ax >= ay && ax >= az) {
        if (d.x > 0) { face = 0; u = -d.z / ax; v = d.y / ax; }
        else { face = 1; u = d.z / ax; v = d.y / ax; }
    } else if (ay >= az) {
        if (d.y > 0) { face = 2; u = d.x / ay; v = -d.z / ay; }
        else { face = 3; u = d.x / ay; v = d.z / ay; }
    } else {
        if (d.z > 0) { face = 4; u = d.x / az; v = d.y / az; }
        else { face = 5; u = d.x / d.z; v = -d.y / d.z; }
    }
    a = std::atan(u);
    b = std::atan(v);
}

const WildTier& wildTier(int tier) { return kTiers[std::clamp(tier, 0, kFarTreeTier)]; }

bool wildThingAt(const Terrain& terrain, uint64_t planetSeed, int tier, int face, int64_t i, int64_t j, WildThing& out) {
    if (!terrain.solid()) return false;
    const double radiusM = terrain.radiusKm() * 1000.0, cell = wildTier(tier).cellM / radiusM;
    uint64_t k = hashCombine(planetSeed, 0x57494C44ull, uint64_t(tier), uint64_t(face), uint64_t(i), uint64_t(j));
    const double a = (double(i) + 0.1 + 0.8 * unitOf(k)) * cell, b = (double(j) + 0.1 + 0.8 * unitOf(k)) * cell;
    if (std::fabs(a) > kPi / 4 || std::fabs(b) > kPi / 4) return false;
    const dvec3 dir = cubeDirection(face, std::tan(a), std::tan(b));

    // The most a place can hold on this kind of world: most places hold nothing, and are let go
    // before the height of their ground is worked out.
    const double roll = unitOf(k);
    const bool small = tier == 0, ground = tier == 2, far = tier == kFarTreeTier;
    bool grove = tier == 3;
    // Only worlds where something grows have a ground cover; a frozen or molten one only if strange
    // species grow there.
    const bool strange = (terrain.type() == PlanetType::Ice || terrain.type() == PlanetType::Lava) && floraLook(planetSeed, terrain.type()).alien > 0;
    // The groves: patches some hundreds of metres across (the stands of a desert smaller), from the seed alone.
    const double groveScaleKm = terrain.type() == PlanetType::Desert ? 0.16 : 0.42;
    const double groveShare = grove || far ? smoothstep(0.34, 0.62, patches(planetSeed ^ 0x47524F56ull, dir * terrain.radiusKm(), groveScaleKm)) : 0.0;
    auto mostOf = [&](int t) {
        const bool s = t == 0, g = t == 2, gr = t == 3;
        switch (terrain.type()) {
            case PlanetType::Terran:
            case PlanetType::Ocean: return gr ? 0.7 * groveShare : g ? 0.88 : s ? 0.82 : 0.72;
            case PlanetType::Desert: return gr ? 0.13 * groveShare : g ? 0.2 : s ? 0.25 : 0.12;
            case PlanetType::Barren: return gr ? 0.0 : g ? 0.0 : s ? 0.3 : 0.12;
            case PlanetType::Lava: return gr ? 0.0 : g ? (strange ? 0.05 : 0.0) : s ? 0.18 : 0.08;
            case PlanetType::Ice: return gr ? 0.0 : g ? (strange ? 0.06 : 0.0) : s ? 0.11 : 0.1;
            default: return 0.0;
        }
    };
    // A place of the far forest stands for the trees of the large things and of the groves round it (at
    // most as many as their places could hold), fewer and on a coarser grid.
    const double farCell2 = wildTier(kFarTreeTier).cellM * wildTier(kFarTreeTier).cellM;
    const double most = far ? (mostOf(1) / (wildTier(1).cellM * wildTier(1).cellM) + mostOf(3) / (wildTier(3).cellM * wildTier(3).cellM)) * farCell2
                            : mostOf(tier);
    if (roll >= most) return false;
    // Nothing on the levelled ground of a gate, in the sea or on its beach.
    if (terrain.hasSite() && length(dir - terrain.siteDir()) * terrain.radiusKm() < terrain.siteFlatKm() + 0.1) return false;
    if (terrain.settlements().under(dir)) return false;   // nor on that of a settlement
    // Nor in its fields or on its roads; only along the hedges between the fields.
    const SettlementGround claimed = terrain.settlements().groundAt(dir);
    if (claimed != SettlementGround::Wild && claimed != SettlementGround::Hedge) return false;
    if (length(dir - terrain.vista().dir) * terrain.radiusKm() < 0.06) return false;   // nor where a ship lands on the vista
    double h, water;
    const Terrain::Cover cover = terrain.cover(dir, kMaxOctaves, h, water);
    // In a lake, a river or the sea, or on the beach: nothing, but for the reeds that stand in the
    // shallows of fresh water.
    const bool fresh = water > 0.01;
    if (h < water + (water > 0.0 ? 0.0015 : 0.004) && !(ground && fresh && h > water - 0.0006)) return false;

    // The chances of each kind of thing, by the kind of world and the region: trees in the forests,
    // few plants on dry ground, none on bare rock; the plants grow in patches.
    const double living = 1.0 - cover.bare;
    const double wood = smoothstep(0.35, 0.75, patches(planetSeed, dir * terrain.radiusKm(), 1.3));
    struct Chances {
        double rock = 0, shrub = 0, tree = 0, grass = 0;
        bool arid = false;
    };
    auto chancesOf = [&](int t) {
        const bool small = t == 0, ground = t == 2, grove = t == 3;   // of that tier
        double rock = 0, shrub = 0, tree = 0, grass = 0;
        bool arid = false;
        switch (terrain.type()) {
            case PlanetType::Terran:
            case PlanetType::Ocean: {
                const double forest = cover.forest, open = living * (1.0 - 0.7 * cover.dry);
                // The conifers of the mountains: the higher, the more of them, until the tree line, below
                // which they thin out.
                FloraPlace place;
                place.type = terrain.type();
                place.heightKm = h;
                place.latitude = std::fabs(dir.y);
                const double line = treeLine(terrain.layers(), place.latitude);
                const double alpine = smoothstep(0.66, 0.32, floraWarmth(place)) * (1.0 - smoothstep(line - 0.5, line, h)) * (1.0 - cover.bare);
                // A grove: of conifers on the slopes of the mountains; a few more trees in the woods.
                if (grove) tree = (0.12 * forest + 0.8 * alpine) * open * groveShare;
                else if (ground) grass = (0.25 + 0.55 * living * (1.0 - 0.5 * cover.dry)) * smoothstep(0.85, 0.4, cover.bare);
                else if (small) { shrub = (0.14 + 0.20 * wood + 0.32 * forest) * open; rock = 0.055 + 0.065 * forest * living + 0.08 * (cover.bare + 0.5 * cover.dry); }
                else { tree = (0.01 + 0.1 * wood + 0.5 * forest * (0.4 + 0.6 * wood) + 0.25 * alpine) * open; rock = 0.025 + 0.08 * cover.bare; }
                arid = cover.dry > 0.5;
                break;
            }
            case PlanetType::Desert:
                arid = true;
                // A stand of cacti and trees of dry ground, on the stony and the sandy ground alike, none in
                // the bare rock nor in the deepest sands.
                if (grove) tree = 0.13 * (1.0 - cover.bare) * (1.0 - smoothstep(0.85, 1.0, cover.dry)) * groveShare;
                else if (ground || small) {
                    // The small plants of dry ground grow in patches tens of metres across.
                    const double clump = 0.4 + 1.6 * smoothstep(0.35, 0.75, patches(planetSeed ^ 0x434C554Dull, dir * terrain.radiusKm(), 0.07));
                    if (ground) {
                        grass = (0.04 + 0.12 * (1.0 - cover.dry)) * living * (0.6 + 0.4 * clump) + (fresh && h < water + 0.004 ? 0.12 : 0.0);
                        break;
                    }
                    shrub = (0.06 * (1.0 - cover.dry) + 0.045) * living * clump;
                    rock = 0.05 + 0.05 * cover.dry;
                }
                else { tree = (0.012 * (1.0 - cover.dry) + 0.02 * smoothstep(0.2, 0.8, cover.dry) * (1.0 - cover.bare)) * living +
                              (fresh && h < water + 0.012 ? 0.08 : 0.0); rock = 0.04 + 0.05 * cover.bare; }
                break;
            case PlanetType::Barren: rock = small ? 0.3 : 0.12; break;
            case PlanetType::Lava:
                if (ground) grass = strange ? 0.05 * (1.0 - cover.dry) : 0.0;
                else rock = small ? 0.18 : 0.08;
                if (strange && !ground) {
                    shrub = small ? 0.02 * (1.0 - cover.dry) : 0.0;
                    tree = small ? 0.0 : 0.01 * (1.0 - cover.dry);
                }
                break;
            default:   // ice
                if (ground) grass = strange ? 0.06 : 0.0;
                else rock = (small ? 0.05 : 0.04) + 0.03 * (cover.dry + cover.bare);
                if (strange && !ground) {
                    shrub = small ? 0.025 : 0.0;
                    tree = small ? 0.0 : 0.012;
                }
                break;
        }
        return Chances{rock, shrub, tree, grass, arid};
    };

    double fill = 1.0;   // a tree of the far forest: how much larger it is drawn, where its place stands for more trees than one
    bool arid = false;
    if (far) {
        // How many trees the places of the large things and of the groves would hold round here, per
        // square metre, and so how likely this place is to hold one.
        auto treesOf = [&](int t) {
            const Chances c = chancesOf(t);
            const double held = std::max(0.0, std::min(mostOf(t), c.rock + c.shrub + c.tree) - (c.rock + c.shrub));
            return held / (wildTier(t).cellM * wildTier(t).cellM);
        };
        const double large = treesOf(1), groves = treesOf(3), share = (large + groves) * farCell2;
        if (roll >= std::min(share, 1.0)) return false;
        fill = std::sqrt(std::clamp(share, 1.0, 2.0));
        out.kind = WildKind::Tree;
        out.groveShare = float(groves / std::max(large + groves, 1e-12));
        grove = unitOf(k) < out.groveShare;
        arid = chancesOf(grove ? 3 : 1).arid;
    } else {
        const Chances c = chancesOf(tier);
        if (roll >= c.rock + c.shrub + c.tree + c.grass) return false;
        out.kind = roll < c.rock ? WildKind::Rock : roll < c.rock + c.shrub ? WildKind::Shrub : roll < c.rock + c.shrub + c.tree ? WildKind::Tree : WildKind::Cover;
        arid = c.arid;
    }
    // Only rocks above the trees and in the snow; no cover there at all.
    const Terrain::SurfaceLayers layers = terrain.layers();
    const double latitude = std::fabs(dir.y);
    const bool snow = (layers.snowWidthKm > 0 && h > layers.snowLineKm - latitude * latitude * layers.snowLineLatitude - 0.3) ||
                      latitude > layers.polarSnowLatitude;
    const bool frozen = terrain.type() == PlanetType::Ice || terrain.type() == PlanetType::Lava;
    if (out.kind != WildKind::Rock && !frozen && ((!arid && h > treeLine(layers, latitude) + (out.kind == WildKind::Tree ? 0.0 : 0.3)) || snow)) {
        if (grove || far) return false;
        if (out.kind == WildKind::Cover) return false;
        out.kind = WildKind::Rock;
    }

    if (claimed == SettlementGround::Hedge && out.kind == WildKind::Rock) return false;   // cleared off the fields
    out.arid = arid;
    // The species, by the climate of the place.
    if (out.kind == WildKind::Rock) {
        out.species = Species::Stone;
    } else {
        FloraPlace place;
        place.type = terrain.type();
        place.heightKm = h;
        place.aboveWaterM = (h - water) * 1000.0;
        place.fresh = fresh;
        place.latitude = latitude;
        place.forest = cover.forest;
        place.dry = cover.dry;
        place.bare = cover.bare;
        place.patch = patches(planetSeed ^ 0x464C57ull, dir * terrain.radiusKm(), 0.06);
        const FloraSize size = out.kind == WildKind::Tree ? FloraSize::Tree : out.kind == WildKind::Shrub ? FloraSize::Small : FloraSize::Cover;
        out.species = pickSpecies(floraLook(planetSeed, terrain.type()), size, place, unitOf(k));
        // The stands of a desert are mostly of cacti.
        if (grove && terrain.type() == PlanetType::Desert && out.species == Species::AridTree && unitOf(k) < 0.75) out.species = Species::Cactus;
        // In the shallows only the reeds.
        if (h < water + 0.0015 && out.species != Species::Reeds) return false;
    }
    const double size = unitOf(k);
    switch (out.kind) {
        case WildKind::Rock: out.sizeM = float(small ? 0.25 + 0.85 * size * size : 1.4 + 3.1 * size * size); break;
        case WildKind::Shrub: out.sizeM = float(0.85 + 1.25 * size); break;
        // The trees of a grove are of all ages: many young ones among the old.
        case WildKind::Tree: out.sizeM = float(grove ? 3.0 + 13.0 * std::pow(size, 0.8) : 6.0 + 9.0 * size); break;
        case WildKind::Cover: out.sizeM = float(0.8 + 0.4 * size); break;
    }
    // Each species at its own height.
    switch (out.species) {
        case Species::Conifer: {
            out.sizeM *= out.kind == WildKind::Tree ? 1.45f : 1.3f;
            // Stunted towards the tree line, as the wind and the cold keep them.
            const double line = treeLine(layers, latitude);
            out.sizeM *= float(1.0 - 0.6 * smoothstep(line - 0.6, line, h));
            break;
        }
        case Species::Palm: out.sizeM *= 1.05f; break;
        case Species::Cactus:
            // From a knee-high young one to the old columns of a stand, many times a man's height.
            out.sizeM = out.kind == WildKind::Tree ? float(grove ? 1.3 + 6.5 * size * size : 3.5 + 0.4 * out.sizeM) : 0.5f + 0.6f * out.sizeM;
            break;
        case Species::Spire: out.sizeM *= 0.8f; break;
        case Species::Reeds: out.sizeM *= 1.9f; break;
        case Species::Fern: out.sizeM *= out.kind == WildKind::Cover ? 1.05f : 0.88f; break;
        case Species::Glowcap: out.sizeM *= out.kind == WildKind::Shrub ? 0.6f : 0.35f; break;
        case Species::Tendril: out.sizeM *= 1.2f; break;
        default: break;
    }
    out.sizeM *= float(fill);
    out.heading = float(unitOf(k) * 2.0 * kPi);
    out.seed = float(unitOf(k));
    out.tier = uint8_t(tier);
    out.up = dir;
    const double sinkM = out.kind == WildKind::Rock ? 0.15 * out.sizeM : 0.05;
    out.posKm = dir * (terrain.radiusKm() + h - sinkM / 1000.0);
    return true;
}

bool WildCover::update(const dvec3& dir, int budget) {
    bool done = true, changed = false;
    const double radiusM = terrain_.radiusKm() * 1000.0;
    int face;
    double a, b;
    wildFaceAngles(dir, face, a, b);
    std::optional<DrawnGround> drawn;   // the heights of the vertices of the terrain's mesh met while working out places
    for (int tier = far_ ? kFarTreeTier : 0; tier < (far_ ? kFarTreeTier + 1 : kWildTiers); ++tier) {
        const WildTier& t = wildTier(tier);
        auto& places = places_[tier];
        const double cell = t.cellM / radiusM;
        const int64_t ci = int64_t(std::floor(a / cell)), cj = int64_t(std::floor(b / cell)), n = int64_t(std::ceil(t.rangeM / t.cellM)) + 1;
        Settled& settled = settled_[tier];
        // The far forest is worked out round a new middle only once the eye has gone a few of its cells
        // away: its edge is kilometres off.
        const int64_t slack = tier == kFarTreeTier ? 4 : 0;
        const bool same = settled.face == face && std::llabs(settled.i - ci) <= slack && std::llabs(settled.j - cj) <= slack;
        if (same && settled.done) continue;
        if (!same) {
            settled = {false, face, ci, cj, 0};
            // Forget what is far behind.
            for (auto it = places.begin(); it != places.end();) {
                if (length(it->second.thing.up - dir) * radiusM > t.rangeM * 1.6) {
                    it = places.erase(it);
                    changed = true;
                } else ++it;
            }
        }
        // The nearest first, ring after ring, from the first ring not yet worked out round that middle,
        // until the budget is spent.
        bool spent = false;
        for (int64_t r = settled.ring; r <= n && !spent; ++r) {
            for (int64_t di = -r; di <= r && !spent; ++di)
                for (int64_t dj = -r; dj <= r; dj += (std::llabs(di) == r ? 1 : 2 * r)) {
                    const int64_t i = settled.i + di, j = settled.j + dj;
                    if (double(di * di + dj * dj) * t.cellM * t.cellM > t.rangeM * t.rangeM * 1.2) continue;
                    const uint64_t key = placeKey(face, i, j);
                    if (places.count(key)) continue;
                    if (budget <= 0) {
                        spent = true;
                        break;
                    }
                    --budget;
                    Place p;
                    p.full = wildThingAt(terrain_, seed_, tier, face, i, j, p.thing);
                    if (!p.full) p.thing.up = cubeDirection(face, std::tan((double(i) + 0.5) * cell), std::tan((double(j) + 0.5) * cell));
                    // A tree of the far forest stands on the ground as drawn there, at once: a few heights
                    // each, and only while places are being worked out.
                    if (p.full && tier == kFarTreeTier) {
                        if (!drawn) drawn.emplace(terrain_);
                        groundAsDrawn(*drawn, p.thing);
                    } else if (p.full && p.thing.kind == WildKind::Tree) {
                        populateTreeCluster(terrain_, seed_, tier, face, i, j, p.thing, p.cluster);
                    }
                    places.emplace(key, std::move(p));
                    changed = true;
                }
            if (!spent) settled.ring = r + 1;
        }
        settled.done = !spent;
        done = done && !spent;
    }
    if (changed) {
        ++revision_;
        full_.clear();
        for (const auto& tier : places_)
            for (const auto& [key, p] : tier)
                if (p.full) {
                    full_.push_back(&p.thing);
                    for (const WildThing& c : p.cluster) full_.push_back(&c);
                }
    }
    return done;
}

void WildCover::near(const dvec3& posKm, double rangeM, std::vector<const WildThing*>& out) const {
    out.clear();
    for (const WildThing* t : full_)
        if (length(t->posKm - posKm) * 1000.0 < rangeM) out.push_back(t);
}

void WildCover::visit(const std::function<void(const WildThing&)>& each) const {
    for (const WildThing* t : full_) each(*t);
}

dvec3 WildCover::pushWalkerOut(const dvec3& feetKm, double radiusM) const {
    dvec3 feet = feetKm;
    std::vector<const WildThing*> close;
    near(feetKm, 12.0, close);
    for (const WildThing* t : close) {
        const double keep = t->solidRadiusM();
        if (keep <= 0) continue;
        const dvec3 off = (feet - t->posKm) * 1000.0;
        const double up = dot(off, t->up);
        if (up > (t->kind == WildKind::Rock ? 0.7 * t->sizeM : t->sizeM)) continue;   // he stands above it
        const dvec3 flat = off - t->up * up;
        const double away = length(flat), reach = keep + radiusM;
        if (away >= reach) continue;
        const dvec3 out = away > 1e-3 ? flat / away : normalize(cross(t->up, std::fabs(t->up.y) < 0.9 ? dvec3(0, 1, 0) : dvec3(1, 0, 0)));
        feet += out * ((reach - away) / 1000.0);
    }
    return feet;
}

size_t WildCover::places() const {
    size_t n = 0;
    for (const auto& places : places_) n += places.size();
    return n;
}

}  // namespace wx
