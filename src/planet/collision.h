// What is solid on a gate site, for the walker and for the ship: the buildings, the gate's platform,
// its ring and its console, and the parked ship. Coordinates are the site's metres: x east, y up from
// the levelled ground at the gate, z north.
#pragma once
#include <cmath>
#include <cstdint>
#include <unordered_map>
#include <vector>

#include "core/math.h"
#include "planet/site.h"

namespace wx::model {
struct SiteDressing;
}

namespace wx {

// A box up to `top`: one tier of a building. It stands on the ground unless it has a `bottom` above it: then
// it is an overhang, the span of an arch, a bridge, and what is under it is free.
struct SolidBox {
    double x, z, halfW, halfD, top;
    double bottom = 0;
    // Turned about its centre: its own x axis (along halfW) is (cosYaw, sinYaw) in the site's (x, z).
    double cosYaw = 1, sinYaw = 0;
    // A point of the site relative to the box, in its own axes; and a direction of its axes in the site's.
    void local(double px, double pz, double& u, double& v) const {
        const double dx = px - x, dz = pz - z;
        u = dx * cosYaw + dz * sinYaw;
        v = -dx * sinYaw + dz * cosYaw;
    }
    void outward(double u, double v, double& dx, double& dz) const {
        dx = u * cosYaw - v * sinYaw;
        dz = u * sinYaw + v * cosYaw;
    }
    // Half sizes of the box round it along the site's axes.
    double reachX() const { return std::fabs(cosYaw) * halfW + std::fabs(sinYaw) * halfD; }
    double reachZ() const { return std::fabs(sinYaw) * halfW + std::fabs(cosYaw) * halfD; }
};

// The tiers a building is made of: a tall one is a podium that fills its lot, then a stack of boxes,
// each narrower than the one below, and the tallest carry a mast. In the older eras a building is one
// block from the ground to its height. Every box is given from the ground up, so each contains the next.
std::vector<SolidBox> buildingTiers(const Building& b, CivilizationEra era = CivilizationEra::SciFi);

// The parked ship as a walker meets it: a rectangle on the ground.
struct ShipFootprint {
    double x = 0, z = 0;          // centre
    double dirX = 0, dirZ = 1;    // unit vector along the hull
    double halfWidth = 9.7, halfLength = 23.6;
};

// A ball of a moving body: its centre relative to the body's own position, and its radius.
struct BodyBall {
    dvec3 offset;
    double radius;
};

class SiteCollision {
public:
    SiteCollision() = default;
    // `trees`: the plaza and the avenue of this city are planted (green worlds only). A building that
    // `dressing` draws from a model is solid where its model is (its boxes, raised ones too) instead
    // of its tiers; a null or empty dressing changes nothing.
    explicit SiteCollision(const Site& site, bool trees = false, const model::SiteDressing* dressing = nullptr);

    // Boxes alone, with no gate nor plaza.
    explicit SiteCollision(const std::vector<SolidBox>& boxes);

    // Height of what carries a walker whose feet are at `feetY` over (x, z): the ground, a step of
    // the gate's platform, or a roof that he is on or above. A roof more than a step above his feet
    // does not carry him: it belongs to a wall in his way.
    double floorUnder(double x, double z, double feetY) const;

    // Moves a walker out of what is solid. He is an upright cylinder of the given radius whose feet
    // are at pos.y; only x and z change. `ship`, if given, is the parked ship. He goes under a raised box
    // when a person can stand there, also while his feet are off the ground and his head touches it.
    dvec3 pushWalkerOut(dvec3 pos, double radius, const ShipFootprint* ship = nullptr) const;

    // Moves a ball out of the buildings, the platform and the ring. Returns true when it touched
    // something; `normal` then receives the direction it was pushed in.
    bool pushBallOut(dvec3& centre, double radius, dvec3* normal = nullptr) const;

    // Moves a body made of balls from one position to another in steps short enough that it cannot
    // pass through a wall, sliding along what it meets. Returns where it ends; `hit` tells whether it
    // touched anything and `normal` the direction of the last push.
    dvec3 moveBody(const dvec3& from, const dvec3& to, const std::vector<BodyBall>& balls, bool* hit = nullptr, dvec3* normal = nullptr) const;

    // Height of the highest roof within `radius` of a point, 0 over open ground. For a flight that
    // must stay above what it passes over: the roof of a raised box counts as any other.
    double highestWithin(double x, double z, double radius) const;

    // How far a ball can go from one point towards another before it meets something solid: 1 when
    // the way is free, less when it is not. For the camera that follows the ship.
    double freeFraction(const dvec3& from, const dvec3& to, double radius) const;

    // Height by which feet may rise in one step: kerbs, steps and the edge of a roof one lands on.
    static constexpr double kStepM = 0.6;
    // Height of a walker, head included.
    static constexpr double kWalkerM = 1.8;

private:
    void file(const SolidBox& box);      // in every lot its footprint reaches, so that one may stand across the edge of a lot
    template <typename Fn>
    void forBoxesNear(double x, double z, double reach, Fn&& fn) const;

    // An upright cylinder standing on the ground: a tree, a fountain's basin, a flag pole.
    struct Post {
        double x, z, radius, height, footRadius;   // footRadius: the ground a walker cannot step on
    };
    std::vector<Post> posts_;
    std::vector<PlazaThing> rects_;                              // the rectangular things of the plaza
    std::vector<SolidBox> boxes_;
    std::unordered_map<uint64_t, std::vector<uint32_t>> lots_;   // boxes of each 64 m lot
    bool city_ = false;
    bool gate_ = true;    // the site has a gate on its platform (a settlement has none)
};

}  // namespace wx
