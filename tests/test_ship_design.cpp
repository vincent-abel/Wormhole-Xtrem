// Every design of the player's ship must agree with the measures the rest of the game uses: the
// mesh within the half width and the half length, the engines at its stern, the door on the right
// flank, and the names read back as written.
#include <array>
#include <cmath>
#include <cstdio>
#include <string>
#include <unordered_map>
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

        // The feet the ship stands on (game/ship_rest.h) are those of its mesh: a sole on the ground
        // under each of them.
        const ShipFeet feet = shipFeet(design);
        CHECK(feet.count >= 3);
        for (int i = 0; i < feet.count; ++i) {
            double x = 0, z = 0, n = 0;
            for (const shipmesh::ShipVertex& v : model.fine)
                if (v.part == shipmesh::kGearPart && std::fabs(v.py - shipmesh::kGroundY) < 0.05 && std::hypot(v.px - feet.foot[i].x, v.pz - feet.foot[i].z) < 1.5) x += v.px, z += v.pz, n += 1;
            CHECK(n > 0 && std::hypot(x / std::max(n, 1.0) - feet.foot[i].x, z / std::max(n, 1.0) - feet.foot[i].z) < 0.1);
        }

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

    // The balls the runic ship meets buildings with: none below its feet and some down to them,
    // within its measures, and alike on either side.
    double across = 0, lowest = 1e9;
    for (const auto& ball : kRunicHullBalls) {
        CHECK(ball[1] - ball[3] >= -1.75 - 1e-9 && std::fabs(ball[0]) + ball[3] < shipMeasures(ShipDesign::Runic).halfWidth + 0.1);
        CHECK(std::fabs(ball[2]) + ball[3] < kShipHalfLength + 0.1);
        lowest = std::min(lowest, ball[1] - ball[3]);
        across += ball[0];
    }
    CHECK(std::fabs(lowest + 1.75) < 1e-9);
    CHECK(std::fabs(across) < 1e-9);
    // Its skin is closed and even: finely cut, the normals of unit length, no face without an extent.
    {
        const shipmesh::ShipModel model = shipmesh::buildShipModel(ShipDesign::Runic);
        std::printf("runic: %zu triangles, %zu seen from far\n", model.fine.size() / 3, model.light.size() / 3);
        CHECK(model.fine.size() / 3 > 140000 && model.light.size() / 3 < 40000);
        bool even = true;
        for (const shipmesh::ShipVertex& v : model.fine) even = even && std::isfinite(v.px + v.py + v.pz) && std::fabs(std::hypot(v.nx, v.ny, v.nz) - 1.0f) < 0.01f;
        CHECK(even);

        // Seen from far it is drawn with the light mesh: its skin must be where the full one's is,
        // galleries and drives' openings too, or the hull would jump as the camera passes from one to
        // the other. Each way, the nearest point of the other mesh's skin.
        auto hullPoints = [](const std::vector<shipmesh::ShipVertex>& verts) {
            std::vector<dvec3> out;
            for (const shipmesh::ShipVertex& v : verts)
                if (v.part == shipmesh::kHullPart) out.push_back({v.px, v.py, v.pz});
            return out;
        };
        const std::vector<dvec3> fine = hullPoints(model.fine), light = hullPoints(model.light);
        // The light mesh's faces of the skin, to measure the full one against them rather than against
        // its corners, which stand 0.4 m apart.
        std::vector<std::array<dvec3, 3>> lightFaces;
        for (size_t i = 0; i + 2 < model.light.size(); i += 3)
            if (model.light[i].part == shipmesh::kHullPart)
                lightFaces.push_back({dvec3(model.light[i].px, model.light[i].py, model.light[i].pz), dvec3(model.light[i + 1].px, model.light[i + 1].py, model.light[i + 1].pz),
                                      dvec3(model.light[i + 2].px, model.light[i + 2].py, model.light[i + 2].pz)});
        auto farthest = [](const std::vector<dvec3>& from, const std::vector<dvec3>& to, size_t every, double& mean) {
            // A grid of 0.5 m cells over `to`, looked up in the cells round each point of `from`.
            std::unordered_map<int64_t, std::vector<dvec3>> grid;
            auto key = [](int x, int y, int z) { return (int64_t(x + 1000) << 40) | (int64_t(y + 1000) << 20) | int64_t(z + 1000); };
            for (const dvec3& p : to) grid[key(int(std::floor(p.x / 0.5)), int(std::floor(p.y / 0.5)), int(std::floor(p.z / 0.5)))].push_back(p);
            double most = 0, sum = 0;
            size_t count = 0;
            for (size_t i = 0; i < from.size(); i += every) {
                const dvec3& p = from[i];
                double best = 1e9;
                const int cx = int(std::floor(p.x / 0.5)), cy = int(std::floor(p.y / 0.5)), cz = int(std::floor(p.z / 0.5));
                for (int dx = -2; dx <= 2; ++dx)
                    for (int dy = -2; dy <= 2; ++dy)
                        for (int dz = -2; dz <= 2; ++dz)
                            if (auto f = grid.find(key(cx + dx, cy + dy, cz + dz)); f != grid.end())
                                for (const dvec3& q : f->second) best = std::min(best, length(q - p));
                most = std::max(most, best);
                sum += std::min(best, 1.0);
                ++count;
            }
            mean = sum / double(std::max<size_t>(count, 1));
            return most;
        };
        // From a point to a face (Ericson, Real-Time Collision Detection, 5.1.5).
        auto toFace = [](const dvec3& p, const std::array<dvec3, 3>& t) {
            const dvec3 &a = t[0], &b = t[1], &c = t[2], ab = b - a, ac = c - a, ap = p - a;
            const double d1 = dot(ab, ap), d2 = dot(ac, ap);
            if (d1 <= 0 && d2 <= 0) return length(p - a);
            const dvec3 bp = p - b;
            const double d3 = dot(ab, bp), d4 = dot(ac, bp);
            if (d3 >= 0 && d4 <= d3) return length(p - b);
            const double vc = d1 * d4 - d3 * d2;
            if (vc <= 0 && d1 >= 0 && d3 <= 0) return length(p - (a + ab * (d1 / (d1 - d3))));
            const dvec3 cp = p - c;
            const double d5 = dot(ab, cp), d6 = dot(ac, cp);
            if (d6 >= 0 && d5 <= d6) return length(p - c);
            const double vb = d5 * d2 - d1 * d6;
            if (vb <= 0 && d2 >= 0 && d6 <= 0) return length(p - (a + ac * (d2 / (d2 - d6))));
            const double va = d3 * d6 - d5 * d4;
            if (va <= 0 && d4 - d3 >= 0 && d5 - d6 >= 0) return length(p - (b + (c - b) * ((d4 - d3) / ((d4 - d3) + (d5 - d6)))));
            const double denom = 1.0 / (va + vb + vc);
            return length(p - (a + ab * (vb * denom) + ac * (vc * denom)));
        };
        double fineOff = 0, meanFine = 0;
        {
            std::unordered_map<int64_t, std::vector<size_t>> grid;
            auto key = [](int x, int y, int z) { return (int64_t(x + 1000) << 40) | (int64_t(y + 1000) << 20) | int64_t(z + 1000); };
            for (size_t i = 0; i < lightFaces.size(); ++i) {
                const dvec3 m = (lightFaces[i][0] + lightFaces[i][1] + lightFaces[i][2]) / 3.0;
                grid[key(int(std::floor(m.x)), int(std::floor(m.y)), int(std::floor(m.z)))].push_back(i);
            }
            size_t count = 0;
            for (size_t i = 0; i < fine.size(); i += 5) {
                const dvec3& p = fine[i];
                // The blades in the galleries of the neck are too fine to be seen from far.
                if (std::fabs(p.z + 7.1) < 3.1 && std::fabs(p.y - 1.36) < 0.75 && std::fabs(p.x) < 1.6) continue;
                double best = 1e9;
                const int cx = int(std::floor(p.x)), cy = int(std::floor(p.y)), cz = int(std::floor(p.z));
                for (int dx = -1; dx <= 1; ++dx)
                    for (int dy = -1; dy <= 1; ++dy)
                        for (int dz = -1; dz <= 1; ++dz)
                            if (auto f = grid.find(key(cx + dx, cy + dy, cz + dz)); f != grid.end())
                                for (size_t t : f->second) best = std::min(best, toFace(p, lightFaces[t]));
                fineOff = std::max(fineOff, best);
                meanFine += std::min(best, 1.0);
                ++count;
            }
            meanFine /= double(std::max<size_t>(count, 1));
        }
        double meanLight = 0;
        const double lightOff = farthest(light, fine, 1, meanLight);
        std::printf("runic: light mesh %.3f m off the full one at most (%.3f m on average), full %.3f m off the light (%.3f)\n", lightOff, meanLight, fineOff, meanFine);
        CHECK(lightOff < 0.25 && fineOff < 0.35 && meanLight < 0.08 && meanFine < 0.06);

        // The balls it meets buildings with wrap its hull: hardly a point of the skin outside them,
        // and none far outside.
        double outside = 0;
        size_t out = 0;
        for (const dvec3& p : fine) {
            double nearest = 1e9;
            for (const auto& ball : kRunicHullBalls) nearest = std::min(nearest, length(p - dvec3(ball[0], ball[1], ball[2])) - ball[3]);
            outside = std::max(outside, nearest);
            out += nearest > 0.3;
        }
        std::printf("runic: %.2f %% of the skin more than 0.3 m outside its balls, %.2f m at most\n", 100.0 * double(out) / double(fine.size()), outside);
        CHECK(double(out) < 0.005 * double(fine.size()) && outside < 0.7);
    }

    if (failures) std::printf("%d failure(s)\n", failures);
    else std::printf("ship design: all passed\n");
    return failures ? 1 : 0;
}
