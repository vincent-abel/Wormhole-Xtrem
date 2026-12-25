// Deterministic stellar system generation: one star and its planets.
#pragma once
#include <optional>
#include <string>
#include <vector>

#include "galaxy/galaxy.h"
#include "world/wormholes.h"

namespace wx {

enum class PlanetType : uint8_t { Lava, Barren, Desert, Terran, Ocean, Ice, GasGiant, IceGiant };

// Kind of ring system. The first four are drawn by hand after the real ones of the Solar System; the
// last three are those the generator gives to other giants.
enum class RingStyle : uint8_t { None, Saturn, Uranus, Jupiter, Neptune, Icy, Dusty, Narrow };

// Rings lie in the planet's equatorial plane, between two distances from its centre. Their radial
// profile (bands, gaps, ringlets) is computed from the style and the seed: see ringProfile().
struct PlanetRings {
    RingStyle style = RingStyle::None;
    double innerRadii = 0, outerRadii = 0;   // in planet radii, from the centre
    double opacity = 0;      // normal optical depth of the densest part
    double forward = 0;      // 0: large icy particles that light back towards the sun; 1: fine dust that lights forwards
    float color[3] = {0, 0, 0};   // albedo of the particles
    uint64_t seed = 0;
    bool present() const { return style != RingStyle::None; }
};

struct Planet {
    int index = 0;
    PlanetType type = PlanetType::Barren;
    std::string name;
    uint64_t seed = 0;
    double orbitAu = 0;
    double radiusKm = 0;
    double massEarth = 0;
    double gravity = 0;        // in g
    double tempK = 0;          // equilibrium temperature
    double periodDays = 0;
    double dayHours = 0;
    int moons = 0;
    bool atmosphere = false;
    bool gate = false;         // a gate of the network stands on this world
    bool city = false;         // ...with a city around it
    dvec3 posKm;               // position relative to the star
    // North pole (unit vector, in the frame of the system): the axis the planet turns about, and the
    // normal of its equator and of its rings. It points below the plane of the system for a planet
    // that turns backwards. spinPhaseRad is how far the planet has turned when the world's clock
    // reads zero. The ground is generated in the planet's own frame, whose y axis is this pole: see
    // galaxy/spin.h.
    dvec3 axis{0, 1, 0};
    double spinPhaseRad = 0;
    PlanetRings rings;
};

struct StarSystem {
    StarId id;
    std::string name;
    StarInfo star;
    dvec3 starPos;             // galactic position, light-years
    std::vector<Planet> planets;
    std::optional<OrbitalWormhole> wormhole;
};

inline bool isLandable(PlanetType t) { return t != PlanetType::GasGiant && t != PlanetType::IceGiant; }
const char* planetTypeName(PlanetType t);
// The planet's north pole: the normal of its equator and of its rings.
inline dvec3 planetAxis(const Planet& p) { return p.axis; }
// Axial tilt from the orbital plane, in radians.
double planetObliquity(const Planet& p);
// A pole tilted by `obliquity` radians from the vertical, leaning towards `azimuth` round it.
dvec3 tiltedAxis(double obliquity, double azimuth);
// Optical depth and colour of the rings at `samples` evenly spaced distances from the inner edge to
// the outer one (the middle of each step): r, g, b, tau for each.
std::vector<float> ringProfile(const PlanetRings& rings, int samples);
// Where a point stands with respect to a planet's rings: its distance from the axis, in planet radii,
// and its height above the plane of the rings, in km (negative below). `relKm` is from the planet's
// centre, in the frame of the system.
struct RingPlace {
    double radiusRadii = 0, heightKm = 0;
};
RingPlace ringPlace(const Planet& planet, const dvec3& relKm);
// The rocks a ring is made of, drawn round a ship that flies through it: three sizes, each scattered
// over a grid of square cells in the plane of the rings that follows the ship, `perCell` places to a
// cell, each place filled with the chance ringRockFill() gives. Sizes run from a centimetre to tens of
// metres; `rangeM` is where the rocks of a size have faded out.
struct RingRockTier {
    double cellM, minSizeM, maxSizeM, rangeM;
    int grid, perCell;
};
constexpr int kRingRockTiers = 3;
const RingRockTier& ringRockTier(int tier);
// Half the thickness of the layer of rocks, in metres.
double ringSlabHalfM(const PlanetRings& rings);
// The chance that a place holds a rock where the ring has normal optical depth `tau`: denser rings
// are fuller, and the fine dust of a forward-scattering ring holds few rocks.
double ringRockFill(const PlanetRings& rings, double tau);
// Whether a camera at this place is near enough to the layer of rocks for any of them to show.
bool nearRingRocks(const Planet& planet, const RingPlace& place);
// Gives a generated giant its tilt and, for some, rings. Draws from its own hash of the planet's seed,
// so the rest of the system comes out as it did before rings existed.
void assignAxisAndRings(Planet& p);
StarSystem generateSystem(const Galaxy& galaxy, const StarId& id, const Star& star, bool withWormhole = true);

}  // namespace wx
