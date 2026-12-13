#include "planet/sward.h"

#include <algorithm>
#include <cmath>

#include "core/hash.h"
#include "core/noise_table.h"
#include "planet/flora.h"
#include "planet/settlements.h"
#include "planet/terrain.h"
#include "planet/wild_cover.h"

namespace wx {

namespace {

uint64_t patchKey(int face, int64_t i, int64_t j) {
    return (uint64_t(face) << 60) | (uint64_t(i + (int64_t(1) << 29)) << 30) | uint64_t(j + (int64_t(1) << 29));
}

// The offsets the ground shader adds to its noise for this planet (as the planet renderer draws them).
dvec3 shaderSeed(uint64_t planetSeed) {
    Rng rng(planetSeed);
    const double x = float(rng.uniform()), y = float(rng.uniform()), z = float(rng.uniform());
    return {x, y, z};
}

// The ground shader's noise(): the noise texture, centred on 0.
double shaderNoise(const dvec3& p) { return noiseTableAt(p) - 0.5; }

}  // namespace

Sward::Sward(const Terrain& terrain, uint64_t planetSeed) : terrain_(terrain), seed_(planetSeed) {
    // The main ground is grass only on the living worlds.
    grows_ = terrain.solid() && (terrain.type() == PlanetType::Terran || terrain.type() == PlanetType::Ocean);
}

double Sward::mainGround(const Terrain& terrain, uint64_t planetSeed, const dvec3& dir, double rawH, double waterKm, double slope, double dry,
                         double bare) {
    // The same shares as the ground shader's (shadeLand in the planet renderer), but for the fine
    // noise of the snow line, which only moves it about.
    const Terrain::SurfaceLayers l = terrain.layers();
    const dvec3 seed = shaderSeed(planetSeed);
    const double fine = shaderNoise(dir * 75.0 + seed), blotch = shaderNoise(dir * 2.25 + seed);
    const double lat = std::fabs(dir.y), above0 = rawH - waterKm;
    const double rockSteep = smoothstep(l.rockSlope[0], l.rockSlope[1], slope);
    const double rockHigh = l.rockHeightKm[1] > 0 ? smoothstep(l.rockHeightKm[0], l.rockHeightKm[1], rawH) : 0.0;
    double snow = 0;
    if (l.snowWidthKm > 0) {
        const double line = l.snowLineKm - lat * lat * l.snowLineLatitude + fine * 0.3;
        snow = smoothstep(line - 0.1, line + l.snowWidthKm, rawH);
    }
    if (lat + fine * 0.03 > l.polarSnowLatitude - 0.004) snow = 1.0;
    const double inland = l.sea ? smoothstep(0.002, 0.01, waterKm) : 0.0;
    const double shoreKm = lerp(l.shoreKm, 0.0025, inland);
    const double shore = l.shoreKm > 0 ? 1.0 - smoothstep(0.0, shoreKm, above0) : 0.0;
    const double flats = std::max(l.flatsNoise[1] > 0 ? smoothstep(l.flatsNoise[0], l.flatsNoise[1], blotch + 0.5) : 0.0, smoothstep(0.2, 0.7, dry + 0.3 * fine));
    const double rock = std::max(std::max(rockSteep * l.rockSlopeShare, rockHigh), smoothstep(0.25, 0.75, bare + 0.3 * fine)) * (1.0 - snow);
    const double alt = std::max(l.shoreIsMaterial ? shore : 0.0, flats) * (1.0 - snow) * (1.0 - rock);
    return std::max(1.0 - snow - rock - alt, 0.0);
}

void Sward::fill(int face, int64_t pi, int64_t pj, std::vector<SwardTuft>& out) const {
    out.clear();
    const int n = kPatchCells;
    const double radiusKm = terrain_.radiusKm(), cell = kCellM / (radiusKm * 1000.0);
    // The heights of the corners of its cells.
    struct Node {
        dvec3 dir, posKm;
        double h = 0, water = 0;
        Terrain::Cover cover;
        bool inside = false;
    };
    Node nodes[kPatchCells + 1][kPatchCells + 1];
    bool any = false;
    for (int y = 0; y <= n; ++y)
        for (int x = 0; x <= n; ++x) {
            Node& nd = nodes[y][x];
            const double a = double(pi * n + x) * cell, b = double(pj * n + y) * cell;
            nd.inside = std::fabs(a) <= kPi / 4 && std::fabs(b) <= kPi / 4;
            if (!nd.inside) continue;
            nd.dir = cubeDirection(face, std::tan(a), std::tan(b));
            nd.cover = terrain_.cover(nd.dir, kMaxOctaves, nd.h, nd.water);
            nd.posKm = nd.dir * (radiusKm + nd.h);
            any = true;
        }
    if (!any) return;
    // The steepness the ground shader sees, from the corners two cells apart (its relief is smoothed so).
    auto slopeAt = [&](int x, int y) {
        const int x0 = std::max(x - 1, 0), x1 = std::min(x + 1, n), y0 = std::max(y - 1, 0), y1 = std::min(y + 1, n);
        const Node &l = nodes[y][x0], &r = nodes[y][x1], &d = nodes[y0][x], &u = nodes[y1][x];
        if (!l.inside || !r.inside || !d.inside || !u.inside) return 1.0;
        const dvec3 nrm = normalize(cross(r.posKm - l.posKm, u.posKm - d.posKm));
        return 1.0 - std::fabs(dot(nrm, nodes[y][x].dir));
    };
    // What only changes over metres is worked out at the corners and the middle of the patch: the
    // colour of the ground (for where the picture cannot give it), the claims of the gate and the
    // settlements.
    const FloraLook look = floraLook(seed_, terrain_.type());
    const dvec3 seed = shaderSeed(seed_);
    struct Coarse {
        float rgb[3] = {0, 0, 0};
        bool wild = false;
    };
    Coarse coarse[3][3];
    for (int cy = 0; cy < 3; ++cy)
        for (int cx = 0; cx < 3; ++cx) {
            const int x = cx * n / 2, y = cy * n / 2;
            const Node& nd = nodes[y][x];
            Coarse& c = coarse[cy][cx];
            if (!nd.inside) continue;
            terrain_.color(nd.dir, nd.h, slopeAt(x, y), c.rgb);
            // The planet-wide markings the ground shader lays over its colour.
            const double macro = shaderNoise(nd.dir * 6.0 + seed) + 0.6 * shaderNoise(nd.dir * 19.0 + dvec3(seed.y, seed.z, seed.x)) +
                                 0.4 * shaderNoise(nd.dir * 61.0 + dvec3(seed.z, seed.x, seed.y));
            const float k = float(std::clamp(1.0 + 0.55 * macro, 0.4, 1.7));
            for (float& v : c.rgb) v *= k;
            // On a strange world the grass is of the world's own colour, as bright as the ground.
            if (look.alien > 0) {
                const float lum = 0.3f * c.rgb[0] + 0.55f * c.rgb[1] + 0.15f * c.rgb[2];
                const float own = 0.3f * look.grass[0] + 0.55f * look.grass[1] + 0.15f * look.grass[2];
                for (int i = 0; i < 3; ++i) c.rgb[i] = 0.5f * c.rgb[i] + 0.5f * look.grass[i] * lum / std::max(own, 0.02f);
            }
            bool wild = !terrain_.settlements().under(nd.dir);
            if (wild) {
                const SettlementGround g = terrain_.settlements().groundAt(nd.dir);
                wild = g == SettlementGround::Wild || g == SettlementGround::Hedge;
            }
            if (wild && terrain_.hasSite() && length(nd.dir - terrain_.siteDir()) * radiusKm < terrain_.siteFlatKm() + 0.05) wild = false;
            c.wild = wild;
        }
    out.reserve(size_t(n * n));
    for (int y = 0; y < n; ++y)
        for (int x = 0; x < n; ++x) {
            const Node &p00 = nodes[y][x], &p10 = nodes[y][x + 1], &p01 = nodes[y + 1][x], &p11 = nodes[y + 1][x + 1];
            if (!p00.inside || !p10.inside || !p01.inside || !p11.inside) continue;
            const Coarse& c = coarse[(2 * y + 1) * 3 / (2 * n)][(2 * x + 1) * 3 / (2 * n)];
            if (!c.wild) continue;
            uint64_t k = hashCombine(seed_, 0x53574152ull, uint64_t(face), uint64_t(pi * n + x), uint64_t(pj * n + y));
            Rng rng(k);
            // Where in its cell, and the ground there, between the corners.
            const double u = rng.range(0.15, 0.85), v = rng.range(0.15, 0.85);
            const double h = lerp(lerp(p00.h, p10.h, u), lerp(p01.h, p11.h, u), v);
            const double water = std::max({p00.water, p10.water, p01.water, p11.water});
            if (std::min({p00.h, p10.h, p01.h, p11.h}) < water + 0.0003) continue;   // in the water or at its edge
            const dvec3 bottom = p00.dir + (p10.dir - p00.dir) * u, top = p01.dir + (p11.dir - p01.dir) * u;
            const dvec3 dir = normalize(bottom + (top - bottom) * v);
            dvec3 nrm = normalize(cross(p10.posKm - p00.posKm + p11.posKm - p01.posKm, p01.posKm - p00.posKm + p11.posKm - p10.posKm));
            if (dot(nrm, dir) < 0) nrm = -nrm;
            const double localSlope = 1.0 - dot(nrm, dir);
            const double dry = 0.25 * (p00.cover.dry + p10.cover.dry + p01.cover.dry + p11.cover.dry);
            const double bare = 0.25 * (p00.cover.bare + p10.cover.bare + p01.cover.bare + p11.cover.bare);
            const double forest = 0.25 * (p00.cover.forest + p10.cover.forest + p01.cover.forest + p11.cover.forest);
            const double slope = 0.25 * (slopeAt(x, y) + slopeAt(x + 1, y) + slopeAt(x, y + 1) + slopeAt(x + 1, y + 1));
            const double main = mainGround(terrain_, seed_, dir, h, water, slope, dry, bare);
            // It thins out where the ground turns to another, and is gone well before; it thins on
            // ground too steep to hold it and under the shade of the woods.
            double grow = smoothstep(0.35, 0.75, main) * (1.0 - smoothstep(0.35, 0.6, localSlope)) * (1.0 - 0.35 * forest);
            grow *= 0.75 + 0.5 * rng.uniform();
            if (grow < 0.12) continue;
            SwardTuft t;
            t.posKm = dir * (radiusKm + h - 0.00004);   // its foot a little in the ground
            t.normal = nrm;
            // The colour between the corners of the patch.
            const double fx = (x + u) / n, fy = (y + v) / n;
            const int cx = fx < 0.5 ? 0 : 1, cy = fy < 0.5 ? 0 : 1;
            const double tx = fx * 2.0 - cx, ty = fy * 2.0 - cy;
            for (int i = 0; i < 3; ++i)
                t.rgb[i] = float(lerp(lerp(coarse[cy][cx].rgb[i], coarse[cy][cx + 1].rgb[i], tx), lerp(coarse[cy + 1][cx].rgb[i], coarse[cy + 1][cx + 1].rgb[i], tx), ty));
            // Taller in some patches some metres across, cropped short in others.
            const double tall = 0.65 + 0.9 * smoothstep(0.3, 0.72, noiseTableAt(t.posKm * 2.5));
            t.heightM = float(std::min(grow, 1.0) * (0.2 + 0.15 * (1.0 - dry)) * tall);
            t.dry = float(saturate(smoothstep(0.1, 0.6, dry) + 0.6 * (1.0 - smoothstep(0.35, 0.8, main))));
            t.heading = float(rng.uniform() * 2.0 * kPi);
            t.seed = float(rng.uniform());
            out.push_back(t);
        }
}

bool Sward::update(const dvec3& dir, int budget) {
    if (!grows_) return true;
    const double radiusM = terrain_.radiusKm() * 1000.0, patchM = kCellM * kPatchCells;
    // Forget what is far behind.
    for (auto it = patches_.begin(); it != patches_.end();) {
        if (length(it->second.middle - dir) * radiusM > kRangeM * 1.5 + patchM) {
            it = patches_.erase(it);
            ++revision_;
        } else ++it;
    }
    int face;
    double a, b;
    wildFaceAngles(dir, face, a, b);
    const double cell = kCellM / radiusM, patch = cell * kPatchCells;
    const int64_t ci = int64_t(std::floor(a / patch)), cj = int64_t(std::floor(b / patch)), reach = int64_t(std::ceil(kRangeM / patchM)) + 1;
    bool done = true;
    // The nearest first, ring after ring.
    for (int64_t r = 0; r <= reach; ++r)
        for (int64_t di = -r; di <= r; ++di)
            for (int64_t dj = -r; dj <= r; ++dj) {
                if (std::max(std::llabs(di), std::llabs(dj)) != r) continue;
                // The middle of the patch within reach.
                const double mi = (double(ci + di) + 0.5) * patch - a, mj = (double(cj + dj) + 0.5) * patch - b;
                if (std::sqrt(mi * mi + mj * mj) * radiusM > kRangeM + patchM * 0.75) continue;
                const uint64_t key = patchKey(face, ci + di, cj + dj);
                if (patches_.count(key)) continue;
                if (budget <= 0) {
                    done = false;
                    continue;
                }
                --budget;
                Patch p;
                fill(face, ci + di, cj + dj, p.tufts);
                const double ma = (double(ci + di) + 0.5) * patch, mb = (double(cj + dj) + 0.5) * patch;
                p.middle = cubeDirection(face, std::tan(std::clamp(ma, -kPi / 4, kPi / 4)), std::tan(std::clamp(mb, -kPi / 4, kPi / 4)));
                patches_.emplace(key, std::move(p));
                ++revision_;
            }
    return done;
}

void Sward::visit(const std::function<void(const SwardTuft&)>& each) const {
    for (const auto& [key, p] : patches_)
        for (const SwardTuft& t : p.tufts) each(t);
}

void Sward::visitPatches(const std::function<void(const dvec3& middle, const std::vector<SwardTuft>& tufts)>& each) const {
    for (const auto& [key, p] : patches_) each(p.middle, p.tufts);
}

size_t Sward::tufts() const {
    size_t n = 0;
    for (const auto& [key, p] : patches_) n += p.tufts.size();
    return n;
}

}  // namespace wx
