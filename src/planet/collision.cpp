#include "planet/collision.h"

#include <algorithm>
#include <cmath>

#include "model/site_dressing.h"

namespace wx {

namespace {

constexpr double kLotM = 64.0;                 // one building per lot of this size, centred on its multiples
constexpr double kFoundationM = -4.0;          // buildings go this far under the ground
// Prismatic arch pillars and lintel bounds (opening x in [-2.8, 2.8], y in [1.2, 8.4] stays free).
constexpr double kArchPillarX = 3.8;
constexpr double kArchPillarHalfW = 1.0;
constexpr double kArchHalfD = 1.05;
constexpr double kArchLintelBottomY = 8.4;
constexpr double kArchTopY = 10.2;
// The platform's three round steps, as gatePlatformHeightM lays them: radius and height of each.
constexpr double kSteps[3][2] = {{9.0, 0.4}, {7.5, 0.8}, {6.0, 1.2}};

uint64_t lotKey(int lx, int lz) { return (uint64_t(uint32_t(lx)) << 32) | uint64_t(uint32_t(lz)); }
int lotOf(double v) { return int(std::lround(v / kLotM)); }

// Pushes a circle out of a rectangle given by its centre and half sizes; returns true if it overlapped.
bool pushCircleOutOfRect(double& x, double& z, double radius, double cx, double cz, double halfW, double halfD) {
    const double dx = x - cx, dz = z - cz;
    const double nx = clampd(dx, -halfW, halfW), nz = clampd(dz, -halfD, halfD);
    const double ox = dx - nx, oz = dz - nz;
    const double dist2 = ox * ox + oz * oz;
    if (dist2 >= radius * radius) return false;
    if (dist2 > 1e-12) {
        // Outside the rectangle but too close to it: move away from the nearest point of its edge.
        const double dist = std::sqrt(dist2);
        x = cx + nx + ox / dist * radius;
        z = cz + nz + oz / dist * radius;
        return true;
    }
    // Inside: leave by the nearest side.
    const double toX = halfW - std::fabs(dx), toZ = halfD - std::fabs(dz);
    if (toX < toZ) x = cx + (dx < 0 ? -1.0 : 1.0) * (halfW + radius);
    else z = cz + (dz < 0 ? -1.0 : 1.0) * (halfD + radius);
    return true;
}

}  // namespace

std::vector<SolidBox> buildingTiers(const Building& b, CivilizationEra era) {
    const double x = b.x, z = b.z, w = b.halfW, d = b.halfD, h = b.height;
    // Older towns build one block per lot; the towers of the scifi cities stand on a podium that
    // fills the lot, and step back as they rise.
    const bool towers = era == CivilizationEra::SciFi || era == CivilizationEra::None;
    std::vector<SolidBox> tiers;
    if (h < 30.0 || !towers) tiers = {{x, z, w, d, h}};
    else if (h < 62.0) tiers = {{x, z, w, d, std::min(9.0, h * 0.25)}, {x, z, w * 0.82, d * 0.82, h}};
    else if (h < 125.0) tiers = {{x, z, w, d, 10.5}, {x, z, w * 0.84, d * 0.84, h * 0.64}, {x, z, w * 0.62, d * 0.62, h}};
    else tiers = {{x, z, w, d, 12.0}, {x, z, w * 0.86, d * 0.86, h * 0.55}, {x, z, w * 0.66, d * 0.66, h * 0.88}, {x, z, w * 0.46, d * 0.46, h * 1.10}, {x, z, 0.5, 0.5, h * 1.32}};
    if (b.yaw != 0.0f)
        for (SolidBox& t : tiers) {
            t.cosYaw = std::cos(double(b.yaw));
            t.sinYaw = std::sin(double(b.yaw));
        }
    return tiers;
}

void SiteCollision::file(const SolidBox& box) {
    for (int lx = lotOf(box.x - box.reachX()); lx <= lotOf(box.x + box.reachX()); ++lx)
        for (int lz = lotOf(box.z - box.reachZ()); lz <= lotOf(box.z + box.reachZ()); ++lz) lots_[lotKey(lx, lz)].push_back(uint32_t(boxes_.size()));
    boxes_.push_back(box);
}

SiteCollision::SiteCollision(const std::vector<SolidBox>& boxes) : gate_(false) {
    for (const SolidBox& box : boxes) file(box);
}

SiteCollision::SiteCollision(const Site& site, bool trees, const model::SiteDressing* dressing)
    : city_(site.city), gate_(site.gate), gateStyle_(siteGateStyle(site)) {
    // What stands on the plaza of a city: a walker goes round the basin, the planter, the pole, the
    // channel or the bench; the ship meets the basin's rim, the tree's crown or the pole.
    if (hasFormalPlaza(site))
        for (const PlazaThing& thing : plazaThings()) {
            if (thing.kind == PlazaThingKind::Tree && !trees) continue;
            const double r = thing.radius;
            if (thing.halfW > 0) rects_.push_back(thing);
            else if (thing.kind == PlazaThingKind::Fountain) posts_.push_back({thing.x, thing.z, r, 1.0, r});
            else if (thing.kind == PlazaThingKind::Tree) posts_.push_back({thing.x, thing.z, 2.6, 8.5, r});
            else if (thing.kind == PlazaThingKind::Lamp) posts_.push_back({thing.x, thing.z, r, 6.5, r});
            else posts_.push_back({thing.x, thing.z, 0.25, 11.0, 0.25});
        }
    for (size_t i = 0; i < site.buildings.size(); ++i) {
        const Building& b = site.buildings[i];
        if (const model::DressedBuilding* d = dressing ? dressing->of(i) : nullptr) {
            // Every box of the model in the building's own lot, as a building's tiers are.
            const uint64_t lot = lotKey(lotOf(b.x), lotOf(b.z));
            for (const model::Box& s : d->solids) {
                // A gap no higher than a step is none: the box stands on the ground.
                const double bottom = double(s.bottom) > kStepM ? double(s.bottom) : 0.0;
                SolidBox box{double(s.cx), double(s.cz), double(s.halfW), double(s.halfD), double(s.top), bottom};
                if (s.yaw != 0.0f) {
                    box.cosYaw = std::cos(double(s.yaw));
                    box.sinYaw = std::sin(double(s.yaw));
                }
                if (site.gate) {
                    lots_[lot].push_back(uint32_t(boxes_.size()));
                    boxes_.push_back(box);
                } else {
                    file(box);
                }
            }
            continue;
        }
        // The buildings of another people are one block each, whatever their era (alien_parts.h).
        for (const SolidBox& box : buildingTiers(b, alienPeople(site.people) ? CivilizationEra::Medieval : site.era)) {
            if (site.gate) {
                lots_[lotKey(lotOf(box.x), lotOf(box.z))].push_back(uint32_t(boxes_.size()));
                boxes_.push_back(box);
            } else {
                file(box);
            }
        }
    }
}

// Calls fn for every box whose lot lies within `reach` of the point. A building never leaves its lot.
template <typename Fn>
void SiteCollision::forBoxesNear(double x, double z, double reach, Fn&& fn) const {
    if (boxes_.empty()) return;
    for (int lx = lotOf(x - reach); lx <= lotOf(x + reach); ++lx)
        for (int lz = lotOf(z - reach); lz <= lotOf(z + reach); ++lz) {
            const auto it = lots_.find(lotKey(lx, lz));
            if (it == lots_.end()) continue;
            for (uint32_t index : it->second) fn(boxes_[index]);
        }
}

double SiteCollision::floorUnder(double x, double z, double feetY) const {
    double floor = gate_ ? gatePlatformHeightM(x, z) : 0.0;
    forBoxesNear(x, z, 0.0, [&](const SolidBox& box) {
        double u, v;
        box.local(x, z, u, v);
        if (std::fabs(u) <= box.halfW && std::fabs(v) <= box.halfD && box.top <= feetY + kStepM) floor = std::max(floor, box.top);
    });
    return floor;
}

dvec3 SiteCollision::pushWalkerOut(dvec3 pos, double radius, const ShipFootprint* ship) const {
    // A few rounds, so that a corner between two walls is settled.
    for (int round = 0; round < 3; ++round) {
        bool moved = false;
        // Walls: every box that rises more than a step above the feet, unless one can stand under it. That is
        // measured from the floor, so that a head that touches it in a jump does not move him sideways.
        forBoxesNear(pos.x, pos.z, radius, [&](const SolidBox& box) {
            if (box.top <= pos.y + kStepM) return;
            if (box.bottom > 0 && box.bottom > pos.y && box.bottom >= std::min(pos.y, floorUnder(pos.x, pos.z, pos.y)) + kWalkerM) return;
            double u, v;
            box.local(pos.x, pos.z, u, v);
            if (pushCircleOutOfRect(u, v, radius, 0.0, 0.0, box.halfW, box.halfD)) {
                double dx, dz;
                box.outward(u, v, dx, dz);
                pos.x = box.x + dx;
                pos.z = box.z + dz;
                moved = true;
            }
        });
        // The portal structure: either the two monolithic pillars of the prismatic arch,
        // or the three oblique pylons of the wormhole relay (leaving the central opening free).
        if (gate_ && pos.y < kArchTopY) {
            if (gateStyle_ == GateStyle::WormholeRelay) {
                const double t = clampd((pos.y - 1.2) / 8.6, 0.0, 1.0);
                const double rPylon = 5.8 + (2.6 - 5.8) * t;
                const double keep = 1.15 + radius;
                for (int k = 0; k < 3; ++k) {
                    const double a = 2.0 * kPi * k / 3.0;
                    const double px = std::sin(a) * rPylon, pz = std::cos(a) * rPylon;
                    const double dx = pos.x - px, dz = pos.z - pz, d = std::hypot(dx, dz);
                    if (d >= keep) continue;
                    if (d > 1e-9) { pos.x = px + dx / d * keep; pos.z = pz + dz / d * keep; }
                    else pos.x = px + keep;
                    moved = true;
                }
            } else {
                for (double side : {-1.0, 1.0})
                    moved = pushCircleOutOfRect(pos.x, pos.z, radius, side * kArchPillarX, 0.0, kArchPillarHalfW, kArchHalfD) || moved;
            }
        }
        // Fountains, trees and flag poles.
        for (const Post& post : posts_) {
            const double dx = pos.x - post.x, dz = pos.z - post.z, d = std::hypot(dx, dz), keep = post.footRadius + radius;
            if (d >= keep || pos.y > post.height) continue;
            if (d > 1e-9) { pos.x = post.x + dx / d * keep; pos.z = post.z + dz / d * keep; }
            else pos.x = post.x + keep;
            moved = true;
        }
        // Channels, planters and benches: low, but one does not walk through them.
        for (const PlazaThing& rect : rects_) {
            if (pos.y >= rect.height) continue;
            const double c = std::cos(double(rect.yaw)), s = std::sin(double(rect.yaw));
            const double dx = pos.x - rect.x, dz = pos.z - rect.z;
            double u = dx * c + dz * s, v = -dx * s + dz * c;
            if (pushCircleOutOfRect(u, v, radius, 0.0, 0.0, rect.halfW, rect.halfD)) {
                pos.x = rect.x + u * c - v * s;
                pos.z = rect.z + u * s + v * c;
                moved = true;
            }
        }
        // The console.
        if (gate_ && pos.y < 1.3) moved = pushCircleOutOfRect(pos.x, pos.z, radius, 0.0, -kConsoleDistanceM, 0.65, 0.50) || moved;
        // The parked ship: its rectangle is turned, so the walker is taken into the ship's own axes.
        if (ship) {
            const double dx = pos.x - ship->x, dz = pos.z - ship->z;
            double across = dx * ship->dirZ - dz * ship->dirX, along = dx * ship->dirX + dz * ship->dirZ;
            if (pushCircleOutOfRect(across, along, radius, 0.0, 0.0, ship->halfWidth, ship->halfLength)) {
                pos.x = ship->x + across * ship->dirZ + along * ship->dirX;
                pos.z = ship->z - across * ship->dirX + along * ship->dirZ;
                moved = true;
            }
        }
        if (!moved) break;
    }
    return pos;
}

bool SiteCollision::pushBallOut(dvec3& c, double radius, dvec3* normal) const {
    bool touched = false;
    auto push = [&](const dvec3& n, double depth) {
        c += n * depth;
        if (normal) *normal = n;
        touched = true;
    };
    // Helper to push a ball out of a SolidBox (buildings or arch monoliths).
    auto pushFromBox = [&](const SolidBox& box) {
        const bool raised = box.bottom > 0;
        if (c.y - radius >= box.top || (raised && c.y + radius <= box.bottom)) return;
        dvec3 rel(0.0, c.y, 0.0);
        box.local(c.x, c.z, rel.x, rel.z);
        auto boxPush = [&](const dvec3& n, double depth) {
            dvec3 w(0.0, n.y, 0.0);
            box.outward(n.x, n.z, w.x, w.z);
            push(w, depth);
        };
        const dvec3 nearest(clampd(rel.x, -box.halfW, box.halfW), clampd(rel.y, raised ? box.bottom : kFoundationM, box.top), clampd(rel.z, -box.halfD, box.halfD));
        const dvec3 out = rel - nearest;
        const double dist = length(out);
        if (dist >= radius) return;
        if (dist > 1e-9) {
            boxPush(out / dist, radius - dist);
            return;
        }
        const double toX = box.halfW - std::fabs(rel.x), toZ = box.halfD - std::fabs(rel.z), toTop = box.top - rel.y;
        const double toBottom = raised ? rel.y - box.bottom : 1e9;
        if (toBottom < toTop && toBottom <= toX && toBottom <= toZ) boxPush({0, -1, 0}, toBottom + radius);
        else if (toTop <= toX && toTop <= toZ) boxPush({0, 1, 0}, toTop + radius);
        else if (toX < toZ) boxPush({rel.x < 0 ? -1.0 : 1.0, 0, 0}, toX + radius);
        else boxPush({0, 0, rel.z < 0 ? -1.0 : 1.0}, toZ + radius);
    };
    // Buildings: the nearest point of each box, or the nearest face when the centre is inside.
    forBoxesNear(c.x, c.z, radius, pushFromBox);
    // The platform: a ball over it is lifted onto it; one that comes at a step from the side is lifted
    // or kept off, whichever is the shorter way.
    const double under = gate_ ? gatePlatformHeightM(c.x, c.z) : 0.0;
    if (under > 0 && c.y - radius < under) push({0, 1, 0}, under + radius - c.y);
    const double r = std::hypot(c.x, c.z);
    for (const auto& step : kSteps) {
        if (!gate_) break;
        const double up = step[1] + radius - c.y, side = step[0] + radius - r;
        if (up <= 0 || side <= 0 || r < step[0]) continue;
        if (up < side) push({0, 1, 0}, up);
        else push({c.x / r, 0, c.z / r}, side);
    }
    // Fountains, trees and flag poles: kept at arm's length, or cleared from above.
    for (const Post& post : posts_) {
        const double dx = c.x - post.x, dz = c.z - post.z, d = std::hypot(dx, dz);
        const double side = post.radius + radius - d, up = post.height + radius - c.y;
        if (side <= 0 || up <= 0) continue;
        if (d < post.radius && up < side) push({0, 1, 0}, up);
        else if (d > 1e-9) push({dx / d, 0, dz / d}, side);
        else push({1, 0, 0}, side);
    }
    // The portal structure: either two arch pillars + lintel, or three oblique relay pylons.
    if (gate_) {
        if (gateStyle_ == GateStyle::WormholeRelay) {
            for (int k = 0; k < 3; ++k) {
                const double a = 2.0 * kPi * k / 3.0;
                const dvec3 foot(std::sin(a) * 5.8, 1.2, std::cos(a) * 5.8);
                const dvec3 tip(std::sin(a) * 2.6, 9.8, std::cos(a) * 2.6);
                const dvec3 ab = tip - foot;
                const double t = clampd(dot(c - foot, ab) / dot(ab, ab), 0.0, 1.0);
                const dvec3 nearest = foot + ab * t;
                const dvec3 out = c - nearest;
                const double dist = length(out);
                const double keep = 1.05 + radius;
                if (dist < keep) {
                    if (dist > 1e-9) push(out / dist, keep - dist);
                    else push({std::sin(a), 0.0, std::cos(a)}, keep);
                }
            }
        } else {
            for (double side : {-1.0, 1.0}) {
                pushFromBox({side * kArchPillarX, 0.0, kArchPillarHalfW, kArchHalfD, kArchTopY, 0.0});
            }
            pushFromBox({0.0, 0.0, kArchPillarX + kArchPillarHalfW, kArchHalfD, kArchTopY, kArchLintelBottomY});
        }
    }
    return touched;
}

double SiteCollision::highestWithin(double x, double z, double radius) const {
    double highest = 0.0;
    forBoxesNear(x, z, radius, [&](const SolidBox& box) {
        double u, v;
        box.local(x, z, u, v);
        if (std::fabs(u) <= box.halfW + radius && std::fabs(v) <= box.halfD + radius) highest = std::max(highest, box.top);
    });
    return highest;
}

double SiteCollision::freeFraction(const dvec3& from, const dvec3& to, double radius) const {
    const double span = length(to - from);
    const int steps = std::clamp(int(std::ceil(span / std::max(0.5 * radius, 0.25))), 1, 600);
    for (int i = 1; i <= steps; ++i) {
        dvec3 c = from + (to - from) * (double(i) / steps);
        if (pushBallOut(c, radius)) return double(i - 1) / steps;
    }
    return 1.0;
}

dvec3 SiteCollision::moveBody(const dvec3& from, const dvec3& to, const std::vector<BodyBall>& balls, bool* hit, dvec3* normal) const {
    // The platform and its steps lift a ball by where its centre is: no ball round the body near them.
    const double platform = 9.0;
    return sweepBody(
        from, to, balls, hit, normal, [&](dvec3& c, double radius, dvec3& n) { return pushBallOut(c, radius, &n); },
        [&](const dvec3& c, double radius) { return !gate_ || std::hypot(c.x, c.z) > platform + radius; });
}

}  // namespace wx
