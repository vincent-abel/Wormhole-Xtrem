// Deterministic procedural galaxy.
//
// One Galaxy class covers every morphological type through GalaxyParams: an exponential disk with
// spiral arms or a ring, a spheroid (the bulge, or the whole body of an elliptical), a bar and a
// clump field for irregulars.
//
// Stars are split into four luminosity levels. Each level lives on its own cubic grid: faint, numerous
// stars use small cells that are only generated near the ship, while rare, bright stars use large cells
// and can be seen from far away. Every star belongs to exactly one cell of one level, and a cell is a
// pure function of (galaxy seed, level, cell coordinates).
#pragma once
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

#include "core/math.h"
#include "galaxy/black_hole.h"

namespace wx {

constexpr int kLevels = 4;
constexpr double kCellSize[kLevels] = {16.0, 64.0, 256.0, 1024.0};   // light-years
constexpr double kSolarRadiusKm = 695700.0;

enum class StarClass : uint8_t { M, K, G, F, A, B, O, KGiant, MGiant, RedSupergiant, BlueSupergiant, WhiteDwarf, BlackHole };
enum class GalaxyType : uint8_t { Spiral, BarredSpiral, Elliptical, Lenticular, Irregular, Ring, DwarfElliptical, DwarfIrregular };
enum class NebulaType : uint8_t { Emission, Reflection, Planetary, SupernovaRemnant, Dark };

// Shape of a galaxy. Lengths in light-years, densities in stars per cubic light-year at the centre of
// the component. The defaults describe the home galaxy.
struct GalaxyParams {
    uint64_t seed = 0;
    GalaxyType type = GalaxyType::Spiral;
    double radius = 60000.0;           // nothing exists beyond this distance from the axis
    double halfHeight = 8192.0;        // nor beyond this distance from the plane
    double diskDensity = 0.062;        // 0 = no disk
    double diskScaleLength = 9000.0;
    double diskScaleHeight = 900.0;
    int arms = 2;                      // 0 = smooth disk
    double armPitchFactor = 4.33;      // 1 / tan(pitch angle)
    double ringRadius = 0.0;           // > 0: the disk is a ring of this radius...
    double ringWidth = 0.0;            // ...and this Gaussian width
    double bulgeDensity = 0.15;        // 0 = no spheroid
    double bulgeScale = 2500.0;
    double bulgeFlattening = 0.6;      // axis ratio along y (1 = round)
    double bulgeElongation = 1.0;      // axis ratio along z
    double barDensity = 0.0;           // 0 = no bar; the bar lies along x
    double barLength = 0.0;
    double barWidth = 0.0;
    double clumpiness = 0.0;           // 0..1, patchiness of irregular galaxies
    double clumpScale = 1000.0;
    bool centralBlackHole = true;
    bool isMilkyWay = false;
};

struct CellKey {
    int32_t level = 0, x = 0, y = 0, z = 0;
    bool operator==(const CellKey& o) const { return level == o.level && x == o.x && y == o.y && z == o.z; }
};
struct CellKeyHash {
    size_t operator()(const CellKey& k) const;
};

// One generated star. Its position is the cell origin plus (x, y, z), stored as floats so that the
// simulation and the renderer agree on the exact same coordinates.
struct Star {
    float x, y, z;       // light-years inside the cell
    float lum;           // solar luminosities
    float temp;          // kelvin
    uint32_t seed;
    StarClass cls;
};

struct StarId {
    CellKey cell;
    uint32_t index = 0;
    bool operator==(const StarId& o) const { return cell == o.cell && index == o.index; }
};

struct StarInfo {
    StarClass cls;
    double temp;      // kelvin
    double lum;       // solar luminosities
    double mass;      // solar masses
    double radius;    // solar radii (for a black hole: its Schwarzschild radius)
    std::string spectral;      // e.g. "G2 V"
    std::string description;   // e.g. "Yellow dwarf"
};

struct Nebula {
    dvec3 pos;            // galactic position, light-years
    double radius;        // light-years
    NebulaType type;
    uint32_t seed;
    std::string name;
};

// One soft sprite of the unresolved light of a galaxy.
struct GlowSprite {
    float x, y, z;        // galaxy frame, light-years
    float radius;         // light-years
    float brightness;
    uint8_t r, g, b;
};

class Galaxy {
public:
    explicit Galaxy(const GalaxyParams& params) : p_(params) {}
    // The home galaxy for a seed.
    explicit Galaxy(uint64_t seed) : Galaxy(homeParams(seed)) {}
    static GalaxyParams homeParams(uint64_t seed) {
        GalaxyParams p;
        p.seed = seed;
        p.isMilkyWay = true;
        return p;
    }

    uint64_t seed() const { return p_.seed; }
    const GalaxyParams& params() const { return p_; }
    double radius() const { return p_.radius; }

    // Number density of all stars, per cubic light-year.
    double density(const dvec3& p) const;
    // Number density of the stars of one level.
    double levelDensity(int level, const dvec3& p) const;
    // All stars of a cell, always in the same order.
    std::vector<Star> generateCell(const CellKey& key) const;
    // Nebulae whose centre lies in a cell of the brightest level.
    std::vector<Nebula> generateNebulae(const CellKey& brightCell) const;
    // Estimated number of stars in the whole galaxy.
    double totalStars() const;
    // A cloud of about `target` sprites standing for the light of the unresolved stars. With `sparkles`,
    // small bright sprites are added where bright young stars gather, which draws the arms sharply
    // when the galaxy is seen from outside without its individual stars.
    std::vector<GlowSprite> glowCloud(size_t target, bool sparkles = false) const;

    // How far a point is outside the luminous body (0 inside), and the scale used to brighten the
    // picture when the ship looks at the galaxy from that far.
    double distanceOutside(const dvec3& p) const;
    double exposureScale() const { return p_.radius / 10.0; }

    bool isCentralBlackHole(const StarId& id) const {
        return p_.centralBlackHole && id.cell == CellKey{kLevels - 1, 0, 0, 0} && id.index == 0;
    }
    // Properties of a star of this galaxy (the central black hole included).
    StarInfo describe(const StarId& id, const Star& star) const;
    std::string starName(const StarId& id) const;

    static CellKey cellAt(int level, const dvec3& p);
    static dvec3 cellOrigin(const CellKey& key);
    static dvec3 starPosition(const CellKey& key, const Star& s) {
        return cellOrigin(key) + dvec3(double(s.x), double(s.y), double(s.z));
    }
    bool cellInsideGalaxy(const CellKey& key) const;
    // Half extent of the grid of bright cells that can hold stars, in cells.
    int brightHalfExtent() const;
    int brightHalfExtentY() const;

private:
    double shape(int level, const dvec3& p) const;
    double clumpFactor(const dvec3& p) const;
    double brightFraction() const;
    void integrate() const;
    StarInfo centralBlackHoleInfo() const;

    GalaxyParams p_;
    mutable std::once_flag integrated_;
    mutable double totalStars_ = 0, brightFraction_ = 0;
};

StarInfo describeStar(int level, uint32_t starSeed);
std::string starName(uint64_t galaxySeed, const StarId& id);
// A pronounceable name from a seed, e.g. "Thaexku".
std::string proceduralName(uint64_t seed, int minSyllables, int maxSyllables);
const char* galaxyTypeName(GalaxyType t);
const char* nebulaTypeName(NebulaType t);
// sRGB-ish colour (0..1) of a black body at the given temperature.
void temperatureToRgb(double kelvin, float rgb[3]);
// Linear colour (brightest channel 1) of a star of that temperature as the eye takes it up close: the
// black body's own linear colour, pushed a little further from grey as a glowing body seen against the
// black of space looks. The Sun is a warm white, a red supergiant orange-red, a hot star blue-white.
void starLightRgb(double kelvin, float rgb[3]);

}  // namespace wx
