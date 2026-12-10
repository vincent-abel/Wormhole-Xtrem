#include "galaxy/galaxy.h"

#include <algorithm>
#include <cctype>
#include <cmath>

#include "core/hash.h"
#include "galaxy/real_stars.h"

namespace wx {

namespace {

// Share of the stellar population in each level, faintest first. The share of the brightest level
// is lowered for very rich galaxies so that their bright stars stay within a fixed budget.
constexpr double kLevelFraction[kLevels] = {0.9584, 0.04, 0.0015, 0.00003};
constexpr double kBrightStarBudget = 3.0e6;
constexpr double kMaxDensity = 0.30;                 // stars / ly^3, bounds the streaming cost
constexpr double kSolarNeighbourhoodDensity = 0.0037;
constexpr double kNebulaePerBrightStar = 6.0e-5;     // nebulae per level-2 star
constexpr double kStarColourBoost = 1.4;     // how much further from grey starLightRgb pushes the colour

struct ArmShape {
    double power;      // sharpness of the arms
    double mean;       // mean of ((1 + cos) / 2)^power over one turn
    double floor;      // share of the density that ignores the arms
    double bulge;      // weight of the spheroid and the bar for this level
};
constexpr ArmShape kArm[kLevels] = {
    {2.0, 0.375, 0.5, 1.0}, {2.0, 0.375, 0.5, 1.0}, {4.0, 0.2734375, 0.3, 0.5}, {8.0, 0.196380615234375, 0.12, 0.15}};

struct ClassRange {
    double tLo, tHi, lLo, lHi, mLo, mHi;
    const char* letter;
    const char* lumClass;
    const char* description;
};
// Indexed by StarClass. Luminosity is interpolated logarithmically, hot end first.
constexpr ClassRange kClass[] = {
    {3700, 2400, 0.07, 0.0005, 0.45, 0.08, "M", "V", "Red dwarf"},
    {5200, 3700, 0.6, 0.08, 0.8, 0.45, "K", "V", "Orange dwarf"},
    {6000, 5200, 1.5, 0.6, 1.04, 0.8, "G", "V", "Yellow dwarf"},
    {7500, 6000, 5.0, 1.5, 1.4, 1.04, "F", "V", "Yellow-white dwarf"},
    {10000, 7500, 25.0, 5.0, 2.1, 1.4, "A", "V", "White main-sequence star"},
    {30000, 10000, 30000.0, 25.0, 16.0, 2.1, "B", "V", "Blue-white main-sequence star"},
    {50000, 30000, 1.0e6, 3.0e4, 90.0, 16.0, "O", "V", "Blue main-sequence star"},
    {4800, 3900, 500.0, 50.0, 2.5, 0.9, "K", "III", "Orange giant"},
    {3800, 3000, 3000.0, 200.0, 5.0, 0.9, "M", "III", "Red giant"},
    {4300, 3300, 3.0e5, 1.0e4, 25.0, 9.0, "M", "I", "Red supergiant"},
    {25000, 10000, 5.0e5, 5.0e4, 40.0, 15.0, "B", "I", "Blue supergiant"},
    {30000, 6000, 0.01, 0.0001, 1.2, 0.5, "D", "", "White dwarf"},
    {12000, 8000, 2.0, 0.02, kStellarHoleMaxMass, kStellarHoleMinMass, "BH", "", "Stellar black hole"},   // light of its accretion disk
};

struct ClassWeight {
    StarClass cls;
    double weight;
    double tMin, tMax;   // slice of the class range used by this level (0 = hot end)
};
const std::vector<ClassWeight>& levelClasses(int level) {
    static const std::vector<ClassWeight> table[kLevels] = {
        {{StarClass::M, 0.78, 0, 1}, {StarClass::K, 0.15, 0, 1}, {StarClass::WhiteDwarf, 0.07, 0, 1}},
        {{StarClass::G, 0.55, 0, 1}, {StarClass::F, 0.45, 0, 1}},
        {{StarClass::A, 0.54, 0, 1}, {StarClass::KGiant, 0.30, 0, 1}, {StarClass::MGiant, 0.05, 0, 1}, {StarClass::B, 0.10, 0.55, 1},
         {StarClass::BlackHole, 0.01, 0, 1}},
        {{StarClass::B, 0.55, 0, 0.55}, {StarClass::O, 0.12, 0, 1}, {StarClass::RedSupergiant, 0.18, 0, 1}, {StarClass::BlueSupergiant, 0.15, 0, 1}},
    };
    return table[level];
}

bool isSpheroidal(GalaxyType t) { return t == GalaxyType::Elliptical || t == GalaxyType::DwarfElliptical; }

double floorDiv(double v, double s) { return std::floor(v / s); }

uint64_t cellSeed(uint64_t seed, const CellKey& k, uint64_t salt) {
    return hashCombine(seed, uint64_t(uint32_t(k.level)), uint64_t(uint32_t(k.x)), uint64_t(uint32_t(k.y)), uint64_t(uint32_t(k.z)), salt);
}

// Smooth lattice noise in [-1, 1].
double latticeNoise(uint64_t seed, const dvec3& p) {
    double fx = std::floor(p.x), fy = std::floor(p.y), fz = std::floor(p.z);
    double tx = p.x - fx, ty = p.y - fy, tz = p.z - fz;
    tx = tx * tx * (3 - 2 * tx); ty = ty * ty * (3 - 2 * ty); tz = tz * tz * (3 - 2 * tz);
    auto corner = [&](int dx, int dy, int dz) {
        uint64_t h = hashCombine(seed, uint64_t(int64_t(fx) + dx), uint64_t(int64_t(fy) + dy), uint64_t(int64_t(fz) + dz));
        return double(h >> 11) * (2.0 / 9007199254740992.0) - 1.0;
    };
    double x00 = lerp(corner(0, 0, 0), corner(1, 0, 0), tx), x10 = lerp(corner(0, 1, 0), corner(1, 1, 0), tx);
    double x01 = lerp(corner(0, 0, 1), corner(1, 0, 1), tx), x11 = lerp(corner(0, 1, 1), corner(1, 1, 1), tx);
    return lerp(lerp(x00, x10, ty), lerp(x01, x11, ty), tz);
}

}  // namespace

size_t CellKeyHash::operator()(const CellKey& k) const {
    return size_t(hashCombine(uint64_t(uint32_t(k.level)), uint64_t(uint32_t(k.x)), uint64_t(uint32_t(k.y)), uint64_t(uint32_t(k.z))));
}

double Galaxy::clumpFactor(const dvec3& p) const {
    dvec3 q = p / p_.clumpScale;
    double n = latticeNoise(p_.seed, q) * 0.65 + latticeNoise(p_.seed ^ 0x5bd1e995ull, q * 2.7) * 0.35;
    return std::max(0.0, 1.0 + p_.clumpiness * 2.2 * n);
}

// Density of a level before its population share is applied.
double Galaxy::shape(int level, const dvec3& p) const {
    const double radius = std::sqrt(p.x * p.x + p.z * p.z);
    if (radius > p_.radius || std::fabs(p.y) > p_.halfHeight) return 0.0;
    const ArmShape& a = kArm[level];

    double disk = 0.0;
    if (p_.diskDensity > 0) {
        double radial = p_.ringRadius > 0 ? std::exp(-0.5 * (radius - p_.ringRadius) * (radius - p_.ringRadius) / (p_.ringWidth * p_.ringWidth))
                                          : std::exp(-radius / p_.diskScaleLength);
        disk = p_.diskDensity * radial * std::exp(-std::fabs(p.y) / p_.diskScaleHeight);
        if (p_.arms > 0) {
            double phase = p_.arms * (std::atan2(p.z, p.x) - p_.armPitchFactor * std::log(std::max(radius, 1.0) / (0.05 * p_.radius)));
            double s = 0.5 * (1.0 + std::cos(phase));
            double arms = a.floor + (1.0 - a.floor) * std::pow(s, a.power) / a.mean;
            // The arms dissolve into the bulge near the centre.
            disk *= 1.0 + (arms - 1.0) * smoothstep(p_.radius / 30.0, p_.radius * 7.0 / 60.0, radius);
        }
        disk *= 1.0 - smoothstep(p_.radius * (5.0 / 6.0), p_.radius, radius);
    }

    double spheroid = 0.0;
    if (p_.bulgeDensity > 0) {
        double by = p.y / p_.bulgeFlattening, bz = p.z / p_.bulgeElongation;
        double r = std::sqrt(p.x * p.x + by * by + bz * bz);
        spheroid = p_.bulgeDensity * std::exp(-r / p_.bulgeScale);
        if (isSpheroidal(p_.type)) spheroid *= 1.0 - smoothstep(0.8 * p_.radius, p_.radius, r);
    }
    if (p_.barDensity > 0) {
        double bx = p.x / p_.barLength, bw2 = (p.y * p.y + p.z * p.z) / (p_.barWidth * p_.barWidth);
        spheroid += p_.barDensity * std::exp(-std::sqrt(bx * bx + bw2));
    }

    double total = disk + a.bulge * spheroid;
    if (p_.clumpiness > 0) total *= clumpFactor(p);
    return std::min(total, kMaxDensity);
}

void Galaxy::integrate() const {
    // Midpoint integration in cylindrical coordinates; quadratic spacing in height puts more samples
    // near the plane, where the density changes fastest.
    const int nr = 96, nt = 24, ny = 48;
    double total = 0, bright = 0;
    for (int ir = 0; ir < nr; ++ir) {
        double r = (ir + 0.5) * p_.radius / nr;
        for (int iy = 0; iy < ny; ++iy) {
            double u0 = double(iy) / ny, u1 = double(iy + 1) / ny;
            double y0 = p_.halfHeight * u0 * u0, y1 = p_.halfHeight * u1 * u1;
            double ringAll = 0, ringBright = 0;
            for (int side = -1; side <= 1; side += 2) {
                double y = side * 0.5 * (y0 + y1);
                for (int it = 0; it < nt; ++it) {
                    double t = (it + 0.5) * 2.0 * kPi / nt;
                    dvec3 p(r * std::cos(t), y, r * std::sin(t));
                    for (int level = 0; level < kLevels; ++level) {
                        double d = kLevelFraction[level] * shape(level, p);
                        ringAll += d;
                        if (level == kLevels - 1) ringBright += d;
                    }
                }
            }
            double volume = 2.0 * kPi * r * (p_.radius / nr) * (y1 - y0) / nt;
            total += ringAll * volume;
            bright += ringBright * volume;
        }
    }
    totalStars_ = total;
    brightFraction_ = kLevelFraction[kLevels - 1] * std::min(1.0, kBrightStarBudget / std::max(bright, 1.0));
}

double Galaxy::totalStars() const {
    std::call_once(integrated_, [this] { integrate(); });
    return totalStars_;
}

double Galaxy::brightFraction() const {
    std::call_once(integrated_, [this] { integrate(); });
    return brightFraction_;
}

double Galaxy::levelDensity(int level, const dvec3& p) const {
    double s = shape(level, p);
    if (s <= 0) return 0.0;
    return (level == kLevels - 1 ? brightFraction() : kLevelFraction[level]) * s;
}

double Galaxy::density(const dvec3& p) const {
    double sum = 0;
    for (int l = 0; l < kLevels; ++l) sum += levelDensity(l, p);
    return sum;
}

double Galaxy::distanceOutside(const dvec3& p) const {
    if (isSpheroidal(p_.type)) {
        double by = p.y / p_.bulgeFlattening, bz = p.z / p_.bulgeElongation;
        return std::max(0.0, std::sqrt(p.x * p.x + by * by + bz * bz) - 0.45 * p_.radius);
    }
    double radius = std::sqrt(p.x * p.x + p.z * p.z);
    return std::hypot(std::max(0.0, radius - p_.radius * (5.0 / 6.0)), std::max(0.0, std::fabs(p.y) - p_.halfHeight * 0.25));
}

CellKey Galaxy::cellAt(int level, const dvec3& p) {
    double s = kCellSize[level];
    return {level, int32_t(floorDiv(p.x, s)), int32_t(floorDiv(p.y, s)), int32_t(floorDiv(p.z, s))};
}

dvec3 Galaxy::cellOrigin(const CellKey& key) {
    double s = kCellSize[key.level];
    return {key.x * s, key.y * s, key.z * s};
}

bool Galaxy::cellInsideGalaxy(const CellKey& key) const {
    double s = kCellSize[key.level];
    dvec3 c = cellOrigin(key) + dvec3(s, s, s) * 0.5;
    double reach = s * 0.87;
    return std::sqrt(c.x * c.x + c.z * c.z) - reach < p_.radius && std::fabs(c.y) - reach < p_.halfHeight;
}

int Galaxy::brightHalfExtent() const { return int(std::ceil(p_.radius / kCellSize[kLevels - 1])); }
int Galaxy::brightHalfExtentY() const { return int(std::ceil(p_.halfHeight / kCellSize[kLevels - 1])); }

std::vector<Star> Galaxy::generateCell(const CellKey& key) const {
    std::vector<Star> stars;
    // The supermassive black hole is the first star of the bright cell at the origin, at offset zero:
    // exactly the centre of the galaxy.
    if (p_.centralBlackHole && key == CellKey{kLevels - 1, 0, 0, 0}) {
        StarInfo hole = centralBlackHoleInfo();
        stars.push_back({0.0f, 0.0f, 0.0f, float(hole.lum), float(hole.temp), uint32_t(hashCombine(p_.seed, 0x534D4248ull)), StarClass::BlackHole});
    }
    std::vector<dvec3> realWorldPos;
    if (p_.isMilkyWay) {
        for (const Star& rs : realStarsInCell(key)) {
            stars.push_back(rs);
            realWorldPos.push_back(starPosition(key, rs));
        }
    }
    if (!cellInsideGalaxy(key)) return stars;
    const double s = kCellSize[key.level];
    const dvec3 origin = cellOrigin(key);
    const double volume = s * s * s;
    // Cheap rejection of the cells of the empty outskirts.
    if (levelDensity(key.level, origin + dvec3(s, s, s) * 0.5) * volume * 65.0 < 1e-3) return stars;

    // Upper bound of the density inside the cell, used for rejection sampling.
    double bound = 0;
    for (int i = 0; i <= 2; ++i)
        for (int j = 0; j <= 2; ++j)
            for (int k = 0; k <= 2; ++k)
                bound = std::max(bound, levelDensity(key.level, origin + dvec3(i, j, k) * (s * 0.5)));
    bound *= 1.3;
    const double expected = bound * volume;
    if (expected < 1e-3) return stars;

    Rng rng(cellSeed(p_.seed, key, 0));
    const uint32_t candidates = uint32_t(expected + rng.uniform());
    const float maxLocal = std::nextafter(float(s), 0.0f);
    stars.reserve(stars.size() + candidates);
    for (uint32_t i = 0; i < candidates; ++i) {
        float fx = std::min(float(rng.uniform() * s), maxLocal);
        float fy = std::min(float(rng.uniform() * s), maxLocal);
        float fz = std::min(float(rng.uniform() * s), maxLocal);
        double accept = rng.uniform();
        uint32_t starSeed = rng.next32();
        dvec3 p = origin + dvec3(double(fx), double(fy), double(fz));
        if (accept * bound >= levelDensity(key.level, p)) continue;
        bool tooClose = false;
        for (const dvec3& rp : realWorldPos) {
            if (length(p - rp) < 0.5) {
                tooClose = true;
                break;
            }
        }
        if (tooClose) continue;
        StarInfo info = describeStar(key.level, starSeed);
        stars.push_back({fx, fy, fz, float(info.lum), float(info.temp), starSeed, info.cls});
    }
    return stars;
}

std::vector<Nebula> Galaxy::generateNebulae(const CellKey& cell) const {
    std::vector<Nebula> out;
    if (cell.level != kLevels - 1 || !cellInsideGalaxy(cell)) return out;
    const double s = kCellSize[cell.level];
    const dvec3 origin = cellOrigin(cell);
    // Nebulae follow the young, bright population (level 2).
    double bound = 0;
    for (int i = 0; i <= 2; ++i)
        for (int j = 0; j <= 2; ++j)
            for (int k = 0; k <= 2; ++k) bound = std::max(bound, shape(2, origin + dvec3(i, j, k) * (s * 0.5)));
    const double expected = kLevelFraction[2] * bound * s * s * s * kNebulaePerBrightStar;
    if (expected < 1e-4) return out;
    Rng rng(cellSeed(p_.seed, cell, 0x4E454255ull));
    const int candidates = std::min(int(expected + rng.uniform()), 8);
    const bool oldPopulation = isSpheroidal(p_.type) || p_.type == GalaxyType::Lenticular;
    for (int i = 0; i < candidates; ++i) {
        dvec3 p = origin + dvec3(rng.uniform(), rng.uniform(), rng.uniform()) * s;
        double accept = rng.uniform(), pick = rng.uniform(), size = rng.uniform();
        uint32_t seed = rng.next32();
        if (accept * bound >= shape(2, p)) continue;
        Nebula n;
        n.pos = p;
        n.seed = seed;
        // Galaxies without star formation only keep what dying stars leave behind.
        if (oldPopulation) pick = 0.55 + pick * 0.35;
        if (pick < 0.40) { n.type = NebulaType::Emission; n.radius = 20.0 * std::pow(10.0, size); }
        else if (pick < 0.55) { n.type = NebulaType::Reflection; n.radius = 3.0 * std::pow(7.0, size); }
        else if (pick < 0.75) { n.type = NebulaType::Planetary; n.radius = 0.3 * std::pow(10.0, size); }
        else if (pick < 0.90) { n.type = NebulaType::SupernovaRemnant; n.radius = 10.0 * std::pow(12.0, size); }
        else { n.type = NebulaType::Dark; n.radius = 10.0 * std::pow(8.0, size); }
        n.name = proceduralName(hashCombine(p_.seed, uint64_t(seed), 0x4E414D45ull), 2, 3) +
                 (n.type == NebulaType::SupernovaRemnant ? " Remnant" : n.type == NebulaType::Dark ? " Cloud" : " Nebula");
        out.push_back(std::move(n));
    }
    return out;
}

std::vector<GlowSprite> Galaxy::glowCloud(size_t target, bool sparkles) const {
    std::vector<GlowSprite> out;
    // About a third of the bounding box holds light, so aim for three times fewer grid cells.
    const double boxVolume = 4.0 * p_.radius * p_.radius * 2.0 * p_.halfHeight;
    const double step = std::max(64.0, std::cbrt(boxVolume / (3.0 * double(std::max<size_t>(target, 1)))));
    const int half = int(std::ceil(p_.radius / step)), halfY = int(std::ceil(p_.halfHeight / step));
    for (int x = -half; x < half; ++x)
        for (int y = -halfY; y < halfY; ++y)
            for (int z = -half; z < half; ++z) {
                Rng rng(hashCombine(p_.seed, uint64_t(uint32_t(x)), uint64_t(uint32_t(y)), uint64_t(uint32_t(z)), 0x474C4F57ull));
                dvec3 p = dvec3(x + rng.uniform(), y + rng.uniform(), z + rng.uniform()) * step;
                double rho = shape(0, p);
                if (rho < kSolarNeighbourhoodDensity * 0.02) continue;
                // Blue where young bright stars are frequent, warm where the population is old.
                double young = saturate(shape(kLevels - 1, p) / rho * 0.5);
                out.push_back({float(p.x), float(p.y), float(p.z), float(1.45 * step),
                               float(std::min(std::pow(rho / kSolarNeighbourhoodDensity, 0.75), 7.0) * step / 1024.0),
                               uint8_t(lerp(255, 150, young)), uint8_t(lerp(205, 190, young)), uint8_t(lerp(150, 255, young))});
            }
    if (!sparkles) return out;

    // One candidate per cell of a grid twice as fine, kept with a probability that follows the density
    // of the brightest stars.
    const double fine = step * 0.5;
    const int fineHalf = int(std::ceil(p_.radius / fine)), fineHalfY = int(std::ceil(p_.halfHeight / fine));
    const double reference = 0.2 * p_.diskDensity + 0.05 * p_.bulgeDensity + 1e-9;
    for (int x = -fineHalf; x < fineHalf; ++x)
        for (int y = -fineHalfY; y < fineHalfY; ++y)
            for (int z = -fineHalf; z < fineHalf; ++z) {
                Rng rng(hashCombine(p_.seed, uint64_t(uint32_t(x)), uint64_t(uint32_t(y)), uint64_t(uint32_t(z)), 0x53504152ull));
                dvec3 p = dvec3(x + rng.uniform(), y + rng.uniform(), z + rng.uniform()) * fine;
                double bright = shape(kLevels - 1, p);
                if (bright <= 0 || rng.uniform() * reference >= bright) continue;
                double young = saturate(bright / std::max(shape(0, p), 1e-12) * 0.5);
                out.push_back({float(p.x), float(p.y), float(p.z), float(0.35 * fine), float(rng.range(8.0, 28.0)),
                               uint8_t(lerp(255, 185, young)), uint8_t(lerp(215, 215, young)), uint8_t(lerp(170, 255, young))});
            }
    return out;
}

StarInfo Galaxy::centralBlackHoleInfo() const {
    Rng rng(hashCombine(p_.seed, 0x534D4248ull));
    StarInfo info;
    info.cls = StarClass::BlackHole;
    // The Milky Way's is Sagittarius A*. Elsewhere the hole grows with the galaxy, as the observed ones do
    // with the mass of their bulge, from that of the Milky Way, with the scatter of the real ones.
    constexpr double kMilkyWayStars = 9.0e10;
    info.mass = p_.isMilkyWay ? kSgrAStarMass
                              : clampd(kSgrAStarMass * std::pow(totalStars() / kMilkyWayStars, 1.1) * std::exp(rng.range(-1.0, 1.0)), 1.0e5, 2.0e10);
    info.radius = schwarzschildRadiusKm(info.mass) / kSolarRadiusKm;
    // Sagittarius A* starves: its disc gives off a few hundred suns (10^36 erg/s). The others are
    // taken as more active.
    info.lum = p_.isMilkyWay ? 300.0 : 2.0e4 * std::sqrt(info.mass / 4.0e6);
    info.temp = 15000.0;
    info.spectral = "SMBH";
    info.description = "Supermassive black hole";
    return info;
}

StarInfo Galaxy::describe(const StarId& id, const Star& star) const {
    if (isCentralBlackHole(id)) return centralBlackHoleInfo();
    if (p_.isMilkyWay) {
        StarInfo real;
        if (describeRealStar(id, real)) return real;
    }
    return describeStar(id.cell.level, star.seed);
}

std::string Galaxy::starName(const StarId& id) const {
    if (p_.isMilkyWay) {
        std::string real;
        if (realStarName(id, real)) return real;
    }
    return wx::starName(p_.seed, id);
}

StarInfo describeStar(int level, uint32_t starSeed) {
    Rng rng(hashCombine(0x57A2ull, uint64_t(starSeed), uint64_t(level)));
    const auto& classes = levelClasses(level);
    double pick = rng.uniform();
    const ClassWeight* chosen = &classes.back();
    for (const auto& c : classes) {
        if (pick < c.weight) { chosen = &c; break; }
        pick -= c.weight;
    }
    const ClassRange& r = kClass[int(chosen->cls)];
    // Hot, bright stars are rarer inside a class: skew towards the cool end.
    double t = chosen->tMin + (chosen->tMax - chosen->tMin) * std::pow(rng.uniform(), 0.7);
    StarInfo info;
    info.cls = chosen->cls;
    info.temp = r.tLo + (r.tHi - r.tLo) * t;
    info.lum = std::exp(lerp(std::log(r.lLo), std::log(r.lHi), t)) * std::exp(rng.range(-0.15, 0.15));
    info.mass = lerp(r.mLo, r.mHi, t);
    info.description = r.description;
    if (info.cls == StarClass::BlackHole) {
        info.radius = schwarzschildRadiusKm(info.mass) / kSolarRadiusKm;
        info.spectral = "BH";
        return info;
    }
    info.radius = info.cls == StarClass::WhiteDwarf ? rng.range(0.008, 0.015)
                                                    : std::sqrt(info.lum) * (5772.0 / info.temp) * (5772.0 / info.temp);
    int sub = std::clamp(int(t * 10.0), 0, 9);
    if (info.cls == StarClass::WhiteDwarf) {
        info.spectral = "DA" + std::to_string(std::clamp(int(50400.0 / info.temp), 1, 9));
    } else {
        info.spectral = std::string(r.letter) + std::to_string(sub) + " " + r.lumClass;
    }
    return info;
}

std::string proceduralName(uint64_t seed, int minSyllables, int maxSyllables) {
    static const char* const onsets[] = {"b", "c", "d", "f", "g", "h", "k", "l", "m", "n", "p", "r", "s", "t", "v", "z",
                                         "br", "cr", "dr", "th", "sh", "kh", "st", "tr", "al", "el", "or", "x", "qu", "y"};
    static const char* const nuclei[] = {"a", "e", "i", "o", "u", "ae", "ia", "ei", "ou", "y", "ua", "eo"};
    static const char* const codas[] = {"", "", "", "n", "r", "s", "l", "x", "th", "m", "k", "nd"};
    Rng rng(seed);
    std::string name;
    int syllables = rng.rangeInt(minSyllables, maxSyllables);
    for (int i = 0; i < syllables; ++i) {
        name += onsets[rng.rangeInt(0, 29)];
        name += nuclei[rng.rangeInt(0, 11)];
        if (i == syllables - 1 || rng.uniform() < 0.3) name += codas[rng.rangeInt(0, 11)];
    }
    name[0] = char(std::toupper(static_cast<unsigned char>(name[0])));
    return name;
}

std::string starName(uint64_t galaxySeed, const StarId& id) {
    uint64_t seed = hashCombine(galaxySeed, CellKeyHash{}(id.cell), uint64_t(id.index), 0x4E414D45ull);
    return proceduralName(seed, 2, 3) + "-" + std::to_string(100 + mix64(seed) % 900);
}

const char* galaxyTypeName(GalaxyType t) {
    switch (t) {
        case GalaxyType::Spiral: return "Spiral galaxy";
        case GalaxyType::BarredSpiral: return "Barred spiral galaxy";
        case GalaxyType::Elliptical: return "Elliptical galaxy";
        case GalaxyType::Lenticular: return "Lenticular galaxy";
        case GalaxyType::Irregular: return "Irregular galaxy";
        case GalaxyType::Ring: return "Ring galaxy";
        case GalaxyType::DwarfElliptical: return "Dwarf elliptical galaxy";
        case GalaxyType::DwarfIrregular: return "Dwarf irregular galaxy";
    }
    return "Galaxy";
}

const char* nebulaTypeName(NebulaType t) {
    switch (t) {
        case NebulaType::Emission: return "Emission nebula";
        case NebulaType::Reflection: return "Reflection nebula";
        case NebulaType::Planetary: return "Planetary nebula";
        case NebulaType::SupernovaRemnant: return "Supernova remnant";
        case NebulaType::Dark: return "Dark nebula";
    }
    return "Nebula";
}

void temperatureToRgb(double kelvin, float rgb[3]) {
    double t = clampd(kelvin, 1000.0, 40000.0) / 100.0;
    double r, g, b;
    if (t <= 66.0) {
        r = 255.0;
        g = 99.4708025861 * std::log(t) - 161.1195681661;
        b = t <= 19.0 ? 0.0 : 138.5177312231 * std::log(t - 10.0) - 305.0447927307;
    } else {
        r = 329.698727446 * std::pow(t - 60.0, -0.1332047592);
        g = 288.1221695283 * std::pow(t - 60.0, -0.0755148492);
        b = 255.0;
    }
    rgb[0] = float(saturate(r / 255.0));
    rgb[1] = float(saturate(g / 255.0));
    rgb[2] = float(saturate(b / 255.0));
}

void starLightRgb(double kelvin, float rgb[3]) {
    float encoded[3];
    temperatureToRgb(kelvin, encoded);
    double c[3];
    for (int i = 0; i < 3; ++i) c[i] = std::pow(double(encoded[i]), 2.2);
    const double y = 0.2126 * c[0] + 0.7152 * c[1] + 0.0722 * c[2];
    double top = 1e-6;
    for (int i = 0; i < 3; ++i) top = std::max(top, c[i] = std::max(y + kStarColourBoost * (c[i] - y), 0.0));
    for (int i = 0; i < 3; ++i) rgb[i] = float(c[i] / top);
}

}  // namespace wx
