// Checks of the crowd's figures that need no window: the meshes are sound, and a walking figure keeps
// the foot that is on the ground where it was put down.
#include <cmath>
#include <cstdio>

#include "render/figure_mesh.h"
#include "render/figure_pose.h"

using namespace wx;

static int failures = 0;
#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #cond);        \
            ++failures;                                                          \
        }                                                                        \
    } while (0)

int main() {
    // Meshes: every variant at every level of detail.
    for (int variant = 0; variant < kFigureVariants; ++variant) {
        size_t previous = 0;
        for (int lod = kFigureLods - 1; lod >= 0; --lod) {
            const FigureMesh mesh = buildFigure(variant, lod);
            CHECK(!mesh.vertices.empty() && mesh.indices.size() % 3 == 0);
            CHECK(mesh.vertices.size() > previous);            // finer levels have more points
            previous = mesh.vertices.size();
            bool sound = true;
            for (const FigureVertex& v : mesh.vertices) {
                const double n = std::sqrt(double(v.nx) * v.nx + double(v.ny) * v.ny + double(v.nz) * v.nz);
                sound = sound && std::fabs(n - 1.0) < 1e-3 && v.boneA >= 0 && v.boneA < float(int(kFigureBones)) && v.boneB >= 0 && v.boneB < float(int(kFigureBones)) &&
                        v.weight >= 0 && v.weight <= 1 && v.py > -0.01 && v.py < 1.85 && std::fabs(v.px) < 0.45 && std::fabs(v.pz) < 0.35;
            }
            CHECK(sound);
            for (uint32_t i : mesh.indices) sound = sound && i < mesh.vertices.size();
            CHECK(sound);
            if (lod == 0) CHECK(mesh.vertices.size() > 6000);  // dense enough to show no facet from near
            if (lod == kFigureLods - 1) CHECK(mesh.vertices.size() < 900);
            if (lod == 0) std::printf("figure %d: %zu points, %zu triangles at the finest level\n", variant, mesh.vertices.size(), mesh.indices.size() / 3);
        }
    }

    // Poses: bones stay rigid, and whatever the person does the feet are on the ground.
    for (FigureAct act : {FigureAct::Walks, FigureAct::Talks, FigureAct::Watches})
        for (uint32_t seed : {1u, 77u, 4242u})
            for (double at = 0; at < 6.0; at += 0.37) {
                FigureMotion m;
                m.act = act;
                m.seed = seed;
                m.time = at * 3.0;
                m.walked = at;
                m.moving = act == FigureAct::Walks ? 1.0 : 0.0;
                m.lookYaw = 0.8;
                m.lookPitch = 0.3;
                m.looking = act == FigureAct::Watches ? 1.0 : 0.0;
                const FigurePose pose = figurePose(m);
                for (const BoneTransform& b : pose.bones) {
                    CHECK(std::fabs(length(b.x) - 1) < 1e-9 && std::fabs(length(b.y) - 1) < 1e-9 && std::fabs(length(b.z) - 1) < 1e-9);
                    CHECK(std::fabs(dot(b.x, b.y)) < 1e-9 && std::fabs(dot(b.y, b.z)) < 1e-9 && std::fabs(dot(b.x, b.z)) < 1e-9);
                    CHECK(std::isfinite(b.t.x) && std::isfinite(b.t.y) && std::isfinite(b.t.z));
                }
                for (int side = 0; side < 2; ++side) {
                    // The ankle is where the shin ends and where the foot begins.
                    const dvec3 ankle = kFigureJoints[kFootL + side];
                    CHECK(length(pose.bones[kShinL + side].apply(ankle) - pose.bones[kFootL + side].apply(ankle)) < 2e-3);
                    const dvec3 knee = kFigureJoints[kShinL + side];
                    CHECK(length(pose.bones[kThighL + side].apply(knee) - pose.bones[kShinL + side].apply(knee)) < 1e-6);
                    // No part of the sole is under the ground by more than a few millimetres.
                    for (double z : {-0.06, 0.0, 0.12, 0.18}) CHECK(pose.bones[kFootL + side].apply({ankle.x, 0.0, z}).y > -0.015);
                }
                // The head stays over the body.
                const dvec3 head = pose.bones[kHead].apply(kFigureHeadCentre);
                CHECK(head.y > 1.45 && head.y < 1.72 && std::fabs(head.x) < 0.12);
            }

    // Walking: while a foot is flat on the ground it does not slide. The figure moves forward by the
    // distance walked, so the foot's place in the world is that distance plus its place under the body.
    for (double pace : {0.95, 1.2, 1.45}) {
        const double step = figureStepLength(pace);
        double worst = 0;
        for (double phase = 0.10; phase < 0.38; phase += 0.01) {
            FigureMotion a, b;
            a.pace = b.pace = pace;
            a.walked = phase * 2 * step;
            b.walked = a.walked + 0.004;
            const dvec3 under(kFigureJoints[kFootL].x, 0.0, 0.03);
            const dvec3 pa = figurePose(a).bones[kFootL].apply(under), pb = figurePose(b).bones[kFootL].apply(under);
            worst = std::max(worst, std::fabs((pb.z + b.walked) - (pa.z + a.walked)));
            CHECK(std::fabs(pa.y) < 0.004);
        }
        std::printf("pace %.2f m/s: step %.2f m, a planted foot slides at most %.2f mm per 4 mm walked\n", pace, step, worst * 1000);
        CHECK(worst < 0.0012);
    }

    if (failures) std::printf("%d check(s) failed\n", failures);
    else std::printf("figure checks passed\n");
    return failures ? 1 : 0;
}
