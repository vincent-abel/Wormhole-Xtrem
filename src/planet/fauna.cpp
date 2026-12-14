#include "planet/fauna.h"

#include <algorithm>
#include <cmath>

#include "core/hash.h"
#include "planet/flora.h"
#include "planet/terrain.h"

namespace wx {

namespace {

enum Layer { kHerds, kFlocks, kSchools, kLayers };
constexpr double kCellM[kLayers] = {450.0, 900.0, 140.0};
constexpr double kRangeM[kLayers] = {Fauna::kHerdRangeM, Fauna::kFlockRangeM, Fauna::kSchoolRangeM};
constexpr double kChance[kLayers] = {0.42, 0.5, 0.55};
constexpr double kFrightS = 7.0;          // how long a group keeps running once frightened
constexpr double kSnapRangeM = 220.0;     // nearer than this, a walker is set on the ground at every step

uint64_t cellKey(int layer, int64_t i, int64_t j, int64_t k) {
    const uint64_t m = (uint64_t(1) << 20) - 1;
    return (uint64_t(layer) << 62) | ((uint64_t(i) & m) << 40) | ((uint64_t(j) & m) << 20) | (uint64_t(k) & m);
}

// East and north along the ground at a place.
void tangents(const dvec3& up, dvec3& east, dvec3& north) {
    east = normalize(cross(std::fabs(up.y) < 0.9 ? dvec3(0, 1, 0) : dvec3(1, 0, 0), up));
    north = cross(up, east);
}

// The point `offM` metres (east, north) from `fromKm`, on the sphere through it.
dvec3 along(const dvec3& fromKm, double eastM, double northM) {
    const dvec3 up = normalize(fromKm);
    dvec3 e, n;
    tangents(up, e, n);
    return normalize(fromKm + (e * eastM + n * northM) / 1000.0) * length(fromKm);
}

dvec3 flatten(const dvec3& v, const dvec3& up) {
    const dvec3 f = v - up * dot(v, up);
    const double l = length(f);
    return l > 1e-12 ? f / l : dvec3(0, 0, 0);
}

dvec3 anyTangent(const dvec3& up) {
    dvec3 e, n;
    tangents(up, e, n);
    return n;
}

}  // namespace

const char* creatureName(Creature c) {
    static const char* const names[kCreatureCount] = {"grazer", "strider", "bird", "fish", "crawler", "floater"};
    return names[std::clamp(int(c), 0, kCreatureCount - 1)];
}

Creature herdKind(const FaunaPlace& place, double roll) {
    if (!place.atmosphere || place.waterDepthM > 0.0 || place.bare > 0.6) return Creature::Count;
    switch (place.type) {
        case PlanetType::Terran:
        case PlanetType::Ocean:
            if (place.strange && roll < 0.55) return Creature::Crawler;
            if (place.forest > 0.7 && roll > 0.7) return Creature::Count;   // few in the deep woods
            return place.dry > 0.5 ? Creature::Strider : Creature::Grazer;
        case PlanetType::Desert:
            if (place.dry > 0.9 && roll > 0.45) return Creature::Count;     // fewer in the sands
            return place.strange && roll < 0.5 ? Creature::Crawler : Creature::Strider;
        default: return Creature::Count;
    }
}

Creature flockKind(const FaunaPlace& place, double roll) {
    if (!place.atmosphere) return Creature::Count;
    const bool living = place.type == PlanetType::Terran || place.type == PlanetType::Ocean || place.type == PlanetType::Desert;
    if (place.strange && roll < (living ? 0.45 : 0.8)) return Creature::Floater;
    if (place.type == PlanetType::Terran || place.type == PlanetType::Ocean) return Creature::Bird;
    if (place.type == PlanetType::Desert && roll < 0.6) return Creature::Bird;
    return Creature::Count;
}

Fauna::Fauna(const Terrain& terrain, uint64_t planetSeed, bool atmosphere)
    : terrain_(terrain), seed_(planetSeed), atmosphere_(atmosphere), strange_(floraLook(planetSeed, terrain.type()).alien > 0) {}

double Fauna::groundAt(const dvec3& dir, double& waterKm) const { return terrain_.rawHeight(dir, kMaxOctaves, waterKm); }

bool Fauna::makeGroup(int layer, int64_t i, int64_t j, int64_t k, Group& g) const {
    const double cellKm = kCellM[layer] / 1000.0, radiusKm = terrain_.radiusKm();
    uint64_t h = hashCombine(seed_, 0x46415541ull, uint64_t(layer), uint64_t(i), uint64_t(j), uint64_t(k));
    Rng rng(h);
    if (rng.uniform() >= kChance[layer]) return false;
    const dvec3 inCell((double(i) + rng.uniform()) * cellKm, (double(j) + rng.uniform()) * cellKm, (double(k) + rng.uniform()) * cellKm);
    const dvec3 dir = normalize(inCell);
    // Each place of the ground belongs to the one cell it lies in.
    const dvec3 onGround = dir * radiusKm;
    if (int64_t(std::floor(onGround.x / cellKm)) != i || int64_t(std::floor(onGround.y / cellKm)) != j || int64_t(std::floor(onGround.z / cellKm)) != k)
        return false;
    if (terrain_.hasSite() && length(dir - terrain_.siteDir()) * radiusKm < terrain_.siteFlatKm() + 0.15) return false;
    if (terrain_.settlements().under(dir)) return false;
    double height, water;
    const Terrain::Cover cover = terrain_.cover(dir, kMaxOctaves, height, water);
    FaunaPlace place;
    place.type = terrain_.type();
    place.strange = strange_;
    place.atmosphere = atmosphere_;
    place.forest = cover.forest;
    place.dry = cover.dry;
    place.bare = cover.bare;
    place.heightKm = height;
    place.waterDepthM = std::max(water - height, 0.0) * 1000.0;
    const double roll = rng.uniform();
    g.homeKm = dir * (radiusKm + height);
    g.homeGroundKm = height;
    g.members.clear();
    auto member = [&](double sizeM) {
        Member m;
        m.seed = float(rng.uniform());
        m.sizeM = float(sizeM * (0.85 + 0.3 * m.seed));
        m.gait = rng.uniform() * 2.0 * kPi;
        return m;
    };
    if (layer == kHerds) {
        g.kind = herdKind(place, roll);
        if (g.kind == Creature::Count) return false;
        if (place.waterDepthM > 0.0 || height < water + 0.003) return false;
        const int count = g.kind == Creature::Grazer ? rng.rangeInt(6, 14) : g.kind == Creature::Strider ? rng.rangeInt(3, 7) : rng.rangeInt(4, 9);
        const double size = g.kind == Creature::Grazer ? 1.9 : g.kind == Creature::Strider ? 2.3 : 1.5;
        g.radiusM = 6.0 + 1.6 * count;
        for (int n = 0; n < count; ++n) {
            Member m = member(size);
            const double a = rng.uniform() * 2.0 * kPi, r = g.radiusM * std::sqrt(rng.uniform());
            m.offsetM = dvec3(r * std::cos(a), 0, r * std::sin(a));
            const dvec3 at = along(g.homeKm, m.offsetM.x, m.offsetM.z);
            double w;
            m.groundKm = m.measuredGroundKm = groundAt(normalize(at), w);
            m.posKm = normalize(at) * (radiusKm + m.groundKm);
            m.measuredAt = m.posKm;
            m.forward = flatten(dvec3(rng.range(-1, 1), rng.range(-1, 1), rng.range(-1, 1)), normalize(at));
            if (length(m.forward) < 0.5) m.forward = anyTangent(normalize(at));
            m.wait = rng.range(0.0, 6.0);
            m.graze = rng.uniform() < 0.6 ? 1.0 : 0.0;
            g.members.push_back(m);
        }
        return true;
    }
    if (layer == kFlocks) {
        g.kind = flockKind(place, roll);
        if (g.kind == Creature::Count) return false;
        const bool bird = g.kind == Creature::Bird;
        // Some of the birds are great soaring ones, alone or a few together, circling high.
        g.soaring = bird && rng.uniform() < 0.35;
        const int count = g.soaring ? rng.rangeInt(1, 3) : bird ? rng.rangeInt(7, 22) : rng.rangeInt(3, 6);
        g.radiusM = g.soaring ? rng.range(60.0, 140.0) : bird ? rng.range(45.0, 120.0) : rng.range(25.0, 60.0);
        // Over the highest ground (or water) under their circle.
        double top = std::max(height, water);
        for (int q = 0; q < 12; ++q)
            for (double f : {0.6, 1.0, 1.3}) {
                double w;
                const double hq = groundAt(normalize(along(g.homeKm, g.radiusM * f * std::cos(q * kPi / 6), g.radiusM * f * std::sin(q * kPi / 6))), w);
                top = std::max({top, hq, w});
            }
        g.heightM = (top - height) * 1000.0 + (g.soaring ? rng.range(60.0, 140.0) : bird ? rng.range(25.0, 75.0) : rng.range(14.0, 35.0));
        for (int n = 0; n < count; ++n) {
            Member m = member(g.soaring ? 1.05 : bird ? 0.55 : 3.2);
            // A flock keeps close enough together to be seen as one from far off.
            const double spread = bird ? rng.range(2.0, 14.0) * 0.6 : rng.range(4.0, 16.0);
            m.offsetM = dvec3(rng.range(-1, 1) * spread, rng.range(-0.4, 0.4) * spread, rng.range(-1, 1) * spread);
            g.members.push_back(m);
        }
        // Half the larger flocks of birds fly in a V: each its place behind the leader, a wing's width
        // and more to the side of the one before (wide enough that each still shows from far off).
        g.skein = bird && !g.soaring && count >= 7 && rng.uniform() < 0.5;
        if (g.skein)
            for (size_t n = 0; n < g.members.size(); ++n) {
                const double rank = double((n + 1) / 2), side = n == 0 ? 0.0 : (n % 2 ? 1.0 : -1.0);
                g.members[n].offsetM = dvec3(side * rank * 3.4, rank * 0.12, -rank * 4.0);   // across, up, along
            }
        return true;
    }
    // A school: in water deep enough all round its circle, on a world where things live in the water.
    if (place.type != PlanetType::Terran && place.type != PlanetType::Ocean) return false;
    if (place.waterDepthM < 2.0) return false;
    double radius = 0;
    for (double r : {14.0, 9.0, 5.0}) {
        bool deep = true;
        for (int q = 0; q < 6 && deep; ++q) {
            double w;
            const dvec3 at = normalize(along(g.homeKm, r * std::cos(q * kPi / 3), r * std::sin(q * kPi / 3)));
            const double bed = groundAt(at, w);
            deep = (w - bed) * 1000.0 > 1.4;
        }
        if (deep) {
            radius = r;
            break;
        }
    }
    if (radius <= 0) return false;
    g.kind = Creature::Fish;
    g.radiusM = radius;
    g.homeGroundKm = water;   // the surface
    g.heightM = std::min(0.5 + 0.35 * place.waterDepthM, 1.6);   // depth under the surface
    const int count = rng.rangeInt(7, 16);
    for (int n = 0; n < count; ++n) {
        Member m = member(rng.range(0.28, 0.6));
        m.offsetM = dvec3(rng.range(-1, 1) * 1.8, rng.range(-0.3, 0.3), rng.range(-1, 1) * 1.8);
        g.members.push_back(m);
    }
    return true;
}

void Fauna::moveHerd(Group& g, double time, double dt, const std::vector<FaunaThreat>& threats, const dvec3& cameraKm) {
    const double radiusKm = terrain_.radiusKm();
    const dvec3 homeUp = normalize(g.homeKm);
    // Frightened by whatever comes too close to any of them.
    for (const FaunaThreat& t : threats) {
        for (const Member& m : g.members) {
            const double away = length(m.posKm - t.posKm) * 1000.0;
            if (away < t.reachM) {
                if (time - g.fleeSince > 1.0 || length(g.fleeDir) < 0.5) {
                    dvec3 dir = flatten(g.homeKm - t.posKm, homeUp);
                    if (length(dir) < 0.5) dir = anyTangent(homeUp);
                    g.fleeDir = dir;
                }
                g.fleeSince = time;
                break;
            }
        }
    }
    const bool fleeing = time - g.fleeSince < kFrightS;
    const double run = g.kind == Creature::Grazer ? 9.0 : g.kind == Creature::Strider ? 11.0 : 7.0;
    if (fleeing) {
        // The herd runs off together; it turns aside from water and from the bare heights.
        const dvec3 ahead = normalize(g.homeKm + g.fleeDir * (25.0 / 1000.0));
        double w;
        const double h = groundAt(ahead, w);
        if (h < w + 0.002 || h - g.homeGroundKm > 0.012) g.fleeDir = flatten(cross(homeUp, g.fleeDir), homeUp);
        const dvec3 moved = normalize(g.homeKm + g.fleeDir * (run * 0.85 * dt / 1000.0));
        g.homeGroundKm = h > w + 0.002 ? lerp(g.homeGroundKm, h, std::min(dt * 2.0, 1.0)) : g.homeGroundKm;
        g.homeKm = moved * (radiusKm + g.homeGroundKm);
        g.fleeDir = flatten(g.fleeDir, normalize(g.homeKm));
    }
    for (size_t n = 0; n < g.members.size(); ++n) {
        Member& m = g.members[n];
        const dvec3 up = normalize(m.posKm);
        dvec3 east, north;
        tangents(normalize(g.homeKm), east, north);
        const double tighten = fleeing ? 0.55 : 1.0;
        const dvec3 targetKm = g.homeKm + (east * m.offsetM.x + north * m.offsetM.z) * (tighten / 1000.0);
        dvec3 toTarget = flatten(targetKm - m.posKm, up);
        const double far = length(targetKm - m.posKm) * 1000.0;
        double speed = 0;
        if (fleeing) {
            m.alarm = std::min(m.alarm + dt * 3.0, 1.0);
            m.graze = std::max(m.graze - dt * 4.0, 0.0);
            speed = run * (0.85 + 0.25 * std::clamp(far / 8.0, 0.0, 1.0));
            if (far < 2.0) toTarget = g.fleeDir;
            m.wait = 2.0 + 4.0 * m.seed;
        } else {
            m.alarm = std::max(m.alarm - dt * 0.4, 0.0);
            m.wait -= dt;
            if (m.wait <= 0 && far < 1.0) {
                // A few steps to new grass, chosen from its own seed and the clock.
                Rng rng(hashCombine(seed_, uint64_t(m.seed * 1e9), uint64_t(time * 0.25)));
                const double a = rng.uniform() * 2.0 * kPi, r = g.radiusM * std::sqrt(rng.uniform());
                m.offsetM = dvec3(r * std::cos(a), 0, r * std::sin(a));
                m.wait = rng.range(3.0, 11.0);
            }
            if (far > 0.6) {
                speed = std::min(1.2 + far * 0.15, 4.0);
                m.graze = std::max(m.graze - dt * 1.5, 0.0);
            } else {
                m.graze = std::min(m.graze + dt * 0.6, 1.0);
            }
        }
        if (length(toTarget) > 0.5) {
            // It turns towards where it goes, at the rate a body that size can.
            const double turn = std::min(dt * (fleeing ? 4.0 : 1.6), 1.0);
            m.forward = flatten(m.forward * (1.0 - turn) + toTarget * turn, up);
            if (length(m.forward) < 0.5) m.forward = toTarget;
        }
        m.pace = lerp(m.pace, speed / run, std::min(dt * 3.0, 1.0));
        const double stepM = m.pace * run * dt;
        m.gait += stepM / std::max(double(m.sizeM) * 0.9, 0.3) * kPi;
        const bool close = length(m.posKm - cameraKm) * 1000.0 < kSnapRangeM;
        bool measured = false;   // the ground under its middle, this frame
        if (stepM > 0) {
            const dvec3 next = normalize(m.posKm + m.forward * (stepM / 1000.0));
            if (close) {
                // Near the eye its feet are set on the ground itself at every step; it is measured under
                // the forefeet and the hind feet too, and the body leans with the slope between them.
                double w;
                const double h = groundAt(next, w);
                if (h > w + 0.001) {
                    m.groundKm = h;
                    m.posKm = next * (radiusKm + h);
                    m.measuredGroundKm = h;
                    m.measuredAt = m.posKm;
                    m.slope = 0;
                    measured = true;
                } else {
                    m.forward = -m.forward;   // the water's edge: back
                }
                m.leveled = false;
            } else {
                // Further off, between two measures of the ground it follows the slope of the last two; the
                // ground is measured again every eighty centimetres.
                m.groundKm += m.slope * stepM;
                m.posKm = next * (radiusKm + m.groundKm);
                const double movedM = length(m.posKm - m.measuredAt) * 1000.0;
                if (movedM > 0.8) {
                    double w;
                    const double h = groundAt(next, w);
                    if (h > w + 0.001) {
                        m.slope = std::clamp((h - m.measuredGroundKm) / movedM, -0.002, 0.002);
                        m.groundKm = h;
                    } else {
                        m.forward = -m.forward;   // the water's edge: back
                        m.slope = 0;
                        m.groundKm = m.measuredGroundKm;
                    }
                    m.measuredGroundKm = m.groundKm;
                    m.measuredAt = m.posKm;
                }
                m.posKm = next * (radiusKm + m.groundKm);
            }
        }
        m.forward = flatten(m.forward, normalize(m.posKm));
        if (close && (stepM > 0 || !m.leveled || length(m.forward - m.leveledFacing) > 0.05)) {
            // The lean of the body: the ground under its forefeet and under its hind feet.
            const dvec3 up = normalize(m.posKm);
            const double half = 0.42 * m.sizeM;
            double w;
            const double front = groundAt(normalize(m.posKm + m.forward * (half / 1000.0)), w);
            const double back = groundAt(normalize(m.posKm - m.forward * (half / 1000.0)), w);
            const double centre = measured ? m.measuredGroundKm : groundAt(up, w);
            m.groundKm = std::max(centre, 0.5 * (front + back));   // on a crest it stands on the crest
            m.posKm = up * (radiusKm + m.groundKm);
            m.pitch = std::atan2((front - back) * 1000.0, 2.0 * half);
            m.leveled = true;
            m.leveledFacing = m.forward;
        } else if (!close) {
            m.pitch = std::atan(std::clamp(m.slope * 1000.0, -1.0, 1.0));
            m.leveled = false;
        }
    }
}

void Fauna::moveFlock(Group& g, double time, double dt, const std::vector<FaunaThreat>& threats) {
    const dvec3 up = normalize(g.homeKm);
    dvec3 east, north;
    tangents(up, east, north);
    const bool bird = g.kind == Creature::Bird;
    for (const FaunaThreat& t : threats) {
        // They take fright when it comes near any of them.
        const dvec3 centre = g.homeKm + (east * g.driftM.x + north * g.driftM.z + up * (g.heightM + g.driftM.y)) / 1000.0;
        double nearest = 1e9;
        for (const Member& m : g.members) nearest = std::min(nearest, length(m.posKm - t.posKm) * 1000.0);
        if (nearest < t.reachM * 0.8) {
            if (time - g.fleeSince > 2.0) {
                dvec3 dir = flatten(centre - t.posKm, up);
                if (length(dir) < 0.5) dir = east;
                g.fleeDir = dir;
            }
            g.fleeSince = time;
        }
    }
    const double fright = 1.0 - smoothstep(kFrightS * 0.6, kFrightS * 1.4, time - g.fleeSince);
    if (fright > 0) {
        // Up and away.
        const double speed = (bird ? 16.0 : 6.0) * fright;
        g.driftM.x += dot(g.fleeDir, east) * speed * dt;
        g.driftM.z += dot(g.fleeDir, north) * speed * dt;
        g.driftM.y = std::min(g.driftM.y + speed * 0.4 * dt, bird ? 90.0 : 40.0);
    } else {
        g.driftM.y = std::max(g.driftM.y - dt * 1.5, 0.0);
    }
    // A flock wheels round its circle as a loose stream, each bird a little behind the one before; the
    // great soaring birds circle slowly on the rising air, each on its own turn, their wings held still.
    const double speed = g.soaring ? 8.5 : bird ? 11.0 : 3.0;
    const double w = speed / g.radiusM;
    if (g.skein) {
        moveSkein(g, time, dt, w, fright, east, north, up);
        return;
    }
    for (size_t n = 0; n < g.members.size(); ++n) {
        Member& m = g.members[n];
        auto placeAt = [&](double t) {
            double a = t * w + double(g.members.size()) * 0.1;
            if (g.soaring) a = t * w * (0.8 + 0.4 * m.seed) + m.seed * 2.0 * kPi;
            else if (bird) a -= (0.05 + 0.15 * m.seed) * (0.6 + 0.4 * std::sin(0.07 * t));
            const double wob = 0.35 * t + m.seed * 20.0;
            const dvec3 own = dvec3(m.offsetM.x * std::cos(wob), m.offsetM.y * std::sin(wob * 1.3), m.offsetM.z * std::sin(wob * 0.9));
            const double r = g.radiusM * (g.soaring ? 0.45 + 0.5 * m.seed : 0.8 + 0.2 * std::sin(0.05 * t + m.seed));
            const double x = r * std::cos(a) + own.x + g.driftM.x, z = r * std::sin(a) + own.z + g.driftM.z;
            const double y = g.heightM + g.driftM.y + own.y + (g.soaring ? 12.0 * std::sin(0.04 * t + m.seed * 6.0) : bird ? 3.0 * std::sin(0.3 * t + m.seed * 6.0) : 5.0 * std::sin(0.3 * t + m.seed * 6.0));
            return g.homeKm + (east * x + north * z + up * y) / 1000.0;
        };
        const dvec3 p = placeAt(time), q = placeAt(time + 0.2);
        m.posKm = p;
        m.forward = flatten(q - p, normalize(p));
        if (length(m.forward) < 0.5) m.forward = east;
        // A bird beats its wings for a few seconds, then glides; a soaring one beats them only now and then;
        // a floater ripples slowly.
        const double cycle = std::fmod(time * (g.soaring ? 0.05 : 0.21) + m.seed * 7.0, 1.0);
        const double beating = g.soaring ? smoothstep(0.0, 0.02, cycle) * (1.0 - smoothstep(0.08, 0.1, cycle)) : smoothstep(0.0, 0.08, cycle) * (1.0 - smoothstep(0.62, 0.72, cycle));
        m.pace = bird ? std::max(beating, fright) : 0.4 + 0.6 * fright;
        if (g.soaring) {
            // Gliding, the wings rest raised a little; they beat slower than a small bird's.
            if (m.pace > 0.05) m.gait += dt * (7.0 + 2.0 * m.seed) * (0.4 + 0.6 * m.pace);
            else m.gait += (std::round(m.gait / (2.0 * kPi)) * 2.0 * kPi + 0.35 - m.gait) * std::min(dt * 2.0, 1.0);
        } else {
            m.gait += dt * (bird ? 15.0 + 4.0 * m.seed : 2.2 + 1.5 * fright);
        }
        m.alarm = float(fright);
    }
}

void Fauna::moveSkein(Group& g, double time, double dt, double w, double fright, const dvec3& east, const dvec3& north, const dvec3& up) {
    // The leader wheels round the circle; the others keep their places behind it, turned with it,
    // swaying a little in them. They beat their wings together, the beat passing down the V, and glide
    // together.
    auto leaderAt = [&](double t) {
        const double a = t * w + double(g.members.size()) * 0.1;
        const double r = g.radiusM * (0.85 + 0.15 * std::sin(0.05 * t));
        const double x = r * std::cos(a) + g.driftM.x, z = r * std::sin(a) + g.driftM.z;
        return dvec3(x, g.heightM + g.driftM.y + 2.0 * std::sin(0.2 * t), z);
    };
    const dvec3 lead = leaderAt(time), ahead = leaderAt(time + 0.5);
    dvec3 along = dvec3(ahead.x - lead.x, 0.0, ahead.z - lead.z);
    along = length(along) > 1e-6 ? normalize(along) : dvec3(1, 0, 0);
    const dvec3 across(along.z, 0.0, -along.x);
    const double cycle = std::fmod(time * 0.17 + g.members[0].seed * 7.0, 1.0);
    const double beating = smoothstep(0.0, 0.06, cycle) * (1.0 - smoothstep(0.7, 0.78, cycle));
    for (size_t n = 0; n < g.members.size(); ++n) {
        Member& m = g.members[n];
        const double rank = double((n + 1) / 2), wob = 0.4 * time + m.seed * 20.0;
        const dvec3 place = lead + across * m.offsetM.x + along * m.offsetM.z + dvec3(0.3 * std::sin(wob), m.offsetM.y + 0.25 * std::sin(wob * 1.3), 0.3 * std::cos(wob * 0.9));
        m.posKm = g.homeKm + (east * place.x + north * place.z + up * place.y) / 1000.0;
        m.forward = flatten(east * along.x + north * along.z, normalize(m.posKm));
        if (length(m.forward) < 0.5) m.forward = east;
        m.pace = std::max(beating, fright);
        if (m.pace > 0.05) m.gait = time * 12.0 - rank * 0.7;
        else m.gait += (std::round(m.gait / (2.0 * kPi)) * 2.0 * kPi + 0.35 - m.gait) * std::min(dt * 2.0, 1.0);   // wings held still, raised a little
        m.alarm = float(fright);
    }
}

void Fauna::moveSchool(Group& g, double time, double dt, const std::vector<FaunaThreat>& threats) {
    const dvec3 up = normalize(g.homeKm);
    dvec3 east, north;
    tangents(up, east, north);
    const double radiusKm = terrain_.radiusKm();
    const dvec3 surface = up * (radiusKm + g.homeGroundKm);
    for (const FaunaThreat& t : threats)
        if (length(surface - t.posKm) * 1000.0 < g.radiusM + t.reachM * 0.4) g.fleeSince = time;
    const double fright = 1.0 - smoothstep(2.0, 5.0, time - g.fleeSince);
    g.driftM.y = lerp(g.driftM.y, fright * 0.6, std::min(dt * 2.0, 1.0));     // they dive
    g.driftM.x += dt * (1.0 + 2.5 * fright);                                  // and dart faster round their pool
    const double w = 1.0 / g.radiusM;
    for (Member& m : g.members) {
        // Each keeps to its pool: its own wandering never takes it past the edge of the deep water
        // measured round the school.
        const double spread = 1.0 + 1.5 * fright;
        const double own = std::min(1.0, g.radiusM * 0.22 / (1.8 * spread));
        auto placeAt = [&](double t) {
            const double a = (g.driftM.x + (t - time) * (1.0 + 2.5 * fright)) * w;
            const double wob = 0.6 * t + m.seed * 30.0;
            const double r = g.radiusM * (0.62 + 0.12 * std::sin(0.11 * t + m.seed * 4.0));
            const double x = r * std::cos(a) + m.offsetM.x * spread * own * std::cos(wob), z = r * std::sin(a) + m.offsetM.z * spread * own * std::sin(wob * 0.8);
            const double y = -(g.heightM + g.driftM.y) + m.offsetM.y * std::sin(wob * 1.1);
            return surface + (east * x + north * z + up * y) / 1000.0;
        };
        dvec3 p = placeAt(time);
        const dvec3 q = placeAt(time + 0.3);
        // The bed under it, measured again every half metre: it swims no deeper than the water lets it,
        // and where the water is too shallow for it to be seen as a fish under the surface (by the
        // banks), it fades away rather than show through the ground.
        if (m.bedKm < -1e8 || length(p - m.bedAt) * 1000.0 > 0.5) {
            double water;
            m.bedKm = groundAt(normalize(p), water);
            m.bedAt = p;
        }
        const double deepM = (g.homeGroundKm - m.bedKm) * 1000.0;
        const double belowKm = radiusKm + g.homeGroundKm - length(p);
        const double room = std::max(deepM - 0.35, 0.05);
        if (belowKm * 1000.0 > room) p = normalize(p) * (radiusKm + g.homeGroundKm - room / 1000.0);
        const double wanted = smoothstep(0.8, 1.6, deepM);
        m.shown += (wanted - m.shown) * std::min(dt * 3.0, 1.0);
        if (dt <= 0) m.shown = wanted;
        m.posKm = p;
        m.forward = flatten(q - p, normalize(p));
        if (length(m.forward) < 0.5) m.forward = east;
        m.pace = 0.3 + 0.7 * fright;
        m.gait += dt * (6.0 + 10.0 * fright);
        m.alarm = float(fright);
    }
}

void Fauna::update(const dvec3& cameraKm, double time, double dt, const std::vector<FaunaThreat>& threats, int budget) {
    if (!terrain_.solid()) {
        groups_.clear();
        animals_.clear();
        return;
    }
    const double radiusKm = terrain_.radiusKm();
    const dvec3 groundKm = normalize(cameraKm) * radiusKm;
    for (auto& [key, g] : groups_) g.stillThere = false;
    std::vector<uint64_t> keys;
    for (int layer = 0; layer < kLayers; ++layer) {
        const double cellKm = kCellM[layer] / 1000.0, rangeKm = kRangeM[layer] / 1000.0;
        const int64_t ci = int64_t(std::floor(groundKm.x / cellKm)), cj = int64_t(std::floor(groundKm.y / cellKm)), ck = int64_t(std::floor(groundKm.z / cellKm));
        const int64_t n = int64_t(std::ceil(rangeKm / cellKm));
        for (int64_t i = ci - n; i <= ci + n; ++i)
            for (int64_t j = cj - n; j <= cj + n; ++j)
                for (int64_t k = ck - n; k <= ck + n; ++k) {
                    // Only the cells the sphere of the ground passes through, within reach.
                    const dvec3 middle((double(i) + 0.5) * cellKm, (double(j) + 0.5) * cellKm, (double(k) + 0.5) * cellKm);
                    if (std::fabs(length(middle) - radiusKm) > cellKm * 0.9) continue;
                    if (length(middle - groundKm) > rangeKm + cellKm) continue;
                    const uint64_t key = cellKey(layer, i, j, k);
                    auto it = groups_.find(key);
                    if (it != groups_.end()) {
                        it->second.stillThere = true;
                        continue;
                    }
                    if (budget <= 0) continue;
                    --budget;
                    Group g;
                    if (!makeGroup(layer, i, j, k, g)) g.members.clear();
                    g.stillThere = true;
                    groups_.emplace(key, std::move(g));
                }
    }
    // Forget those far behind; move the others, each group in its own way.
    for (auto it = groups_.begin(); it != groups_.end();) {
        if (!it->second.stillThere) it = groups_.erase(it);
        else {
            keys.push_back(it->first);
            ++it;
        }
    }
    std::sort(keys.begin(), keys.end());
    animals_.clear();
    std::vector<dvec3> before;
    for (uint64_t key : keys) {
        Group& g = groups_[key];
        if (g.members.empty()) continue;
        before.clear();
        for (const Member& m : g.members) before.push_back(m.posKm);
        if (g.kind == Creature::Bird || g.kind == Creature::Floater) moveFlock(g, time, dt, threats);
        else if (g.kind == Creature::Fish) moveSchool(g, time, dt, threats);
        else moveHerd(g, time, dt, threats, cameraKm);
        for (size_t n = 0; n < g.members.size(); ++n) {
            const Member& m = g.members[n];
            Animal a;
            if (n < before.size()) a.movedKm = m.posKm - before[n];
            a.kind = g.kind;
            a.posKm = m.posKm;
            a.up = normalize(m.posKm);
            a.forward = m.forward;
            a.sizeM = m.sizeM;
            a.gait = float(std::fmod(m.gait, 2.0 * kPi * 64.0));
            a.pace = float(m.pace);
            a.graze = float(m.graze);
            a.seed = m.seed;
            a.alarm = float(m.alarm);
            a.pitch = float(m.pitch);
            if (g.kind == Creature::Fish) {
                a.belowM = float(radiusKm + g.homeGroundKm - length(m.posKm)) * 1000.0f;
                a.shown = float(m.shown);
            }
            animals_.push_back(a);
        }
    }
}

}  // namespace wx
