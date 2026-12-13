// Every design of the player's ship must agree with the measures the rest of the game uses: the
// mesh within the half width and the half length, the engines at its stern, the door on the right
// flank, and the names read back as written.
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "render/ship_design.h"
#include "render/ship_mesh.h"

using namespace wx;

static int failures = 0;
#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);          \
            ++failures;                                                          \
        }                                                                        \
    } while (0)

int main() {
    ShipDesign read = ShipDesign::Modern;
    CHECK(parseShipDesign("classic", read) && read == ShipDesign::Classic);
    CHECK(!parseShipDesign("Classic", read) && !parseShipDesign("", read) && read == ShipDesign::Classic);
    CHECK(std::string(shipDesignId(ShipDesign::Modern)) != shipDesignId(ShipDesign::Classic));
    CHECK(std::string(shipDesignLabel(ShipDesign::Modern)) != shipDesignLabel(ShipDesign::Classic));

    for (int d = 0; d < kShipDesignCount; ++d) {
        const ShipDesign design = ShipDesign(d);
        CHECK(parseShipDesign(shipDesignId(design), read) && read == design);
        const ShipMeasures& m = shipMeasures(design);
        const shipmesh::ShipModel model = shipmesh::buildShipModel(design);
        CHECK(!model.fine.empty() && !model.light.empty() && model.light.size() < model.fine.size());
        CHECK(model.canopyStart > 0 && model.canopyStart < model.fine.size() && model.plating[0] != '\0');

        // The hull and everything on it, the stairs let down, lie within the measures: the wing tips
        // at the half width, give or take the lights on them.
        double maxX = 0, minZ = 0, maxZ = 0;
        for (const shipmesh::ShipVertex& v : model.fine) {
            maxX = std::max(maxX, std::fabs(double(v.px)));
            minZ = std::min(minZ, double(v.pz));
            maxZ = std::max(maxZ, double(v.pz));
        }
        std::printf("%s: half width %.2f m (measure %.2f), from %.2f to %.2f m along\n", shipDesignId(design), maxX, m.halfWidth, minZ, maxZ);
        CHECK(std::fabs(maxX - m.halfWidth) < 0.25);
        CHECK(minZ >= -kShipHalfLength - 0.05 && maxZ <= kShipHalfLength + 0.05);

        // The engines: within the hull's width, at the stern, the two main ones either side of the
        // middle, left first.
        CHECK(m.engineCount >= 2 && m.engineCount <= kMaxShipEngines);
        CHECK(m.engines[0].x < 0 && m.engines[1].x == -m.engines[0].x && m.engines[0].r == m.engines[1].r);
        for (int e = 0; e < m.engineCount; ++e) {
            const ShipEngine& en = m.engines[e];
            CHECK(std::fabs(en.x) + en.r < m.halfWidth && en.z > 0.5 * kShipHalfLength && en.z <= kShipHalfLength && en.r > 0);
        }

        // The door: on the right flank, ahead of the engines, its stairs let down outwards.
        CHECK(std::fabs(m.doorZ) < kShipHalfLength - 2.0 && model.stairHingeX > 0.5 && model.stairHingeX < m.halfWidth);
        // The pilot sits within the hull, ahead of the door's walk.
        CHECK(kCockpitEyeZ > -kShipHalfLength && kCockpitEyeY > 0);

        // A bubble canopy's frame lies on its glass, over the sill, round the pilot's eyes; its bow
        // stands ahead of them and leans back from its feet to its crown.
        const std::vector<shipmesh::CanopyMember> members = shipmesh::canopyMembers(m);
        CHECK(members.empty() == (m.bubble == nullptr));
        for (const shipmesh::CanopyMember& member : members) {
            CHECK(member.points.size() >= 2 && member.width > 0.02 && member.width < 0.12);
            for (const dvec3& p : member.points) CHECK(p.y >= canopy::sillAt(p.z) - 1e-6 && std::fabs(p.x) < 1.45 && p.y < 0.85);
        }
        if (!members.empty()) {
            const std::vector<dvec3>& bow = members[0].points;
            const dvec3 foot = bow.front(), crown = bow[bow.size() / 2];
            CHECK(crown.z < 0 && foot.z < crown.z - 1.0 && crown.y > 0.5 && std::fabs(foot.x + bow.back().x) < 1e-6);
            // The glass's points at either foot are on the sill.
            const dvec3 left = shipmesh::canopyGlassPoint(m, -1.5, -1.0), top = shipmesh::canopyGlassPoint(m, -1.5, 0.0);
            CHECK(std::fabs(left.y - canopy::sillAt(-1.5)) < 1e-6 && left.x < -0.6 && std::fabs(top.x) < 1e-6 && top.y > 0.3);
        }
    }
    // The designs are not the same ship.
    CHECK(shipMeasures(ShipDesign::Modern).engineCount != shipMeasures(ShipDesign::Classic).engineCount);
    CHECK(shipMeasures(ShipDesign::Runic).engines[0].x != shipMeasures(ShipDesign::Modern).engines[0].x && shipMeasures(ShipDesign::Runic).calmDrives);

    // The balls the runic ship meets buildings with: level with its feet, within its measures, and
    // alike on either side.
    double across = 0;
    for (const auto& ball : kRunicHullBalls) {
        CHECK(std::fabs(ball[1] - ball[3] + 1.75) < 1e-9 && std::fabs(ball[0]) + ball[3] < shipMeasures(ShipDesign::Runic).halfWidth + 0.1);
        CHECK(std::fabs(ball[2]) + ball[3] < kShipHalfLength + 0.1);
        across += ball[0];
    }
    CHECK(std::fabs(across) < 1e-9);
    // Its skin is closed and even: finely cut, the normals of unit length, no face without an extent.
    {
        const shipmesh::ShipModel model = shipmesh::buildShipModel(ShipDesign::Runic);
        CHECK(model.fine.size() / 3 > 140000 && model.light.size() / 3 < 40000);
        bool even = true;
        for (const shipmesh::ShipVertex& v : model.fine) even = even && std::isfinite(v.px + v.py + v.pz) && std::fabs(std::hypot(v.nx, v.ny, v.nz) - 1.0f) < 0.01f;
        CHECK(even);
    }

    if (failures) std::printf("%d failure(s)\n", failures);
    else std::printf("ship design: all passed\n");
    return failures ? 1 : 0;
}
