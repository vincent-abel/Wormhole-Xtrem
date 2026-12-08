#include "galaxy/galaxy.h"

#include <algorithm>
#include <cctype>
#include <cmath>

#include "core/hash.h"

namespace wx {

namespace {

// Share of the stellar population in each level, faintest first.
constexpr double kLevelFraction[kLevels] = {0.9584, 0.04, 0.0015, 0.00003};

constexpr double kDiskCentralDensity = 0.062;   // stars / ly^3 at the centre of the disk
constexpr double kDiskScaleLength = 9000.0;
constexpr double kDiskScaleHeight = 900.0;
constexpr double kBulgeCentralDensity = 0.15;
constexpr double kBulgeScale = 2500.0;
constexpr double kBulgeFlattening = 0.6;
constexpr double kArmPitchFactor = 4.33;        // 1 / tan(13 degrees)

struct ArmShape {
    double power;      // sharpness of the arms
    double mean;       // mean of ((1 + cos) / 2)^power over one turn
    double floor;      // share of the density that ignores the arms
    double bulge;      // weight of the bulge for this level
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
        {{StarClass::A, 0.55, 0, 1}, {StarClass::KGiant, 0.30, 0, 1}, {StarClass::MGiant, 0.05, 0, 1}, {StarClass::B, 0.10, 0.55, 1}},
        {{StarClass::B, 0.55, 0, 0.55}, {StarClass::O, 0.12, 0, 1}, {StarClass::RedSupergiant, 0.18, 0, 1}, {StarClass::BlueSupergiant, 0.15, 0, 1}},
    };
    return table[level];
}

double armFactor(int level, double radius, double theta) {
    const ArmShape& a = kArm[level];
    double phase = 2.0 * (theta - kArmPitchFactor * std::log(std::max(radius, 1.0) / 3000.0));
    double s = 0.5 * (1.0 + std::cos(phase));
    double arms = a.floor + (1.0 - a.floor) * std::pow(s, a.power) / a.mean;
    // The arms dissolve into the bulge near the centre.
    double blend = smoothstep(2000.0, 7000.0, radius);
    return 1.0 + (arms - 1.0) * blend;
}

double floorDiv(double v, double s) { return std::floor(v / s); }

}  // namespace

size_t CellKeyHash::operator()(const CellKey& k) const {
    return size_t(hashCombine(uint64_t(uint32_t(k.level)), uint64_t(uint32_t(k.x)), uint64_t(uint32_t(k.y)), uint64_t(uint32_t(k.z))));
}

double Galaxy::levelDensity(int level, const dvec3& p) const {
    double radius = std::sqrt(p.x * p.x + p.z * p.z);
    if (radius > kGalaxyRadius || std::fabs(p.y) > kGalaxyHalfHeight) return 0.0;
    double theta = std::atan2(p.z, p.x);
    double disk = kDiskCentralDensity * std::exp(-radius / kDiskScaleLength - std::fabs(p.y) / kDiskScaleHeight);
    disk *= armFactor(level, radius, theta) * (1.0 - smoothstep(50000.0, kGalaxyRadius, radius));
    double by = p.y / kBulgeFlattening;
    double bulge = kBulgeCentralDensity * std::exp(-std::sqrt(radius * radius + by * by) / kBulgeScale);
    return kLevelFraction[level] * (disk + kArm[level].bulge * bulge);
}

double Galaxy::density(const dvec3& p) const {
    double sum = 0;
    for (int l = 0; l < kLevels; ++l) sum += levelDensity(l, p);
    return sum;
}

CellKey Galaxy::cellAt(int level, const dvec3& p) {
    double s = kCellSize[level];
    return {level, int32_t(floorDiv(p.x, s)), int32_t(floorDiv(p.y, s)), int32_t(floorDiv(p.z, s))};
}

dvec3 Galaxy::cellOrigin(const CellKey& key) {
    double s = kCellSize[key.level];
    return {key.x * s, key.y * s, key.z * s};
}

bool Galaxy::cellInsideGalaxy(const CellKey& key) {
    double s = kCellSize[key.level];
    dvec3 c = cellOrigin(key) + dvec3(s, s, s) * 0.5;
    double reach = s * 0.87;
    return std::sqrt(c.x * c.x + c.z * c.z) - reach < kGalaxyRadius && std::fabs(c.y) - reach < kGalaxyHalfHeight;
}

std::vector<Star> Galaxy::generateCell(const CellKey& key) const {
    std::vector<Star> stars;
    if (!cellInsideGalaxy(key)) return stars;
    const double s = kCellSize[key.level];
    const dvec3 origin = cellOrigin(key);

    // Upper bound of the density inside the cell, used for rejection sampling.
    double bound = 0;
    for (int i = 0; i <= 2; ++i)
        for (int j = 0; j <= 2; ++j)
            for (int k = 0; k <= 2; ++k)
                bound = std::max(bound, levelDensity(key.level, origin + dvec3(i, j, k) * (s * 0.5)));
    bound *= 1.3;
    const double expected = bound * s * s * s;
    if (expected < 1e-3) return stars;

    Rng rng(hashCombine(seed_, uint64_t(uint32_t(key.level)), uint64_t(uint32_t(key.x)), uint64_t(uint32_t(key.y)), uint64_t(uint32_t(key.z))));
    const uint32_t candidates = uint32_t(expected + rng.uniform());
    const float maxLocal = std::nextafter(float(s), 0.0f);
    stars.reserve(candidates);
    for (uint32_t i = 0; i < candidates; ++i) {
        float fx = std::min(float(rng.uniform() * s), maxLocal);
        float fy = std::min(float(rng.uniform() * s), maxLocal);
        float fz = std::min(float(rng.uniform() * s), maxLocal);
        double accept = rng.uniform();
        uint32_t starSeed = rng.next32();
        dvec3 p = origin + dvec3(double(fx), double(fy), double(fz));
        if (accept * bound >= levelDensity(key.level, p)) continue;
        StarInfo info = describeStar(key.level, starSeed);
        stars.push_back({fx, fy, fz, float(info.lum), float(info.temp), starSeed, info.cls});
    }
    return stars;
}

double Galaxy::estimateTotalStars() const {
    // Midpoint integration in cylindrical coordinates, fine enough for the smooth density.
    const int nr = 600, nt = 96, ny = 160;
    double total = 0;
    for (int ir = 0; ir < nr; ++ir) {
        double r = (ir + 0.5) * kGalaxyRadius / nr;
        for (int iy = 0; iy < ny; ++iy) {
            // Quadratic spacing puts more samples near the plane, where the density changes fastest.
            double u0 = double(iy) / ny, u1 = double(iy + 1) / ny;
            double y0 = kGalaxyHalfHeight * u0 * u0, y1 = kGalaxyHalfHeight * u1 * u1;
            double y = 0.5 * (y0 + y1);
            double ring = 0;
            for (int it = 0; it < nt; ++it) {
                double t = (it + 0.5) * 2.0 * kPi / nt;
                ring += density({r * std::cos(t), y, r * std::sin(t)});
            }
            total += ring / nt * 2.0 * kPi * r * (kGalaxyRadius / nr) * (y1 - y0) * 2.0;
        }
    }
    return total;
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
    info.radius = info.cls == StarClass::WhiteDwarf ? rng.range(0.008, 0.015)
                                                    : std::sqrt(info.lum) * (5772.0 / info.temp) * (5772.0 / info.temp);
    int sub = std::clamp(int(t * 10.0), 0, 9);
    if (info.cls == StarClass::WhiteDwarf) {
        info.spectral = "DA" + std::to_string(std::clamp(int(50400.0 / info.temp), 1, 9));
    } else {
        info.spectral = std::string(r.letter) + std::to_string(sub) + " " + r.lumClass;
    }
    info.description = r.description;
    return info;
}

std::string starName(uint64_t galaxySeed, const StarId& id) {
    static const char* const onsets[] = {"b", "c", "d", "f", "g", "h", "k", "l", "m", "n", "p", "r", "s", "t", "v", "z",
                                         "br", "cr", "dr", "th", "sh", "kh", "st", "tr", "al", "el", "or", "x", "qu", "y"};
    static const char* const nuclei[] = {"a", "e", "i", "o", "u", "ae", "ia", "ei", "ou", "y", "ua", "eo"};
    static const char* const codas[] = {"", "", "", "n", "r", "s", "l", "x", "th", "m", "k", "nd"};
    Rng rng(hashCombine(galaxySeed, CellKeyHash{}(id.cell), uint64_t(id.index), 0x4E414D45ull));
    std::string name;
    int syllables = rng.rangeInt(2, 3);
    for (int i = 0; i < syllables; ++i) {
        name += onsets[rng.rangeInt(0, 29)];
        name += nuclei[rng.rangeInt(0, 11)];
        if (i == syllables - 1 || rng.uniform() < 0.3) name += codas[rng.rangeInt(0, 11)];
    }
    name[0] = char(std::toupper(static_cast<unsigned char>(name[0])));
    name += "-" + std::to_string(100 + rng.rangeInt(0, 899));
    return name;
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

}  // namespace wx
