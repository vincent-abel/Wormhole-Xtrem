// How the figures of the crowd stand and move: from what a person is doing at an instant, the place
// and the turn of each bone of the skeleton. Walking is driven by the distance walked: a foot on the
// ground stays where it was put down while the body passes over it.
#pragma once
#include <cstdint>

#include "render/figure_mesh.h"

namespace wx {

// Where a bone carries the points that follow it: p' = (x, y, z columns) * p + t, in the figure's own
// frame (standing on y = 0, facing +z, metres for a person 1.75 m tall).
struct BoneTransform {
    dvec3 x{1, 0, 0}, y{0, 1, 0}, z{0, 0, 1}, t;
    dvec3 apply(const dvec3& p) const { return x * p.x + y * p.y + z * p.z + t; }
};
struct FigurePose {
    BoneTransform bones[kFigureBones];
};

enum class FigureAct { Walks, Talks, Watches };
struct FigureMotion {
    FigureAct act = FigureAct::Walks;
    double walked = 0;       // metres walked, for a person 1.75 m tall
    double pace = 1.2;       // m/s when walking at full pace
    double moving = 1;       // 0 standing .. 1 walking at full pace
    double curve = 0;        // radians turned per metre (positive to the right): the body leans into it
    double time = 0;         // seconds, for breathing and the gestures of those who stand
    uint32_t seed = 0;       // tells one person's manner from another's
    double lookYaw = 0;      // where the eyes go, from straight ahead: to the right, and up
    double lookPitch = 0;
    double looking = 0;      // 0 looks ahead .. 1 looks there
    // In deep water: 0 on one's feet .. 1 swimming, with its surface `waterM` over the feet; where one is in
    // the crawl (radians: the right hand goes in at 0, the left one at pi) and how much of it shows, 0 for
    // somebody upright who treads water .. 1 for somebody stretched out on it.
    double swimming = 0, waterM = 1.3, stroke = 0, stroking = 0;
};

// Length of one step, heel to heel, of a person 1.75 m tall walking at that pace.
double figureStepLength(double pace);
FigurePose figurePose(const FigureMotion& motion);

}  // namespace wx
