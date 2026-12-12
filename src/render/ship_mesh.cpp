// The parts both designs of the ship share: the landing legs and the thrusters.
#include "render/ship_mesh.h"

namespace wx::shipmesh {

void buildLeg(MeshBuilder& m, const dvec3& top, double swing, bool fine) {
    m.extraAt = nullptr;
    m.extra = {float(top.y), float(top.z), float(swing), 0.0f};
    const Frame down{top, {1, 0, 0}, {0, 0, -1}, {0, -1, 0}};
    const double length = top.y - kGroundY, knee = 0.52 * length;
    const int sides = fine ? 20 : 8;
    m.revolve(down, {{-0.05, 0.0}, {-0.05, 0.27}, {0.12, 0.27}, {0.16, 0.225}, {knee, 0.225}, {knee + 0.03, 0.26}, {knee + 0.12, 0.26}, {knee + 0.15, 0.16}}, kSteel, kGearPart, sides);
    m.revolve(down, {{knee, 0.145}, {length - 0.2, 0.145}}, kChrome, kGearPart, sides);
    // The foot: an axle across, and a pad with a raised middle.
    const dvec3 foot(top.x, kGroundY, top.z);
    m.rod(foot + dvec3(-0.40, 0.27, 0), foot + dvec3(0.40, 0.27, 0), 0.17, kSteel, kGearPart, fine ? 14 : 6);
    m.box(foot + dvec3(-0.78, 0.0, -0.98), foot + dvec3(0.78, 0.12, 0.98), 0.05, kDarkSteel, kGearPart);
    m.box(foot + dvec3(-0.52, 0.12, -0.66), foot + dvec3(0.52, 0.19, 0.66), 0.03, kDarkSteel, kGearPart);
    // Braces: one along the ship, two across.
    m.rod(top + dvec3(0, -0.02, swing * 1.45), top + dvec3(0, -knee + 0.05, swing * 0.20), 0.085, kSteel, kGearPart, 8);
    for (double side : {-1.0, 1.0}) m.rod(top + dvec3(side * 0.74, -0.02, 0), top + dvec3(side * 0.20, -knee + 0.08, 0), 0.065, kSteel, kGearPart, 8);
    if (fine) {
        const dvec3 a = top + dvec3(0, -knee - 0.06, -swing * 0.25), k = top + dvec3(0, -0.72 * length, -swing * 0.56), b = foot + dvec3(0, 0.38, -swing * 0.15);
        for (double side : {-1.0, 1.0}) {
            m.rod(a + dvec3(side * 0.09, 0, 0), k + dvec3(side * 0.09, 0, 0), 0.04, kSteel, kGearPart, 6);
            m.rod(k + dvec3(side * 0.09, 0, 0), b + dvec3(side * 0.09, 0, 0), 0.04, kSteel, kGearPart, 6);
        }
        m.rod(k + dvec3(-0.14, 0, 0), k + dvec3(0.14, 0, 0), 0.05, kChrome, kGearPart, 6);
        m.rod(top + dvec3(0.24, -0.1, swing * 0.05), top + dvec3(0.24, -knee, swing * 0.05), 0.022, kDarkSteel, kGearPart, 6);
    }
    // The doors of the bay hang open on either side from their hinges, leaning out: a thick skin, and
    // on its inner face a frame round the edge, ribs across it, the hinges' knuckles and brackets
    // along the top, and the jack that opens it.
    constexpr double kLean = 0.45, kHalfHeight = 0.37, kHalfLength = 0.72, kSkin = 0.03;
    const int corners = m.corners;
    m.corners = 1;
    for (double side : {-1.0, 1.0}) {
        const dvec3 hinge = top + dvec3(side * 0.60, 0.02, 0);
        const dvec3 out(side * std::cos(kLean), std::sin(kLean), 0), hang(side * std::sin(kLean), -std::cos(kLean), 0), along(0, 0, 1);
        // A box on the door: `across` metres down from the hinge, `off` metres out of the skin's middle (negative: inwards).
        auto onDoor = [&](double across, double off, double z, const dvec3& half, double bevel, Color c) {
            m.box(Frame{hinge + hang * across + out * off + along * z, out, hang, along}, half, bevel, c, kGearPart);
        };
        onDoor(0.04 + kHalfHeight, 0.0, 0.0, {kSkin, kHalfHeight, kHalfLength}, 0.02, kDarkSteel);
        if (!fine) continue;
        const double inner = -kSkin - 0.028;
        onDoor(0.07, inner, 0.0, {0.028, 0.03, kHalfLength - 0.03}, 0.008, kSteel);
        onDoor(0.04 + 2 * kHalfHeight - 0.04, inner, 0.0, {0.028, 0.03, kHalfLength - 0.03}, 0.008, kSteel);
        for (double z : {-1.0, 1.0}) onDoor(0.04 + kHalfHeight, inner, z * (kHalfLength - 0.05), {0.028, kHalfHeight - 0.03, 0.025}, 0.008, kSteel);
        for (double z : {-0.36, 0.0, 0.36}) onDoor(0.04 + kHalfHeight, -kSkin - 0.02, z, {0.02, kHalfHeight - 0.06, 0.014}, 0.006, kSteel);
        onDoor(0.04 + kHalfHeight, -kSkin - 0.016, 0.0, {0.016, 0.016, kHalfLength - 0.06}, 0.005, kSteel);
        for (double z : {-0.52, 0.0, 0.52}) {
            m.rod(hinge + along * (z - 0.07), hinge + along * (z + 0.07), 0.034, kChrome, kGearPart, 8);
            onDoor(0.07, -kSkin - 0.02, z, {0.02, 0.06, 0.045}, 0.006, kSteel);
            m.box(Frame{hinge + dvec3(-side * 0.03, 0.05, z), {1, 0, 0}, {0, 1, 0}, {0, 0, 1}}, {0.05, 0.05, 0.045}, 0.0, kDarkSteel, kGearPart);
        }
        // The jack: a sleeve from the top of the bay to a cylinder rod on the door's middle.
        const dvec3 base = top + dvec3(side * 0.30, -0.02, 0.0), end = hinge + hang * 0.42 - out * (kSkin + 0.05);
        const dvec3 mid = base + (end - base) * 0.55;
        m.rod(base, mid, 0.038, kSteel, kGearPart, 10);
        m.rod(mid - (end - base) * 0.05, end, 0.020, kChrome, kGearPart, 8);
    }
    m.corners = corners;
}

void buildThrusters(MeshBuilder& m, const Frame& f) {
    m.box(Frame{f.o + f.ax * 0.012, f.az, f.ay, f.ax}, {0.36, 0.15, 0.025}, 0.012, kPaintDark, kDarkPart);
    for (int k = -1; k <= 1; ++k) {
        const Frame cup{f.o + f.az * (0.21 * k) + f.ax * 0.02, f.ay, f.az, f.ax};
        m.revolve(cup, {{0.0, 0.080}, {0.05, 0.088}, {0.05, 0.066}, {0.012, 0.04}, {0.012, 0.0}}, kDarkSteel, kDarkPart, 12);
    }
}

}  // namespace wx::shipmesh
