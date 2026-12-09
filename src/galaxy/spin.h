// The turning of planets: each one spins about its own axis, so that day and night pass over its
// ground. Everything here is a pure function of the planet and of the world's clock, so the same
// clock always gives the same sky, on every machine.
//
// Two frames are used. The frame of the system is the one positions are kept in: its origin is the
// star, its axes do not turn. A planet's own frame turns with it: its origin is the planet's centre
// and its y axis the north pole; the terrain, the gate site and whatever is built on the ground are
// given in it. planetSpin() is the rotation from the second to the first at a given time.
//
// The world's clock counts game seconds, which pass kGameSecondsPerSecond times faster than real
// ones: a planet whose day is 24 hours long turns once in 2 minutes, one of 6 hours in 30 seconds,
// one of 60 hours in 5 minutes. Only the turn of the planets, and so day and night, reads this
// clock: everything else in the game keeps real seconds.
#pragma once
#include <cstdint>

#include "galaxy/system.h"

namespace wx {

constexpr double kGameSecondsPerSecond = 720.0;
constexpr double kGateWorldMaxTiltRad = 0.45;   // a gate world leans no further than this (about 26 degrees)

// The planet's north pole in the frame of the system: the axis it turns about.
inline dvec3 planetAxis(const Planet& p) { return p.axis; }
// How far the axis leans from the vertical of the system, 0 to pi; more than a right angle turns backwards.
double planetObliquity(const Planet& p);
// The axis that leans by `obliquity` from the vertical, towards `azimuth` round it.
dvec3 tiltedAxis(double obliquity, double azimuth);

// Game seconds the sun takes to come back to the same place in the planet's sky. Planets do not move
// along their orbit, so the turn that counts is the one seen from the sun: the planet's own turn
// (dayHours) less the one its year would give. Negative when the sun goes round the other way;
// infinite for a world that always shows its sun the same face (its day is as long as its year).
double solarDaySeconds(const Planet& p);

// How far the planet has turned about its axis when the clock reads `clock`, in radians, 0 to 2 pi.
double planetSpinAngle(const Planet& p, double clock);
// The rotation that takes a vector of the planet's own frame into the frame of the system.
Quat planetSpin(const Planet& p, double clock);

// A point given from the planet's centre in its own frame, as a position in the system (from the
// star), and back.
dvec3 bodyToSystemKm(const Planet& p, double clock, const dvec3& bodyKm);
dvec3 systemToBodyKm(const Planet& p, double clock, const dvec3& sysKm);

// Sine of the sun's height above the horizon at a point of the ground (a unit vector of the planet's
// own frame), and the highest and lowest it reaches there in the course of a day.
double sunHeight(const Planet& p, double clock, const dvec3& bodyDir);
void sunHeightRange(const Planet& p, const dvec3& bodyDir, double& lowest, double& highest);
// The hour at that point by its own sun, 0 to 24: 12 when the sun is at its highest, 6 about sunrise.
double solarHour(const Planet& p, double clock, const dvec3& bodyDir);
// The first reading of the clock, at `from` or after, at which the hour at that point is `hour`.
// `from` itself for a world that does not turn before its sun.
double clockAtSolarHour(const Planet& p, const dvec3& bodyDir, double hour, double from = 0.0);

// How much of the planet's turn carries a ship at that height: all of it on the ground and in the
// low air, none high in orbit, and a smooth share in between, so that nothing jumps on the way.
double carriedShare(const Planet& p, double altitudeKm);

// Gives a planet its tilt, the direction it leans to and its phase, drawn from a hash of its seed
// that nothing else uses: the rest of the system comes out as it did before planets turned.
void assignSpin(Planet& p);
// Stands the axis up to `most` when it leans further, and leans it by `obliquity`, both without
// changing the side it leans to.
void capObliquity(Planet& p, double most);
void setObliquity(Planet& p, double obliquity);

// The clock of a shared universe: game seconds since the start of 2025 (UTC), from the time of day
// of the machine that runs the server.
double worldClockAtUnixMs(uint64_t unixMs);

}  // namespace wx
