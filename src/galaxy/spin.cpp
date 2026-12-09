#include "galaxy/spin.h"

#include <algorithm>
#include <cmath>
#include <limits>

#include "core/hash.h"

namespace wx {

namespace {

constexpr double kUnixMsAtEpoch = 1735689600000.0;   // 2025-01-01T00:00:00Z

dvec3 sunDirection(const Planet& p) { return normalize(-p.posKm); }

// The lean of the axis: the rotation that takes the vertical of the system to the planet's pole.
// It is the shortest one: about the horizontal line at right angles to the way the axis leans.
Quat tiltOf(const Planet& p) {
    const double lean = std::hypot(p.axis.x, p.axis.z);
    if (lean < 1e-12) return p.axis.y >= 0.0 ? Quat{} : Quat::axisAngle({1, 0, 0}, kPi);
    return Quat::axisAngle({p.axis.z / lean, 0.0, -p.axis.x / lean}, std::atan2(lean, p.axis.y));
}

}  // namespace

dvec3 tiltedAxis(double obliquity, double azimuth) {
    const double s = std::sin(obliquity);
    return {s * std::cos(azimuth), std::cos(obliquity), s * std::sin(azimuth)};
}

double planetObliquity(const Planet& p) { return std::acos(std::clamp(p.axis.y, -1.0, 1.0)); }

void capObliquity(Planet& p, double most) {
    if (planetObliquity(p) > most) p.axis = tiltedAxis(most, std::atan2(p.axis.z, p.axis.x));
}

void setObliquity(Planet& p, double obliquity) { p.axis = tiltedAxis(obliquity, std::atan2(p.axis.z, p.axis.x)); }

double solarDaySeconds(const Planet& p) {
    const double infinite = std::numeric_limits<double>::infinity();
    if (!(p.dayHours > 0.0)) return infinite;
    const double own = p.dayHours * 3600.0;
    // Turns per second as seen from the sun. A planet that leans turns less against its orbit.
    const double year = p.periodDays * 86400.0;
    const double rate = 1.0 / own - (year > 0.0 ? p.axis.y / year : 0.0);
    // Locked to its sun: what is left of the turn is the rounding of the figures it was given with.
    if (std::fabs(rate * own) < 0.02) return infinite;
    return 1.0 / rate;
}

double planetSpinAngle(const Planet& p, double clock) {
    const double day = solarDaySeconds(p);
    double angle = p.spinPhaseRad;
    // The clock is cut down to the day in progress first, which is exact, so that the angle is as
    // precise after years of play as in the first minute.
    if (std::isfinite(day)) angle += 2.0 * kPi * std::fmod(clock, std::fabs(day)) / day;
    angle = std::fmod(angle, 2.0 * kPi);
    return angle < 0.0 ? angle + 2.0 * kPi : angle;
}

Quat planetSpin(const Planet& p, double clock) {
    return (tiltOf(p) * Quat::axisAngle({0, 1, 0}, planetSpinAngle(p, clock))).normalized();
}

dvec3 bodyToSystemKm(const Planet& p, double clock, const dvec3& bodyKm) { return p.posKm + planetSpin(p, clock).rotate(bodyKm); }
dvec3 systemToBodyKm(const Planet& p, double clock, const dvec3& sysKm) { return planetSpin(p, clock).conjugate().rotate(sysKm - p.posKm); }

double sunHeight(const Planet& p, double clock, const dvec3& bodyDir) {
    return dot(planetSpin(p, clock).rotate(bodyDir), sunDirection(p));
}

void sunHeightRange(const Planet& p, const dvec3& bodyDir, double& lowest, double& highest) {
    if (!std::isfinite(solarDaySeconds(p))) {
        lowest = highest = sunHeight(p, 0.0, bodyDir);
        return;
    }
    // The point goes round the axis at a constant latitude: the part of the sun's direction along
    // the axis stays, the part across it swings between with and against the point.
    const double alongPoint = clampd(bodyDir.y, -1.0, 1.0), alongSun = clampd(dot(planetAxis(p), sunDirection(p)), -1.0, 1.0);
    const double across = std::sqrt((1.0 - alongPoint * alongPoint) * (1.0 - alongSun * alongSun));
    lowest = alongPoint * alongSun - across;
    highest = alongPoint * alongSun + across;
}

double solarHour(const Planet& p, double clock, const dvec3& bodyDir) {
    const dvec3 axis = planetAxis(p), sun = sunDirection(p), point = planetSpin(p, clock).rotate(bodyDir);
    const dvec3 sunFlat = sun - axis * dot(axis, sun), pointFlat = point - axis * dot(axis, point);
    if (length(sunFlat) < 1e-9 || length(pointFlat) < 1e-9) return 12.0;   // the sun over a pole, or the point on one
    // How far past the sun's meridian the point has turned.
    const double past = std::atan2(dot(axis, cross(sunFlat, pointFlat)), dot(sunFlat, pointFlat));
    const double way = solarDaySeconds(p) < 0.0 ? -1.0 : 1.0;
    return 12.0 + 12.0 * way * past / kPi;
}

double clockAtSolarHour(const Planet& p, const dvec3& bodyDir, double hour, double from) {
    const double day = solarDaySeconds(p);
    if (!std::isfinite(day)) return from;
    double wait = std::fmod(hour - solarHour(p, from, bodyDir), 24.0);
    if (wait < 0.0) wait += 24.0;
    return from + wait / 24.0 * std::fabs(day);
}

double carriedShare(const Planet& p, double altitudeKm) {
    return 1.0 - smoothstep(0.03 * p.radiusKm, 0.30 * p.radiusKm, altitudeKm);
}

void assignSpin(Planet& p) {
    Rng rng(hashCombine(p.seed, 0x5350494Eull));
    // Most planets stand nearly upright; some lean far over, and a few turn backwards.
    const double kind = rng.uniform();
    const double obliquity = kind < 0.80 ? rng.range(0.0, 0.5) : kind < 0.95 ? rng.range(0.5, 1.3) : kPi - rng.range(0.0, 0.5);
    p.axis = tiltedAxis(obliquity, rng.range(0.0, 2.0 * kPi));
    p.spinPhaseRad = rng.range(0.0, 2.0 * kPi);
}

double worldClockAtUnixMs(uint64_t unixMs) {
    return std::max(double(unixMs) - kUnixMsAtEpoch, 0.0) * 0.001 * kGameSecondsPerSecond;
}

}  // namespace wx
