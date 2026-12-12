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

}  // namespace

struct Terrain::SettlementPlan {
    std::once_flag once;
    SettlementMap map;
};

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
    amp_ = 1.0;
    switch (type_) {
        case PlanetType::Terran: seaBias_ = rng.range(-0.12, 0.08); break;
        case PlanetType::Ocean: seaBias_ = rng.range(-0.55, -0.35); amp_ = 0.7; break;
        case PlanetType::Lava: seaBias_ = rng.range(0.1, 0.3); amp_ = 1.1; break;
        case PlanetType::Desert: amp_ = 0.8; break;
        case PlanetType::Barren: amp_ = 1.25; break;
        case PlanetType::Ice: amp_ = 0.6; break;
        default: amp_ = 0.0; break;
    }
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

void Terrain::ridged(dvec3 p, int octaves, double* sums) const {
    double amp = 1, weight = 1;
    sums[0] = 0;
    for (int i = 0; i < octaves; ++i) {
        double n = 1.0 - std::fabs(noise(p));
        n *= n * weight;
        weight = saturate(n * 2.0);
        sums[i + 1] = sums[i] + amp * n;
        p = p * 2.0 + dvec3(3.1, 27.7, 11.9);
        amp *= 0.5;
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

void Terrain::naturalHeights(const dvec3& dir, const int* octaves, int count, double* out) const {
    if (!solid()) {
        for (int i = 0; i < count; ++i) out[i] = 0.0;
        return;
    }
    int most = 1;
    for (int i = 0; i < count; ++i) most = std::max(most, std::clamp(octaves[i], 1, kMaxOctaves));
    const dvec3 p = dir * 1.7 + offset_;
    double continents[7], mountains[6], ridges[13], fine[kMaxOctaves + 1];
    fbm(p, std::min(most, 6), 0.5, continents);
    fbm(p * 2.3 + dvec3(31, 7, 19), std::min(most, 5), 0.5, mountains);
    if (most > 2) ridged(p * 4.0 + dvec3(5, 13, 2), std::min(most - 2, 12), ridges);
    if (most > 6) fbm(p * 64.0, most - 6, 0.62, fine);
    for (int i = 0; i < count; ++i) {
        const int o = std::clamp(octaves[i], 1, kMaxOctaves);
        double h = (continents[std::min(o, 6)] * 0.6 + seaBias_) * 5.0;
        const double m = saturate(mountains[std::min(o, 5)] * 1.6 + 0.15);
        if (o > 2) h += (ridges[std::min(o - 2, 12)] - 0.6) * m * m * 4.5 * amp_;
        if (o > 6) h += fine[o - 6] * (0.12 + 0.5 * m) * amp_;
        out[i] = h + groundRelief(dir, o);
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

double Terrain::groundRelief(const dvec3& dir, int octaves) const {
    if (!solid() || octaves < 10) return 0.0;
    const dvec3 pos = dir * radius_;
    // A feature `km` across shows once the mesh has a few vertices along it.
    auto weight = [&](double km) { return saturate(double(octaves) - (5.0 + std::log2(radius_ / (4.0 * km)))); };
    auto ridge = [&](double n) { return sq(1.0 - std::fabs(n)); };
    double h = 0, w = 0;
    switch (type_) {
        case PlanetType::Desert: {
            // Fields of dunes across the wind, between flats of hard ground.
            const double field = smoothstep(-0.25, 0.35, noise(pos / 4.0 + offset_));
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
            // Pressure ridges, broken blocks, and drifts.
            if ((w = weight(0.6)) > 0) h += w * 0.06 * sq(ridge(noise(pos / 0.6 + offset_)));
            if ((w = weight(0.15)) > 0) h += w * 0.01 * ridge(noise(pos / 0.15 + offset_ * 2.0));
            if ((w = weight(1.5)) > 0) h += w * craters(pos, 1.8, 0.25, 5);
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
            // Rolling hills, and rock that breaks through on their tops.
            if ((w = weight(1.4)) > 0) h += w * 0.04 * noise(pos / 1.4 + offset_);
            if ((w = weight(0.4)) > 0) h += w * 0.012 * noise(pos / 0.4 + offset_ * 2.0);
            if ((w = weight(0.25)) > 0) h += w * 0.0035 * sq(ridge(noise(pos / 0.25 + offset_ * 3.0))) * smoothstep(0.1, 0.5, noise(pos / 2.0));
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
    const double latitude = std::fabs(dir.y);
    const double patch = noise(dir * 9.0 + offset_) * 0.5 + 0.5;
    const double fine = noise(dir * 300.0 + offset_) * 0.5 + 0.5;
    const double h = sea_ ? std::max(rawH, 0.0) : rawH;
    switch (type_) {
        case PlanetType::GasGiant:
        case PlanetType::IceGiant: {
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
            break;
        }
        case PlanetType::Terran:
        case PlanetType::Ocean: {
            const float grass[3] = {0.20f, 0.42f, 0.13f}, forest[3] = {0.08f, 0.26f, 0.08f}, dry[3] = {0.55f, 0.47f, 0.27f};
            float tmp[3];
            mixRgb(tmp, grass, forest, patch * 1.3 - 0.1);
            mixRgb(rgb, tmp, dry, smoothstep(0.35, 0.75, 1.0 - latitude) * (1.0 - patch) * 1.4);
            break;
        }
        case PlanetType::Desert: {
            const float sand[3] = {0.80f, 0.60f, 0.36f}, red[3] = {0.60f, 0.30f, 0.18f};
            mixRgb(rgb, sand, red, patch * 1.2 + h * 0.08);
            break;
        }
        case PlanetType::Ice: {
            const float ice[3] = {0.82f, 0.90f, 0.96f}, blue[3] = {0.52f, 0.70f, 0.88f};
            mixRgb(rgb, ice, blue, patch * 0.9 - h * 0.05);
            break;
        }
        case PlanetType::Lava: {
            const float basalt[3] = {0.10f, 0.09f, 0.09f}, ash[3] = {0.24f, 0.20f, 0.18f};
            mixRgb(rgb, basalt, ash, patch + slope * 0.5);
            break;
        }
        case PlanetType::Barren: {
            const float light[3] = {0.52f, 0.50f, 0.47f}, dark[3] = {0.27f, 0.26f, 0.25f}, dust[3] = {0.45f, 0.40f, 0.34f};
            float tmp[3];
            mixRgb(tmp, dark, light, patch * 0.8 + h * 0.06 + fine * 0.2);
            mixRgb(rgb, tmp, dust, smoothstep(0.2, 0.5, slope) * 0.5);
            break;
        }
    }
    if (solid())
        for (int i = 0; i < 3; ++i) rgb[i] = std::clamp(rgb[i] * tint_[i] * float(0.9 + 0.2 * fine), 0.0f, 1.0f);
}

Terrain::SurfaceLayers Terrain::layers() const {
    SurfaceLayers l;
    auto set = [](float out[3], float r, float g, float b) { out[0] = r; out[1] = g; out[2] = b; };
    for (int i = 0; i < 3; ++i) l.tint[i] = tint_[i];
    if (solid()) {
        // The finest octaves of naturalHeight(): lattice cells of radius / 109 km, about 0.3 km high
        // there, each octave 0.62 as high for half the size (0.62 = 2^-0.69).
        const double cellKm = radius_ / (1.7 * 64.0);
        l.detailKm = float(0.3 * amp_ / std::pow(cellKm, 0.69));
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
            l.rockHeightKm[0] = 2.0f; l.rockHeightKm[1] = 3.2f;
            l.rockColored = true;
            set(l.rock, 0.40f, 0.37f, 0.34f);
            l.snowLineKm = 3.6f; l.snowLineLatitude = 4.2f; l.snowWidthKm = 0.4f;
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
            terrain.color(dirs[i], raw[i], slope, rgb);
            dvec3 rel = pos[i] - mesh.center;
            bound = std::max(bound, length(rel));
            ChunkVertex& v = mesh.vertices[i];
            v.px = float(rel.x); v.py = float(rel.y); v.pz = float(rel.z);
            v.normal = snorm10(n.x) | snorm10(n.y) << 10 | snorm10(n.z) << 20;
            v.r = unorm8(rgb[0]); v.g = unorm8(rgb[1]); v.b = unorm8(rgb[2]);
            v.slope = unorm8(slope);
            v.parentSlope = unorm8(slopeOf(parent, i));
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
