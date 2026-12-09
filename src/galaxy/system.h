// Deterministic stellar system generation: one star and its planets.
#pragma once
#include <string>
#include <vector>

#include "galaxy/galaxy.h"

namespace wx {

enum class PlanetType : uint8_t { Lava, Barren, Desert, Terran, Ocean, Ice, GasGiant, IceGiant };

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
    // The planet turns about an axis that leans by axialTiltRad from the vertical of the system
    // (more than a right angle: it turns backwards), towards axisAzimuthRad round that vertical;
    // spinPhaseRad is how far it has turned when the world's clock reads zero. See galaxy/spin.h.
    double axialTiltRad = 0, axisAzimuthRad = 0, spinPhaseRad = 0;
};

struct StarSystem {
    StarId id;
    std::string name;
    StarInfo star;
    dvec3 starPos;             // galactic position, light-years
    std::vector<Planet> planets;
};

inline bool isLandable(PlanetType t) { return t != PlanetType::GasGiant && t != PlanetType::IceGiant; }
const char* planetTypeName(PlanetType t);
StarSystem generateSystem(const Galaxy& galaxy, const StarId& id, const Star& star);

}  // namespace wx
