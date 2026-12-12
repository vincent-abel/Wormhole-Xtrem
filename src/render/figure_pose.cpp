#include "render/figure_pose.h"

#include <algorithm>
#include <cmath>

#include "core/hash.h"

namespace wx {

namespace {

struct Turn {
    dvec3 x{1, 0, 0}, y{0, 1, 0}, z{0, 0, 1};
    dvec3 operator*(const dvec3& p) const { return x * p.x + y * p.y + z * p.z; }
    Turn operator*(const Turn& o) const { return {(*this) * o.x, (*this) * o.y, (*this) * o.z}; }
};
// Turns about the figure's axes. About x, a positive angle tips the head forward; about y, it turns
// the figure to its right... seen from above, clockwise; about z, it raises the +x side.
Turn aboutX(double a) { return {{1, 0, 0}, {0, std::cos(a), std::sin(a)}, {0, -std::sin(a), std::cos(a)}}; }
Turn aboutY(double a) { return {{std::cos(a), 0, -std::sin(a)}, {0, 1, 0}, {std::sin(a), 0, std::cos(a)}}; }
Turn aboutZ(double a) { return {{std::cos(a), std::sin(a), 0}, {-std::sin(a), std::cos(a), 0}, {0, 0, 1}}; }

BoneTransform bone(const Turn& r, const dvec3& restJoint, const dvec3& joint) {
    return {r.x, r.y, r.z, joint - r * restJoint};
}
double ease(double a, double b, double x) { return smoothstep(a, b, x); }
// A slow, smooth wander between -1 and 1, different for each seed and channel.
double wander(uint32_t seed, int channel, double time, double period) {
    Rng rng(hashCombine(uint64_t(seed), uint64_t(channel), 0x57414E44ull));
    const double a = rng.range(0, 2 * kPi), b = rng.range(0, 2 * kPi), k = rng.range(0.8, 1.25);
    return 0.6 * std::sin(2 * kPi * time / (period * k) + a) + 0.4 * std::sin(2 * kPi * time / (period * k * 0.37) + b);
}

constexpr double kStance = 0.62;                       // share of a leg's cycle spent on the ground
constexpr double kBallM = 0.165, kHeelM = 0.06;        // from under the ankle to where the toes bend, and to the heel

// One leg's part of the walking cycle, p in 0..1 from the moment its heel comes down: where the ankle
// is (height, and distance ahead of the body), and how far the toes point down.
struct Footfall {
    double y, z, pitch;
};
Footfall footfall(double p, double step) {
    const double reach = step * kStance;               // the foot comes down this far ahead of the body
    double flat, lift = 0;
    if (p < kStance) {
        flat = reach - 2.0 * step * p;                 // on the ground: the body passes over it
    } else {
        // In the air: back to the front, leaving and landing at the speed of the ground.
        const double u = (p - kStance) / (1.0 - kStance), m = -2.0 * step * (1.0 - kStance);
        const double u2 = u * u, u3 = u2 * u;
        flat = (2 * u3 - 3 * u2 + 1) * -reach + (u3 - 2 * u2 + u) * m + (-2 * u3 + 3 * u2) * reach + (u3 - u2) * m;
        lift = 0.055 * std::pow(std::sin(kPi * u), 2) * (1.0 - 0.35 * u);
    }
    // Toes up as the heel lands, flat, heel up as the foot pushes off, then round again in the air.
    double pitch;
    if (p < 0.09) pitch = lerp(-0.26, 0.0, ease(0.0, 0.09, p));
    else if (p < kStance - 0.22) pitch = 0.0;
    else if (p < kStance) pitch = lerp(0.0, 0.58, ease(kStance - 0.22, kStance, p));
    else if (p < kStance + 0.16) pitch = lerp(0.58, 0.18, ease(kStance, kStance + 0.16, p));
    else pitch = lerp(0.18, -0.26, ease(kStance + 0.16, 1.0, p));
    // The foot turns about its ball when the heel is up, about its heel when the toes are up.
    Footfall f;
    const double c = std::cos(pitch), s = std::sin(pitch);
    if (pitch > 0) {
        f.y = kFigureAnkleM * c + kBallM * s;
        f.z = flat + kBallM + kFigureAnkleM * s - kBallM * c;
    } else {
        f.y = kFigureAnkleM * c + kHeelM * s * -1.0;
        f.z = flat - kHeelM + kFigureAnkleM * s + kHeelM * c;
    }
    f.y += lift;
    f.pitch = pitch;
    return f;
}

// An arm, by what the shoulder and the elbow do. `forward` swings the arm ahead, `out` lifts it from
// the side, `twist` turns it about its own length (towards the chest), `bend` folds the elbow.
struct Arm {
    double forward = 0, out = 0, twist = 0, bend = 0.15;
};

// Somebody in deep water: stretched out on it in a crawl, or upright, treading it. The whole body
// tilts about the neck, which the water holds just over its surface.
FigurePose swimPose(const FigureMotion& m) {
    FigurePose pose;
    const double flat = smoothstep(0.0, 1.0, m.stroking), tilt = lerp(0.16, 1.45, flat);
    // The +x arm is the one on the right hand side of somebody seen from behind (see figure_mesh.h).
    const double roll = 0.42 * std::sin(m.stroke) * flat;
    const double scull = std::sin(m.time * 2.6), kick = m.time * 3.4;
    const Turn body = aboutX(tilt), trunk = body * aboutY(roll * 0.75), shoulders = body * aboutY(roll) * aboutX(-0.14 * flat);
    pose.bones[kPelvis] = bone(trunk, kFigureJoints[kPelvis], dvec3());
    pose.bones[kChest] = bone(shoulders, kFigureJoints[kChest], pose.bones[kPelvis].apply(kFigureJoints[kChest]));
    // The face looks where one goes, and turns aside to breathe with every other stroke.
    const double breathe = std::pow(std::max(0.0, std::sin(m.stroke - 0.5)), 3.0) * flat;
    pose.bones[kHead] = bone(aboutY(0.75 * breathe) * aboutX(lerp(-0.05 - 0.5 * clampd(m.lookPitch, -0.5, 0.5), 0.45, flat)), kFigureJoints[kHead],
                             pose.bones[kChest].apply(kFigureJoints[kHead]));
    for (int side = 0; side < 2; ++side) {
        const double sx = side == 0 ? 1.0 : -1.0, phase = std::fmod(m.stroke + (side == 0 ? 0.0 : kPi), 2.0 * kPi);
        // The arm turns right round: in ahead over the head, down through the water to the hip, and back
        // over the surface with the elbow high.
        const bool pulls = phase < kPi * 1.1;
        const double round = pulls ? lerp(2.95, -0.25, smoothstep(0.0, 1.0, phase / (kPi * 1.1))) : lerp(-0.25, 2.95 - 2.0 * kPi, (phase - kPi * 1.1) / (kPi * 0.9));
        const double lifted = pulls ? 0.0 : std::sin(kPi * (phase - kPi * 1.1) / (kPi * 0.9));
        Arm crawl, tread;
        crawl.forward = round;
        crawl.out = 0.10 + 0.40 * lifted;
        crawl.bend = pulls ? 0.15 + 0.65 * std::sin(kPi * phase / (kPi * 1.1)) : 0.15 + 1.0 * lifted;
        tread.forward = 0.75 + 0.15 * scull;
        tread.out = 0.65 + 0.28 * std::sin(m.time * 2.6 + 0.6);
        tread.twist = 0.5 * scull;
        tread.bend = 0.75;
        const double swung = lerp(tread.forward, round < -kPi * 0.6 && flat < 0.5 ? round + 2.0 * kPi : round, flat);
        const Turn upper = shoulders * aboutX(-swung) * aboutZ(sx * lerp(tread.out, crawl.out, flat)) * aboutY(-sx * lerp(tread.twist, 0.0, flat));
        pose.bones[kUpperArmL + side] = bone(upper, kFigureJoints[kUpperArmL + side], pose.bones[kChest].apply(kFigureJoints[kUpperArmL + side]));
        pose.bones[kForearmL + side] = bone(upper * aboutX(-lerp(tread.bend, crawl.bend, flat)), kFigureJoints[kForearmL + side],
                                            pose.bones[kUpperArmL + side].apply(kFigureJoints[kForearmL + side]));
        // A quick flutter of the legs, or a slow scissor under an upright body.
        const double flutter = 0.24 * std::sin(3.0 * m.stroke + (side == 0 ? 0.0 : kPi)), pedal = 0.45 + 0.35 * std::sin(kick + (side == 0 ? 0.0 : kPi));
        const double thigh = lerp(pedal, flutter, flat), knee = lerp(0.75 - 0.35 * std::sin(kick + 0.8 + (side == 0 ? 0.0 : kPi)), 0.22 - 0.5 * flutter, flat);
        const Turn upperLeg = trunk * aboutX(-thigh) * aboutZ(sx * lerp(0.12, 0.03, flat)), lowerLeg = upperLeg * aboutX(std::max(knee, 0.0));
        pose.bones[kThighL + side] = bone(upperLeg, kFigureJoints[kThighL + side], pose.bones[kPelvis].apply(kFigureJoints[kThighL + side]));
        pose.bones[kShinL + side] = bone(lowerLeg, kFigureJoints[kShinL + side], pose.bones[kThighL + side].apply(kFigureJoints[kShinL + side]));
        pose.bones[kFootL + side] = bone(lowerLeg * aboutX(lerp(0.4, 1.0, flat)), kFigureJoints[kFootL + side], pose.bones[kShinL + side].apply(kFigureJoints[kFootL + side]));
    }
    // The neck over the place, at the height the water holds it.
    const dvec3 neck = pose.bones[kHead].apply(kFigureJoints[kHead]);
    const dvec3 shift(-neck.x, m.waterM + lerp(0.14, 0.07, flat) - neck.y, -neck.z);
    for (BoneTransform& b : pose.bones) b.t += shift;
    return pose;
}

}  // namespace

double figureStepLength(double pace) { return 0.46 + 0.10 * pace; }

FigurePose figurePose(const FigureMotion& m) {
    if (m.swimming > 0.5) return swimPose(m);
    FigurePose pose;
    const double step = figureStepLength(m.pace);
    const double go = ease(0.0, 0.7, m.moving);        // how much of the walk shows
    const double phase = m.walked / (2.0 * step) - std::floor(m.walked / (2.0 * step));
    const double a2 = 2 * kPi * phase;
    Rng manner(hashCombine(uint64_t(m.seed), 0x4D414E4Eull));
    const double swagger = manner.range(0.8, 1.25), armSwing = manner.range(0.75, 1.3), stoop = manner.range(-0.02, 0.05);
    const double stanceHalf = manner.range(0.085, 0.125), toeOut = manner.range(0.08, 0.22);
    const int habit = manner.rangeInt(0, 5);

    // Feet. Walking, each follows its cycle; standing, they stay apart under the hips, and the weight
    // moves slowly from one to the other.
    dvec3 ankle[2];
    double footPitch[2], footYaw[2];
    const double shift = m.act == FigureAct::Walks ? 0.0 : wander(m.seed, 1, m.time, 9.0);
    for (int side = 0; side < 2; ++side) {
        const double sx = side == 0 ? 1.0 : -1.0;
        const Footfall f = footfall(side == 0 ? phase : std::fmod(phase + 0.5, 1.0), step);
        const dvec3 walking(sx * (kFigureHipHalfM - 0.022), f.y, f.z);
        const dvec3 standing(sx * stanceHalf, kFigureAnkleM, (side == 0 ? 0.03 : -0.03) * (habit % 2 ? 1.0 : -1.0));
        ankle[side] = standing + (walking - standing) * go;
        footPitch[side] = f.pitch * go;
        footYaw[side] = sx * toeOut * (1.0 - 0.6 * go);
    }

    // Pelvis. It turns with the stride, drops on the side of the foot in the air, shifts over the foot
    // that carries the weight, and rides as high as the legs allow.
    const double yaw = -0.11 * swagger * std::cos(a2) * go;
    const double list = (0.05 * swagger * std::sin(a2 - 0.3) * go) + 0.035 * shift * (1.0 - go);
    const double sway = 0.020 * std::sin(a2) * go + 0.045 * shift * (1.0 - go);
    const double lean = 0.035 * go + stoop * 0.3;
    const double bank = clampd(-m.curve * m.pace * m.pace * 0.06, -0.12, 0.12) * go;      // into the turn
    const Turn pelvisTurn = aboutY(yaw) * aboutZ(list + bank) * aboutX(lean);
    const double reachMax = (kFigureThighM + kFigureShinM) * 0.985;
    double hipY = 1e9;
    {
        // The highest the hips can be with both ankles in reach; where the two limits meet they blend.
        double sum = 0;
        const double k = 0.012;
        for (int side = 0; side < 2; ++side) {
            const double sx = side == 0 ? 1.0 : -1.0;
            const dvec3 hipOffset = pelvisTurn * dvec3(sx * kFigureHipHalfM, -0.03, 0);
            const double dx = ankle[side].x - (sway + hipOffset.x), dz = ankle[side].z - hipOffset.z;
            const double limit = ankle[side].y + std::sqrt(std::max(reachMax * reachMax - dx * dx - dz * dz, 0.04)) - hipOffset.y;
            sum += std::exp(-limit / k);
            hipY = std::min(hipY, limit);
        }
        hipY = std::min(-k * std::log(sum), 0.95 - 0.004);
    }
    const dvec3 pelvisAt(sway, hipY - 0.002 * std::sin(m.time * 1.3 + double(m.seed % 7)), 0);
    pose.bones[kPelvis] = bone(pelvisTurn, kFigureJoints[kPelvis], pelvisAt);

    // Legs: the knee goes where the two bones meet, bent forward.
    for (int side = 0; side < 2; ++side) {
        const dvec3 hip = pose.bones[kPelvis].apply(kFigureJoints[kThighL + side]);
        dvec3 to = ankle[side] - hip;
        double d = length(to);
        const double least = 0.25, most = kFigureThighM + kFigureShinM - 1e-4;
        if (d > most) { to = to * (most / d); d = most; }
        if (d < least) { to = normalize(to) * least; d = least; }
        const dvec3 dir = to / d;
        const double along = (kFigureThighM * kFigureThighM - kFigureShinM * kFigureShinM + d * d) / (2 * d);
        const double off = std::sqrt(std::max(kFigureThighM * kFigureThighM - along * along, 0.0));
        const dvec3 ahead = pelvisTurn * dvec3(0, 0.15, 1);
        const dvec3 forward = normalize(ahead - dir * dot(ahead, dir));
        const dvec3 knee = hip + dir * along + forward * off, foot = hip + to;
        const dvec3 right = pelvisTurn.x;
        auto hanging = [&](const dvec3& from, const dvec3& end) {
            Turn r;
            r.y = normalize(from - end);                              // the bone hangs down: its y points back up it
            r.x = normalize(right - r.y * dot(right, r.y));
            r.z = cross(r.x, r.y);
            return r;
        };
        pose.bones[kThighL + side] = bone(hanging(hip, knee), kFigureJoints[kThighL + side], hip);
        pose.bones[kShinL + side] = bone(hanging(knee, foot), kFigureJoints[kShinL + side], knee);
        pose.bones[kFootL + side] = bone(aboutY(footYaw[side] + yaw * 0.3) * aboutX(footPitch[side]), kFigureJoints[kFootL + side], foot);
    }

    // Chest: it turns against the pelvis, so the shoulders swing opposite to the hips, and breathes.
    const double breath = std::sin(m.time * (1.5 + 0.2 * swagger) + double(m.seed % 13));
    const double lookYaw = clampd(m.lookYaw, -1.9, 1.9) * m.looking, lookPitch = clampd(m.lookPitch, -0.5, 0.9) * m.looking;
    const Turn chestTurn = aboutY(-0.65 * yaw + 0.30 * lookYaw + 0.03 * shift * (1.0 - go)) * aboutZ(-0.55 * list) *
                           aboutX(lean * 0.6 + stoop + 0.012 * breath - 0.10 * lookPitch);
    const dvec3 chestAt = pose.bones[kPelvis].apply(kFigureJoints[kChest]);
    pose.bones[kChest] = bone(chestTurn, kFigureJoints[kChest], chestAt);

    // Head: steady over the body, turned to what it looks at; those who talk nod and look about.
    double headYaw = 0.72 * lookYaw, headPitch = -0.75 * lookPitch + 0.04 - stoop * 0.5, headTilt = 0;
    if (m.act == FigureAct::Talks) {
        headYaw += 0.22 * wander(m.seed, 2, m.time, 5.0);
        headPitch += 0.07 * wander(m.seed, 3, m.time, 2.3) + 0.05 * std::max(0.0, wander(m.seed, 4, m.time, 6.0)) * std::sin(m.time * 5.5);
        headTilt = 0.08 * wander(m.seed, 5, m.time, 7.0);
    } else if (m.act == FigureAct::Watches) {
        headYaw += 0.10 * wander(m.seed, 2, m.time, 8.0);
        headTilt = 0.05 * wander(m.seed, 5, m.time, 11.0);
    } else {
        headYaw += 0.10 * wander(m.seed, 2, m.time, 6.0) * (1.0 - m.looking);
    }
    const Turn headTurn = aboutY(headYaw) * aboutZ(headTilt) * aboutX(headPitch);
    pose.bones[kHead] = bone(headTurn, kFigureJoints[kHead], pose.bones[kChest].apply(kFigureJoints[kHead]));

    // Arms. Walking, each swings against the leg of its side, the elbow opening behind and closing in
    // front. Standing, they hang, or do what the person's habit is; those who talk move their hands.
    for (int side = 0; side < 2; ++side) {
        const double sx = side == 0 ? 1.0 : -1.0;
        const double swing = (side == 0 ? -1.0 : 1.0) * std::cos(a2 + 0.15);            // 1 = fully ahead
        Arm walk;
        walk.forward = 0.34 * armSwing * swing;
        walk.out = 0.05;
        walk.bend = 0.22 + 0.26 * (0.5 + 0.5 * swing);
        Arm rest;
        rest.out = 0.04 + 0.02 * std::sin(m.time * 0.7 + sx);
        rest.bend = 0.16;
        rest.forward = 0.03 * wander(m.seed, 6 + side, m.time, 6.0);
        if (m.act == FigureAct::Watches && habit < 2) {
            // Hands on the hips.
            rest.out = 0.62; rest.forward = -0.30; rest.twist = 1.25; rest.bend = 1.75;
        } else if (m.act == FigureAct::Watches && habit == 2 && side == 0) {
            // Now and then an arm comes up to point at the gate.
            const double up = ease(0.55, 0.8, wander(m.seed, 9, m.time, 14.0));
            rest.forward = lerp(rest.forward, 1.25 + 0.5 * m.lookPitch, up); rest.bend = lerp(rest.bend, 0.12, up);
        } else if (m.act == FigureAct::Talks) {
            // The hands come up to speak when it is this one's turn, and move with the words.
            const double turnToSpeak = ease(0.05, 0.45, wander(m.seed, 10, m.time, 11.0)) * (side == habit % 2 || habit > 3 ? 1.0 : 0.35);
            const double beat = std::sin(m.time * (3.1 + 0.4 * side) + double(m.seed % 5)) * (0.5 + 0.5 * wander(m.seed, 11 + side, m.time, 1.7));
            rest.forward = lerp(rest.forward, 0.42 + 0.10 * beat, turnToSpeak);
            rest.bend = lerp(rest.bend, 1.35 + 0.28 * beat, turnToSpeak);
            rest.twist = lerp(0.0, 0.45 + 0.20 * beat, turnToSpeak);
            rest.out = lerp(rest.out, 0.14 + 0.08 * beat, turnToSpeak);
        }
        Arm arm;
        arm.forward = lerp(rest.forward, walk.forward, go);
        arm.out = lerp(rest.out, walk.out, go);
        arm.twist = lerp(rest.twist, walk.twist, go);
        arm.bend = lerp(rest.bend, walk.bend, go);
        const Turn upper = chestTurn * aboutX(-arm.forward) * aboutZ(sx * arm.out) * aboutY(-sx * arm.twist);
        const dvec3 shoulder = pose.bones[kChest].apply(kFigureJoints[kUpperArmL + side]);
        pose.bones[kUpperArmL + side] = bone(upper, kFigureJoints[kUpperArmL + side], shoulder);
        const Turn lower = upper * aboutX(-arm.bend);
        pose.bones[kForearmL + side] = bone(lower, kFigureJoints[kForearmL + side], pose.bones[kUpperArmL + side].apply(kFigureJoints[kForearmL + side]));
    }
    return pose;
}

}  // namespace wx
