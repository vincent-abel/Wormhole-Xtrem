// Small model files made in memory for the tests of the model library: nodes with boxes, empties,
// materials, so that the tests state what they need and nothing is read from disk.
#pragma once
#include <cstring>
#include <string>
#include <vector>

#include "model/gltf.h"
#include "model/model_catalog.h"

namespace wx::model::fake {

// A box mesh of half sizes (hx, hy, hz) centred on (cx, cy, cz), 24 vertices with normals and UVs.
inline GltfPrimitive box(float hx, float hy, float hz, float cx = 0, float cy = 0, float cz = 0, int material = -1) {
    GltfPrimitive p;
    p.material = material;
    static const float n[6][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    static const float u[6][3] = {{0, 0, -1}, {0, 0, 1}, {1, 0, 0}, {1, 0, 0}, {1, 0, 0}, {-1, 0, 0}};
    for (int f = 0; f < 6; ++f) {
        const float v[3] = {n[f][1] * u[f][2] - n[f][2] * u[f][1], n[f][2] * u[f][0] - n[f][0] * u[f][2], n[f][0] * u[f][1] - n[f][1] * u[f][0]};
        const uint32_t base = uint32_t(p.pos.size() / 3);
        for (int c = 0; c < 4; ++c) {
            const float a = (c == 1 || c == 2) ? 1.0f : -1.0f, b = c >= 2 ? 1.0f : -1.0f;
            const float h[3] = {hx, hy, hz}, o[3] = {cx, cy, cz};
            for (int k = 0; k < 3; ++k) p.pos.push_back(o[k] + h[k] * (n[f][k] + a * u[f][k] + b * v[k]));
            for (int k = 0; k < 3; ++k) p.nrm.push_back(n[f][k]);
            p.uv0.push_back(a * 0.5f + 0.5f);
            p.uv0.push_back(b * 0.5f + 0.5f);
        }
        for (uint32_t i : {0u, 1u, 2u, 0u, 2u, 3u}) p.idx.push_back(base + i);
    }
    return p;
}

struct FileMaker {
    GltfFile f;
    int node(const std::string& name, int parent, float x, float y, float z, int mesh = -1, float scaleX = 1) {
        GltfNode n;
        n.name = name;
        n.parent = parent;
        matIdentity(n.local);
        n.local[0] = scaleX;
        n.local[12] = x;
        n.local[13] = y;
        n.local[14] = z;
        n.mesh = mesh;
        const int i = int(f.nodes.size());
        if (parent >= 0) {
            matMultiply(f.nodes[size_t(parent)].world, n.local, n.world);
            f.nodes[size_t(parent)].children.push_back(i);
        } else {
            std::memcpy(n.world, n.local, sizeof n.world);
            f.roots.push_back(i);
        }
        f.nodes.push_back(n);
        return i;
    }
    int mesh(const GltfPrimitive& p) {
        f.meshes.push_back({p});
        return int(f.meshes.size()) - 1;
    }
    int boxMesh(float hx, float hy, float hz, float cy = 0, int material = -1) { return mesh(box(hx, hy, hz, 0, cy, 0, material)); }
    int material(const std::string& name) {
        ModelMaterial m;
        m.name = name;
        f.materials.push_back(m);
        return int(f.materials.size()) - 1;
    }
};

// A tower: a box of half sizes (hx, h/2, hz) standing on the ground.
inline void addTower(FileMaker& m, const std::string& name, float hx, float h, float hz, float x = 0) {
    m.node(name, -1, x, 0, 0, m.boxMesh(hx, h * 0.5f, hz, h * 0.5f));
}

inline ModelCatalog catalogue(const std::vector<std::pair<std::string, GltfFile>>& files, const std::vector<std::string>& prefabTexts = {}) {
    ModelCatalog cat;
    for (const auto& [origin, file] : files) buildModels(file, origin, cat, cat.warnings);
    for (const std::string& text : prefabTexts) {
        std::vector<Prefab> prefabs;
        parsePrefabText(text, "test.wxprefab", prefabs, cat.warnings);
        for (Prefab& p : prefabs) cat.prefabs.push_back(std::move(p));
    }
    finishCatalog(cat);
    return cat;
}

}  // namespace wx::model::fake
