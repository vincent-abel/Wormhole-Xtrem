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

// Features scattered one at most to a cell of a grid (craters, volcanoes), and those of the 27 cells
// round a point. Neighbouring points mostly share them, so each thread keeps the last of each kind.
struct CellFeature {
    dvec3 centre;             // in cells
    double r = 0;             // radius, in cells
    double a = 0, b = 0;
    uint64_t k = 0;
};
struct FeatureCells {
    bool known = false;
    uint64_t salt = 0, seed = 0;
    double radius = 0;
    int64_t x = 0, y = 0, z = 0;
    int count = 0;
    std::array<CellFeature, 27> list;
};
// `make` draws the feature of a cell (its random key, its corner) and says whether it has one.
template <typename Make>
const FeatureCells& featureCells(const dvec3& q, uint64_t salt, uint64_t seed, double radius, Make&& make) {
    thread_local std::array<FeatureCells, 32> kept;      // the salts in use differ by their last five bits
    FeatureCells& c = kept[size_t(salt % 32)];
    const int64_t x = int64_t(std::floor(q.x)), y = int64_t(std::floor(q.y)), z = int64_t(std::floor(q.z));
    if (c.known && c.salt == salt && c.seed == seed && c.radius == radius && c.x == x && c.y == y && c.z == z) return c;
    c.known = true;
    c.salt = salt;
    c.seed = seed;
    c.radius = radius;
    c.x = x;
    c.y = y;
    c.z = z;
    c.count = 0;
    for (int dz = -1; dz <= 1; ++dz)
        for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx) {
                const uint64_t k = hashCombine(seed, salt, uint64_t(x + dx), uint64_t(y + dy), uint64_t(z + dz));
                CellFeature& f = c.list[size_t(c.count)];
                if (make(k, dvec3(double(x + dx), double(y + dy), double(z + dz)), f)) ++c.count;
            }
    return c;
}

}  // namespace

struct Terrain::SettlementPlan {
    std::once_flag once;
    SettlementMap map;
};

struct Terrain::VistaPlan {
    std::once_flag once;
    Vista vista;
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
            s.scarpKm = 0.25; s.volcanoKm = vary(4.0, 7.0);
            break;
        default:
            break;
    }
    return s;
}

Terrain::Terrain(const Planet& planet)
    : radius_(planet.radiusKm), type_(planet.type), tempK_(planet.tempK), settlements_(std::make_shared<SettlementPlan>()), vista_(std::make_shared<VistaPlan>()), planet_(planet) {
    Rng rng(hashCombine(planet.seed, 0x7E44A1ull));
    std::array<uint8_t, 256> p;
    std::iota(p.begin(), p.end(), uint8_t(0));
    for (int i = 255; i > 0; --i) std::swap(p[size_t(i)], p[size_t(rng.rangeInt(0, i))]);
    for (int i = 0; i < 512; ++i) perm_[size_t(i)] = p[size_t(i & 255)];
    offset_ = {rng.range(-50, 50), rng.range(-50, 50), rng.range(-50, 50)};
    for (float& t : tint_) t = float(rng.range(0.85, 1.15));
    // A milder shade on living worlds, whose greens it would otherwise turn yellow or teal.
    if (planet.type == PlanetType::Terran || planet.type == PlanetType::Ocean)
        for (float& t : tint_) t = 1.0f + (t - 1.0f) * 0.4f;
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
        // The ground the roads follow: that of a copy of this terrain without its settlements, which the
        // plan can keep as long as it needs.
        auto land = std::make_shared<Terrain>(*this);
        land->settlements_.reset();
        const GroundHeight bare = [land](const dvec3& dir, int octaves) {
            const double h = land->naturalHeight(dir, octaves);
            const double km = land->site_ ? length(dir - land->siteDir_) * land->radius_ : 1e300;
            return km < land->siteBlendKm_ ? lerp(land->siteHeight_, h, smoothstep(land->siteFlatKm_, land->siteBlendKm_, km)) : h;
        };
        settlements_->map = SettlementMap(std::move(list), radius_, bare, sea_);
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
    naturalHeights(dir, regionsAt(dir), octaves, count, out);
}

void Terrain::naturalHeights(const dvec3& dir, const Regions& r, const int* octaves, int count, double* out) const {
    if (!solid()) {
        for (int i = 0; i < count; ++i) out[i] = 0.0;
        return;
    }
    int most = 1;
    for (int i = 0; i < count; ++i) most = std::max(most, std::clamp(octaves[i], 1, kMaxOctaves));
    const Shape& s = shape_;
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
    // The fields of great craters: the same for every number of octaves, but for the smaller ones.
    double bigCraters = 0, smallCraters = 0;
    if (s.craterShare > 0 && r.special > 0) {
        bigCraters = 0.1 * craters(pos, 160.0, s.craterShare, 21);
        if (weight(most, 30.0) > 0) smallCraters = 0.2 * craters(pos, 32.0, s.craterShare + 0.2, 22);
    }
    // The edges of the plateaus and mesas wind in spurs and bays, as rivers and rockfalls leave them.
    const bool walls = r.plateau > 0 || (s.canyonFloor && r.canyon > 0);
    const double spurs = walls && weight(most, 4.0) > 0 ? noise(pos / 4.0 + offset_) : 0.0;
    const double bays = r.plateau > 0 && weight(most, 1.2) > 0 ? noise(pos / 1.2 - offset_) : 0.0;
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
            // The tops of the mesas are level, the hills worn off them.
            const double level = s.canyonFloor ? 1.0 - 0.85 * r.plateau : 1.0;
            const double rough = (s.plainKm + s.hillKm * r.hills * (1.0 - r.mountains)) * level + 0.04 * s.mountainKm * r.mountains;
            h += fine[o - 6] * rough * (s.glacierKm > 0 ? 1.0 - 0.6 * r.special : 1.0);
        }
        // Plateaus and mesas: steps of the noise with flat tops and steep risers.
        if (r.plateau > 0 && o > 4) {
            const double x = steps[std::min(o - 4, stepOctaves)] * s.plateauSteps + 0.4 + 0.05 * weight(o, 4.0) * spurs + 0.02 * weight(o, 1.2) * bays;
            const double floorX = std::floor(x), f = x - floorX;
            // A cliff over a foot of scree: as steep as the mesh can hold, on a desert the walls of
            // mesas, elsewhere gentler escarpments.
            const double spacingKm = 2.0 * radius_ / std::exp2(double(o));
            const double w = std::clamp(0.03 * spacingKm, s.canyonFloor ? 0.005 : 0.03, 0.12);
            const double t = floorX + 0.75 * smoothstep(1.0 - w, 1.0, f) + 0.25 * smoothstep(1.0 - std::min(6.0 * w, 0.5), 1.0 - 0.5 * w, f);
            h += s.plateauKm * r.plateau * land * std::max(t, 0.0);
        }
        // Canyons, or river valleys that end at the sea.
        if (r.canyon > 0 && o > 3) {
            const double v = std::fabs(valleys[std::min(o - 3, valleyOctaves)]);
            double cut = 0;
            if (s.canyonFloor) {
                // Three cliffs with a ledge between, as steep as the mesh can hold, down to a flat floor.
                const double u = 3.0 * (1.0 - saturate((v + 0.004 * weight(o, 4.0) * spurs - 0.02) / 0.04)), ledge = std::floor(u);
                const double w = std::clamp(0.4 * 2.0 * radius_ / std::exp2(double(o)), 0.1, 1.0);
                cut = std::min((ledge + 0.15 * (u - ledge) + 0.85 * smoothstep(1.0 - w, 1.0, u - ledge)) / 3.0, 1.0);
            } else {
                cut = sq(1.0 - smoothstep(0.0, 0.06, v));
            }
            double depth = s.canyonKm * r.canyon * cut;
            if (sea_) depth = std::min(depth, std::max(h - 0.02, 0.0) * 0.8);
            h -= depth;
        }
        h += volcano + scarp * (1.0 - r.mountains);
        if (s.craterShare > 0 && r.special > 0) h += (bigCraters + weight(o, 30.0) * smallCraters) * r.special;
        // Plains of cooled lava, flat and low, round the seas of a lava world.
        if (type_ == PlanetType::Lava) h = lerp(h, 0.08 + 0.15 * (h - 0.08), r.special * smoothstep(-0.2, 0.3, base) * 0.85);
        out[i] = h;
    }
    groundRelief(dir, r, octaves, count, out);
}

// Bowls with a raised rim, one at most in each cell of a grid `cellKm` across, of every size up
// to about a third of the cell.
double Terrain::craters(const dvec3& posKm, double cellKm, double chance, uint64_t salt) const {
    const dvec3 q = posKm / cellKm;
    const FeatureCells& cells = featureCells(q, salt, seed_, radius_, [&](uint64_t k, const dvec3& cell, CellFeature& f) {
        if (unitFrom(k) > chance) return false;
        f.centre = cell;
        f.centre.z += unitFrom(k);       // in this order, whatever the compiler
        f.centre.y += unitFrom(k);
        f.centre.x += unitFrom(k);
        f.r = unitFrom(k);
        f.r = 0.12 + 0.36 * f.r * unitFrom(k);
        const double fresh = 0.4 + 0.6 * unitFrom(k);
        f.a = 0.18 * f.r * cellKm * fresh;
        f.b = 0.05 * f.r * cellKm * fresh;
        return true;
    });
    double h = 0;
    for (int i = 0; i < cells.count; ++i) {
        const CellFeature& f = cells.list[size_t(i)];
        const double x = length(q - f.centre) / f.r;
        if (x > 2.2) continue;
        h += x < 1.0 ? f.a * (x * x - 1.0) + f.b * x * x * x * x : f.b * std::exp(-sq((x - 1.0) / 0.45));
    }
    return h;
}

double Terrain::cones(const dvec3& posKm, double cellKm, double chance, uint64_t salt, double* lava) const {
    const dvec3 q = posKm / cellKm;
    const FeatureCells& cells = featureCells(q, salt, seed_, radius_, [&](uint64_t k, const dvec3& cell, CellFeature& f) {
        if (unitFrom(k) > chance) return false;
        // The cone stands on the ground below a point of the cell, if that is near enough to stay
        // within reach of the cells round every point it covers.
        f.centre = cell;
        f.centre.z += unitFrom(k);       // in this order, whatever the compiler
        f.centre.y += unitFrom(k);
        f.centre.x += unitFrom(k);
        const double ground = radius_ / cellKm, off = length(f.centre) - ground;
        if (std::fabs(off) > 0.5) return false;
        f.centre = f.centre * (ground / (ground + off));
        f.r = 0.07 + 0.16 * unitFrom(k);
        f.a = 0.5 + 0.5 * unitFrom(k);      // how tall
        f.k = k;
        return true;
    });
    double h = 0;
    for (int i = 0; i < cells.count; ++i) {
        const CellFeature& f = cells.list[size_t(i)];
        const dvec3 d = q - f.centre;
        const double x = length(d) / f.r;
        if (x >= 1.0) continue;
        // Steep near the top, spreading out at the foot; a crater in the summit.
        h += f.a * (std::pow(1.0 - x, 2.2) - 0.2 * smoothstep(0.07, 0.03, x));
        if (!lava) continue;
        // Molten rock in the crater, and a few flows that run down the flanks, winding and cooling.
        uint64_t k = f.k;
        const dvec3 axis = normalize(f.centre), e = normalize(cross(axis, dvec3(0.31, 0.95, 0.07))), g = cross(axis, e);
        const double bearing = std::atan2(dot(d, g), dot(d, e));
        double molten = smoothstep(0.05, 0.03, x);
        for (int flow = 0; flow < 4; ++flow) {
            const double start = unitFrom(k) * 2.0 * kPi, reach = 0.2 + 0.45 * unitFrom(k), halfKm = 0.3 + 0.7 * unitFrom(k);
            if (x > reach) continue;
            double turn = bearing - start - 0.6 * noise(dvec3(x * 7.0, 3.7 * flow, double(k & 255) + 0.5));
            turn -= 2.0 * kPi * std::round(turn / (2.0 * kPi));
            molten = std::max(molten, smoothstep(2.0 * halfKm, 0.5 * halfKm, std::fabs(turn) * x * f.r * cellKm) * (1.0 - 0.75 * x / reach));
        }
        *lava = std::max(*lava, molten);
    }
    return h;
}

void Terrain::groundRelief(const dvec3& dir, const Regions& r, const int* octaves, int count, double* out) const {
    int most = 0;
    for (int i = 0; i < count; ++i) most = std::max(most, octaves[i]);
    if (!solid() || most < 10) return;
    const dvec3 pos = dir * radius_;
    // A feature `km` across shows once the mesh has a few vertices along it. Each is worked out once,
    // if the largest number of octaves shows it, and added to every height with its own weight.
    auto weight = [&](int o, double km) { return saturate(double(o) - (5.0 + std::log2(radius_ / (4.0 * km)))); };
    auto term = [&](double km, auto&& feature) {
        if (weight(most, km) <= 0) return;
        const double h = feature();
        for (int i = 0; i < count; ++i) out[i] += weight(octaves[i], km) * h;
    };
    auto ridge = [&](double n) { return sq(1.0 - std::fabs(n)); };
    switch (type_) {
        case PlanetType::Desert: {
            // Seas of great dunes, and fields of smaller ones across the wind between flats of hard ground.
            const double field = std::max(smoothstep(-0.25, 0.35, noise(pos / 4.0 + offset_)) * (1.0 - r.plateau), r.special);
            if (r.special > 0 && r.mountains < 1)
                term(1.6, [&] {
                    dvec3 q = pos / 1.6 + offset_ * 0.5;
                    q += dvec3(noise(q * 0.2), noise(q * 0.21 + dvec3(3, 7, 1)), noise(q * 0.19 + dvec3(5, 2, 8))) * 1.2;
                    q += wind_ * (dot(q, wind_) * 1.4);
                    return shape_.duneKm * r.special * (1.0 - r.mountains) * ridge(noise(q));
                });
            term(0.35, [&] {
                dvec3 q = pos / 0.35 + offset_;
                q += dvec3(noise(q * 0.31), noise(q * 0.29 + dvec3(7, 1, 3)), noise(q * 0.33 + dvec3(2, 9, 5))) * 0.8;
                q += wind_ * (dot(q, wind_) * 1.6);
                return field * 0.024 * ridge(noise(q));
            });
            term(0.07, [&] {
                dvec3 q = pos / 0.07 + offset_ * 3.0;
                q += wind_ * (dot(q, wind_) * 1.2);
                return (0.3 + 0.7 * field) * 0.0035 * ridge(noise(q));
            });
            // Badlands: gullies cut into the hills.
            if (r.hills > 0 && field < 1) term(0.5, [&] { return -0.03 * r.hills * (1.0 - field) * ridge(noise(pos / 0.5 + offset_ * 1.5)); });
            term(1.6, [&] { return 0.03 * noise(pos / 1.6 + offset_ * 2.0); });
            break;
        }
        case PlanetType::Barren:
            term(2.0, [&] { return 0.12 * noise(pos / 2.0 + offset_) + 1.5 * craters(pos, 2.4, 0.45, 1); });
            term(0.5, [&] { return 1.5 * (craters(pos, 0.6, 0.85, 2) + craters(pos, 0.35, 0.7, 7)); });
            term(0.12, [&] { return 1.3 * (craters(pos, 0.14, 0.85, 3) + craters(pos, 0.08, 0.7, 8)); });
            term(0.03, [&] { return craters(pos, 0.035, 0.5, 4) + 0.0012 * noise(pos / 0.03); });
            break;
        case PlanetType::Ice:
            // Pressure ridges, broken blocks, drifts, and the crevasses of the glaciers.
            term(0.6, [&] { return 0.06 * sq(ridge(noise(pos / 0.6 + offset_))); });
            term(0.15, [&] { return 0.01 * ridge(noise(pos / 0.15 + offset_ * 2.0)); });
            term(1.5, [&] { return craters(pos, 1.8, 0.25, 5); });
            if (r.special > 0)
                term(0.25, [&] {
                    dvec3 q = pos / 0.25 + offset_ * 4.0;
                    q += wind_ * (dot(q, wind_) * 3.0);
                    return -0.012 * r.special * smoothstep(0.06, 0.0, std::fabs(noise(q)));
                });
            term(0.03, [&] {
                dvec3 q = pos / 0.03;
                q += wind_ * (dot(q, wind_) * 2.0);
                return 0.0008 * noise(q);
            });
            break;
        case PlanetType::Lava:
            // Tongues of cooled flows, and small vents.
            term(0.25, [&] { return 0.009 * ridge(noise(pos / 0.25 + offset_)); });
            term(0.4, [&] { return craters(pos, 0.5, 0.3, 6) * 0.7; });
            term(0.05, [&] { return 0.0015 * noise(pos / 0.05); });
            break;
        default: {
            // Rolling hills, and rock that breaks through on their tops, more of it in the mountains.
            term(1.4, [&] { return (0.03 + 0.03 * r.hills) * noise(pos / 1.4 + offset_); });
            term(0.4, [&] { return (0.01 + 0.012 * r.hills) * noise(pos / 0.4 + offset_ * 2.0); });
            term(0.25, [&] {
                const double rocky = smoothstep(0.1, 0.5, noise(pos / 2.0)) + r.mountains;
                return rocky > 0 ? 0.0035 * sq(ridge(noise(pos / 0.25 + offset_ * 3.0))) * rocky : 0.0;
            });
            break;
        }
    }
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
    colorAt(dir, solid() ? regionsAt(dir) : Regions{}, rawH, slope, rgb, cover);
}

void Terrain::colorAt(const dvec3& dir, const Regions& r, double rawH, double slope, float rgb[3], Cover& cover) const {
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
    // How high the ground stands in its range, from the foothills to the peaks.
    const double heights = r.mountains * smoothstep(1.2, 3.4, h);
    switch (type_) {
        case PlanetType::Terran:
        case PlanetType::Ocean: {
            // Muted greens, olive and browns, as grass, woods and earth look from afar.
            const float lush[3] = {0.125f, 0.165f, 0.075f}, meadow[3] = {0.16f, 0.20f, 0.09f}, olive[3] = {0.21f, 0.21f, 0.11f};
            const float forest[3] = {0.08f, 0.115f, 0.05f}, conifer[3] = {0.055f, 0.09f, 0.055f}, earth[3] = {0.26f, 0.22f, 0.16f};
            const float savanna[3] = {0.22f, 0.24f, 0.13f}, scrub[3] = {0.24f, 0.22f, 0.15f}, sand[3] = {0.50f, 0.45f, 0.35f};
            const float tundra[3] = {0.28f, 0.29f, 0.24f}, alpine[3] = {0.25f, 0.26f, 0.21f}, steppe[3] = {0.25f, 0.26f, 0.16f};
            // Warm near the equator and low, cold towards the poles and high up; the tropics are dry.
            const double warmth = 1.0 - latitude * sq(latitude) * 1.15 - h * 0.12 + (patch - 0.5) * 0.15;
            const double forestPatch = noise(dir * 60.0 + offset_) + 0.5;
            const double wet = r.moisture * 0.8 + 0.12 - smoothstep(0.65, 0.95, warmth) * 0.4 + (patch - 0.5) * 0.4;
            // The valleys among the ranges hold the water: greener, wooded.
            const double valley = r.mountains * (1.0 - smoothstep(0.6, 2.2, h));
            // Woods up the lower slopes of the ranges, then alpine grass and scree, then the rock.
            const double alpineShare = r.mountains * smoothstep(2.2, 3.6, h);
            const double woods = smoothstep(-0.1, 0.5, wet + (forestPatch - 0.5) * 0.9 + valley * 0.4) * smoothstep(0.15, 0.35, warmth) * (1.0 - alpineShare);
            // Dry grass and scrub where it rains little; true deserts of sand only in the driest and warmest.
            const double dryness = smoothstep(-0.2, -0.65, wet);
            const double desert = smoothstep(-0.75, -1.05, wet) * smoothstep(0.6, 0.9, warmth);
            const double cold = smoothstep(0.3, 0.0, warmth);
            float tmp[3];
            mixRgb(tmp, meadow, lush, patch * 1.4 - 0.2);
            mixRgb(rgb, tmp, olive, smoothstep(0.35, 0.75, forestPatch * 0.6 + fine * 0.6) * (1.0 - valley));
            mixRgb(tmp, rgb, earth, smoothstep(0.78, 0.95, fine) * 0.5);
            mixRgb(rgb, tmp, forest, woods);
            // Conifers where it is cool: high up the ranges and towards the poles.
            mixRgb(tmp, rgb, conifer, woods * smoothstep(0.55, 0.3, warmth - r.mountains * 0.2));
            mixRgb(rgb, tmp, steppe, r.plateau * 0.6);
            mixRgb(tmp, rgb, savanna, dryness);
            mixRgb(rgb, tmp, scrub, dryness * r.hills * 0.7 + r.canyon * dryness * 0.3);
            mixRgb(tmp, rgb, sand, desert);
            mixRgb(rgb, tmp, tundra, cold);
            mixRgb(tmp, rgb, alpine, alpineShare);
            for (int i = 0; i < 3; ++i) rgb[i] = tmp[i];
            cover.forest = float(woods * (1.0 - cold) * (1.0 - desert));
            cover.dry = float(saturate(desert * 0.9 + dryness * 0.25 * (r.hills + r.canyon)));
            cover.bare = float(r.mountains * smoothstep(2.6, 3.6, h));
            break;
        }
        case PlanetType::Desert: {
            const float sand[3] = {0.80f, 0.60f, 0.36f}, red[3] = {0.60f, 0.30f, 0.18f}, pale[3] = {0.86f, 0.72f, 0.50f};
            const float varnish[3] = {0.36f, 0.24f, 0.17f}, ochre[3] = {0.72f, 0.46f, 0.24f};
            float tmp[3];
            mixRgb(tmp, sand, red, patch * 1.2 + h * 0.06);
            // Layers of rock in the walls of the mesas, canyons and mountains.
            const double strata = std::sin(h * 70.0 + noise(dir * 40.0 + offset_) * 2.0) * 0.5 + 0.5;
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
            // The share of molten rock, which glows (the renderer lights it).
            double lava = 0;
            cones(dir * radius_, 450.0, 0.6, 31, &lava);
            cover.dry = float(lava);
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
            l.snowLineKm = 4.0f; l.snowLineLatitude = 4.4f; l.snowWidthKm = 0.15f;
            // Snow on the ground, a little blue and grey: whiter clouds float above it.
            set(l.snow, 0.80f, 0.84f, 0.90f);
            break;
        case PlanetType::Desert:
            l.rockSlope[0] = 0.30f; l.rockSlope[1] = 0.60f;
            l.rockColored = true;
            set(l.rock, 0.42f, 0.30f, 0.24f);
            if (tempK_ < 260) l.polarSnowLatitude = 0.9f;
            set(l.snow, 0.90f, 0.90f, 0.92f);
            l.flatsNoise[0] = 0.55f; l.flatsNoise[1] = 0.75f;     // stony flats among the dunes
            l.strata = 0.35f;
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

Terrain::Vista Terrain::vista() const {
    std::call_once(vista_->once, [this] { vista_->vista = findVista(); });
    return vista_->vista;
}

Terrain::Vista Terrain::findVista() const {
    Vista best;
    if (!solid()) return best;
    const bool living = type_ == PlanetType::Terran || type_ == PlanetType::Ocean;
    const SurfaceLayers look = layers();
    // Candidates spread over the planet away from the poles, first judged by their regions alone:
    // inside a range or at its foot, among mesas on a desert, by a volcano where there are some.
    Rng rng(hashCombine(seed_, 0x7157Aull));
    struct Candidate {
        dvec3 dir;
        Regions r;
        double score;
    };
    std::vector<Candidate> candidates;
    for (int i = 0; i < 6000; ++i) {
        const dvec3 dir = normalize(dvec3(rng.range(-1, 1), rng.range(-1, 1), rng.range(-1, 1)));
        if (std::fabs(dir.y) > 0.65) continue;
        const Regions r = regionsAt(dir);
        double score = 1.0 - std::fabs(r.mountains - 0.8) * 1.4 + 0.2 * r.hills;
        if (type_ == PlanetType::Desert) score = 1.5 * r.plateau + 0.4 * r.canyon - 0.5 * r.special;
        if (living) score += 0.3 * saturate(r.moisture + 0.4);
        if (type_ == PlanetType::Lava) score -= 0.6 * r.special;
        if (shape_.volcanoKm > 0) {
            // Or low on the flank of a volcano.
            const double cone = cones(dir * radius_, 450.0, 0.6, 31);
            score += 1.5 * smoothstep(0.0, 0.04, cone) * smoothstep(0.3, 0.12, cone);
        }
        candidates.push_back({dir, r, score});
    }
    std::stable_sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b) { return a.score > b.score; });
    // Steepness of the ground at a point, over `km` round it.
    auto steepness = [&](const dvec3& dir, double h, double km, int octaves) {
        const dvec3 east = normalize(cross(dvec3(0, 1, 0), dir)), north = cross(dir, east);
        double steep = 0;
        for (int k = 0; k < 4; ++k) {
            const double a = k * kPi * 0.5;
            const dvec3 d = normalize(dir + (east * std::cos(a) + north * std::sin(a)) * (km / radius_));
            steep = std::max(steep, std::fabs(naturalHeight(d, octaves) - h) / km);
        }
        return steep;
    };
    double bestScore = -1e9, highest = -1e9;
    bool found = false;
    const int octaves = 15;
    // The best 400 are looked at closely; the others only if none of those will do, as on a world
    // that is nearly all sea. Failing them all, the highest ground met.
    for (size_t c = 0; c < candidates.size() && (c < 400 || !found); ++c) {
        const dvec3& dir = candidates[c].dir;
        const Regions& r = candidates[c].r;
        double h;
        naturalHeights(dir, r, &octaves, 1, &h);
        if (!found && h > highest) {
            highest = h;
            best.dir = dir;
            best.toward = normalize(cross(dvec3(0, 1, 0), dir));
        }
        if (sea_ && h < 0.05) continue;
        if (settlements().flatten(dir, h) != h) continue;        // the wild, not a village
        const double steep = steepness(dir, h, 0.2, octaves);
        if (steep > 0.22) continue;
        // The heights seen from there: along each bearing, the summits that stand out over what is
        // nearer, the higher the better; how far the ground rises close round (a valley); water (the sea
        // or a lake) not far off.
        const dvec3 east = normalize(cross(dvec3(0, 1, 0), dir)), north = cross(dir, east);
        double view = 0, water = 0, rise = 0;
        dvec3 toward = east;
        for (int k = 0; k < 12; ++k) {
            const double a = k * kPi / 6.0;
            const dvec3 along = east * std::cos(a) + north * std::sin(a);
            double hidden = -1;     // the largest angle above the horizon so far along the bearing
            for (const double km : {2.5, 5.0, 9.0, 16.0, 28.0}) {
                const dvec3 d = normalize(dir + along * (km / radius_));
                const double hk = naturalHeight(d, 13);
                if (sea_ && hk < 0) {
                    if (km < 10) water += 1.0 / 36.0;
                    continue;
                }
                if (km < 10) rise += std::max(hk - h, 0.0) / 36.0;
                // The ground falls away with the curve of the planet.
                const double angle = std::atan2(hk - h - km * km / (2.0 * radius_), km);
                if (angle > hidden && km > 4) {
                    // A summit, worth more the higher it stands; seen better with the sun to one side:
                    // towards the pole, in the morning light.
                    // On a desert a mesa will do.
                    const bool mesas = type_ == PlanetType::Desert;
                    double worth = angle * smoothstep(mesas ? 0.1 : 0.3, mesas ? 0.5 : 1.8, hk - h) * (1.0 + 0.4 * smoothstep(2.0, 3.5, hk));
                    worth *= 1.0 + 0.2 * dot(along, dvec3(0, dir.y >= 0 ? 1 : -1, 0));
                    if (worth > view) { view = worth; toward = along; }
                }
                hidden = std::max(hidden, angle);
            }
        }
        double score = std::min(view, 0.35) * 12.0 + std::min(rise, 0.6) * 1.5 - steep * 4.0 + 0.3 * candidates[c].score;
        float rgb[3];
        Cover cover;
        colorAt(dir, r, h, steep, rgb, cover);
        score -= 1.5 * cover.bare + 0.8 * cover.dry;
        if (living) {
            // By water but not on a spit of land in it, among woods and meadows, below the snow.
            score += 1.5 * std::min(water, 0.2) * 5.0 - 2.0 * std::max(water - 0.4, 0.0);
            score += 0.8 * (1.0 - std::fabs(cover.forest - 0.45) * 2.0);
            const double snowLine = look.snowLineKm - sq(dir.y) * look.snowLineLatitude;
            if (h > snowLine - 0.6) score -= 3.0;
            score -= 2.0 * smoothstep(1.9, 2.5, h);      // below the trees' line (WildCover)
        }
        if (score > bestScore) {
            bestScore = score;
            found = true;
            best.dir = dir;
            best.toward = toward;
        }
    }
    // Nothing but sea met: climb from its highest floor, which leads to an islet if there is one.
    if (sea_ && !found) {
        for (double km = 64.0; km > 0.1 && highest < 0.2;) {
            const dvec3 east = normalize(cross(dvec3(0, 1, 0), best.dir)), north = cross(best.dir, east);
            dvec3 up = best.dir;
            for (int k = 0; k < 12; ++k) {
                const double a = k * kPi / 6.0;
                const dvec3 d = normalize(best.dir + (east * std::cos(a) + north * std::sin(a)) * (km / radius_));
                const double h = naturalHeight(d, octaves);
                if (h > highest) { highest = h; up = d; }
            }
            if (up.x == best.dir.x && up.y == best.dir.y && up.z == best.dir.z) km *= 0.5;
            best.dir = up;
        }
    }
    // The most level ground near the place found, for the ship to stand on.
    const dvec3 east = normalize(cross(dvec3(0, 1, 0), best.dir)), north = cross(best.dir, east);
    double flattest = 1e9;
    dvec3 chosen = best.dir;
    for (int j = -2; j <= 2; ++j)
        for (int i = -2; i <= 2; ++i) {
            const dvec3 d = normalize(best.dir + (east * i + north * j) * (0.25 / radius_));
            const double h = naturalHeight(d, 18);
            if (sea_ && h < 0.03) continue;
            const double steep = steepness(d, h, 0.03, 18) + 0.02 * (std::abs(i) + std::abs(j));
            if (steep < flattest) { flattest = steep; chosen = d; }
        }
    best.toward = normalize(best.toward - chosen * dot(best.toward, chosen));
    best.dir = chosen;
    return best;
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
    // The regions of each vertex, worked out once for its heights and its colour.
    std::vector<Terrain::Regions> regions(size_t(g * g));
    const int counts[3] = {octaves, octaves - 2, octaves - 3};
    for (int b = 0; b < g; ++b) {
        for (int a = 0; a < g; ++a) {
            double u = -1.0 + 2.0 * (ci + double(a - 1) / kChunkQuads) / cells;
            double v = -1.0 + 2.0 * (cj + double(b - 1) / kChunkQuads) / cells;
            dvec3 d = cubeDirection(face, u, v);
            double heights[3];
            size_t i = size_t(b * g + a);
            if (terrain.solid()) regions[i] = terrain.regionsAt(d);
            terrain.naturalHeights(d, regions[i], counts, 3, heights);
            for (double& h : heights) h = terrain.flatten(d, h);
            const double h = heights[0];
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
            terrain.colorAt(dirs[i], regions[i], raw[i], slope, rgb, cover);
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
