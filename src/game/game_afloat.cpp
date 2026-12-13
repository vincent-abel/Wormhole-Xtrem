// The ship on the ground and on the water (game/ship_rest.h): where it comes to rest, how it rides the
// waves, the banks it keeps off, the marks it leaves on the surface, and the places it lands at by itself.
#include "game/game.h"

namespace wx {

namespace {
constexpr double kRestWithinKm = 0.3;       // higher up the ship is measured from the surface alone
constexpr double kWalkerClearM = 27.0;      // what the ship leaves between its middle and a walker
constexpr double kWorthM = 70.0;            // it comes down this much further off for ground that is a metre more level
constexpr double kBridgeClearM = kShipHalfLength + 4.0;      // and a bridge

// How far a place is from the edge of a bridge, seen from above (metres); `body` in km from the planet's centre.
double fromBridgeM(const Bridge& bridge, double radiusKm, const dvec3& body) {
    const dvec3 m = bridge.frame(radiusKm).local(body);
    return std::hypot(std::max(std::fabs(m.x) - bridge.length * 0.5, 0.0), std::max(std::fabs(m.z) - bridge.halfWidth, 0.0));
}
}  // namespace

ShipRest Game::shipRestAt(int planet, const dvec3& posKm, const Basis& ship) const {
    const Planet& p = system_.planets[size_t(planet)];
    const SpunTerrain ground = planets_->ground(planet);
    const dvec3 rel = posKm - p.posKm, up = normalize(rel);
    dvec3 ahead = ship.fwd - up * dot(ship.fwd, up);
    if (length(ahead) < 1e-3) ahead = ship.up - up * dot(ship.up, up);      // it stands on its nose or its tail
    ahead = normalize(ahead);
    const dvec3 right = cross(ahead, up);
    return shipRest([&](double rightM, double aftM) {
        const dvec3 dir = normalize(rel + (right * rightM - ahead * aftM) / 1000.0);
        return GroundAt{ground->surfaceHeight(dir) * 1000.0, ground->waterDepth(dir) * 1000.0};
    }, shipDesign_);
}

Quat Game::restLean(const Quat& rot) const {
    if (restPitch_ == 0 && restRoll_ == 0) return rot;
    const Basis b = basisFromQuat(rot);
    return (Quat::axisAngle(b.fwd, restRoll_) * Quat::axisAngle(b.right, restPitch_) * rot).normalized();
}

double Game::shipAltitudeKm(int planet, const dvec3& posKm) const {
    double surface = planets_->altitude(planet, posKm);
    if (!onFoot_ && planet == nearPlanet_)
        if (const double deck = bridgeRadiusKm(posKm); deck > 0) return length(posKm - system_.planets[size_t(planet)].posKm) - deck;
    if (onFoot_ || surface > kRestWithinKm || !isLandable(system_.planets[size_t(planet)].type)) return surface;
    const double rest = shipRestAt(planet, posKm, basisFromQuat(rot_)).centreM / 1000.0;
    return surface + (kEyeHeightKm - rest) * (1.0 - smoothstep(0.1, kRestWithinKm, surface));
}

double Game::shipGear() const {
    const double down = onFoot_ ? 1.0 : (inSystem_ && nearPlanet_ >= 0 ? 1.0 - smoothstep(0.02, 0.08, altitudeKm_) : 0.0);
    return down * (1.0 - wetGear_);
}

// The best place near `nearKm`, the nearer the better, where the hull has level ground under it or, unless it is to be `dry`,
// open water, clear of any bridge; the least bad within `mostM` when none is good. The ship would point `ahead`.
dvec3 Game::findBerth(int planet, const dvec3& nearKm, const dvec3& ahead, double mostM, bool dry, double* unevenM) const {
    const Planet& p = system_.planets[size_t(planet)];
    const SpunTerrain ground = planets_->ground(planet);
    const dvec3 rel = nearKm - p.posKm, up = normalize(rel), fwd = normalize(ahead - up * dot(ahead, up)), right = cross(fwd, up);
    dvec3 best = normalize(rel);
    double least = 1e30, score = 1e30;
    const Quat toBody = spin(planet).conjugate();
    std::vector<Bridge> bridges;
    if (const Terrain* land = planets_->terrain(planet); land->hasSite())
        for (const Bridge& b : land->settlements().bridges())
            if (fromBridgeM(b, p.radiusKm, toBody.rotate(rel)) < mostM + 100.0) bridges.push_back(b);
    for (int i = 0; i < 4000; ++i) {
        const double r = 7.0 * std::sqrt(double(i)), a = double(i) * 2.399963229728653;
        if (r > mostM || kBerthSlackM + r / kWorthM > score) break;
        const dvec3 at = rel + (right * (r * std::cos(a)) + fwd * (r * std::sin(a))) / 1000.0;
        if (onFoot_ && length(p.posKm + at - sysKm_) * 1000.0 < kWalkerClearM) continue;
        if (std::any_of(bridges.begin(), bridges.end(), [&](const Bridge& b) { return fromBridgeM(b, p.radiusKm, toBody.rotate(at)) < kBridgeClearM; })) continue;
        bool wet = false;
        const double uneven = berthUnevenM([&](double rightM, double aftM) {
            const dvec3 dir = normalize(at + (right * rightM - fwd * aftM) / 1000.0);
            const GroundAt g{ground->surfaceHeight(dir) * 1000.0, ground->waterDepth(dir) * 1000.0};
            wet = wet || g.depthM > 0;
            return g;
        });
        if (dry && wet) continue;
        if (std::max(uneven, kBerthSlackM) + r / kWorthM < score) score = std::max(uneven, kBerthSlackM) + r / kWorthM, least = uneven, best = normalize(at);
    }
    if (unevenM) *unevenM = least;
    const dvec3 over = p.posKm + best * length(rel);
    const double rest = shipRestAt(planet, over, {right, up, fwd}).centreM / 1000.0;
    return p.posKm + best * (p.radiusKm + ground->surfaceHeight(best) + rest);
}

// A ring on the water at a place, and drops thrown up from it.
void Game::markWater(const dvec3& posKm, double strength, bool splash) {
    const Planet& p = system_.planets[size_t(nearPlanet_)];
    const SpunTerrain ground = planets_->ground(nearPlanet_);
    const dvec3 dir = normalize(posKm - p.posKm);
    if (ground->waterDepth(dir) <= 0) return;
    const double seed = std::fmod(time_ * 7.31 + double(waterMarks_.size()) * 0.37, 1.0);
    waterMarks_.push_back({nearPlanet_, ground.toBody(dir) * (p.radiusKm + ground->surfaceHeight(dir)), time_, float(strength), float(seed), splash});
}

// The ship, flown or parked, against the water under it.
void Game::updateShipAfloat(double dt) {
    rest_ = {};
    const bool parked = onFoot_, here = inSystem_ && nearPlanet_ >= 0 && !hole_.falling() && isLandable(system_.planets[size_t(nearPlanet_)].type) &&
                                        (!parked || (shipIsHere() && parked_.planet == nearPlanet_));
    dvec3& at = parked ? parked_.posKm : sysKm_;
    const double surfaceKm = here ? planets_->altitude(nearPlanet_, at) : 1e30;
    // On the deck of a bridge, or over it, there is no water for the ship.
    if (surfaceKm < kRestWithinKm && bridgeRadiusKm(at) <= 0) rest_ = shipRestAt(nearPlanet_, at, basisFromQuat(parked ? parked_.rot : rot_));
    // At rest, or within a hand of it: the water carries it from there.
    const bool flying = parked && shipArriving_ > 0;
    const bool down = rest_.afloat && !flying && (parked ? surfaceKm < 0.004 : landed_);
    if (dt > 0) {
        afloat_ = clampd(afloat_ + (down ? dt : -dt) / 0.9, 0.0, 1.0);
        wetGear_ = clampd(wetGear_ + (rest_.afloat ? dt : -dt) / 1.2, 0.0, 1.0);
    }
    if (here && surfaceKm < kRestWithinKm && dt > 0) {
        const Planet& p = system_.planets[size_t(nearPlanet_)];
        const dvec3 up = normalize(at - p.posKm);
        const Basis ship = basisFromQuat(parked ? parked_.rot : rot_);
        const dvec3 ahead = normalize(ship.fwd - up * dot(ship.fwd, up) + ship.up * 1e-9), right = cross(ahead, up);
        // The waves of open water lift it more than those of a pool; three of them, so that no two are alike.
        const double waves = 0.35 + 0.65 * saturate(rest_.depthM / 12.0), t = time_;
        bobHeaveM_ = waves * (0.085 * std::sin(t * 1.31) + 0.050 * std::sin(t * 2.03 + 1.1) + 0.022 * std::sin(t * 3.17 + 2.6));
        bobRoll_ = waves * (0.016 * std::sin(t * 0.97 + 0.7) + 0.008 * std::sin(t * 1.73 + 2.0));
        bobPitch_ = waves * (0.010 * std::sin(t * 1.13 + 1.9) + 0.005 * std::sin(t * 1.91 + 0.3));
        // A bank against the hull: it drifts off towards open water, and stays at its level.
        const bool bridged = std::any_of(bridges_.begin(), bridges_.end(), [&](const NearBridge& b) {
            return fromBridgeM(b.shape, p.radiusKm, spin(nearPlanet_).conjugate().rotate(at - p.posKm)) < kBridgeClearM;
        });
        if (down && !bridged && std::hypot(rest_.offRight, rest_.offAft) > 0.05 && (parked || length(flyVel_) == 0.0)) {
            at += (right * rest_.offRight - ahead * rest_.offAft) * (1.6 * dt / 1000.0);
        }
        // A parked ship keeps to the water's level too, also one that was saved standing on it.
        if (parked && down) {
            const dvec3 dir = normalize(at - p.posKm);
            const double wanted = p.radiusKm + planets_->ground(nearPlanet_)->surfaceHeight(dir) + rest_.centreM / 1000.0, is = length(at - p.posKm);
            at = p.posKm + dir * (is + (wanted - is) * std::min(1.0, 3.0 * dt));
        }
        auto round = [&](double angle, double out) {        // a place on the outline of the hull
            return at + (right * (std::cos(angle) * 6.5 * out) + ahead * (std::sin(angle) * 19.0 * out)) / 1000.0;
        };
        if (down && !wasAfloat_) {
            const double hard = saturate(0.35 + sinkMS_ / 8.0);
            for (int i = 0; i < 14; ++i) markWater(round(i * 2.0 * kPi / 14.0, 1.0), hard, true);
            synth_->trigger(Sound::Splash, float(0.45 + 0.4 * hard));
            nextHullRing_ = time_ + 1.0;
        } else if (!down && wasAfloat_) {
            for (int i = 0; i < 10; ++i) markWater(round(i * 2.0 * kPi / 10.0, 0.8), 0.5, i % 2 == 0);
            synth_->trigger(Sound::Drip, 0.8f);
        } else if (down && time_ > nextHullRing_) {
            const double pick = std::fmod(time_ * 13.7, 1.0);
            markWater(round(pick * 2.0 * kPi, 1.0), 0.16 + 0.14 * waves, false);
            nextHullRing_ = time_ + 0.35 + 0.5 * std::fmod(time_ * 5.3, 1.0);
        }
    }
    wasAfloat_ = down;
    // Standing on its feet on a gentle slope it leans along it: parked, or landed by the pilot, not on
    // a roof or a deck, nor in the air.
    // Its legs stretch or sink into themselves so that each foot finds the ground, on a steep slope too.
    double pitch = 0, roll = 0, legs[kMostFeet] = {};
    if (here && rest_.centreM > 0 && std::fabs(surfaceKm * 1000.0 - rest_.centreM) < 0.6 && (parked ? shipArriving_ <= 0 : landed_ && !onStructure_)) {
        pitch = rest_.pitch;
        roll = rest_.roll;
        for (int i = 0; i < kMostFeet; ++i) legs[i] = rest_.legM[i];
    }
    const double ease = dt > 0 ? std::min(1.0, 3.0 * dt) : 1.0;
    restPitch_ += (pitch - restPitch_) * ease;
    restRoll_ += (roll - restRoll_) * ease;
    for (int i = 0; i < kMostFeet; ++i) restLegs_[i] += (legs[i] - restLegs_[i]) * ease;
}

}  // namespace wx
