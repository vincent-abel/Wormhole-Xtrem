// Deterministic procedural galaxy.
//
// Stars are split into four luminosity levels. Each level lives on its own cubic grid: faint, numerous
// stars use small cells that are only generated near the ship, while rare, bright stars use large cells
// and can be seen from far away. Every star belongs to exactly one cell of one level, and a cell is a
// pure function of (galaxy seed, level, cell coordinates).
#pragma once
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "core/math.h"

namespace wx {

constexpr int kLevels = 4;
constexpr double kCellSize[kLevels] = {16.0, 64.0, 256.0, 1024.0};   // light-years
constexpr double kGalaxyRadius = 60000.0;                            // light-years
constexpr double kGalaxyHalfHeight = 8192.0;                         // light-years

enum class StarClass : uint8_t { M, K, G, F, A, B, O, KGiant, MGiant, RedSupergiant, BlueSupergiant, WhiteDwarf };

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
    double radius;    // solar radii
    std::string spectral;      // e.g. "G2 V"
    std::string description;   // e.g. "Yellow dwarf"
};

class Galaxy {
public:
    explicit Galaxy(uint64_t seed) : seed_(seed) {}
    uint64_t seed() const { return seed_; }

    // Number density of all stars, per cubic light-year.
    double density(const dvec3& p) const;
    // Number density of the stars of one level.
    double levelDensity(int level, const dvec3& p) const;
    // All stars of a cell, always in the same order.
    std::vector<Star> generateCell(const CellKey& key) const;
    // Estimated number of stars in the whole galaxy.
    double estimateTotalStars() const;

    static CellKey cellAt(int level, const dvec3& p);
    static dvec3 cellOrigin(const CellKey& key);
    static dvec3 starPosition(const CellKey& key, const Star& s) {
        return cellOrigin(key) + dvec3(double(s.x), double(s.y), double(s.z));
    }
    static bool cellInsideGalaxy(const CellKey& key);

private:
    uint64_t seed_;
};

StarInfo describeStar(int level, uint32_t starSeed);
std::string starName(uint64_t galaxySeed, const StarId& id);
// sRGB-ish colour (0..1) of a black body at the given temperature.
void temperatureToRgb(double kelvin, float rgb[3]);

}  // namespace wx
