// Checks of what the renderer of models is asked to draw: the instances where the city and the
// construction pieces stand, culled by the view, at the level of detail of their distance, gathered by
// primitive, the see-through ones the farthest first.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

#include "model/build_dress.h"
#include "model/draw_list.h"
#include "model_fakes.h"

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

// An eye at the origin that looks to +z, 90 degrees wide both ways.
DrawView lookingNorth() {
    DrawView v{};
    v.clip[0][0] = 1.0;
    v.clip[1][1] = 1.0;
    v.clip[3][2] = 1.0;
    return v;
}

ModelInstance at(const ModelCatalog& cat, int model, float x, float y, float z) {
    Placed p;
    p.model = model;
    const float identity[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
    std::copy(identity, identity + 12, p.xform);
    for (size_t i = 0; i < cat.models[size_t(model)].parts.size(); ++i) p.parts.push_back(int(i));
    ModelInstance m;
    m.placed.push_back(p);
    m.xform[3] = x;
    m.xform[7] = y;
    m.xform[11] = z;
    return m;
}

int modelNamed(const ModelCatalog& cat, const std::string& name) {
    for (size_t i = 0; i < cat.models.size(); ++i)
        if (cat.models[i].name == name) return int(i);
    return -1;
}

bool near(double a, double b) { return std::abs(a - b) < 1e-3; }

void cullingAndBatches() {
    fake::FileMaker f;
    fake::addTower(f, "alpha", 5, 20, 5);
    fake::addTower(f, "beta", 5, 20, 5);
    const ModelCatalog cat = fake::catalogue({{"a.glb", f.f}});
    const int a = modelNamed(cat, "alpha"), b = modelNamed(cat, "beta");
    CHECK(a >= 0 && b >= 0);
    if (a < 0 || b < 0) return;
    DrawList list(cat);
    CHECK(list.empty() && list.primCount() == 2);
    const std::vector<ModelInstance> all = {
        at(cat, b, 0, 0, 100),   at(cat, a, 0, 0, 100),     at(cat, a, 30, 0, 200),  // in view
        at(cat, a, 0, 0, -100),  at(cat, a, 300, 0, 100),   at(cat, a, -300, 0, 100),  // behind, right, left
        at(cat, a, 0, 400, 100), at(cat, a, 0, 0, 60000.0f),                           // above, too small
        at(cat, a, 105, 0, 100),                                                       // astride the edge
    };
    list.setInstances(all);
    CHECK(!list.empty() && !list.hasBlended());
    DrawSet set;
    list.solid(lookingNorth(), set);
    CHECK(set.records.size() == 4 && set.batches.size() == 2);
    uint32_t seen = 0;
    for (const Batch& batch : set.batches) {
        CHECK(batch.first == seen);
        CHECK(batch.count == (batch.prim == list.primIndex(a, 0) ? 3u : 1u));
        seen += batch.count;
    }
    CHECK(seen == set.records.size());
    list.blended(lookingNorth(), set);
    CHECK(set.batches.empty() && set.records.empty());
    list.setInstances({});
    list.solid(lookingNorth(), set);
    CHECK(list.empty() && set.batches.empty() && set.records.empty());
}

void levelsOfDetail() {
    fake::FileMaker f;
    fake::addTower(f, "tower", 5, 20, 5);
    fake::addTower(f, "tower_lod1", 5, 20, 5);
    fake::addTower(f, "tower_lod2", 5, 20, 5);
    const ModelCatalog cat = fake::catalogue({{"a.glb", f.f}});
    const int t = modelNamed(cat, "tower");
    CHECK(t >= 0);
    if (t < 0) return;
    const Model& m = cat.models[size_t(t)];
    CHECK(m.parts.size() == 3);
    std::vector<int> kept;
    for (size_t i = 0; i < m.parts.size(); ++i) kept.push_back(int(i));
    for (int lod = 0; lod < 3; ++lod) {
        const std::vector<int> parts = partsAtLod(m, kept, lod);
        CHECK(parts.size() == 1 && m.parts[size_t(parts[0])].lod == lod);
    }
    // Without the version asked for, the next finer one.
    std::vector<int> two;
    for (int i : kept)
        if (m.parts[size_t(i)].lod != 1) two.push_back(i);
    const std::vector<int> finer = partsAtLod(m, two, 1);
    CHECK(finer.size() == 1 && m.parts[size_t(finer[0])].lod == 0);

    DrawList list(cat);
    auto lodAt = [&](float z, bool shadow) {
        const std::vector<ModelInstance> one = {at(cat, t, 0, 0, z)};
        list.setInstances(one);
        DrawView v = lookingNorth();
        v.shadow = shadow;
        DrawSet set;
        list.solid(v, set);
        if (set.batches.size() != 1) return -1;
        for (const ModelPart& p : m.parts)
            for (int prim : p.prims)
                if (list.primIndex(t, prim) == set.batches[0].prim) return int(p.lod);
        return -1;
    };
    CHECK(lodAt(100, false) == 0 && lodAt(800, false) == 1 && lodAt(2500, false) == 2);
    CHECK(lodAt(100, true) == 1 && lodAt(800, true) == 2 && lodAt(2500, true) == 2);
}

void seeThrough() {
    fake::FileMaker f;
    const int glass = f.material("glass");
    f.f.materials[size_t(glass)].alpha = AlphaMode::Blend;
    f.node("pane", -1, 0, 0, 0, f.boxMesh(2, 2, 2, 2, glass));
    const ModelCatalog cat = fake::catalogue({{"a.glb", f.f}});
    const int p = modelNamed(cat, "pane");
    CHECK(p >= 0);
    if (p < 0) return;
    DrawList list(cat);
    const std::vector<ModelInstance> row = {at(cat, p, 0, 0, 50), at(cat, p, 0, 0, 200), at(cat, p, 0, 0, 120)};
    list.setInstances(row);
    CHECK(list.hasBlended());
    DrawSet set;
    list.solid(lookingNorth(), set);
    CHECK(set.batches.empty());
    list.blended(lookingNorth(), set);
    CHECK(set.batches.size() == 3 && set.records.size() == 3);
    if (set.records.size() == 3) CHECK(set.records[0].row[2][3] == 200 && set.records[1].row[2][3] == 120 && set.records[2].row[2][3] == 50);
}

void whereBuildingsStand() {
    for (int turns = 0; turns < 4; ++turns) {
        DressedBuilding d;
        d.x = 37;
        d.z = -12;
        d.quarterTurns = turns;
        d.scale = 1.2f;
        const ModelInstance m = instanceOf(d);
        const float p[3] = {3, 7, -5};
        float want[3], got[3];
        dressedPoint(d, p, want);
        xformPoint(m.xform, p, got);
        for (int k = 0; k < 3; ++k) CHECK(near(want[k], got[k]));
    }
}

void constructionPieces() {
    fake::FileMaker f;
    fake::addTower(f, "mast", 1, 10, 2);
    const ModelCatalog cat = fake::catalogue({{"a.glb", f.f}}, {"wxprefab 1\nprefab look\n  use build 7\n  part mast\nend\n"});
    StructureRecord s{};
    s.prefabId = 7;
    s.x = 10;
    s.y = 2;
    s.z = -4;
    s.yaw = 0.7f;
    s.scale = 1.5f;
    s.material = 3;
    s.colorRgba = 0x336699FFu;
    ModelInstance m;
    CHECK(dressStructure(cat, s, m));
    CHECK(m.placed.size() == 1 && m.tint == s.colorRgba && m.builtLayer == 3);
    // Turned as the boxes of the piece are: x towards z.
    const float p[3] = {2, 1, 3};
    float got[3];
    xformPoint(m.xform, p, got);
    const double c = std::cos(0.7), n = std::sin(0.7);
    CHECK(near(got[0], 10 + 1.5 * (2 * c - 3 * n)) && near(got[1], 2 + 1.5) && near(got[2], -4 + 1.5 * (2 * n + 3 * c)));
    // The ghost, which has no id nor owner yet, looks the same.
    StructureRecord ghost = s;
    ghost.id = 99;
    ModelInstance g;
    CHECK(dressStructure(cat, ghost, g) && std::equal(m.xform, m.xform + 12, g.xform) && g.placed.size() == 1 && g.placed[0].parts == m.placed[0].parts);
    // A piece is drawn at the size it collides at, whatever the prefab says of scales.
    const ModelCatalog loose = fake::catalogue({{"a.glb", f.f}}, {"wxprefab 1\nprefab look\n  use build 7\n  fit none\n  part mast\nend\n"});
    for (int i = 0; i < 50; ++i) {
        StructureRecord other = s;
        other.x = float(i);
        CHECK(dressStructure(loose, other, g) && near(g.xform[5], 1.5));
    }
    s.prefabId = 8;
    CHECK(!dressStructure(cat, s, m));
    CHECK(!dressStructure(ModelCatalog(), ghost, m));
}

}  // namespace

int main() {
    cullingAndBatches();
    levelsOfDetail();
    seeThrough();
    whereBuildingsStand();
    constructionPieces();
    if (failures == 0) std::printf("draw list: all checks passed\n");
    return failures == 0 ? 0 : 1;
}
