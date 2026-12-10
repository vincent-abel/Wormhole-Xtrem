// The world's clock: the game seconds that say how far every planet has turned (galaxy/spin.h), and
// the pace they pass at. It goes at the game's own pace (0 holds it still, more speeds it up) or, in a
// shared universe, follows the server's. It also reads the hour at a place of a planet, and chooses
// the hour a scene starts at.
//
// It keeps its own state: the reading and the pace. What it needs of the world (a planet, how it is
// turned, where the place is) comes with each call.
#pragma once

#include <optional>
#include <string>

#include "core/math.h"
#include "galaxy/spin.h"
#include "galaxy/system.h"

namespace wx {

class WorldClock {
public:
    // The hour a scene starts at (setHour), and, for the demonstration that has not reached its world
    // yet, the hour of its gate at the start.
    struct SceneHour {
        double hour = 0;         // 0 to 24
        double tourStart = 0;
    };

    // At the start: the reading, and the game's own pace in game seconds per real second.
    void start(double clock, double rate) {
        clock_ = clock;
        rate_ = rate;
    }
    // Moves the reading. What the planets carry is the game's to turn (see planet_carry.h).
    void set(double clock) { clock_ = clock; }

    double now() const { return clock_; }
    double rate() const { return rate_; }        // the game's own pace; 0 when the clock is held still
    // The pace it goes at: the server's, when the universe is shared.
    double pace(bool shared) const { return shared ? kGameSecondsPerSecond : rate_; }
    // The reading `seconds` real seconds from now.
    double ahead(double seconds, bool shared) const { return clock_ + seconds * pace(shared); }
    // The reading after `dt` real seconds: the server's own when there is one.
    double next(double dt, const std::optional<double>& server) const { return server ? *server : clock_ + dt * rate_; }

    // The hour by the sun at a place of a planet turned by `spin`, as "14:05".
    std::string hourText(const Planet& p, const Quat& spin, const dvec3& posKm) const;
    // The first reading from now at which the hour at a point of the ground (a unit vector of the
    // planet's own frame) is `hour`.
    double atHour(const Planet& p, const dvec3& bodyDir, double hour) const { return clockAtSolarHour(p, bodyDir, hour, clock_); }
    // The hour a scene starts at: the one asked (negative: none), or the one the scene needs (a city
    // by day in the morning, a city by night after midnight). None when the scene keeps the hour.
    static std::optional<SceneHour> sceneHour(double asked, const std::string& planetType, const std::string& scene);

private:
    double clock_ = 0;
    double rate_ = kGameSecondsPerSecond;
};

}  // namespace wx
