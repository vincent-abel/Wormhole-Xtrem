// The coarser levels made for big models: fewer triangles, the shape kept, and models that are small or
// bring levels of their own left as they are.
#include <cmath>
#include <cstdio>
#include <vector>

#include "model/coarser.h"
#include "model/draw_list.h"

using namespace wx;
using namespace wx::model;

static int failures = 0;
#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);          \
            ++failures;                                                          \
        }                                                                        \
    } while (0)

namespace {

// A wall of `side` metres in the plane z = `z`, facing +z, cut into n by n squares.
void addWall(ModelPrim& p, float side, int n, float z) {
    const uint32_t first = uint32_t(p.pos.size() / 3);
    for (int j = 0; j <= n; ++j)
        for (int i = 0; i <= n; ++i) {
            p.pos.insert(p.pos.end(), {side * float(i) / float(n), side * float(j) / float(n), z});
            p.nrm.insert(p.nrm.end(), {0, 0, 1});
            p.uv0.insert(p.uv0.end(), {float(i) / float(n), float(j) / float(n)});
        }
    for (int j = 0; j < n; ++j)
        for (int i = 0; i < n; ++i) {
            const uint32_t a = first + uint32_t(j * (n + 1) + i), b = a + 1, c = a + uint32_t(n + 1), d = c + 1;
            p.idx.insert(p.idx.end(), {a, b, d, a, d, c});
        }
}

size_t triangles(const Model& m, int lod) {
    size_t n = 0;
    for (const ModelPart& part : m.parts)
        if (part.lod == lod)
            for (int pi : part.prims) n += m.prims[size_t(pi)].idx.size() / 3;
    return n;
}

Model bigModel() {
    Model m;
    m.name = "wall";
    ModelPart body;
    body.name = "wall";
    body.kind = PartKind::Always;
    body.prims = {0};
    m.parts.push_back(body);
    ModelPrim p;
    addWall(p, 20.0f, 120, 0.0f);   // 28 800 triangles, 17 cm apart
    m.prims.push_back(p);
    m.hi[0] = m.hi[1] = 20.0f;
    return m;
}

}  // namespace

int main() {
    // A fine wall becomes a coarse one over the same square, facing the same way.
    {
        ModelPrim p;
        addWall(p, 10.0f, 100, 0.0f);
        const ModelPrim c = coarserPrim(p, 1.0f);
        CHECK(c.idx.size() / 3 < p.idx.size() / 3 / 20 && !c.idx.empty());
        CHECK(c.uv0.size() / 2 == c.pos.size() / 3 && c.nrm.size() == c.pos.size());
        float lo = 1e9f, hi = -1e9f;
        for (size_t i = 0; i < c.pos.size(); i += 3) lo = std::min(lo, c.pos[i]), hi = std::max(hi, c.pos[i]);
        CHECK(lo < 0.6f && hi > 9.4f);
        for (size_t i = 2; i < c.nrm.size(); i += 3) CHECK(c.nrm[i] > 0.99f);
        for (size_t t = 0; t + 2 < c.idx.size(); t += 3) {
            // Still facing +z.
            const float *a = &c.pos[c.idx[t] * 3], *b = &c.pos[c.idx[t + 1] * 3], *d = &c.pos[c.idx[t + 2] * 3];
            CHECK((b[0] - a[0]) * (d[1] - a[1]) - (b[1] - a[1]) * (d[0] - a[0]) > 0);
        }
    }
    // Two walls back to back in the same cells stay two: what faces away is gathered apart.
    {
        ModelPrim p;
        addWall(p, 4.0f, 4, 0.0f);
        ModelPrim back;
        addWall(back, 4.0f, 4, 0.05f);
        for (size_t i = 2; i < back.nrm.size(); i += 3) back.nrm[i] = -1;
        const uint32_t shift = uint32_t(p.pos.size() / 3);
        p.pos.insert(p.pos.end(), back.pos.begin(), back.pos.end());
        p.nrm.insert(p.nrm.end(), back.nrm.begin(), back.nrm.end());
        p.uv0.insert(p.uv0.end(), back.uv0.begin(), back.uv0.end());
        for (uint32_t i : back.idx) p.idx.push_back(i + shift);
        const ModelPrim c = coarserPrim(p, 2.0f);
        bool front = false, behind = false;
        for (size_t i = 2; i < c.nrm.size(); i += 3) front = front || c.nrm[i] > 0.9f, behind = behind || c.nrm[i] < -0.9f;
        CHECK(front && behind);
    }
    // A big model gains two coarser levels, each lighter, that the draw list picks by distance.
    {
        Model m = bigModel();
        addCoarserLevels(m);
        CHECK(m.lodCount == 3);
        CHECK(triangles(m, 1) > 0 && triangles(m, 1) < triangles(m, 0) * 3 / 4);
        CHECK(triangles(m, 2) > 0 && triangles(m, 2) < triangles(m, 1) * 3 / 4);
        CHECK(m.lodFromM[0] == kCoarserFromM[0] && m.lodFromM[1] == kCoarserFromM[1]);
        for (int lod = 0; lod < 3; ++lod) {
            const std::vector<int> parts = partsAtLod(m, {0, 1, 2}, lod);
            CHECK(parts.size() == 1 && m.parts[size_t(parts[0])].lod == lod);
        }
    }
    // A small model, and one with levels of its own, stay as they are.
    {
        Model small = bigModel();
        small.prims[0] = ModelPrim();
        addWall(small.prims[0], 20.0f, 10, 0.0f);
        addCoarserLevels(small);
        CHECK(small.lodCount == 1 && small.parts.size() == 1 && small.lodFromM[0] == 500.0f);
        Model own = bigModel();
        own.lodCount = 2;
        addCoarserLevels(own);
        CHECK(own.parts.size() == 1);
    }

    if (failures == 0) std::printf("coarser: all checks passed\n");
    return failures == 0 ? 0 : 1;
}
