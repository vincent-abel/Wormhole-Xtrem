// Checks of the model library: the names' grammar, models and prefabs read from files (handedness,
// parts, colliders, sockets, levels of detail, Blender prefabs), the folder scan, the .wxprefab
// format and its errors, the automatic colliders, the samples when they are there.
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "core/paths.h"
#include "image/image_decode.h"
#include "model/build_catalog.h"
#include "model/compose.h"
#include "model/draw_list.h"
#include "model/model_catalog.h"
#include "model_fakes.h"
#include "test_dirs.h"

using namespace wx;
using namespace wx::model;

static int failures = 0;
#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #cond);        \
            ++failures;                                                          \
        }                                                                        \
    } while (0)

namespace {

bool near(float a, float b) { return std::fabs(a - b) < 1e-4f; }
bool anyWarning(const std::vector<std::string>& w, const std::string& part) {
    for (const std::string& s : w)
        if (s.find(part) != std::string::npos) return true;
    return false;
}

void testNames() {
    CHECK(normName("SciFi_Tower_HD") == "scifi_tower_hd");
    CHECK(normName("My Tower.001") == "my_tower");
    CHECK(normName("Caf\xC3\xA9 #1") == "caf_1");
    CHECK(nameHash("SciFi Tower.002") == nameHash("scifi_tower"));
    CHECK(losesCharacters("Caf\xC3\xA9") && losesCharacters("a.b") && !losesCharacters("My Tower.001") && !losesCharacters("house-a_2"));
    CHECK(prefabName("MyBlock") == "myblock" && prefabName("pf_Yard") == "yard" && prefabName("City:SciFi_Tower") == "city:scifi_tower" && prefabName("\xC3\xA9").empty());
    CHECK(nameHash("") == 0xcbf29ce484222325ull);
    std::string family, variant;
    splitVariant("house-a", family, variant);
    CHECK(family == "house" && variant == "a");
    splitVariant("house-02", family, variant);
    CHECK(family == "house" && variant == "02");
    splitVariant("scifi_tower_hd", family, variant);
    CHECK(family == "scifi_tower_hd" && variant.empty());
    splitVariant("north-west-tower", family, variant);
    CHECK(family == "north-west-tower" && variant.empty());   // "tower" is too long to be a variant
    splitVariant("-a", family, variant);
    CHECK(family == "-a" && variant.empty());

    NameTag t = parseNameTag("opt_x_p30");
    CHECK(t.kind == PartKind::Optional && t.chancePermille == 300 && t.base == "x" && t.role == NameTag::Role::Plain);
    t = parseNameTag("opt_antenna");
    CHECK(t.kind == PartKind::Optional && t.chancePermille == 500 && t.base == "antenna");
    t = parseNameTag("one_roof_a_w3");
    CHECK(t.kind == PartKind::OneOf && t.group == "roof" && t.base == "a" && t.weight == 3);
    t = parseNameTag("one_roof_flat");
    CHECK(t.kind == PartKind::OneOf && t.group == "roof" && t.base == "flat" && t.weight == 1);
    CHECK(parseNameTag("col_body").role == NameTag::Role::Collider && parseNameTag("col_body").base == "body");
    CHECK(parseNameTag("sock_pad").role == NameTag::Role::Socket && parseNameTag("sock_pad").base == "pad");
    t = parseNameTag("scifi_kiosk-a_lod1");
    CHECK(t.lod == 1 && t.base == "scifi_kiosk-a");
    CHECK(parseNameTag("pf_block").role == NameTag::Role::Prefab);
    t = parseNameTag("ref_house-a");
    CHECK(t.role == NameTag::Role::Ref && t.base == "house-a");
    t = parseNameTag("opt_ref_antenna_p30");
    CHECK(t.role == NameTag::Role::Ref && t.kind == PartKind::Optional && t.chancePermille == 300 && t.base == "antenna");
    CHECK(parseNameTag("").role == NameTag::Role::Plain && parseNameTag("").base.empty());
    CHECK(parseNameTag("_helper").role == NameTag::Role::Ignored && parseNameTag("preview_cam").role == NameTag::Role::Ignored);
    CHECK(implicitCityEra("scifi_tower_hd") == 4 && implicitCityEra("medieval-house") == 2 && implicitCityEra("scifi_organic_dome") == 4 && implicitCityEra("old_hut") == 0 && implicitCityEra("scifitower") == 0);
}

void testModelsFromFiles() {
    fake::FileMaker m;
    const int glass = m.material("Glass");
    m.f.materials[size_t(glass)].alpha = AlphaMode::Blend;
    // A model away from the world's origin, its front (glTF +Z) marked by a box in front of it.
    const int root = m.node("Shed_A", -1, 100, 0, 50, m.boxMesh(2, 1.5f, 3, 1.5f));
    m.node("door", root, 1, 0.5f, 3.2f, m.boxMesh(0.5f, 0.5f, 0.2f));   // to the glTF +X side
    m.node("opt_flag_p25", root, 0, 3, 0, m.boxMesh(0.1f, 2, 0.1f, 2, glass));
    const int roof = m.node("one_roof_gable_w3", root, 0, 3, 0, m.boxMesh(2, 0.5f, 3, 0.5f));
    m.node("one_roof_gable_lod1", roof, 0, 0, 0, m.boxMesh(2, 0.4f, 3, 0.4f));
    m.node("one_roof_flat", root, 0, 3, 0, m.boxMesh(2, 0.1f, 3, 0.1f));
    m.node("col_walls", root, 0, 1.5f, 0, m.boxMesh(2, 1.5f, 3));
    const int sock = m.node("sock_door", root, 1, 0, 3.4f);
    m.f.nodes[size_t(sock)].local[0] = 0;   // turned 90 degrees about +Y in glTF
    m.f.nodes[size_t(sock)].local[2] = -1;
    m.f.nodes[size_t(sock)].local[8] = 1;
    m.f.nodes[size_t(sock)].local[10] = 0;
    matMultiply(m.f.nodes[size_t(root)].world, m.f.nodes[size_t(sock)].local, m.f.nodes[size_t(sock)].world);
    m.node("_scratch", root, 0, 0, 0, m.boxMesh(50, 50, 50));
    m.node("Shed_A_lod1", -1, 0, 0, 0, m.boxMesh(2, 1.5f, 3, 1.5f));
    ModelCatalog cat;
    std::vector<std::string> warnings;
    buildModels(m.f, "shed.glb", cat, warnings);
    CHECK(warnings.empty());
    for (const std::string& w : warnings) std::printf("  %s\n", w.c_str());
    CHECK(cat.models.size() == 1);
    if (cat.models.size() != 1) return;
    const Model& s = cat.models[0];
    CHECK(s.name == "shed_a" && s.family == "shed_a" && s.variant.empty() && s.file == "shed.glb");
    CHECK(s.parts.size() == 6);   // body, flag, gable, gable lod1, flat, and the top-level lod1
    CHECK(s.lodCount == 2);
    // x turned over: the door on the glTF +X side is at -x; the front (glTF +Z) stays towards +z.
    CHECK(near(s.lo[0], -2) && near(s.hi[0], 2) && near(s.lo[1], 0) && near(s.hi[1], 7) && near(s.hi[2], 3.4f) && near(s.lo[2], -3));
    bool doorLeft = false;
    for (const ModelPrim& p : s.prims)
        for (size_t i = 0; i < p.pos.size(); i += 3) doorLeft = doorLeft || (near(p.pos[i], -1.5f) && near(p.pos[i + 2], 3.4f));
    CHECK(doorLeft);
    for (const ModelPrim& p : s.prims)
        for (size_t t = 0; t + 2 < p.idx.size(); t += 3) {
            // Every triangle still faces the way its normal says (winding turned over with x).
            const float *a = &p.pos[p.idx[t] * 3], *b = &p.pos[p.idx[t + 1] * 3], *c = &p.pos[p.idx[t + 2] * 3];
            const float e1[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]}, e2[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
            const float nx = e1[1] * e2[2] - e1[2] * e2[1], ny = e1[2] * e2[0] - e1[0] * e2[2], nz = e1[0] * e2[1] - e1[1] * e2[0];
            const float* n = &p.nrm[p.idx[t] * 3];
            CHECK(nx * n[0] + ny * n[1] + nz * n[2] > 0);
        }
    CHECK(s.colliders.size() == 1 && near(s.colliders[0].halfW, 2) && near(s.colliders[0].top, 3) && near(s.colliders[0].halfD, 3));
    CHECK(s.sockets.size() == 1 && s.sockets[0].name == "door" && near(s.sockets[0].x, -1) && near(s.sockets[0].z, 3.4f));
    if (s.sockets.size() == 1) CHECK(near(std::fabs(s.sockets[0].yaw), 1.5707964f));
    // A second file with the same model name: the first stays.
    buildModels(m.f, "shed2.glb", cat, warnings);
    CHECK(cat.models.size() == 1 && anyWarning(warnings, "already comes from shed.glb"));
}

void testAutoColliders() {
    fake::FileMaker m;
    const int glass = m.material("Glass");
    m.f.materials[size_t(glass)].alpha = AlphaMode::Blend;
    const int root = m.node("tower", -1, 0, 0, 0, m.boxMesh(5, 10, 5, 10));      // 10 x 20 x 10 m
    m.node("cap", root, 0, 20, 0, m.boxMesh(2, 5, 2, 5));                        // 4 x 10 x 4 m on top
    m.node("balcony", root, 0, 8, 6, m.boxMesh(3, 0.2f, 1, 0, glass));            // see-through: no collider
    ModelCatalog cat;
    std::vector<std::string> warnings;
    buildModels(m.f, "t.glb", cat, warnings);
    CHECK(cat.models.size() == 1);
    if (cat.models.size() != 1) return;
    const Model& t = cat.models[0];
    const std::vector<Box> boxes = t.autoColliders;
    CHECK(boxes.size() == 8);
    float top = 0;
    for (const Box& b : boxes) {
        top = std::max(top, b.top);
        CHECK(b.bottom == t.lo[1]);                                                // a ledge is not a way through
        if (b.top < 23) CHECK(near(b.halfW, 5) && b.halfD <= 5.06f);              // the balcony does not widen it
        if (b.top > 25) CHECK(near(b.halfW, 2.1f));                                // 0.1 m of slack
    }
    CHECK(near(top, t.hi[1]));
    // Every solid vertex of the model lies in a box.
    for (const ModelPart& part : t.parts)
        for (int pi : part.prims) {
            const ModelPrim& p = t.prims[size_t(pi)];
            if (p.material >= 0 && cat.materials[size_t(p.material)].alpha == AlphaMode::Blend) continue;
            for (size_t i = 0; i < p.pos.size(); i += 3) {
                bool in = false;
                for (const Box& b : boxes)
                    in = in || (std::fabs(p.pos[i] - b.cx) <= b.halfW + 1e-3f && std::fabs(p.pos[i + 2] - b.cz) <= b.halfD + 1e-3f && p.pos[i + 1] >= b.bottom - 1e-3f &&
                                p.pos[i + 1] <= b.top + 1e-3f);
                CHECK(in);
            }
        }
}

// Whether a point is in one of the boxes.
bool solidAt(const std::vector<Box>& boxes, float x, float y, float z) {
    for (const Box& b : boxes)
        if (std::fabs(x - b.cx) < b.halfW && std::fabs(z - b.cz) < b.halfD && y > b.bottom && y < b.top) return true;
    return false;
}

// What is really open below stays open.
void testRaisedColliders() {
    const auto boxesOf = [](fake::FileMaker& m) {
        ModelCatalog cat;
        std::vector<std::string> warnings;
        buildModels(m.f, "t.glb", cat, warnings);
        CHECK(cat.models.size() == 1);
        return cat.models.empty() ? std::vector<Box>{} : cat.models[0].autoColliders;
    };
    {
        // Two towers on a podium, 10 m apart, with a bridge at 30 m.
        fake::FileMaker m;
        const int root = m.node("twins", -1, 0, 0, 0, m.boxMesh(20, 4, 10, 4));
        m.node("west", root, -12, 0, 0, m.boxMesh(7, 30, 8, 30));
        m.node("east", root, 12, 0, 0, m.boxMesh(7, 30, 8, 30));
        m.node("bridge", root, 0, 32, 0, m.boxMesh(6, 2, 2));
        const std::vector<Box> boxes = boxesOf(m);
        CHECK(solidAt(boxes, 0, 4, 0) && solidAt(boxes, -12, 20, 0) && solidAt(boxes, 12, 50, 0));
        CHECK(solidAt(boxes, 0, 31, 0) && solidAt(boxes, 0, 33, 1));
        for (float y = 9; y < 29.5f; y += 1) CHECK(!solidAt(boxes, 0, y, 0) && !solidAt(boxes, 3, y, 7));
        for (float y = 35; y < 60; y += 1) CHECK(!solidAt(boxes, 0, y, 0));
        for (const Box& b : boxes)
            if (b.bottom > 0) CHECK(b.bottom > 29.5f && b.top < 34.5f);
    }
    {
        // A block with a passage 4 m wide and 4 m high through it, with a thin floor all the way.
        fake::FileMaker m;
        const int root = m.node("arch", -1, 0, 0, 0, m.boxMesh(15, 0.1f, 10, 0.1f));
        m.node("left", root, -8.5f, 0, 0, m.boxMesh(6.5f, 8, 10, 8));
        m.node("right", root, 8.5f, 0, 0, m.boxMesh(6.5f, 8, 10, 8));
        m.node("over", root, 0, 10, 0, m.boxMesh(2, 6, 10));
        const std::vector<Box> boxes = boxesOf(m);
        for (float z = -9; z <= 9; z += 1) {
            CHECK(!solidAt(boxes, 0, 1, z) && !solidAt(boxes, 1, 3, z) && solidAt(boxes, 0, 5, z) && solidAt(boxes, 0, 15, z));
            CHECK(solidAt(boxes, 8, 1, z) && solidAt(boxes, -8, 1, z));
        }
        // The floor is stepped on at its own height.
        for (const Box& b : boxes)
            if (std::fabs(b.cx) < b.halfW && b.bottom <= 0) CHECK(b.top < 0.25f);
    }
    {
        // A porch in the front of a block: closed on three sides.
        fake::FileMaker m;
        const int root = m.node("porch", -1, 0, 0, 0, m.boxMesh(15, 8, 6, 8));
        m.node("left", root, -9.5f, 0, 9, m.boxMesh(5.5f, 8, 3, 8));
        m.node("right", root, 9.5f, 0, 9, m.boxMesh(5.5f, 8, 3, 8));
        m.node("over", root, 0, 10, 9, m.boxMesh(4, 6, 3));
        const std::vector<Box> boxes = boxesOf(m);
        CHECK(!solidAt(boxes, 0, 1, 9) && !solidAt(boxes, 3, 2, 11) && solidAt(boxes, 0, 1, 5) && solidAt(boxes, 10, 1, 9) && solidAt(boxes, 0, 9, 9));
    }
    {
        // A room with a roof and no door, and one closed by glass: nobody gets in, so they are solid.
        fake::FileMaker m;
        const int glass = m.material("Glass");
        m.f.materials[size_t(glass)].alpha = AlphaMode::Blend;
        const int root = m.node("lobby", -1, 0, 0, 0, m.boxMesh(10, 1, 10, 9));
        for (float side : {-1.0f, 1.0f}) {
            m.node("wall", root, side * 9.9f, 0, 0, m.boxMesh(0.1f, 4, 10, 4));
            m.node("pane", root, 0, 0, side * 9.9f, m.boxMesh(10, 4, 0.1f, 4, glass));
        }
        for (const Box& b : boxesOf(m)) CHECK(b.bottom <= 0);
    }
}

void testBlenderPrefabs() {
    fake::FileMaker kiosk;
    fake::addTower(kiosk, "kiosk-a", 2, 3, 2);
    fake::addTower(kiosk, "kiosk-b", 2, 4, 2, 20);
    fake::FileMaker block;
    const int pf = block.node("pf_block", -1, 10, 0, 0);
    block.node("ref_kiosk", pf, -5, 0, 0);
    const int mirrored = block.node("opt_ref_kiosk_p80.001", pf, 5, 0, 1, -1, -1);
    (void)mirrored;
    block.node("sock_gate", pf, 0, 0, 6);
    block.node("lamp", pf, 0, 0, 4, block.boxMesh(0.2f, 2, 0.2f, 2));   // a mesh of its own: model "block/lamp"
    block.node("col_wall", pf, 0, 1, 0, block.boxMesh(6, 1, 0.5f));
    const ModelCatalog cat = fake::catalogue({{"kiosk.glb", kiosk.f}, {"block.glb", block.f}});
    CHECK(cat.warnings.empty());
    for (const std::string& w : cat.warnings) std::printf("  %s\n", w.c_str());
    CHECK(cat.models.size() == 3 && cat.find("block/lamp") && !cat.prefab("lamp") && !cat.prefab("block/lamp") && cat.family("kiosk").size() == 2);
    const Prefab* p = cat.prefab("block");
    CHECK(p && p->refs.size() == 3 && !p->collideAuto && p->colliders.size() == 1);
    if (!p) return;
    for (const PrefabRef& r : p->refs) {
        if (r.model == "kiosk" && !r.mirrorX) CHECK(near(r.at[0], 5) && near(r.at[2], 0) && r.kind == PartKind::Always);
        if (r.model == "kiosk" && r.mirrorX) CHECK(near(r.at[0], -5) && near(r.at[2], 1) && r.kind == PartKind::Optional && r.chancePermille == 800 && near(r.scale, 1));
        if (r.model == "block/lamp") CHECK(near(r.at[2], 4) && r.exact);
    }
    CHECK(p->sockets.size() == 1 && near(p->sockets[0].z, 6));
}

// A prefab's own meshes belong to it: duplicates, and the same name in two prefabs, stay what they are.
void testPrefabMeshes() {
    fake::FileMaker m;
    const int fence = m.node("pf_fence", -1, 0, 0, 0);
    m.node("post", fence, 0, 0, 0, m.boxMesh(0.5f, 3, 0.5f, 3));
    m.node("post.001", fence, 5, 0, 0, m.boxMesh(4, 1, 0.5f, 1));
    m.node("post_lod1", fence, 0, 0, 0, m.boxMesh(0.5f, 3, 0.5f, 3));
    const int gate = m.node("pf_gate2", -1, 50, 0, 0);
    m.node("post.002", gate, 0, 0, 0, m.boxMesh(1.5f, 5, 1.5f, 5));
    m.node("post", -1, 90, 0, 0, m.boxMesh(1, 1, 1, 1));
    const ModelCatalog cat = fake::catalogue({{"f.glb", m.f}});
    CHECK(cat.warnings.size() == 1 && anyWarning(cat.warnings, "'post_lod1' in prefab 'fence'"));
    auto heights = [&](const char* name) {
        std::string s;
        const Prefab* p = cat.prefab(name);
        if (!p) return std::string("none");
        Composed c;
        CHECK(composePrefab(*p, cat, chooseInstance(*p, cat, 1), c));
        for (const Placed& q : c.placed) s += std::to_string(int(cat.models[size_t(q.model)].hi[1])) + " ";
        return s;
    };
    CHECK(heights("fence") == "6 2 " && heights("gate2") == "10 " && heights("post") == "2 ");
}

// Objects that have no usable name are drawn all the same.
void testNamelessObjects() {
    fake::FileMaker m;
    const int root = m.node("scifi_h", -1, 0, 0, 0, m.boxMesh(1, 1, 1, 1));
    m.node("", root, 0, 2, 0, m.boxMesh(1, 1, 1, 1));
    m.node("\xE5\xA1\x94", root, 0, 4, 0, m.boxMesh(1, 1, 1, 1));
    fake::FileMaker alone;
    alone.node("", -1, 0, 0, 0, alone.boxMesh(1, 1, 1, 1));
    alone.node("\xE5\xA1\x94", -1, 9, 0, 0, alone.boxMesh(1, 1, 1, 1));
    alone.node("Caf\xC3\xA9", -1, 18, 0, 0, alone.boxMesh(1, 1, 1, 1));
    const ModelCatalog cat = fake::catalogue({{"h.glb", m.f}, {"dir/My Hut.glb", alone.f}});
    CHECK(cat.find("scifi_h") && near(cat.find("scifi_h")->hi[1], 6) && cat.find("scifi_h")->parts.size() == 1);
    CHECK(cat.find("my_hut") && cat.find("my_hut_2") && cat.find("caf"));
    CHECK(cat.warnings.size() == 3 && anyWarning(cat.warnings, "is read as 'caf'") && anyWarning(cat.warnings, "read as 'my_hut_2'"));
}

// A child with a coarser version beside it gives way to it alone; a version of nothing is left out.
void testChildLevels() {
    fake::FileMaker m;
    const int root = m.node("scifi_l", -1, 0, 0, 0, m.boxMesh(5, 5, 5, 5));
    m.node("window", root, 0, 5, 5, m.boxMesh(1, 1, 0.1f));
    m.node("window.001", root, 2, 5, 5, m.boxMesh(1, 1, 0.1f));
    m.node("window_lod1", root, 0, 5, 5, m.boxMesh(1, 1, 0.1f));
    m.node("stairs_lod1", root, 0, 0, 5, m.boxMesh(1, 1, 1, 1));
    const ModelCatalog cat = fake::catalogue({{"l.glb", m.f}});
    CHECK(cat.warnings.size() == 1 && anyWarning(cat.warnings, "'stairs_lod1'"));
    CHECK(cat.models.size() == 1);
    if (cat.models.size() != 1) return;
    const Model& l = cat.models[0];
    auto drawn = [&](int lod) {
        std::string s;
        for (int part : partsAtLod(l, keptParts(l, 3), lod)) s += l.parts[size_t(part)].name + std::to_string(l.parts[size_t(part)].lod) + " ";
        return s;
    };
    CHECK(l.lodCount == 2 && drawn(0) == "scifi_l0 window0 window0 " && drawn(1) == "scifi_l0 window1 " && drawn(2) == drawn(1));
    // A coarser version of the whole model, as one of its children, still stands in for all of it.
    fake::FileMaker w;
    const int whole = w.node("hut", -1, 0, 0, 0, w.boxMesh(5, 5, 5, 5));
    w.node("hut_lod1", whole, 0, 0, 0, w.boxMesh(5, 5, 5, 5));
    const ModelCatalog huts = fake::catalogue({{"w.glb", w.f}});
    CHECK(huts.warnings.empty() && huts.models.size() == 1 && partsAtLod(huts.models[0], {0, 1}, 1) == std::vector<int>{1});
}

// The fingerprint tells apart whatever makes two cities differ, not only sizes and names.
void testFingerprint() {
    auto print = [](const char* antenna, float wall, float pad, const char* text = "") {
        fake::FileMaker m;
        const int root = m.node("scifi_fp", -1, 0, 0, 0, m.boxMesh(5, 10, 5, 10));
        m.node(antenna, root, 0, 5, 0, m.boxMesh(1, 1, 1));
        m.node("col_wall", root, 0, 1, 0, m.boxMesh(wall, 1, 1));
        m.node("sock_pad", root, pad, 20, 0);
        return fake::catalogue({{"f.glb", m.f}}, std::string(text).empty() ? std::vector<std::string>{} : std::vector<std::string>{text}).fingerprint;
    };
    const uint64_t base = print("opt_mast_p10", 0.5f, 0);
    CHECK(base == print("opt_mast_p10", 0.5f, 0));
    CHECK(base != print("opt_mast_p90", 0.5f, 0) && base != print("opt_mast_p10", 5, 0) && base != print("opt_mast_p10", 0.5f, 1) && base != print("one_mast_a", 0.5f, 0));
    const char* nested = "wxprefab 1\nprefab in\n part scifi_fp\nend\nprefab out\n part pf_in optional %d\nend\n";
    char a[160], b[160];
    std::snprintf(a, sizeof a, nested, 100);
    std::snprintf(b, sizeof b, nested, 900);
    CHECK(print("opt_mast_p10", 0.5f, 0, a) != print("opt_mast_p10", 0.5f, 0, b));
}

void testPrefabText() {
    const std::string text = R"(# a comment
wxprefab 1
prefab towers            # the first
  use city medieval scifi
  fit none
  scale 0.5 2
  height 0.1 3
  height-m 10 90
  share 700
  weight 4
  mirror x
  facing fixed
  part tower-a at 1 2 3 yaw 90 scale 1.5 mirror optional 250
  part Tower.001 group g weight 2
  tint #c8ccd2 #11223344
  collide 0 0 0 10 2 2
  socket pad 1 2 3 yaw 45
end
prefab broken
  part tower at 1 2
end
prefab fine
  part tower
  colour blue
end
prefab unfinished
  part tower
)";
    std::vector<Prefab> out;
    std::vector<std::string> warnings;
    CHECK(parsePrefabText(text, "x.wxprefab", out, warnings));
    CHECK(out.size() == 2);
    CHECK(anyWarning(warnings, "x.wxprefab:20: bad 'part' line") && anyWarning(warnings, "x.wxprefab:21: prefab 'broken' dropped"));
    CHECK(anyWarning(warnings, "x.wxprefab:24: unknown 'colour'") && anyWarning(warnings, "'unfinished' has no 'end'"));
    if (out.size() == 2) {
        const Prefab& p = out[0];
        CHECK(p.name == "towers" && p.use == Use::City && p.eraMask == ((1u << 2) | (1u << 4)) && !p.fitFootprint && p.scaleMax == 2 && p.hRelMax == 3);
        CHECK(p.hAbsMin == 10 && p.hAbsMax == 90 && p.sharePermille == 700 && p.weight == 4 && p.mirror && !p.facingGate && !p.collideAuto);
        CHECK(p.refs.size() == 2 && p.refs[0].kind == PartKind::Optional && p.refs[0].chancePermille == 250 && p.refs[0].mirrorX && near(p.refs[0].yaw, 1.5707964f));
        CHECK(p.refs.size() == 2 && p.refs[1].model == "tower" && p.refs[1].kind == PartKind::OneOf && p.refs[1].group == "g" && p.refs[1].weight == 2);
        CHECK(p.tints.size() == 2 && p.tints[0] == 0xC8CCD2FFu && p.tints[1] == 0x11223344u && p.sockets.size() == 1 && p.colliders.size() == 1);
        // The canonical text reads back to the same prefab.
        std::vector<Prefab> again;
        std::vector<std::string> w;
        CHECK(parsePrefabText("wxprefab 1\n" + formatPrefab(p), "y", again, w) && w.empty() && again.size() == 1 && formatPrefab(again[0]) == formatPrefab(p));
    }
    warnings.clear();
    CHECK(!parsePrefabText("wxprefab 2\nprefab a\npart x\nend\n", "v.wxprefab", out, warnings) && anyWarning(warnings, "v.wxprefab:1: version 2"));
    CHECK(!parsePrefabText("prefab a\n", "h.wxprefab", out, warnings) && anyWarning(warnings, "h.wxprefab:1: first line is not"));
}

void testCatalogueRules() {
    fake::FileMaker a;
    fake::addTower(a, "SciFi_Tower_HD", 5, 40, 5);
    fake::addTower(a, "gadget", 1, 1, 1, 30);
    fake::FileMaker big;
    fake::addTower(big, "fat_tower", 9, 18, 9);
    const std::string text =
        "wxprefab 1\nprefab good\n part gadget\nend\nprefab lost\n part nothing\nend\nprefab piece\n use build watch-tower\n part gadget\nend\n"
        "prefab fat\n use build 7\n part fat_tower\nend\nprefab nopiece\n use build wall-of-fame\n part gadget\nend\nprefab nest\n part pf_good at 1 0 0\nend\n";
    const ModelCatalog cat = fake::catalogue({{"a.glb", a.f}, {"big.glb", big.f}}, {text});
    CHECK(cat.prefab("city:scifi_tower_hd") && cat.prefab("city:scifi_tower_hd")->eraMask == (1u << 4));
    CHECK(cat.prefab("scifi_tower_hd") && cat.prefab("gadget") && !cat.prefab("city:gadget"));
    CHECK(cat.prefab("good") && !cat.prefab("lost") && anyWarning(cat.warnings, "no model 'nothing'"));
    CHECK(cat.prefab("piece") && cat.prefab("piece")->buildId == 7);   // the slug of the WatchTower
    CHECK(!cat.prefab("fat") && anyWarning(cat.warnings, "reaches beyond the WatchTower piece"));
    CHECK(!cat.prefab("nopiece") && anyWarning(cat.warnings, "no construction piece 'wall-of-fame'"));
    const Prefab* nest = cat.prefab("nest");
    CHECK(nest && nest->refs.size() == 1 && nest->refs[0].model == "gadget" && near(nest->refs[0].at[0], 1));
    CHECK(nest && nest->nests.size() == 1 && nest->refs[0].nest == 0);
    // Names are compared as the references write them, whatever the case, with or without the "pf_".
    const ModelCatalog named = fake::catalogue({{"a.glb", a.f}}, {"wxprefab 1\nprefab MyBlock\n part gadget\nend\nprefab pf_yard\n part pf_MyBlock\nend\nprefab two\n part pf_yard\nend\n"});
    CHECK(named.warnings.empty() && named.prefab("myblock") && named.prefab("yard") && named.prefab("two"));
    // A model on its own is itself, even when its name is also that of a family.
    fake::FileMaker family;
    for (const char* n : {"kiosk", "kiosk-a", "kiosk-b"}) fake::addTower(family, n, 1, 3, 1);
    const ModelCatalog kiosks = fake::catalogue({{"k.glb", family.f}}, {"wxprefab 1\nprefab any\n part kiosk\nend\n"});
    bool others = false;
    for (uint64_t seed = 0; seed < 50; ++seed) {
        CHECK(chooseInstance(*kiosks.prefab("kiosk"), kiosks, seed).refModel[0] == kiosks.modelIndex("kiosk"));
        others = others || chooseInstance(*kiosks.prefab("any"), kiosks, seed).refModel[0] != kiosks.modelIndex("kiosk");
    }
    CHECK(others);
    for (size_t i = 1; i < cat.prefabs.size(); ++i) CHECK(cat.prefabs[i - 1].name < cat.prefabs[i].name);
    for (size_t i = 1; i < cat.models.size(); ++i) CHECK(cat.models[i - 1].name < cat.models[i].name);
    CHECK(cat.fingerprint != 0 && cat.fingerprint == fake::catalogue({{"a.glb", a.f}, {"big.glb", big.f}}, {text}).fingerprint);
    // The construction catalogue's slugs.
    CHECK(buildIdForSlug("foundation-slab") == 0 && buildIdForSlug("park-planter") == 11 && buildIdForSlug("nope") == -1);
}

void testFolderScan() {
    namespace fs = std::filesystem;
    const fs::path dir = testDirectory("wx_test_models-José-ж");
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir / "b" / "deep");
    fs::create_directories(dir / "_skip");
    fs::create_directories(dir / ".hidden");
    const std::string fixtures = WX_FIXTURES_DIR;
    auto copy = [&](const char* from, const fs::path& to) { fs::copy_file(fsPath(fixtures + "/" + from), to); };
    copy("variants.glb", dir / "b" / "deep" / "variants.glb");
    copy("variants.glb", dir / "z_again.glb");          // the same names later in the order: skipped
    copy("tri_basic.glb", dir / "a.GLB");
    copy("materials.glb", dir / "_skip" / "materials.glb");
    copy("materials.glb", dir / ".hidden" / "materials.glb");
    std::ofstream(dir / "notes.txt") << "not a model";
    std::ofstream(dir / "broken.glb") << "not a glb";
    std::ofstream(dir / "p.wxprefab") << "wxprefab 1\nprefab two\n  part house\n  part house-b at 10 0 0\nend\n";
    bool linked = false;
    fs::create_directory_symlink(dir / "b", dir / "link", ec);   // a second way to the same folder
    linked = !ec;
    fs::create_directory_symlink(dir, dir / "b" / "loop", ec);
    const ModelCatalog cat = loadModelCatalog(utf8Path(dir));
    CHECK(cat.models.size() == 3);   // house-a, house-b, tri_basic
    CHECK(cat.find("house-a") && cat.find("house-a")->file == "b/deep/variants.glb");
    CHECK(anyWarning(cat.warnings, "z_again.glb: model 'house-a' already comes from b/deep/variants.glb"));
    CHECK(anyWarning(cat.warnings, "broken.glb: JSON"));
    if (linked) CHECK(anyWarning(cat.warnings, "already read"));
    const Prefab* two = cat.prefab("two");
    CHECK(two && two->refs.size() == 2 && two->origin == "p.wxprefab:2");
    CHECK(!cat.find("materials"));
    // The variants fixture: a family, its optional, one-of and collider children, a level of detail.
    const std::vector<int> houses = cat.family("house");
    CHECK(houses.size() == 2);
    if (houses.size() == 2) {
        const Model& a = cat.models[size_t(houses[0])];
        CHECK(a.variant == "a" && a.lodCount == 2 && a.colliders.size() == 1 && near(a.colliders[0].halfW, 3) && near(a.colliders[0].top, 5));
        int optional = 0, oneOf = 0;
        for (const ModelPart& part : a.parts) {
            optional += part.kind == PartKind::Optional && part.name == "chimney" && part.chancePermille == 500;
            oneOf += part.kind == PartKind::OneOf && part.group == "roof" && (part.name == "flat" || (part.name == "gable" && part.weight == 3));
        }
        CHECK(optional == 1 && oneOf == 2);
    }
    // The files are read several at a time: the result is the same every time, and the materials of each still go
    // with its own models.
    copy("materials.glb", dir / "y_materials.glb");
    const ModelCatalog several = loadModelCatalog(utf8Path(dir));
    const std::string described = describeCatalog(several, true);
    for (int i = 0; i < 10; ++i) CHECK(describeCatalog(loadModelCatalog(utf8Path(dir)), true) == described);
    const ModelCatalog alone = loadModelCatalog(std::string(), {utf8Path(dir / "y_materials.glb")});
    CHECK(!alone.models.empty() && alone.materials.size() < several.materials.size());
    for (const Model& m : alone.models) {
        const Model* same = several.find(m.name);
        CHECK(same && same->prims.size() == m.prims.size());
        if (!same || same->prims.size() != m.prims.size()) continue;
        for (size_t i = 0; i < m.prims.size(); ++i) {
            const int x = m.prims[i].material, y = same->prims[i].material;
            CHECK((x < 0) == (y < 0));
            if (x < 0 || y < 0) continue;
            const ModelMaterial &p = alone.materials[size_t(x)], &q = several.materials[size_t(y)];
            CHECK(p.name == q.name && p.base.present() == q.base.present());
            if (p.base.present() && q.base.present()) CHECK(alone.images[size_t(p.base.image)].digest == several.images[size_t(q.base.image)].digest);
        }
    }
    CHECK(loadModelCatalog(utf8Path(dir / "missing")).empty());
    CHECK(loadModelCatalog(std::string()).models.empty());
    const ModelCatalog extra = loadModelCatalog(std::string(), {utf8Path(dir / "a.GLB")});
    CHECK(extra.models.size() == 1 && extra.prefabs.size() == 1);
    fs::remove_all(dir, ec);
}

void testSamples() {
    const std::string dir = std::string(WX_ASSETS_DIR) + "/models";
    std::error_code ec;
    if (!std::filesystem::is_directory(fsPath(dir), ec)) {
        std::printf("(assets/models is not there: the samples are not checked; tools/make_sample_models.py makes them)\n");
        return;
    }
    const ModelCatalog cat = loadModelCatalog(dir);
    std::fputs(describeCatalog(cat, false).c_str(), stdout);
    for (const Model& m : cat.models)
        std::printf("  model %-18s %zu vertices, %zu prims, %zu parts, %zu colliders, %zu sockets\n", m.name.c_str(), m.vertexCount(), m.prims.size(), m.parts.size(),
                    m.colliders.size(), m.sockets.size());
    for (size_t i = 0; i < cat.materials.size(); ++i) {
        const ModelMaterial& m = cat.materials[i];
        std::printf("  material %-22s base %.2f %.2f %.2f %.2f metal %.2f rough %.2f emissive x%.1f coat %.2f %s textures %d\n", m.name.c_str(), double(m.baseColor[0]),
                    double(m.baseColor[1]), double(m.baseColor[2]), double(m.baseColor[3]), double(m.metallic), double(m.roughness), double(m.emissiveStrength),
                    double(m.clearcoat), m.alpha == AlphaMode::Blend ? "BLEND" : m.alpha == AlphaMode::Mask ? "MASK" : "opaque",
                    int(m.base.present()) + int(m.metalRough.present()) + int(m.normal.present()) + int(m.occlusion.present()) + int(m.emissiveTex.present()));
    }
    for (const Prefab& p : cat.prefabs) std::printf("  prefab %s (%s)\n", p.name.c_str(), p.implicit ? "implicit" : p.origin.c_str());
    for (const GltfImage& im : cat.images) {
        Image decoded;
        std::string error;
        CHECK(decodeImage(im.bytes, im.mime, decoded, error));
    }
    if (cat.find("scifi_kiosk-a") && cat.find("scifi_kiosk-b")) {
        CHECK(cat.warnings.empty());
        CHECK(cat.family("scifi_kiosk").size() == 2 && cat.prefab("scifi_block") && cat.prefab("city-kiosk-block") && cat.prefab("build-watchtower-dress"));
        const Prefab* block = cat.prefab("scifi_block");
        CHECK(block && block->refs.size() == 2 && block->refs[0].mirrorX != block->refs[1].mirrorX && block->sockets.size() == 1);
        for (const std::string& w : cat.warnings) std::printf("  %s\n", w.c_str());
    } else {
        std::printf("  (the samples are not there: run tools/make_sample_models.py)\n");
    }
}

}  // namespace

int main() {
    testNames();
    testModelsFromFiles();
    testAutoColliders();
    testRaisedColliders();
    testBlenderPrefabs();
    testPrefabMeshes();
    testNamelessObjects();
    testChildLevels();
    testFingerprint();
    testPrefabText();
    testCatalogueRules();
    testFolderScan();
    testSamples();
    if (failures) {
        std::printf("%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("all model catalogue tests passed\n");
    return 0;
}
