#include "game/called_flight.h"

#include <algorithm>
#include <cmath>

namespace wx {

namespace {
constexpr int kSamples = 600;
// A lift rises over this much of the flight (0..1) before its stretch, and comes down over as
// much after it, so that the ship climbs over what it clears without a jolt.
constexpr double kLiftRamp = 0.3;
// Nor does it lift as it leaves or as it lands.
double ends(double u) { return smoothstep(0.0, 0.06, u) * (1.0 - smoothstep(0.94, 1.0, u)); }

double liftKm(const CalledFlight& f, double u) {
    double sum = 0;
    for (const auto& [u0, u1, km] : f.lifts) sum += km * smoothstep(u0 - kLiftRamp, u0, u) * (1.0 - smoothstep(u1, u1 + kLiftRamp, u));
    return sum * ends(u);
}

dvec3 baseAt(const CalledFlight& f, double u) {
    if (f.fromGround) {
        // An arch whose height grows with the distance to cover.
        const double span = length(f.toKm - f.fromKm);
        return f.fromKm + (f.toKm - f.fromKm) * smoothstep(0.12, 0.92, u) + f.up * ((0.012 + 0.25 * span) * std::pow(std::sin(kPi * smoothstep(0.0, 1.0, u)), 1.5));
    }
    // Down a slope that flattens out over the spot, then straight down the last metres.
    const dvec3 over = f.toKm + f.up * 0.012;
    return u < 0.78 ? f.fromKm + (over - f.fromKm) * (1.0 - std::pow(1.0 - smoothstep(0.0, 0.78, u), 1.6)) : over + (f.toKm - over) * smoothstep(0.78, 1.0, u);
}

// How many metres higher the ship must be at a place to keep clear of the obstacles.
double shortM(const dvec3& km, const std::vector<FlightObstacle>& obstacles, double asideM, double overM) {
    double most = 0;
    for (const FlightObstacle& o : obstacles) {
        const dvec3 d = (km - o.originKm) * 1000.0;
        const double along = std::max(std::fabs(dot(d, o.x)) - o.halfLengthM, 0.0), across = std::max(std::fabs(dot(d, o.z)) - o.halfWidthM, 0.0);
        if (std::hypot(along, across) >= asideM) continue;
        most = std::max(most, o.topM + overM - dot(d, o.y));
    }
    return most;
}
}  // namespace

dvec3 calledFlightAt(const CalledFlight& flight, double u) {
    u = std::clamp(u, 0.0, 1.0);
    return baseAt(flight, u) + flight.up * liftKm(flight, u);
}

double flightBreachM(const CalledFlight& flight, const std::vector<FlightObstacle>& obstacles, double asideM, double overM) {
    double worst = 0;
    for (int i = 0; i <= kSamples; ++i) worst = std::max(worst, shortM(calledFlightAt(flight, double(i) / kSamples), obstacles, asideM, overM));
    return worst;
}

void clearObstacles(CalledFlight& flight, const std::vector<FlightObstacle>& obstacles, double asideM, double overM) {
    if (obstacles.empty()) return;
    // Each stretch where it would breach gets a lift of as much as it lacks there at most. The lift is
    // along the flight's up, which is the obstacles' give or take the curve of the ground, so a second
    // look settles what is left.
    for (int pass = 0; pass < 3; ++pass) {
        bool any = false;
        double u0 = 0, most = 0;
        bool in = false;
        for (int i = 1; i <= kSamples; ++i) {
            const double u = double(i) / kSamples;
            const double lacks = i < kSamples ? shortM(calledFlightAt(flight, u), obstacles, asideM, overM) / std::max(ends(u), 0.05) : 0.0;
            if (lacks > 0) {
                if (!in) u0 = u, most = 0, in = true;
                most = std::max(most, lacks);
            } else if (in) {
                flight.lifts.push_back({u0, u - 1.0 / kSamples, (most + 0.5) / 1000.0});
                in = false;
                any = true;
            }
        }
        if (!any) return;
    }
}

}  // namespace wx
