// Checks of the crowd's figures that need no window: the meshes are sound, and a walking figure keeps
// the foot that is on the ground where it was put down.
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "core/paths.h"
#include "render/figure_assets.h"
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

    // Swimming: the limbs hold together, the head is at the surface, and who swims the crawl lies on it.
    for (double crawl : {0.0, 1.0})
        for (double stroke = 0; stroke < 6.28; stroke += 0.21) {
            FigureMotion m;
            m.act = FigureAct::Walks;
            m.time = stroke * 1.7;
            m.swimming = 1;
            m.waterM = 1.3;
            m.stroke = stroke;
            m.stroking = crawl;
            const FigurePose pose = figurePose(m);
            for (const BoneTransform& b : pose.bones)
                CHECK(std::fabs(length(b.x) - 1) < 1e-6 && std::fabs(dot(b.x, b.y)) < 1e-6 && std::isfinite(b.t.x + b.t.y + b.t.z));
            for (int side = 0; side < 2; ++side) {
                const dvec3 ankle = kFigureJoints[kFootL + side], knee = kFigureJoints[kShinL + side];
                CHECK(length(pose.bones[kShinL + side].apply(ankle) - pose.bones[kFootL + side].apply(ankle)) < 2e-3);
                CHECK(length(pose.bones[kThighL + side].apply(knee) - pose.bones[kShinL + side].apply(knee)) < 2e-3);
            }
            const dvec3 head = pose.bones[kHead].apply(kFigureHeadCentre), foot = pose.bones[kFootL].apply(kFigureJoints[kFootL]);
            CHECK(head.y > 1.25 && head.y < 1.75);
            if (crawl > 0.5) CHECK(head.z - foot.z > 1.0 && foot.y > 0.8);
            else CHECK(foot.y < 0.8);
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

    // Pictures: a QOI stream that uses every kind of chunk comes out as the pixels it stands for.
    {
        std::vector<uint8_t> qoi = {'q', 'o', 'i', 'f', 0, 0, 0, 4, 0, 0, 0, 2, 4, 0};
        const uint8_t chunks[] = {0xFE, 10, 20, 30,                  // a colour in full
                                  0xC1,                              // twice more
                                  0x40 | 3 << 4 | 2 << 2 | 0,        // a small step: +1, 0, -2
                                  0x80 | 40, 5 << 4 | 12,            // a wider step: green +8, red +5, blue +12
                                  0xFF, 1, 2, 3, 4,                  // a colour with its alpha
                                  uint8_t((11 * 3 + 20 * 5 + 28 * 7 + 255 * 11) & 63),   // one seen before
                                  0xC0};                             // once more
        qoi.insert(qoi.end(), chunks, chunks + sizeof chunks);
        const uint8_t tail[] = {0, 0, 0, 0, 0, 0, 0, 1};
        qoi.insert(qoi.end(), tail, tail + 8);
        FigureImage image;
        CHECK(decodeQoi(qoi, image) && image.width == 4 && image.height == 2);
        const uint8_t expected[8][4] = {{10, 20, 30, 255}, {10, 20, 30, 255}, {10, 20, 30, 255}, {11, 20, 28, 255},
                                        {16, 28, 40, 255}, {1, 2, 3, 4}, {11, 20, 28, 255}, {11, 20, 28, 255}};
        CHECK(image.rgba.size() == 32 && std::memcmp(image.rgba.data(), expected, 32) == 0);
        qoi.resize(qoi.size() - 12);                                 // cut short: refused
        CHECK(!decodeQoi(qoi, image));
        CHECK(!decodeQoi({'n', 'o', 'p', 'e'}, image));
    }

    // A cast written by hand reads back; a level that repeats the one before is a copy of it; a file cut
    // short is refused.
    {
        const std::filesystem::path dir = std::filesystem::temp_directory_path() / fsPath("wx_test_figures-José-ж");
        std::filesystem::create_directories(dir);
        std::vector<uint8_t> file = {'W', 'X', 'F', 'G', 1, 0, 0, 0, 1, 0, 0, 0,          // one picture
                                     0, 2, 51, 102, 255, 5, 0, 'a', '.', 'q', 'o', 'i',  // small, hair, its colour, its name
                                     1, 0, 0, 0,                                          // one figure
                                     1, 255, 1};                                          // a woman, old, dark hair
        auto put = [&](uint32_t v) { for (int i = 0; i < 4; ++i) file.push_back(uint8_t(v >> (8 * i))); };
        auto mesh = [&] {
            put(3); put(3);
            for (int i = 0; i < 3; ++i) {
                const int16_t p[3] = {int16_t(i * 1638), 16384, 0};
                const uint8_t rest[12] = {0, 127, 0, 16, 2, 1, 128, 255, 0, 0, 255, 255};
                file.insert(file.end(), reinterpret_cast<const uint8_t*>(p), reinterpret_cast<const uint8_t*>(p) + 6);
                file.insert(file.end(), rest, rest + 12);
            }
            for (uint16_t index : {0, 1, 2}) { file.push_back(uint8_t(index)); file.push_back(0); }
        };
        mesh();
        put(0xFFFFFFFFu);
        mesh();
        mesh();
        const std::string path = utf8Path(dir / "figures.wxf");
        std::ofstream(fsPath(path), std::ios::binary).write(reinterpret_cast<const char*>(file.data()), std::streamsize(file.size()));
        FigureCast cast;
        std::string error;
        CHECK(loadFigureCast(utf8Path(dir), cast, error));
        CHECK(cast.textures.size() == 1 && cast.textures[0].file == "a.qoi" && !cast.textures[0].large && cast.textures[0].dye == FigureDye::Hair);
        CHECK(cast.models.size() == 1 && cast.models[0].woman && cast.models[0].darkHair && cast.models[0].age > 0.99);
        if (cast.models.size() == 1) {
            const FigureMesh& first = cast.models[0].lods[0];
            CHECK(first.vertices.size() == 3 && first.indices.size() == 3 && cast.models[0].lods[1].vertices.size() == 3);
            if (first.vertices.size() == 3) {
                const FigureVertex& v = first.vertices[1];
                CHECK(std::fabs(v.px - 0.1f) < 1e-3f && std::fabs(v.py - 1.0f) < 1e-6f && v.ny > 0.99f && v.boneA == 2 && v.boneB == 1);
                CHECK(std::fabs(v.weight - 0.5f) < 0.01f && int(v.material) == kFigureTextured && v.u == 0.0f && v.v == 1.0f);
            }
        }
        std::ofstream(fsPath(path), std::ios::binary).write(reinterpret_cast<const char*>(file.data()), std::streamsize(file.size() - 7));
        CHECK(!loadFigureCast(utf8Path(dir), cast, error) && !error.empty());
        std::filesystem::remove_all(dir);
        CHECK(!loadFigureCast(utf8Path(dir), cast, error));
    }

    // The cast that comes with the game: every figure is sound at every level, stands on the ground in
    // the game's own proportions, and its pictures are there at the size of their array.
    {
        const std::string dir = std::string(WX_ASSETS_DIR) + "/figures";
        FigureCast cast;
        std::string error;
        CHECK(loadFigureCast(dir, cast, error));
        CHECK(cast.models.size() >= 8);
        int women = 0, small = 0;
        for (const FigureModel& model : cast.models) {
            women += model.woman ? 1 : 0;
            for (int lod = 0; lod < kFigureLods; ++lod) {
                const FigureMesh& mesh = model.lods[lod];
                bool sound = !mesh.vertices.empty() && mesh.indices.size() % 3 == 0;
                float lowest = 1e9f, highest = -1e9f;
                for (const FigureVertex& v : mesh.vertices) {
                    const double n = std::sqrt(double(v.nx) * v.nx + double(v.ny) * v.ny + double(v.nz) * v.nz);
                    sound = sound && std::fabs(n - 1.0) < 0.02 && v.boneA < float(int(kFigureBones)) && v.boneB < float(int(kFigureBones)) && v.weight >= 0 && v.weight <= 0.51f &&
                            std::fabs(v.px) < 0.50 && std::fabs(v.pz) < 0.40 && int(v.material) >= kFigureTextured && v.u >= 0 && v.u <= 1 && v.v >= 0 && v.v <= 1;
                    lowest = std::min(lowest, v.py);
                    highest = std::max(highest, v.py);
                }
                CHECK(sound);
                CHECK(lowest > -0.005f && lowest < 0.02f && highest > 1.66f && highest < 1.92f);
                if (lod > 0) CHECK(mesh.vertices.size() <= model.lods[lod - 1].vertices.size());
                if (lod == 0) CHECK(mesh.vertices.size() > 10000);
                if (lod == kFigureLods - 1) CHECK(mesh.vertices.size() < 1500);
            }
        }
        CHECK(women >= 3 && women <= int(cast.models.size()) - 3);
        for (const FigureTexture& t : cast.textures) {
            small += t.large ? 0 : 1;
            FigureImage image;
            const int side = t.large ? 2048 : 1024;
            CHECK(loadFigurePicture(dir + "/" + t.file, image) && image.width == side && image.height == side);
        }
        CHECK(small <= 48);                                          // the shader's table of dyes holds no more
        std::printf("cast: %zu figures (%d women), %zu pictures\n", cast.models.size(), women, cast.textures.size());
    }

    if (failures) std::printf("%d check(s) failed\n", failures);
    else std::printf("figure checks passed\n");
    return failures ? 1 : 0;
}
