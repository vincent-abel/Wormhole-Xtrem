#include "planet/terrain.h"

#include <algorithm>
#include <cmath>
#include <mutex>
#include <numeric>

#include "core/hash.h"
#include "planet/site.h"

namespace wx {

namespace {

double sq(double x) { return x * x; }
double fade(double t) { return t * t * t * (t * (t * 6 - 15) + 10); }
double grad(int h, double x, double y, double z) {
    h &= 15;
    double u = h < 8 ? x : y;
    double v = h < 4 ? y : (h == 12 || h == 14 ? x : z);
    return ((h & 1) ? -u : u) + ((h & 2) ? -v : v);
}
void mixRgb(float out[3], const float a[3], const float b[3], double t) {
    float f = float(saturate(t));
    for (int i = 0; i < 3; ++i) out[i] = a[i] + (b[i] - a[i]) * f;
}

// Smooth maximum of a and b, rounded over about k.
double smoothMax(double a, double b, double k) { return 0.5 * (a + b + std::sqrt(sq(a - b) + k * k)); }

double unitFrom(uint64_t& k) {
    k = mix64(k + 0x9E3779B97F4A7C15ull);
    return double(k >> 11) * (1.0 / 9007199254740992.0);
}

}  // namespace

struct Terrain::SettlementPlan {
    std::once_flag once;
    SettlementMap map;
};

// The land of each kind of world, a little different on each planet: some are rugged, some flat.
Terrain::Shape Terrain::landShape(PlanetType type, uint64_t seed) {
    Shape s;
    auto vary = [&](double lo, double hi) { return lo + (hi - lo) * unitFrom(seed); };
    switch (type) {
        case PlanetType::Terran:
            s.mountainKm = vary(1.8, 2.8); s.mountainShare = vary(0.25, 0.6);
            s.plainKm = 0.15; s.hillKm = vary(0.7, 1.2);
            s.plateauKm = vary(0.3, 0.55); s.plateauSteps = 2.5; s.plateauShare = vary(0.1, 0.35);
            s.canyonKm = 0.45; s.canyonShare = vary(0.3, 0.6);
            break;
        case PlanetType::Ocean:
            s.mountainKm = vary(1.6, 2.6); s.mountainShare = vary(0.2, 0.45);
            s.plainKm = 0.08; s.hillKm = 0.6;
            s.canyonKm = 0.3; s.canyonShare = 0.3;
            break;
        case PlanetType::Desert:
            s.mountainKm = vary(1.3, 2.2); s.mountainShare = vary(0.15, 0.4);
            s.plainKm = 0.08; s.hillKm = 0.5;
            s.plateauKm = vary(0.25, 0.4); s.plateauSteps = 4.0; s.plateauShare = vary(0.35, 0.6);
            s.canyonKm = vary(0.7, 1.2); s.canyonShare = vary(0.35, 0.6); s.canyonFloor = true;
            s.duneKm = 0.09;
            break;
        case PlanetType::Ice:
            s.mountainKm = vary(1.2, 2.0); s.mountainShare = vary(0.25, 0.5);
            s.plainKm = 0.06; s.hillKm = 0.35;
            s.glacierKm = 0.5;
            break;
        case PlanetType::Barren:
            s.mountainKm = vary(1.0, 1.8); s.mountainShare = vary(0.1, 0.3);
            s.plainKm = 0.1; s.hillKm = 0.5;
            s.craterShare = vary(0.4, 0.7); s.scarpKm = vary(0.3, 0.6);
            s.volcanoKm = vary(1.5, 3.0);
            break;
        case PlanetType::Lava:
            s.mountainKm = vary(1.0, 1.6); s.mountainShare = vary(0.15, 0.3);
            s.plainKm = 0.06; s.hillKm = 0.4;
            s.scarpKm = 0.25; s.volcanoKm = vary(3.0, 5.0);
            break;
        default:
            break;
    }
    return s;
}

Terrain::Terrain(const Planet& planet)
    : radius_(planet.radiusKm), type_(planet.type), tempK_(planet.tempK), settlements_(std::make_shared<SettlementPlan>()), planet_(planet) {
    Rng rng(hashCombine(planet.seed, 0x7E44A1ull));
    std::array<uint8_t, 256> p;
    std::iota(p.begin(), p.end(), uint8_t(0));
    for (int i = 255; i > 0; --i) std::swap(p[size_t(i)], p[size_t(rng.rangeInt(0, i))]);
    for (int i = 0; i < 512; ++i) perm_[size_t(i)] = p[size_t(i & 255)];
    offset_ = {rng.range(-50, 50), rng.range(-50, 50), rng.range(-50, 50)};
    for (float& t : tint_) t = float(rng.range(0.85, 1.15));
    wind_ = normalize(dvec3(rng.range(-1, 1), rng.range(-0.3, 0.3), rng.range(-1, 1)));
    seed_ = planet.seed;

    sea_ = type_ == PlanetType::Terran || type_ == PlanetType::Ocean || type_ == PlanetType::Lava;
    seaBias_ = 0.0;
    switch (type_) {
        case PlanetType::Terran: seaBias_ = rng.range(-0.12, 0.08); break;
        case PlanetType::Ocean: seaBias_ = rng.range(-0.55, -0.35); break;
        case PlanetType::Lava: seaBias_ = rng.range(0.1, 0.3); break;
        default: break;
    }
    shape_ = landShape(type_, hashCombine(planet.seed, 0x5EA1F0ull));
    // Stop subdividing when a chunk edge is about 64 m, i.e. 2 m between vertices.
    maxLevel_ = solid() ? std::clamp(int(std::ceil(std::log2(2.0 * radius_ / 0.064))), 4, kMaxOctaves - 5) : 6;

    if (planet.gate && solid()) {
        // The site: somewhere away from the poles, on dry land where there is a sea.
        dvec3 chosen(1, 0, 0);
        double height = 0;
        for (int attempt = 0; attempt < 200; ++attempt) {
            chosen = normalize(dvec3(rng.range(-1, 1), rng.range(-0.6, 0.6), rng.range(-1, 1)));
            height = naturalHeight(chosen, 14);
            if (!sea_ || height > 0.15) break;
        }
        siteDir_ = chosen;
        siteHeight_ = sea_ ? std::max(height, 0.15) : height;
        // Room for the largest city (site.h), whatever its era.
        siteFlatKm_ = planet.city ? 3.9 : 0.15;
        siteBlendKm_ = planet.city ? 6.5 : 0.7;
        site_ = true;
    }
}

const SettlementMap& Terrain::settlements() const {
    std::call_once(settlements_->once, [this] {
        std::vector<Settlement> list;
        Settlement gate;
        gate.dir = siteDir_;
        gate.heightKm = siteHeight_;
        gate.flatKm = siteFlatKm_;
        gate.blendKm = siteBlendKm_;
        gate.kind = SettlementKind::Metropolis;
        gate.gate = true;
        gate.seed = planet_.seed;
        if (site_ && planet_.city) {
            const CivilizationProfile civ = classifyPlanet(planet_);
            gate.radiusM = float(cityRadiusM(civ.era, civ.state));
            list.push_back(gate);
        }
        const GroundHeight height = [this](const dvec3& dir, int octaves) { return naturalHeight(dir, octaves); };
        std::vector<Settlement> planned = planSettlements(planet_, radius_, sea_, site_ ? &gate : nullptr, height);
        list.insert(list.end(), planned.begin(), planned.end());
        settlements_->map = SettlementMap(std::move(list), radius_);
    });
    return settlements_->map;
}

dvec3 Terrain::siteEast() const { return normalize(cross(dvec3(0, 1, 0), siteDir_)); }
dvec3 Terrain::siteNorth() const { return cross(siteDir_, siteEast()); }

double Terrain::noise(const dvec3& p) const {
    double fx = std::floor(p.x), fy = std::floor(p.y), fz = std::floor(p.z);
    int X = int(int64_t(fx) & 255), Y = int(int64_t(fy) & 255), Z = int(int64_t(fz) & 255);
    double x = p.x - fx, y = p.y - fy, z = p.z - fz;
    double u = fade(x), v = fade(y), w = fade(z);
    int A = perm_[size_t(X)] + Y, AA = perm_[size_t(A)] + Z, AB = perm_[size_t(A + 1)] + Z;
    int B = perm_[size_t(X + 1)] + Y, BA = perm_[size_t(B)] + Z, BB = perm_[size_t(B + 1)] + Z;
    double x1 = lerp(grad(perm_[size_t(AA)], x, y, z), grad(perm_[size_t(BA)], x - 1, y, z), u);
    double x2 = lerp(grad(perm_[size_t(AB)], x, y - 1, z), grad(perm_[size_t(BB)], x - 1, y - 1, z), u);
    double x3 = lerp(grad(perm_[size_t(AA + 1)], x, y, z - 1), grad(perm_[size_t(BA + 1)], x - 1, y, z - 1), u);
    double x4 = lerp(grad(perm_[size_t(AB + 1)], x, y - 1, z - 1), grad(perm_[size_t(BB + 1)], x - 1, y - 1, z - 1), u);
    return lerp(lerp(x1, x2, v), lerp(x3, x4, v), w);
}

void Terrain::fbm(dvec3 p, int octaves, double gain, double* sums) const {
    double amp = 1;
    sums[0] = 0;
    for (int i = 0; i < octaves; ++i) {
        sums[i + 1] = sums[i] + amp * noise(p);
        p = p * 2.0 + dvec3(17.3, 9.1, 5.7);
        amp *= gain;
    }
}

double Terrain::fbm(dvec3 p, int octaves, double gain) const {
    double sums[kMaxOctaves + 1];
    fbm(p, octaves, gain, sums);
    return sums[octaves];
}

void Terrain::ridged(dvec3 p, int octaves, double gain, double* sums) const {
    // Sharp crests where the noise crosses zero; each octave is weighted by the ones before it, so that
    // the detail gathers on the crests and the valleys between them stay smooth, as erosion leaves them.
    double amp = 1, weight = 1;
    sums[0] = 0;
    for (int i = 0; i < octaves; ++i) {
        double n = std::max(1.0 - std::fabs(noise(p)) * 1.3, 0.0);
        n *= n * weight;
        if (i > 0) weight = smoothstep(0.0, 1.0, n * 1.5);
        sums[i + 1] = sums[i] + amp * n;
        p = p * 2.0 + dvec3(3.1, 27.7, 11.9);
        amp *= gain;
    }
}

double Terrain::flatten(const dvec3& dir, double h) const {
    h = settlements().flatten(dir, h);
    if (!site_) return h;
    // Level ground around the gate, easing back into the natural relief.
    const double distanceKm = length(dir - siteDir_) * radius_;
    if (distanceKm >= siteBlendKm_) return h;
    return lerp(siteHeight_, h, smoothstep(siteFlatKm_, siteBlendKm_, distanceKm));
}

double Terrain::rawHeight(const dvec3& dir, int octaves) const { return flatten(dir, naturalHeight(dir, octaves)); }

void Terrain::rawHeights(const dvec3& dir, const int* octaves, int count, double* out) const {
    naturalHeights(dir, octaves, count, out);
    for (int i = 0; i < count; ++i) out[i] = flatten(dir, out[i]);
}

double Terrain::naturalHeight(const dvec3& dir, int octaves) const {
    double h;
    naturalHeights(dir, &octaves, 1, &h);
    return h;
}

Terrain::Regions Terrain::regionsAt(const dvec3& dir) const {
    Regions r;
    const Shape& s = shape_;
    const dvec3 p = dir * 1.7 + offset_;
    // A warp, so that the borders of the regions wind instead of following the lattice of the noise;
    // the relief itself is drawn with a gentler one, which would otherwise stretch it out of shape.
    const dvec3 warp(noise(p * 1.9 + dvec3(4.1, 0.7, 9.3)), noise(p * 1.9 + dvec3(8.2, 3.3, 1.9)), noise(p * 1.9 + dvec3(2.6, 7.4, 5.1)));
    r.q = p + warp * 0.08;
    const dvec3 q = p + warp * 0.3;
    double belt = 0;
    if (s.mountainKm > 0) {
        // The ranges run along the lines where a coarse noise crosses zero: long winding belts, broken
        // into chains by a second noise.
        belt = 1.0 - std::fabs(noise(q * 1.3 + dvec3(11, 3, 7))) * 7.0;
        const double chain = noise(q * 3.1 + dvec3(1, 17, 5)) * 2.0 + s.mountainShare - 0.3;
        belt += chain;
        r.mountains = smoothstep(0.35, 0.95, belt);
    }
    // Hills on their own, and the foothills round the ranges.
    r.hills = std::max(smoothstep(-0.15, 0.2, noise(q * 2.3 + dvec3(6, 1, 12))), smoothstep(-0.3, 0.35, belt) * 0.8);
    if (s.plateauShare > 0)
        r.plateau = smoothstep(0.0, 0.12, noise(q * 1.7 + dvec3(14, 5, 3)) + s.plateauShare - 0.35) * smoothstep(0.3, 0.0, belt);
    if (s.canyonShare > 0) r.canyon = smoothstep(0.0, 0.15, noise(q * 2.0 + dvec3(2, 9, 16)) + s.canyonShare - 0.35) * smoothstep(0.4, 0.0, belt);
    r.moisture = std::clamp(noise(q * 1.2 + dvec3(19, 4, 8)) * 2.6, -1.0, 1.0);
    r.special = smoothstep(-0.05, 0.12, noise(q * 1.5 + dvec3(7, 21, 2)));
    return r;
}

void Terrain::naturalHeights(const dvec3& dir, const int* octaves, int count, double* out) const {
    if (!solid()) {
        for (int i = 0; i < count; ++i) out[i] = 0.0;
        return;
    }
    int most = 1;
    for (int i = 0; i < count; ++i) most = std::max(most, std::clamp(octaves[i], 1, kMaxOctaves));
    const Shape& s = shape_;
    const Regions r = regionsAt(dir);
    const dvec3& q = r.q;
    const dvec3 pos = dir * radius_;
    // Each part of the relief starts at its own size: one of base frequency f (2^k times that of the
    // continents) takes its first octave with the k + 1-th of the continents, so that a chunk gets the
    // same sizes of every part.
    double continents[7], fine[kMaxOctaves + 1], ridges[17], steps[7], valleys[7];
    fbm(q, std::min(most, 6), 0.5, continents);
    if (most > 6) fbm(q * 64.0, most - 6, 0.62, fine);
    // The ranges: ridged noise, whose finer octaves are weighted by the coarser ones, so that the
    // valleys stay smooth and the crests break into peaks; their own warp bends the crests.
    const int ridgeOctaves = std::min(most - 6, 16);
    if (r.mountains > 0 && ridgeOctaves > 0) {
        dvec3 m = q * 48.0 + dvec3(5, 13, 2);
        m += dvec3(noise(m * 0.5), noise(m * 0.5 + dvec3(7.7, 1.3, 4.4)), noise(m * 0.5 + dvec3(3.1, 9.9, 6.2))) * 0.5;
        ridged(m, ridgeOctaves, 0.6, ridges);
    }
    const int stepOctaves = std::min(most - 4, 6);
    if (r.plateau > 0 && stepOctaves > 0) fbm(q * 16.0 + dvec3(9, 2, 14), stepOctaves, 0.42, steps);
    const int valleyOctaves = std::min(most - 3, 6);
    if (r.canyon > 0 && valleyOctaves > 0) fbm(q * 8.0 + dvec3(3, 8, 1), valleyOctaves, 0.42, valleys);
    // Features of a given size in km, shown once the mesh has a few vertices across them.
    auto weight = [&](int o, double km) { return saturate(double(o) - (5.0 + std::log2(radius_ / (4.0 * km)))); };
    // Single features: volcanoes, and the long cliffs of the old plains.
    const double volcano = s.volcanoKm > 0 ? s.volcanoKm * cones(pos, 450.0, 0.6, 31) : 0.0;
    const double scarp = s.scarpKm > 0 ? s.scarpKm * smoothstep(-0.012, 0.012, noise(q * 6.0 + dvec3(4, 4, 9))) : 0.0;
    for (int i = 0; i < count; ++i) {
        const int o = std::clamp(octaves[i], 1, kMaxOctaves);
        const double base = (continents[std::min(o, 6)] * 0.6 + seaBias_) * 5.0;
        double h = base;
        // The ranges stand on the land; under a sea only their tops break through, as islands.
        const double land = sea_ ? smoothstep(-1.5, 0.3, base) : 1.0;
        const double m = r.mountains * land;
        if (m > 0 && o > 6) {
            double range = s.mountainKm * m * (0.35 * m + 0.6 * ridges[std::min(o - 6, ridgeOctaves)] * (0.3 + 0.7 * m));
            // On an ice world the glaciers fill the valleys between the crests.
            if (s.glacierKm > 0) range = lerp(range, smoothMax(range, s.mountainKm * m * (0.5 * m + 0.6) - s.glacierKm, 0.15), r.special);
            h += range;
        }
        if (o > 6) {
            const double rough = s.plainKm + s.hillKm * r.hills * (1.0 - r.mountains) + 0.04 * s.mountainKm * r.mountains;
            h += fine[o - 6] * rough * (s.glacierKm > 0 ? 1.0 - 0.6 * r.special : 1.0);
        }
        // Plateaus and mesas: steps of the noise with flat tops and steep risers.
        if (r.plateau > 0 && o > 4) {
            const double x = steps[std::min(o - 4, stepOctaves)] * s.plateauSteps + 0.4;
            const double floorX = std::floor(x);
            const double t = floorX + smoothstep(0.88, 1.0, x - floorX);
            h += s.plateauKm * r.plateau * land * std::max(t, 0.0);
        }
        // Canyons, or river valleys that end at the sea.
        if (r.canyon > 0 && o > 3) {
            const double v = std::fabs(valleys[std::min(o - 3, valleyOctaves)]);
            const double cut = s.canyonFloor ? 1.0 - smoothstep(0.02, 0.05, v) : sq(1.0 - smoothstep(0.0, 0.06, v));
            double depth = s.canyonKm * r.canyon * cut;
            if (sea_) depth = std::min(depth, std::max(h - 0.02, 0.0) * 0.8);
            h -= depth;
        }
        h += volcano + scarp * (1.0 - r.mountains);
        if (s.craterShare > 0 && r.special > 0) {
            double c = 0.1 * craters(pos, 160.0, s.craterShare, 21);
            if (const double w = weight(o, 30.0); w > 0) c += w * 0.2 * craters(pos, 32.0, s.craterShare + 0.2, 22);
            h += c * r.special;
        }
        // Plains of cooled lava, flat and low, round the seas of a lava world.
        if (type_ == PlanetType::Lava) h = lerp(h, 0.08 + 0.15 * (h - 0.08), r.special * smoothstep(-0.2, 0.3, base) * 0.85);
        out[i] = h + groundRelief(dir, r, o);
    }
}

// Bowls with a raised rim, one at most in each cell of a grid `cellKm` across, of every size up
// to about a third of the cell.
double Terrain::craters(const dvec3& posKm, double cellKm, double chance, uint64_t salt) const {
    const dvec3 q = posKm / cellKm;
    const double fx = std::floor(q.x), fy = std::floor(q.y), fz = std::floor(q.z);
    double h = 0;
    for (int dz = -1; dz <= 1; ++dz)
        for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx) {
                const int64_t cx = int64_t(fx) + dx, cy = int64_t(fy) + dy, cz = int64_t(fz) + dz;
                uint64_t k = hashCombine(seed_, salt, uint64_t(cx), uint64_t(cy), uint64_t(cz));
                auto unit = [&]() { k = mix64(k + 0x9E3779B97F4A7C15ull); return double(k >> 11) * (1.0 / 9007199254740992.0); };
                if (unit() > chance) continue;
                const dvec3 centre(double(cx) + unit(), double(cy) + unit(), double(cz) + unit());
                const double r = 0.12 + 0.36 * unit() * unit(), x = length(q - centre) / r;
                if (x > 2.2) continue;
                const double fresh = 0.4 + 0.6 * unit();
                const double depth = 0.18 * r * cellKm * fresh, rim = 0.05 * r * cellKm * fresh;
                h += x < 1.0 ? depth * (x * x - 1.0) + rim * x * x * x * x : rim * std::exp(-sq((x - 1.0) / 0.45));
            }
    return h;
}

double Terrain::cones(const dvec3& posKm, double cellKm, double chance, uint64_t salt) const {
    const dvec3 q = posKm / cellKm;
    const double fx = std::floor(q.x), fy = std::floor(q.y), fz = std::floor(q.z);
    double h = 0;
    for (int dz = -1; dz <= 1; ++dz)
        for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx) {
                const int64_t cx = int64_t(fx) + dx, cy = int64_t(fy) + dy, cz = int64_t(fz) + dz;
                uint64_t k = hashCombine(seed_, salt, uint64_t(cx), uint64_t(cy), uint64_t(cz));
                if (unitFrom(k) > chance) continue;
                // The cone stands on the ground below a point of the cell, if that is near enough to stay
                // within reach of the cells round every point it covers.
                dvec3 centre(double(cx) + unitFrom(k), double(cy) + unitFrom(k), double(cz) + unitFrom(k));
                const double ground = radius_ / cellKm, off = length(centre) - ground;
                if (std::fabs(off) > 0.5) continue;
                centre = centre * (ground / (ground + off));
                const double r = 0.12 + 0.25 * unitFrom(k), x = length(q - centre) / r;
                if (x >= 1.0) continue;
                // Steep near the top, spreading out at the foot; a crater in the summit.
                const double tall = 0.4 + 0.6 * unitFrom(k);
                h += tall * (std::pow(1.0 - x, 2.2) - 0.25 * smoothstep(0.1, 0.0, x));
            }
    return h;
}

double Terrain::groundRelief(const dvec3& dir, const Regions& r, int octaves) const {
    if (!solid() || octaves < 10) return 0.0;
    const dvec3 pos = dir * radius_;
    // A feature `km` across shows once the mesh has a few vertices along it.
    auto weight = [&](double km) { return saturate(double(octaves) - (5.0 + std::log2(radius_ / (4.0 * km)))); };
    auto ridge = [&](double n) { return sq(1.0 - std::fabs(n)); };
    double h = 0, w = 0;
    switch (type_) {
        case PlanetType::Desert: {
            // Seas of great dunes, and fields of smaller ones across the wind between flats of hard ground.
            const double field = std::max(smoothstep(-0.25, 0.35, noise(pos / 4.0 + offset_)) * (1.0 - r.plateau), r.special);
            if ((w = weight(1.6)) > 0) {
                dvec3 q = pos / 1.6 + offset_ * 0.5;
                q += dvec3(noise(q * 0.2), noise(q * 0.21 + dvec3(3, 7, 1)), noise(q * 0.19 + dvec3(5, 2, 8))) * 1.2;
                q += wind_ * (dot(q, wind_) * 1.4);
                h += w * shape_.duneKm * r.special * (1.0 - r.mountains) * ridge(noise(q));
            }
            if ((w = weight(0.35)) > 0) {
                dvec3 q = pos / 0.35 + offset_;
                q += dvec3(noise(q * 0.31), noise(q * 0.29 + dvec3(7, 1, 3)), noise(q * 0.33 + dvec3(2, 9, 5))) * 0.8;
                q += wind_ * (dot(q, wind_) * 1.6);
                h += w * field * 0.024 * ridge(noise(q));
            }
            if ((w = weight(0.07)) > 0) {
                dvec3 q = pos / 0.07 + offset_ * 3.0;
                q += wind_ * (dot(q, wind_) * 1.2);
                h += w * (0.3 + 0.7 * field) * 0.0035 * ridge(noise(q));
            }
            // Badlands: gullies cut into the hills.
            if ((w = weight(0.5)) > 0) h -= w * 0.03 * r.hills * (1.0 - field) * ridge(noise(pos / 0.5 + offset_ * 1.5));
            if ((w = weight(1.6)) > 0) h += w * 0.03 * noise(pos / 1.6 + offset_ * 2.0);
            break;
        }
        case PlanetType::Barren:
            if ((w = weight(2.0)) > 0) h += w * (0.12 * noise(pos / 2.0 + offset_) + 1.5 * craters(pos, 2.4, 0.45, 1));
            if ((w = weight(0.5)) > 0) h += w * 1.5 * (craters(pos, 0.6, 0.85, 2) + craters(pos, 0.35, 0.7, 7));
            if ((w = weight(0.12)) > 0) h += w * 1.3 * (craters(pos, 0.14, 0.85, 3) + craters(pos, 0.08, 0.7, 8));
            if ((w = weight(0.03)) > 0) h += w * (craters(pos, 0.035, 0.5, 4) + 0.0012 * noise(pos / 0.03));
            break;
        case PlanetType::Ice:
            // Pressure ridges, broken blocks, drifts, and the crevasses of the glaciers.
            if ((w = weight(0.6)) > 0) h += w * 0.06 * sq(ridge(noise(pos / 0.6 + offset_)));
            if ((w = weight(0.15)) > 0) h += w * 0.01 * ridge(noise(pos / 0.15 + offset_ * 2.0));
            if ((w = weight(1.5)) > 0) h += w * craters(pos, 1.8, 0.25, 5);
            if ((w = weight(0.25)) > 0) {
                dvec3 q = pos / 0.25 + offset_ * 4.0;
                q += wind_ * (dot(q, wind_) * 3.0);
                h -= w * 0.012 * r.special * smoothstep(0.06, 0.0, std::fabs(noise(q)));
            }
            if ((w = weight(0.03)) > 0) {
                dvec3 q = pos / 0.03;
                q += wind_ * (dot(q, wind_) * 2.0);
                h += w * 0.0008 * noise(q);
            }
            break;
        case PlanetType::Lava:
            // Tongues of cooled flows, and small vents.
            if ((w = weight(0.25)) > 0) h += w * 0.009 * ridge(noise(pos / 0.25 + offset_));
            if ((w = weight(0.4)) > 0) h += w * craters(pos, 0.5, 0.3, 6) * 0.7;
            if ((w = weight(0.05)) > 0) h += w * 0.0015 * noise(pos / 0.05);
            break;
        default: {
            // Rolling hills, and rock that breaks through on their tops, more of it in the mountains.
            const double rocky = smoothstep(0.1, 0.5, noise(pos / 2.0)) + r.mountains;
            if ((w = weight(1.4)) > 0) h += w * (0.03 + 0.03 * r.hills) * noise(pos / 1.4 + offset_);
            if ((w = weight(0.4)) > 0) h += w * (0.01 + 0.012 * r.hills) * noise(pos / 0.4 + offset_ * 2.0);
            if ((w = weight(0.25)) > 0) h += w * 0.0035 * sq(ridge(noise(pos / 0.25 + offset_ * 3.0))) * rocky;
            break;
        }
    }
    return h;
}

double Terrain::surfaceHeight(const dvec3& dir, int octaves) const {
    double h = rawHeight(dir, octaves);
    return sea_ ? std::max(h, 0.0) : h;
}

void Terrain::color(const dvec3& dir, double rawH, double slope, float rgb[3]) const {
    Cover cover;
    color(dir, rawH, slope, rgb, cover);
}

Terrain::Cover Terrain::cover(const dvec3& dir, double rawH) const {
    Cover cover;
    float rgb[3];
    color(dir, rawH, 0.0, rgb, cover);
    return cover;
}

void Terrain::color(const dvec3& dir, double rawH, double slope, float rgb[3], Cover& cover) const {
    cover = {};
    const double latitude = std::fabs(dir.y);
    const double patch = noise(dir * 9.0 + offset_) * 0.5 + 0.5;
    const double fine = noise(dir * 300.0 + offset_) * 0.5 + 0.5;
    const double h = sea_ ? std::max(rawH, 0.0) : rawH;
    if (!solid()) {
        // The terrain is given in the planet's own frame, whose y axis is its pole.
        const double north = dir.y;
        double swirl = fbm(dir * 3.0 + offset_, 4, 0.5) * 0.12;
        double band = std::sin((north + swirl) * 22.0 + offset_.x) * 0.5 + 0.5;
        double band2 = std::sin((north + swirl * 0.5) * 61.0 + offset_.y) * 0.5 + 0.5;
        const float gasA[3] = {0.80f, 0.62f, 0.42f}, gasB[3] = {0.55f, 0.36f, 0.24f}, gasC[3] = {0.93f, 0.86f, 0.72f};
        const float iceA[3] = {0.35f, 0.62f, 0.80f}, iceB[3] = {0.22f, 0.42f, 0.72f}, iceC[3] = {0.62f, 0.85f, 0.90f};
        const bool gas = type_ == PlanetType::GasGiant;
        float tmp[3];
        mixRgb(tmp, gas ? gasA : iceA, gas ? gasB : iceB, band);
        mixRgb(rgb, tmp, gas ? gasC : iceC, band2 * (gas ? 0.45 : 0.25));
        return;
    }
    const Regions r = regionsAt(dir);
    // How high the ground stands in its range, from the foothills to the peaks.
    const double heights = r.mountains * smoothstep(1.2, 3.4, h);
    switch (type_) {
        case PlanetType::Terran:
        case PlanetType::Ocean: {
            const float lush[3] = {0.17f, 0.37f, 0.10f}, meadow[3] = {0.28f, 0.40f, 0.14f}, forest[3] = {0.07f, 0.22f, 0.07f};
            const float savanna[3] = {0.47f, 0.44f, 0.22f}, scrub[3] = {0.44f, 0.34f, 0.22f}, sand[3] = {0.76f, 0.64f, 0.42f};
            const float tundra[3] = {0.36f, 0.37f, 0.27f}, alpine[3] = {0.32f, 0.30f, 0.26f}, steppe[3] = {0.42f, 0.44f, 0.23f};
            // Warm near the equator and low, cold towards the poles and high up; the tropics are dry.
            const double warmth = 1.0 - latitude * sq(latitude) * 1.15 - h * 0.12 + (patch - 0.5) * 0.15;
            const double forestPatch = noise(dir * 60.0 + offset_) + 0.5;
            const double wet = r.moisture - smoothstep(0.65, 0.95, warmth) * 0.45 + (patch - 0.5) * 0.4;
            const double woods = smoothstep(-0.1, 0.5, wet + (forestPatch - 0.5) * 0.9) * smoothstep(0.15, 0.35, warmth) * (1.0 - heights);
            const double dryness = smoothstep(-0.15, -0.6, wet);
            const double desert = smoothstep(-0.55, -0.95, wet) * smoothstep(0.5, 0.8, warmth);
            const double cold = smoothstep(0.3, 0.0, warmth);
            float tmp[3];
            mixRgb(tmp, meadow, lush, patch * 1.4 - 0.2);
            mixRgb(rgb, tmp, forest, woods);
            mixRgb(tmp, rgb, steppe, r.plateau * 0.6);
            mixRgb(rgb, tmp, savanna, dryness);
            mixRgb(tmp, rgb, scrub, dryness * r.hills * 0.7 + r.canyon * dryness * 0.3);
            mixRgb(rgb, tmp, sand, desert);
            mixRgb(tmp, rgb, tundra, cold);
            mixRgb(rgb, tmp, alpine, heights);
            cover.forest = float(woods * (1.0 - cold) * (1.0 - desert));
            cover.dry = float(saturate(desert + dryness * 0.35 * (r.hills + r.canyon)));
            cover.bare = float(r.mountains * smoothstep(2.6, 3.6, h));
            break;
        }
        case PlanetType::Desert: {
            const float sand[3] = {0.80f, 0.60f, 0.36f}, red[3] = {0.60f, 0.30f, 0.18f}, pale[3] = {0.86f, 0.72f, 0.50f};
            const float varnish[3] = {0.36f, 0.24f, 0.17f}, ochre[3] = {0.72f, 0.46f, 0.24f};
            float tmp[3];
            mixRgb(tmp, sand, red, patch * 1.2 + h * 0.06);
            // Layers of rock in the walls of the mesas, canyons and mountains.
            const double strata = std::sin(h * 26.0 + noise(dir * 40.0 + offset_) * 2.0) * 0.5 + 0.5;
            const double walls = std::max(r.plateau, std::max(r.canyon, r.mountains)) * smoothstep(0.15, 0.45, slope);
            mixRgb(rgb, tmp, strata > 0.5 ? ochre : varnish, walls * 0.7 * std::fabs(strata - 0.5) * 2.0);
            mixRgb(tmp, rgb, varnish, heights * 0.6 + r.plateau * (1.0 - r.special) * 0.25);
            mixRgb(rgb, tmp, pale, r.special * (1.0 - r.mountains));
            cover.dry = float((1.0 - r.special) * smoothstep(0.3, 0.8, patch + r.hills * 0.3 + r.plateau * 0.4));
            cover.bare = float(saturate(heights + walls * 0.6));
            break;
        }
        case PlanetType::Ice: {
            const float ice[3] = {0.82f, 0.90f, 0.96f}, blue[3] = {0.52f, 0.70f, 0.88f}, glacier[3] = {0.66f, 0.80f, 0.92f};
            const float moraine[3] = {0.48f, 0.48f, 0.50f};
            float tmp[3];
            mixRgb(tmp, ice, blue, patch * 0.9 - h * 0.05);
            mixRgb(rgb, tmp, glacier, r.special * 0.7);
            const double stony = smoothstep(0.2, 0.7, r.hills * (1.0 - r.special) + (patch - 0.5));
            mixRgb(tmp, rgb, moraine, stony * 0.6);
            for (int i = 0; i < 3; ++i) rgb[i] = tmp[i];
            cover.dry = float(stony * 0.8);
            cover.bare = float(heights * smoothstep(0.2, 0.5, slope));
            break;
        }
        case PlanetType::Lava: {
            const float basalt[3] = {0.10f, 0.09f, 0.09f}, ash[3] = {0.24f, 0.20f, 0.18f}, rust[3] = {0.30f, 0.16f, 0.10f};
            float tmp[3];
            mixRgb(tmp, basalt, ash, patch + slope * 0.5 + heights * 0.4);
            mixRgb(rgb, tmp, rust, r.hills * (1.0 - r.special) * 0.5 * patch);
            cover.bare = float(heights);
            break;
        }
        case PlanetType::Barren:
        default: {
            const float light[3] = {0.52f, 0.50f, 0.47f}, dark[3] = {0.27f, 0.26f, 0.25f}, dust[3] = {0.45f, 0.40f, 0.34f};
            float tmp[3];
            // Dark, smooth lowlands; bright cratered highlands.
            mixRgb(tmp, dark, light, patch * 0.8 + h * 0.06 + fine * 0.2 + r.special * 0.25 + r.hills * 0.15 - 0.1);
            mixRgb(rgb, tmp, dust, smoothstep(0.2, 0.5, slope) * 0.5);
            cover.dry = float(smoothstep(0.4, 0.8, patch + r.special * 0.3));
            cover.bare = float(heights);
            break;
        }
    }
    for (int i = 0; i < 3; ++i) rgb[i] = std::clamp(rgb[i] * tint_[i] * float(0.9 + 0.2 * fine), 0.0f, 1.0f);
}

Terrain::SurfaceLayers Terrain::layers() const {
    SurfaceLayers l;
    auto set = [](float out[3], float r, float g, float b) { out[0] = r; out[1] = g; out[2] = b; };
    for (int i = 0; i < 3; ++i) l.tint[i] = tint_[i];
    if (solid()) {
        // The finest octaves of naturalHeight(): lattice cells of radius / 109 km, as high there as the
        // swell of the plains and some of that of the hills, each octave 0.62 as high for half the size
        // (0.62 = 2^-0.69).
        const double cellKm = radius_ / (1.7 * 64.0);
        l.detailKm = float((shape_.plainKm + 0.4 * shape_.hillKm) / std::pow(cellKm, 0.69));
    }
    switch (type_) {
        case PlanetType::Terran:
        case PlanetType::Ocean:
            l.sea = true;
            set(l.shallow, 0.06f, 0.30f, 0.45f);
            set(l.deep, 0.02f, 0.07f, 0.22f);
            l.seaIceLatitude = 0.93f;
            l.shoreKm = 0.06f;
            set(l.shore, 0.76f, 0.70f, 0.50f);
            l.shoreIsMaterial = true;
            l.rockSlope[0] = 0.25f; l.rockSlope[1] = 0.55f;
            l.rockHeightKm[0] = 2.6f; l.rockHeightKm[1] = 3.6f;
            l.rockColored = true;
            set(l.rock, 0.40f, 0.37f, 0.34f);
            l.snowLineKm = 4.0f; l.snowLineLatitude = 4.4f; l.snowWidthKm = 0.4f;
            set(l.snow, 0.93f, 0.94f, 0.97f);
            break;
        case PlanetType::Desert:
            l.rockSlope[0] = 0.30f; l.rockSlope[1] = 0.60f;
            l.rockColored = true;
            set(l.rock, 0.42f, 0.30f, 0.24f);
            if (tempK_ < 260) l.polarSnowLatitude = 0.9f;
            set(l.snow, 0.90f, 0.90f, 0.92f);
            l.flatsNoise[0] = 0.55f; l.flatsNoise[1] = 0.75f;     // stony flats among the dunes
            break;
        case PlanetType::Ice:
            l.rockSlope[0] = 0.45f; l.rockSlope[1] = 0.75f;
            l.rockColored = true;
            set(l.rock, 0.36f, 0.38f, 0.42f);
            break;
        case PlanetType::Lava:
            l.sea = true;
            set(l.shallow, 1.0f, 0.55f, 0.08f);       // hot
            set(l.deep, 0.75f, 0.14f, 0.02f);         // crust
            l.mottledSea = true;
            l.shoreKm = 0.15f;
            set(l.shore, 0.55f, 0.12f, 0.03f);        // rock still glowing just above the lava
            l.rockSlope[0] = 0.35f; l.rockSlope[1] = 0.65f; l.rockSlopeShare = 0.6f;
            break;
        default:
            break;
    }
    return l;
}

dvec3 cubeDirection(int face, double u, double v) {
    switch (face) {
        case 0: return normalize({1, v, -u});
        case 1: return normalize({-1, v, u});
        case 2: return normalize({u, 1, -v});
        case 3: return normalize({u, -1, v});
        case 4: return normalize({u, v, 1});
        default: return normalize({-u, v, -1});
    }
}

ChunkMesh buildChunk(const Terrain& terrain, int face, int level, int ci, int cj) {
    const int g = kChunkGrid;
    const int octaves = std::min(level + 5, kMaxOctaves);
    const double cells = double(1 << level);
    const double radius = terrain.radiusKm();

    // Sample one extra row on every side: it gives the normals of the border vertices.
    std::vector<dvec3> pos(size_t(g * g)), dirs(size_t(g * g));
    std::vector<double> raw(size_t(g * g)), smooth(size_t(g * g)), parent(size_t(g * g));
    const int counts[3] = {octaves, octaves - 2, octaves - 3};
    for (int b = 0; b < g; ++b) {
        for (int a = 0; a < g; ++a) {
            double u = -1.0 + 2.0 * (ci + double(a - 1) / kChunkQuads) / cells;
            double v = -1.0 + 2.0 * (cj + double(b - 1) / kChunkQuads) / cells;
            dvec3 d = cubeDirection(face, u, v);
            double heights[3];
            terrain.rawHeights(d, counts, 3, heights);
            const double h = heights[0];
            size_t i = size_t(b * g + a);
            dirs[i] = d;
            raw[i] = h;
            smooth[i] = heights[1];
            parent[i] = heights[2];
            pos[i] = d * (radius + (terrain.hasSea() ? std::max(h, 0.0) : h));
        }
    }

    ChunkMesh mesh;
    const int mid = 1 + kChunkQuads / 2;
    mesh.center = pos[size_t(mid * g + mid)];
    mesh.vertices.resize(size_t(g * g));
    const double chunkSize = 2.0 * radius / cells;
    const double skirt = chunkSize * 0.12;
    double bound = 0;

    // Steepness of the ground of a height field at a vertex, 0 flat to 1 vertical.
    auto slopeOf = [&](const std::vector<double>& field, size_t i) {
        if (terrain.hasSea() && field[i] < 0) return 0.0;
        auto at = [&](size_t k) { return dirs[k] * (radius + (terrain.hasSea() ? std::max(field[k], 0.0) : field[k])); };
        const dvec3 n = normalize(cross(at(i + 1) - at(i - 1), at(i + size_t(g)) - at(i - size_t(g))));
        return 1.0 - saturate(std::fabs(dot(n, dirs[i])));
    };
    auto unorm8 = [](double v) { return uint8_t(saturate(v) * 255.0 + 0.5); };
    auto snorm10 = [](double v) { return uint32_t(int(std::lround(std::clamp(v, -1.0, 1.0) * 511.0)) & 0x3FF); };

    for (int b = 1; b < g - 1; ++b) {
        for (int a = 1; a < g - 1; ++a) {
            size_t i = size_t(b * g + a);
            dvec3 n = cross(pos[i + 1] - pos[i - 1], pos[i + size_t(g)] - pos[i - size_t(g)]);
            n = normalize(n);
            if (dot(n, dirs[i]) < 0) n = -n;
            if (terrain.hasSea() && raw[i] < 0) n = dirs[i];      // the sea is flat
            const double slope = slopeOf(smooth, i);
            float rgb[3];
            Terrain::Cover cover;
            terrain.color(dirs[i], raw[i], slope, rgb, cover);
            dvec3 rel = pos[i] - mesh.center;
            bound = std::max(bound, length(rel));
            ChunkVertex& v = mesh.vertices[i];
            v.px = float(rel.x); v.py = float(rel.y); v.pz = float(rel.z);
            v.normal = snorm10(n.x) | snorm10(n.y) << 10 | snorm10(n.z) << 20;
            v.r = unorm8(rgb[0]); v.g = unorm8(rgb[1]); v.b = unorm8(rgb[2]);
            v.slope = unorm8(slope);
            v.parentSlope = unorm8(slopeOf(parent, i));
            v.dry = unorm8(cover.dry);
            v.bare = unorm8(cover.bare);
            v.pad = 0;
            v.height = float(smooth[i]);
            v.parentHeight = float(parent[i]);
        }
    }
    // Skirt ring: copies of the border vertices pushed towards the planet centre, hiding the cracks
    // between chunks of different levels.
    for (int b = 0; b < g; ++b) {
        for (int a = 0; a < g; ++a) {
            if (a > 0 && a < g - 1 && b > 0 && b < g - 1) continue;
            int ia = std::clamp(a, 1, g - 2), ib = std::clamp(b, 1, g - 2);
            size_t src = size_t(ib * g + ia);
            dvec3 lowered = pos[src] - dirs[src] * skirt - mesh.center;
            ChunkVertex v = mesh.vertices[src];
            v.px = float(lowered.x); v.py = float(lowered.y); v.pz = float(lowered.z);
            mesh.vertices[size_t(b * g + a)] = v;
        }
    }
    mesh.radius = bound + skirt;
    return mesh;
}

std::vector<uint32_t> chunkIndices() {
    std::vector<uint32_t> idx;
    const int g = kChunkGrid;
    idx.reserve(size_t((g - 1) * (g - 1) * 6));
    for (int b = 0; b < g - 1; ++b) {
        for (int a = 0; a < g - 1; ++a) {
            uint32_t i0 = uint32_t(b * g + a), i1 = i0 + 1, i2 = i0 + uint32_t(g), i3 = i2 + 1;
            idx.insert(idx.end(), {i0, i1, i2, i1, i3, i2});
        }
    }
    return idx;
}

}  // namespace wx
