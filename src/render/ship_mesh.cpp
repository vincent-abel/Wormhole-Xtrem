// The parts the designs of the ship share: the landing legs and the thrusters.
#include "render/ship_mesh.h"

#include <algorithm>

namespace wx::shipmesh {

namespace {

// The outline of a bubble canopy's glass at one of its sections, as the hull's mesh lofts it: from its
// foot on the left over the top to its foot on the right, cut where it comes out of the hull.
std::vector<Point> sectionOutline(const CanopySection& c) {
    const double foot = canopy::sillAt(c.z) - 0.02;
    const std::vector<Point> ring = MeshBuilder::rounded(trapeze(c.z, 0.5 * (c.top + foot), c.halfTop, c.halfWidth, 0.5 * (c.top - foot), c.rounding), 10);
    // The outline runs from the top right corner leftwards, down, and back along the foot: walk it
    // from the bottom left corner up and over to the bottom right one.
    const size_t corner = ring.size() / 4;
    std::vector<Point> path;
    for (size_t k = 0; k < 3 * corner; ++k) path.push_back(ring[(3 * corner - 1 - k + ring.size()) % ring.size()]);
    for (size_t k = 0; k < corner; ++k) path.push_back(ring[ring.size() - 1 - k]);
    return path;
}

}  // namespace

dvec3 canopyGlassPoint(const ShipMeasures& m, double z, double u) {
    // The sections either side of z; the hull's mesh joins their outlines point to point.
    int k = 0;
    while (k + 2 < m.bubbleCount && z > m.bubble[k + 1].z) ++k;
    const double t = std::clamp((z - m.bubble[k].z) / (m.bubble[k + 1].z - m.bubble[k].z), 0.0, 1.0);
    const std::vector<Point> a = sectionOutline(m.bubble[k]), b = sectionOutline(m.bubble[k + 1]);
    std::vector<Point> path(a.size());
    for (size_t i = 0; i < a.size(); ++i) path[i] = {a[i][0] + (b[i][0] - a[i][0]) * t, a[i][1] + (b[i][1] - a[i][1]) * t};
    // Cut where the glass rises out of the hull, at the sill, on either side.
    const double sill = canopy::sillAt(z);
    std::vector<Point> cut;
    for (size_t i = 0; i + 1 < path.size(); ++i) {
        const Point &p = path[i], &q = path[i + 1];
        if (p[1] >= sill) cut.push_back(p);
        if ((p[1] >= sill) != (q[1] >= sill)) {
            const double f = (sill - p[1]) / (q[1] - p[1]);
            cut.push_back({p[0] + (q[0] - p[0]) * f, sill});
        }
    }
    if (path.back()[1] >= sill) cut.push_back(path.back());
    // The point at that share of its length.
    std::vector<double> along{0.0};
    for (size_t i = 0; i + 1 < cut.size(); ++i) along.push_back(along.back() + std::hypot(cut[i + 1][0] - cut[i][0], cut[i + 1][1] - cut[i][1]));
    const double s = (std::clamp(u, -1.0, 1.0) + 1.0) * 0.5 * along.back();
    size_t i = 0;
    while (i + 2 < along.size() && s > along[i + 1]) ++i;
    const double f = along[i + 1] > along[i] ? (s - along[i]) / (along[i + 1] - along[i]) : 0.0;
    return {cut[i][0] + (cut[i + 1][0] - cut[i][0]) * f, cut[i][1] + (cut[i + 1][1] - cut[i][1]) * f, z};
}

std::vector<CanopyMember> canopyMembers(const ShipMeasures& m) {
    std::vector<CanopyMember> out;
    if (!m.bubble) return out;
    const double front = m.bubble[0].z + 0.10, back = m.bubble[m.bubbleCount - 1].z - 0.04;
    if (m.bubble == kRunicCanopy) {
        // The runic design's: two slender ribs that spring from one foot on either sill and part as they
        // climb, the outer one far back; the hoop where the glass ends, and the sills.
        constexpr int n = 24;
        for (const auto& [top, foot, width] : {std::array<double, 3>{-0.98, -2.42, 0.034}, std::array<double, 3>{-0.46, -2.30, 0.044}}) {
            CanopyMember rib{{}, width, 1.3 * width, true};
            for (int i = 0; i <= n; ++i) {
                const double u = -1.0 + 2.0 * i / n;
                rib.points.push_back(canopyGlassPoint(m, lerp(top, foot, std::pow(std::fabs(u), 3.5)), u));
            }
            out.push_back(rib);
        }
        CanopyMember hoop{{}, 0.085, 0.095, true};
        for (int i = 0; i <= n; ++i) hoop.points.push_back(canopyGlassPoint(m, back, -1.0 + 2.0 * i / n));
        out.push_back(hoop);
        for (double side : {-1.0, 1.0}) {
            CanopyMember sill{{}, 0.050, 0.050, false};
            for (int i = 0; i <= 14; ++i) sill.points.push_back(canopyGlassPoint(m, lerp(front, back, i / 14.0), side));
            out.push_back(sill);
        }
        return out;
    }
    // The bow round the windscreen: its feet far forward on the sills, sweeping up and back to the
    // crown, so that it frames the view instead of crossing it.
    {
        CanopyMember bow{{}, 0.044, 0.056, true};
        constexpr int n = 32;
        for (int i = 0; i <= n; ++i) {
            // Low at the sides it is far forward; it sweeps back as it climbs, most where the glass
            // turns over towards the crown.
            const double u = -1.0 + 2.0 * i / n, z = -0.86 + (-2.40 + 0.86) * std::pow(std::fabs(u), 3.5);
            bow.points.push_back(canopyGlassPoint(m, z, u));
        }
        out.push_back(bow);
    }
    // The hoop over the shoulders and the one where the glass ends.
    for (const auto& [z, width, depth] : {std::array<double, 3>{-0.30, 0.066, 0.075}, std::array<double, 3>{back, 0.080, 0.090}}) {
        CanopyMember hoop{{}, width, depth, false};
        constexpr int n = 24;
        for (int i = 0; i <= n; ++i) hoop.points.push_back(canopyGlassPoint(m, z, -1.0 + 2.0 * i / n));
        out.push_back(hoop);
    }
    // A spine along the crown from the bow to the last hoop, and the sills along the foot of the glass.
    {
        CanopyMember spine{{}, 0.040, 0.048, false};
        for (int i = 0; i <= 8; ++i) spine.points.push_back(canopyGlassPoint(m, lerp(-0.86, back, i / 8.0), 0.0));
        out.push_back(spine);
    }
    for (double side : {-1.0, 1.0}) {
        CanopyMember sill{{}, 0.060, 0.060, false};
        for (int i = 0; i <= 14; ++i) sill.points.push_back(canopyGlassPoint(m, lerp(front, back, i / 14.0), side));
        out.push_back(sill);
    }
    return out;
}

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
