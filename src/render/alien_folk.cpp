#include "render/alien_folk.h"

#include <algorithm>
#include <cmath>

#include "core/hash.h"

namespace wx {

namespace {

constexpr double kGreetSeconds = 2.6;
constexpr double kCueGapSeconds = 0.35;
constexpr double kCellM = 4.0;
// The player's ship standing on the ground, as the collisions know it (collision.h).
constexpr double kShipHalfLengthM = 23.6, kShipHalfWidthM = 9.7;

uint64_t cellKey(double x, double z) {
    return (uint64_t(uint32_t(int32_t(std::floor(x / kCellM)))) << 32) | uint64_t(uint32_t(int32_t(std::floor(z / kCellM))));
}
double approach(double value, double target, double up, double down) { return value + clampd(target - value, -down, up); }
double turnTowards(double heading, double target, double most) { return heading + clampd(std::remainder(target - heading, 2.0 * kPi), -most, most); }
// Signed distance to a hull lying along a unit direction.
double hullDistance(double x, double z, const dvec3& at, const dvec3& dir, double halfLength, double halfWidth) {
    const double dx = x - at.x, dz = z - at.z;
    const double along = clampd(dx * dir.x + dz * dir.z, -(halfLength - halfWidth), halfLength - halfWidth);
    return std::hypot(dx - dir.x * along, dz - dir.z * along) - halfWidth;
}

}  // namespace

void AlienFolk::setSite(const Site& site, const std::vector<AlienShipPlan>& ships) {
    people_ = site.people;
    walkers_ = alienPeople(site.people) ? site.walkers : std::vector<Walker>{};
    states_.assign(walkers_.size(), State{});
    poses_.assign(walkers_.size(), FolkPose{});
    cues_.clear();
    grid_.clear();
    lastTime_ = -1;
    lastCue_ = -1e9;
    hadShip_ = false;
    if (walkers_.empty()) return;
    // The body seen from above: two discs along it, as wide as it is without its thin legs.
    const AlienBody body = buildAlienBody(people_, 1);
    double side = 0.3, front = -1e9, back = 1e9;
    for (const AlienVertex& v : body.vertices) {
        side = std::max(side, std::fabs(double(v.px)));
        front = std::max(front, double(v.pz));
        back = std::min(back, double(v.pz));
    }
    radius_ = std::max(0.45, side * 0.8);
    reach_ = std::max(0.0, 0.5 * (front - back) - radius_);
    ground_ = SiteObstacles(site, 6.0);
    for (const AlienShipPlan& s : ships)
        if (s.parked)
            ground_.addHull(s.x, s.z, std::sin(double(s.heading)), std::cos(double(s.heading)), alienShipLength(people_, s.design) * 0.5,
                            alienShipHalfWidth(people_, s.design));
    for (size_t i = 0; i < walkers_.size(); ++i) {
        Rng rng(hashCombine(uint64_t(walkers_[i].seed), 0x464F4C4Bull));
        poses_[i].seed = float(rng.uniform());
        poses_[i].size = float(rng.range(0.88, 1.10));
        states_[i].temper = float(rng.uniform());
    }
    spreadStanding();
    for (size_t i = 0; i < walkers_.size(); ++i) states_[i].heading = walkerState(walkers_[i], 0.0).heading;
}

double AlienFolk::pushOut(double x, double z, double heading, double size, double& px, double& pz) const {
    constexpr double kMarginM = 0.3;
    const double dx = std::sin(heading), dz = std::cos(heading), r = radius_ * size;
    double least = 1e9;
    for (double s : {-1.0, 1.0}) {
        const double cx = x + dx * reach_ * size * s, cz = z + dz * reach_ * size * s;
        const double d = ground_.distance(cx, cz) - r;
        least = std::min(least, d);
        if (d >= kMarginM) continue;
        double gx, gz;
        ground_.away(cx, cz, gx, gz);
        px += gx * (kMarginM - d);
        pz += gz * (kMarginM - d);
        if (reach_ <= 0) break;
    }
    return least;
}

double AlienFolk::clearance(double x, double z, double heading, double size) const {
    double px = 0, pz = 0;
    return pushOut(x, z, heading, size, px, pz);
}

void AlienFolk::spreadStanding() {
    const size_t n = walkers_.size();
    // The groups who talk: those standing one after the other within a step of each other.
    std::vector<int> group(n, -1);
    std::vector<std::pair<double, double>> centres;
    for (size_t i = 0; i < n; ++i) {
        if (walkers_[i].kind != WalkerKind::Talks) continue;
        if (i > 0 && group[i - 1] >= 0 && std::hypot(double(walkers_[i].ax - walkers_[i - 1].ax), double(walkers_[i].az - walkers_[i - 1].az)) < 1.7) {
            group[i] = group[i - 1];
        } else {
            group[i] = int(centres.size());
            centres.push_back({0, 0});
        }
    }
    std::vector<int> members(centres.size(), 0);
    for (size_t i = 0; i < n; ++i)
        if (group[i] >= 0) {
            centres[size_t(group[i])].first += walkers_[i].ax;
            centres[size_t(group[i])].second += walkers_[i].az;
            ++members[size_t(group[i])];
        }
    for (size_t g = 0; g < centres.size(); ++g) {
        centres[g].first /= members[g];
        centres[g].second /= members[g];
    }
    // Facing the middle of their group, their fronts a body's width from it.
    const double ring = (reach_ + radius_ * 1.15 + 0.2) * 1.1;
    for (size_t i = 0; i < n; ++i) {
        if (group[i] < 0 || members[size_t(group[i])] < 2) continue;
        const auto& c = centres[size_t(group[i])];
        double dx = walkers_[i].ax - c.first, dz = walkers_[i].az - c.second;
        const double len = std::hypot(dx, dz);
        if (len < 1e-4) { dx = std::sin(double(walkers_[i].facing) + kPi); dz = std::cos(double(walkers_[i].facing) + kPi); }
        else { dx /= len; dz /= len; }
        const double r = std::max(len, ring);
        walkers_[i].ax = walkers_[i].bx = float(c.first + dx * r);
        walkers_[i].az = walkers_[i].bz = float(c.second + dz * r);
    }
    // Then everyone who stands is moved off what stands there and off the others.
    std::vector<size_t> standing;
    for (size_t i = 0; i < n; ++i)
        if (walkers_[i].kind != WalkerKind::Walks) standing.push_back(i);
    for (int pass = 0; pass < 14; ++pass) {
        for (size_t a = 0; a < standing.size(); ++a) {
            Walker& w = walkers_[standing[a]];
            const double size = poses_[standing[a]].size;
            double px = 0, pz = 0;
            pushOut(w.ax, w.az, w.facing, size, px, pz);
            for (size_t b = 0; b < standing.size(); ++b) {
                if (a == b) continue;
                const Walker& o = walkers_[standing[b]];
                const double dx = double(w.ax) - o.ax, dz = double(w.az) - o.az, d = std::hypot(dx, dz);
                const double least = (radius_ + reach_) * (size + poses_[standing[b]].size) + 0.2;
                if (d >= least) continue;
                // Those of one group only keep the space between their fronts.
                const bool together = group[standing[a]] >= 0 && group[standing[a]] == group[standing[b]];
                const double want = together ? radius_ * (size + poses_[standing[b]].size) + 0.2 : least;
                if (d >= want) continue;
                const double ux = d > 1e-4 ? dx / d : std::sin(double(a)), uz = d > 1e-4 ? dz / d : std::cos(double(a));
                px += ux * (want - d) * 0.5;
                pz += uz * (want - d) * 0.5;
            }
            w.ax = w.bx = float(w.ax + px * 0.6);
            w.az = w.bz = float(w.az + pz * 0.6);
        }
    }
    // The talkers turn back to the middle of their group.
    for (size_t i = 0; i < n; ++i) {
        if (group[i] < 0 || members[size_t(group[i])] < 2) continue;
        const auto& c = centres[size_t(group[i])];
        walkers_[i].facing = float(std::atan2(c.first - walkers_[i].ax, c.second - walkers_[i].az));
    }
}

void AlienFolk::update(double time, const FolkSurroundings& around) {
    if (walkers_.empty()) return;
    const bool first = lastTime_ < 0;
    const double step = first || time < lastTime_ || time - lastTime_ > 0.5 ? 0.0 : time - lastTime_;
    if (first)
        for (State& s : states_) s.clock = time;
    // The ship: coming down or taking off near them is a threat; standing on the ground, a thing to keep off.
    const double shipSpeed = around.shipHere && hadShip_ && step > 0 ? length(around.shipM - lastShip_) / step : 0.0;
    const bool shipComing = around.shipHere && around.shipM.y < 40.0 && around.shipM.y > 0.5 && shipSpeed > 0.8;
    const bool shipDown = around.shipHere && around.shipM.y < 6.0 && !shipComing;
    dvec3 shipDir = around.shipDir;
    shipDir.y = 0;
    shipDir = length(shipDir) > 1e-6 ? normalize(shipDir) : dvec3(0, 0, 1);
    const double camX = around.cameraM.x, camZ = around.cameraM.z;

    // Where everyone stood last frame, by cells.
    grid_.clear();
    if (!first)
        for (size_t i = 0; i < poses_.size(); ++i) grid_.push_back({cellKey(poses_[i].x, poses_[i].z), uint32_t(i)});
    std::sort(grid_.begin(), grid_.end());

    for (size_t i = 0; i < walkers_.size(); ++i) {
        State& st = states_[i];
        FolkPose& pose = poses_[i];
        const WalkerState base = walkerState(walkers_[i], st.clock);
        const double x = base.x + st.ox, z = base.z + st.oz, size = pose.size;
        const double dCam = std::hypot(x - camX, z - camZ);
        if (first) st.heading = base.heading;
        if (dCam > kSimulatedWithinM || step <= 0.0) {
            st.clock += step;
            pose.x = float(x);
            pose.z = float(z);
            pose.heading = float(st.heading = turnTowards(st.heading, base.heading, 3.0 * step + (first ? 10.0 : 0.0)));
            pose.walked = base.walked + st.stepped;
            pose.moving = base.moving;
            pose.attention = float(st.attention);
            pose.gesture = float(st.gesture);
            pose.fear = float(st.fear);
            pose.mood = st.mood;
            continue;
        }
        // What it makes of the pilot and of the ship.
        const double pilotD = around.onFoot ? dCam : 1e9;
        const double shipD = shipComing ? std::hypot(x - around.shipM.x, z - around.shipM.z) : 1e9;
        const FolkMood was = st.mood;
        const double inMood = time - st.moodSince;
        FolkMood mood = FolkMood::Calm;
        if (shipD < 55.0) {
            mood = FolkMood::Flee;
            st.fromX = around.shipM.x;
            st.fromZ = around.shipM.z;
        } else if (pilotD < 2.2 && st.temper < 0.12) {
            mood = FolkMood::Flee;
            st.fromX = camX;
            st.fromZ = camZ;
        } else if (was == FolkMood::Flee && inMood < 4.0) {
            mood = FolkMood::Flee;
        } else if (pilotD < 4.2 && st.temper < 0.35) {
            mood = FolkMood::Shy;
            st.fromX = camX;
            st.fromZ = camZ;
        } else if (was == FolkMood::Shy && pilotD < 6.0) {
            mood = FolkMood::Shy;
            st.fromX = camX;
            st.fromZ = camZ;
        } else if (was == FolkMood::Greet && inMood < kGreetSeconds) {
            mood = FolkMood::Greet;
        } else if (pilotD < 11.0) {
            mood = FolkMood::Watch;
            st.watched += step;
            if (!st.greeted && st.temper > 0.55 && st.watched > 1.0 && pilotD < 9.0) {
                mood = FolkMood::Greet;
                st.greeted = true;
            }
        } else if (pilotD > 16.0) {
            st.greeted = false;
            st.watched = 0;
        }
        if (mood != was) {
            st.moodSince = time;
            const bool startled = (mood == FolkMood::Shy || mood == FolkMood::Flee) && was != FolkMood::Shy && was != FolkMood::Flee;
            if ((startled || mood == FolkMood::Greet) && dCam < kCueWithinM && time - lastCue_ > kCueGapSeconds) {
                // From its head, as the camera sees it.
                const dvec3 rel(x - around.cameraM.x, 1.4 * pose.size - around.cameraM.y, z - around.cameraM.z);
                const dvec3 up = cross(around.cameraAhead, around.cameraRight);
                cues_.push_back({startled ? FolkCueKind::Startle : FolkCueKind::Greet, people_, float(x), float(z), float(dCam), float(dot(rel, around.cameraRight)),
                                 float(dot(rel, up)), float(dot(rel, around.cameraAhead))});
                lastCue_ = time;
            }
        }
        st.mood = mood;

        const bool looking = mood == FolkMood::Watch || mood == FolkMood::Greet || mood == FolkMood::Shy;
        const double wanted = mood == FolkMood::Shy ? 1.0 : looking ? 1.0 - smoothstep(5.0, 11.0, pilotD) : 0.0;
        st.attention = approach(st.attention, wanted, 1.5 * step, 0.6 * step);
        st.gesture = approach(st.gesture, mood == FolkMood::Greet ? 1.0 : 0.0, 2.0 * step, 1.2 * step);
        st.fear = approach(st.fear, mood == FolkMood::Flee ? 1.0 : mood == FolkMood::Shy ? 0.6 : 0.0, 3.0 * step, 0.4 * step);

        // Where it wants to go from its loop: away from what scares it, off the others and off what stands.
        double vx = 0, vz = 0;
        if (mood == FolkMood::Shy || mood == FolkMood::Flee) {
            double ax = x - st.fromX, az = z - st.fromZ;
            const double d = std::max(std::hypot(ax, az), 1e-3);
            ax /= d;
            az /= d;
            const double far = mood == FolkMood::Shy ? 6.0 : (shipD < 1e8 ? 62.0 : 26.0);
            const double pace = (mood == FolkMood::Shy ? 1.3 : 3.6) * (1.0 - smoothstep(far * 0.8, far, d));
            vx += ax * pace;
            vz += az * pace;
        }
        double px = 0, pz = 0, slow = 1.0;
        const double hx = std::sin(st.heading), hz = std::cos(st.heading), r = radius_ * size;
        const uint64_t home = cellKey(x, z);
        for (int cx = -1; cx <= 1; ++cx)
            for (int cz = -1; cz <= 1; ++cz) {
                const uint64_t k = ((home & 0xFFFFFFFF00000000ull) + (uint64_t(int64_t(cx)) << 32)) | uint64_t(uint32_t(uint32_t(home) + uint32_t(int32_t(cz))));
                for (auto it = std::lower_bound(grid_.begin(), grid_.end(), std::make_pair(k, uint32_t(0))); it != grid_.end() && it->first == k; ++it) {
                    const size_t j = it->second;
                    if (j == i) continue;
                    const FolkPose& o = poses_[j];
                    const double ox = std::sin(double(o.heading)), oz = std::cos(double(o.heading)), ro = radius_ * o.size;
                    // The nearest pair of their discs.
                    for (double s : {-1.0, 1.0})
                        for (double t : {-1.0, 1.0}) {
                            const double ax = x + hx * reach_ * size * s, az = z + hz * reach_ * size * s;
                            const double bx = o.x + ox * reach_ * o.size * t, bz = o.z + oz * reach_ * o.size * t;
                            const double dx = ax - bx, dz = az - bz, d = std::hypot(dx, dz), overlap = r + ro + 0.15 - d;
                            if (overlap <= 0) continue;
                            const double ux = d > 1e-4 ? dx / d : (i < j ? 1.0 : -1.0), uz = d > 1e-4 ? dz / d : 0.0;
                            px += ux * overlap * 0.5;
                            pz += uz * overlap * 0.5;
                        }
                    // One in the way ahead: slow down behind it and keep to the right to pass it.
                    const double dx = o.x - x, dz = o.z - z, d = std::hypot(dx, dz);
                    if (base.moving > 0.2 && d > 1e-3 && d < 2.0 * (radius_ + reach_) * size + 1.6) {
                        const double ahead = (dx * hx + dz * hz) / d;
                        if (ahead > 0.75) {
                            slow = std::min(slow, clampd((d - 2.0 * (radius_ + reach_) * size) / 1.6, 0.2, 1.0));
                            px += hz * 0.35;
                            pz -= hx * 0.35;
                        }
                    }
                }
            }
        pushOut(x, z, st.heading, size, px, pz);
        if (around.onFoot && pilotD < r + reach_ + 0.8) {
            const double d = std::max(pilotD, 1e-3);
            px += (x - camX) / d * (r + reach_ + 0.8 - pilotD);
            pz += (z - camZ) / d * (r + reach_ + 0.8 - pilotD);
        }
        if (shipDown) {
            const double keep = r + reach_ * size + 0.6;
            const double d = hullDistance(x, z, around.shipM, shipDir, kShipHalfLengthM, kShipHalfWidthM);
            if (d < keep) {
                constexpr double e = 0.2;
                double gx = hullDistance(x + e, z, around.shipM, shipDir, kShipHalfLengthM, kShipHalfWidthM) - hullDistance(x - e, z, around.shipM, shipDir, kShipHalfLengthM, kShipHalfWidthM);
                double gz = hullDistance(x, z + e, around.shipM, shipDir, kShipHalfLengthM, kShipHalfWidthM) - hullDistance(x, z - e, around.shipM, shipDir, kShipHalfLengthM, kShipHalfWidthM);
                const double len = std::max(std::hypot(gx, gz), 1e-6);
                px += gx / len * (keep - d);
                pz += gz / len * (keep - d);
            }
        }
        vx += px * 3.0;
        vz += pz * 3.0;
        if (mood != FolkMood::Shy && mood != FolkMood::Flee) {
            // Back towards its loop once nothing presses on it.
            const double back = std::hypot(px, pz) < 0.05 ? 0.35 : 0.08;
            vx -= st.ox * back;
            vz -= st.oz * back;
        }
        const double most = mood == FolkMood::Flee ? 4.0 : 1.6, speed = std::hypot(vx, vz);
        if (speed > most) {
            vx *= most / speed;
            vz *= most / speed;
        }
        // It never strays more than a few metres from its loop, unless it runs; then it walks back.
        const double before = std::hypot(st.ox, st.oz);
        st.ox += vx * step;
        st.oz += vz * step;
        const double limit = mood == FolkMood::Flee ? 70.0 : std::max(9.0, before), off = std::hypot(st.ox, st.oz);
        if (off > limit) {
            st.ox *= limit / off;
            st.oz *= limit / off;
        }
        const double moved = std::min(std::hypot(vx, vz), most);
        st.stepped += moved * step;
        const double rate = (1.0 - st.attention) * (mood == FolkMood::Shy || mood == FolkMood::Flee ? 0.0 : 1.0) * slow;
        st.clock += step * rate;

        // Which way it faces: running, the way it runs; else along its loop, turned to the pilot as it attends.
        double target;
        if ((mood == FolkMood::Flee && moved > 0.5) || (mood == FolkMood::Calm && moved > 0.9)) {
            target = std::atan2(vx, vz);
        } else {
            const double toPilot = std::atan2(camX - x, camZ - z);
            target = base.heading + std::remainder(toPilot - double(base.heading), 2.0 * kPi) * st.attention * (mood == FolkMood::Shy ? 1.0 : 0.75);
        }
        st.heading = turnTowards(st.heading, target, 3.5 * step);
        pose.x = float(base.x + st.ox);
        pose.z = float(base.z + st.oz);
        pose.heading = float(st.heading);
        pose.walked = base.walked + st.stepped;
        pose.moving = float(std::max(double(base.moving) * rate, std::min(moved / 1.25, 2.0)));
        pose.attention = float(st.attention);
        pose.gesture = float(st.gesture);
        pose.fear = float(st.fear);
        pose.mood = mood;
    }
    lastTime_ = time;
    lastShip_ = around.shipM;
    hadShip_ = around.shipHere;
}

void AlienFolk::takeCues(std::vector<FolkCue>& out) {
    out.insert(out.end(), cues_.begin(), cues_.end());
    cues_.clear();
}

}  // namespace wx
