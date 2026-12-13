// The flight of a ship that was called to the walker (Game::callShip): from where it stood, in an arch
// over the ground, or down from the sky in a long descent that flattens out over its spot; raised
// where it would pass through a bridge or brush against one. It knows nothing of the game.
#pragma once
#include <array>
#include <vector>

#include "core/math.h"

namespace wx {

struct CalledFlight {
    dvec3 fromKm, toKm;        // where it leaves from and where it lands
    dvec3 up;                  // the way up at its spot
    bool fromGround = false;   // it stood near by, rather than came from the sky
    // {u0, u1, km}: how much higher it passes from the moment u0 to the moment u1 (0..1) of its flight,
    // to clear what is below; it rises to that before and comes down after, smoothly. They add up.
    std::vector<std::array<double, 3>> lifts;
};
// Where it is at the moment u (0 when it leaves, 1 when it stands on its spot).
dvec3 calledFlightAt(const CalledFlight& flight, double u);

// What it must fly over: a box seen from above, in a frame of its own (origin in km, axes x along it,
// y up, z across), x within halfLengthM and z within halfWidthM of the origin, up to topM above it.
struct FlightObstacle {
    dvec3 originKm, x, y, z;
    double halfLengthM = 0, halfWidthM = 0, topM = 0;
};
// By how many metres the flight passes under what it must keep at its worst: its middle within `asideM`
// of an obstacle seen from above, and less than `overM` above its top. 0 when it is clear.
double flightBreachM(const CalledFlight& flight, const std::vector<FlightObstacle>& obstacles, double asideM, double overM);
// Raises the flight where it would breach, smoothly, and not at its ends.
void clearObstacles(CalledFlight& flight, const std::vector<FlightObstacle>& obstacles, double asideM, double overM);

}  // namespace wx
