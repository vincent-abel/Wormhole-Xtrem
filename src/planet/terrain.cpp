#include "planet/terrain.h"

#include <algorithm>
#include <cmath>
#include <numeric>

#include "core/hash.h"

namespace wx {

namespace {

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

Terrain::Terrain(const Planet& planet) : radius_(planet.radiusKm), type_(planet.type), tempK_(planet.tempK) {
    Rng rng(hashCombine(planet.seed, 0x7E44A1ull));
    std::array<uint8_t, 256> p;
    std::iota(p.begin(), p.end(), uint8_t(0));
    for (int i = 255; i > 0; --i) std::swap(p[size_t(i)], p[size_t(rng.rangeInt(0, i))]);
    for (int i = 0; i < 512; ++i) perm_[size_t(i)] = p[size_t(i & 255)];
    offset_ = {rng.range(-50, 50), rng.range(-50, 50), rng.range(-50, 50)};
    for (float& t : tint_) t = float(rng.range(0.85, 1.15));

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
        siteFlatKm_ = planet.city ? 1.5 : 0.15;
        siteBlendKm_ = planet.city ? 3.2 : 0.7;
        site_ = true;
    }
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

double Terrain::fbm(dvec3 p, int octaves, double gain) const {
    double sum = 0, amp = 1;
    for (int i = 0; i < octaves; ++i) {
        sum += amp * noise(p);
        p = p * 2.0 + dvec3(17.3, 9.1, 5.7);
        amp *= gain;
    }
    return sum;
}

double Terrain::ridged(dvec3 p, int octaves) const {
    double sum = 0, amp = 1, weight = 1;
    for (int i = 0; i < octaves; ++i) {
        double n = 1.0 - std::fabs(noise(p));
        n *= n * weight;
        weight = saturate(n * 2.0);
        sum += amp * n;
        p = p * 2.0 + dvec3(3.1, 27.7, 11.9);
        amp *= 0.5;
    }
    return sum;
}

double Terrain::rawHeight(const dvec3& dir, int octaves) const {
    const double h = naturalHeight(dir, octaves);
    if (!site_) return h;
    // Level ground around the gate, easing back into the natural relief.
    const double distanceKm = length(dir - siteDir_) * radius_;
    if (distanceKm >= siteBlendKm_) return h;
    return lerp(siteHeight_, h, smoothstep(siteFlatKm_, siteBlendKm_, distanceKm));
}

double Terrain::naturalHeight(const dvec3& dir, int octaves) const {
    if (!solid()) return 0.0;
    octaves = std::clamp(octaves, 1, kMaxOctaves);
    dvec3 p = dir * 1.7 + offset_;
    double continents = fbm(p, std::min(octaves, 6), 0.5);
    double h = (continents * 0.6 + seaBias_) * 5.0;
    double mountains = saturate(fbm(p * 2.3 + dvec3(31, 7, 19), std::min(octaves, 5), 0.5) * 1.6 + 0.15);
    if (octaves > 2) h += (ridged(p * 4.0 + dvec3(5, 13, 2), std::min(octaves - 2, 12)) - 0.6) * mountains * mountains * 4.5 * amp_;
    if (octaves > 6) h += fbm(p * 64.0, octaves - 6, 0.62) * (0.12 + 0.5 * mountains) * amp_;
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
    auto set = [&](float r, float g, float b) { rgb[0] = r; rgb[1] = g; rgb[2] = b; };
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
            if (rawH < 0) {
                const float deep[3] = {0.02f, 0.07f, 0.22f}, shallow[3] = {0.06f, 0.30f, 0.45f};
                mixRgb(rgb, shallow, deep, -rawH / 1.5);
                if (latitude > 0.93) set(0.85f, 0.90f, 0.95f);
                break;
            }
            const float sand[3] = {0.76f, 0.70f, 0.50f}, grass[3] = {0.20f, 0.42f, 0.13f}, forest[3] = {0.08f, 0.26f, 0.08f};
            const float dry[3] = {0.55f, 0.47f, 0.27f}, rock[3] = {0.40f, 0.37f, 0.34f}, snow[3] = {0.93f, 0.94f, 0.97f};
            float land[3], tmp[3];
            mixRgb(tmp, grass, forest, patch * 1.3 - 0.1);
            mixRgb(land, tmp, dry, smoothstep(0.35, 0.75, 1.0 - latitude) * (1.0 - patch) * 1.4);
            mixRgb(tmp, sand, land, smoothstep(0.0, 0.06, rawH));
            mixRgb(land, tmp, rock, std::max(smoothstep(0.25, 0.55, slope), smoothstep(2.0, 3.2, rawH)));
            double snowLine = 3.6 - latitude * latitude * 4.2 + (fine - 0.5) * 0.3;
            mixRgb(rgb, land, snow, smoothstep(snowLine, snowLine + 0.4, rawH) * (1.0 - smoothstep(0.6, 0.9, slope)));
            break;
        }
        case PlanetType::Desert: {
            const float sand[3] = {0.80f, 0.60f, 0.36f}, red[3] = {0.60f, 0.30f, 0.18f}, rock[3] = {0.42f, 0.30f, 0.24f};
            float tmp[3];
            mixRgb(tmp, sand, red, patch * 1.2 + rawH * 0.08);
            mixRgb(rgb, tmp, rock, smoothstep(0.3, 0.6, slope));
            if (tempK_ < 260 && latitude > 0.9) set(0.90f, 0.90f, 0.92f);
            break;
        }
        case PlanetType::Ice: {
            const float ice[3] = {0.82f, 0.90f, 0.96f}, blue[3] = {0.52f, 0.70f, 0.88f}, rock[3] = {0.36f, 0.38f, 0.42f};
            float tmp[3];
            mixRgb(tmp, ice, blue, patch * 0.9 - rawH * 0.05);
            mixRgb(rgb, tmp, rock, smoothstep(0.45, 0.75, slope));
            break;
        }
        case PlanetType::Lava: {
            if (rawH < 0) {
                const float hot[3] = {1.0f, 0.55f, 0.08f}, crust[3] = {0.75f, 0.14f, 0.02f};
                mixRgb(rgb, hot, crust, fine * 0.8 + patch * 0.4);
                break;
            }
            const float basalt[3] = {0.10f, 0.09f, 0.09f}, ash[3] = {0.24f, 0.20f, 0.18f}, glow[3] = {0.55f, 0.12f, 0.03f};
            float tmp[3];
            mixRgb(tmp, basalt, ash, patch + slope * 0.5);
            mixRgb(rgb, glow, tmp, smoothstep(0.0, 0.15, rawH));
            break;
        }
        case PlanetType::Barren: {
            const float light[3] = {0.52f, 0.50f, 0.47f}, dark[3] = {0.27f, 0.26f, 0.25f}, dust[3] = {0.45f, 0.40f, 0.34f};
            float tmp[3];
            mixRgb(tmp, dark, light, patch * 0.8 + rawH * 0.06 + fine * 0.2);
            mixRgb(rgb, tmp, dust, smoothstep(0.2, 0.5, slope) * 0.5);
            break;
        }
    }
    const bool water = sea_ && rawH < 0;
    for (int i = 0; i < 3; ++i) rgb[i] = std::clamp(rgb[i] * (water ? 1.0f : tint_[i]) * float(0.9 + 0.2 * fine), 0.0f, 1.0f);
}

void Terrain::materials(const dvec3& dir, double rawH, double slope, uint8_t out[4]) const {
    const double latitude = std::fabs(dir.y);
    double rock = 0, alt = 0, snow = 0;
    switch (type_) {
        case PlanetType::Terran:
        case PlanetType::Ocean: {
            rock = std::max(smoothstep(0.25, 0.55, slope), smoothstep(2.0, 3.2, rawH));
            alt = 1.0 - smoothstep(0.0, 0.06, rawH);                              // beach sand
            double snowLine = 3.6 - latitude * latitude * 4.2;
            snow = smoothstep(snowLine, snowLine + 0.4, rawH) * (1.0 - smoothstep(0.6, 0.9, slope));
            break;
        }
        case PlanetType::Desert:
            rock = smoothstep(0.30, 0.60, slope);
            alt = smoothstep(0.55, 0.75, noise(dir * 9.0 + offset_) * 0.5 + 0.5); // stony flats among the dunes
            snow = tempK_ < 260 && latitude > 0.9 ? 1.0 : 0.0;
            break;
        case PlanetType::Ice:
            rock = smoothstep(0.45, 0.75, slope);
            break;
        case PlanetType::Lava:
            rock = smoothstep(0.35, 0.65, slope) * 0.6;
            break;
        default:
            rock = smoothstep(0.20, 0.50, slope);
            break;
    }
    snow = saturate(snow);
    rock = saturate(rock) * (1.0 - snow);
    alt = saturate(alt) * (1.0 - snow) * (1.0 - rock);
    const double ground = std::max(0.0, 1.0 - snow - rock - alt);
    out[1] = uint8_t(rock * 255.0);
    out[2] = uint8_t(alt * 255.0);
    out[3] = uint8_t(snow * 255.0);
    out[0] = uint8_t(std::min(255.0, ground * 255.0));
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
    std::vector<double> raw(size_t(g * g));
    for (int b = 0; b < g; ++b) {
        for (int a = 0; a < g; ++a) {
            double u = -1.0 + 2.0 * (ci + double(a - 1) / kChunkQuads) / cells;
            double v = -1.0 + 2.0 * (cj + double(b - 1) / kChunkQuads) / cells;
            dvec3 d = cubeDirection(face, u, v);
            double h = terrain.rawHeight(d, octaves);
            size_t i = size_t(b * g + a);
            dirs[i] = d;
            raw[i] = h;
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

    for (int b = 1; b < g - 1; ++b) {
        for (int a = 1; a < g - 1; ++a) {
            size_t i = size_t(b * g + a);
            dvec3 n = cross(pos[i + 1] - pos[i - 1], pos[i + size_t(g)] - pos[i - size_t(g)]);
            n = normalize(n);
            if (dot(n, dirs[i]) < 0) n = -n;
            const bool water = terrain.hasSea() && raw[i] < 0;
            if (water) n = dirs[i];
            float rgb[3];
            terrain.color(dirs[i], raw[i], 1.0 - saturate(dot(n, dirs[i])), rgb);
            dvec3 rel = pos[i] - mesh.center;
            bound = std::max(bound, length(rel));
            mesh.vertices[i] = {float(rel.x), float(rel.y), float(rel.z), float(n.x), float(n.y), float(n.z),
                                uint8_t(rgb[0] * 255.0f), uint8_t(rgb[1] * 255.0f), uint8_t(rgb[2] * 255.0f), uint8_t(water ? 255 : 0), 0, 0, 0, 0};
            ChunkVertex& made = mesh.vertices[i];
            uint8_t shares[4];
            terrain.materials(dirs[i], raw[i], 1.0 - saturate(dot(n, dirs[i])), shares);
            made.m0 = shares[0]; made.m1 = shares[1]; made.m2 = shares[2]; made.m3 = shares[3];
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
