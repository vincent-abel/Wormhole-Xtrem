#include "model/coarser.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <numeric>
#include <unordered_set>

namespace wx::model {

namespace {

size_t trianglesOf(const Model& m, const ModelPart& part) {
    size_t n = 0;
    for (int pi : part.prims) n += m.prims[size_t(pi)].idx.size() / 3;
    return n;
}

int facing(const float* n) {
    int axis = 0;
    for (int k = 1; k < 3; ++k)
        if (std::fabs(n[k]) > std::fabs(n[axis])) axis = k;
    return axis * 2 + (n[axis] < 0 ? 1 : 0);
}

}  // namespace

ModelPrim coarserPrim(const ModelPrim& p, float cellM) {
    ModelPrim out;
    out.material = p.material;
    const size_t n = p.pos.size() / 3;
    if (n == 0) return out;
    const bool hasNrm = p.nrm.size() == n * 3;
    // The cell and the facing of every point, as one key; the points sorted by it.
    std::vector<uint64_t> key(n);
    for (size_t i = 0; i < n; ++i) {
        uint64_t k = 0;
        for (int c = 0; c < 3; ++c) k = (k << 20) | (uint64_t(int64_t(std::floor(p.pos[i * 3 + c] / cellM)) + (1 << 19)) & 0xFFFFFu);
        key[i] = (k << 3) | uint64_t(hasNrm ? facing(&p.nrm[i * 3]) : 0);
    }
    std::vector<uint32_t> order(n);
    std::iota(order.begin(), order.end(), 0u);
    std::sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) { return key[a] != key[b] ? key[a] < key[b] : a < b; });
    std::vector<uint32_t> cluster(n);
    std::vector<uint32_t> pick;   // the point whose attributes each cluster keeps
    std::vector<std::array<float, 6>> mean;
    for (size_t s = 0; s < n;) {
        size_t e = s;
        std::array<float, 6> sum{};
        while (e < n && key[order[e]] == key[order[s]]) {
            const uint32_t i = order[e];
            for (int c = 0; c < 3; ++c) sum[size_t(c)] += p.pos[i * 3 + c];
            if (hasNrm)
                for (int c = 0; c < 3; ++c) sum[size_t(3 + c)] += p.nrm[i * 3 + c];
            cluster[i] = uint32_t(pick.size());
            ++e;
        }
        const float count = float(e - s);
        for (int c = 0; c < 3; ++c) sum[size_t(c)] /= count;
        uint32_t best = order[s];
        float bestD = 1e30f;
        for (size_t k = s; k < e; ++k) {
            const uint32_t i = order[k];
            float d = 0;
            for (int c = 0; c < 3; ++c) d += (p.pos[i * 3 + c] - sum[size_t(c)]) * (p.pos[i * 3 + c] - sum[size_t(c)]);
            if (d < bestD) bestD = d, best = i;
        }
        pick.push_back(best);
        mean.push_back(sum);
        s = e;
    }
    // The triangles between three different clusters, each once (turned so that its least point is first).
    std::unordered_set<uint64_t> seen;
    std::vector<uint32_t> used(pick.size(), UINT32_MAX);
    auto vertexOf = [&](uint32_t c) {
        if (used[c] != UINT32_MAX) return used[c];
        const uint32_t i = pick[c];
        used[c] = uint32_t(out.pos.size() / 3);
        for (int k = 0; k < 3; ++k) out.pos.push_back(mean[c][size_t(k)]);
        if (hasNrm) {
            float len = std::sqrt(mean[c][3] * mean[c][3] + mean[c][4] * mean[c][4] + mean[c][5] * mean[c][5]);
            for (int k = 0; k < 3; ++k) out.nrm.push_back(len > 1e-6f ? mean[c][size_t(3 + k)] / len : p.nrm[i * 3 + k]);
        }
        if (p.tan.size() == n * 4) out.tan.insert(out.tan.end(), &p.tan[i * 4], &p.tan[i * 4] + 4);
        if (p.uv0.size() == n * 2) out.uv0.insert(out.uv0.end(), &p.uv0[i * 2], &p.uv0[i * 2] + 2);
        if (p.uv1.size() == n * 2) out.uv1.insert(out.uv1.end(), &p.uv1[i * 2], &p.uv1[i * 2] + 2);
        if (p.col.size() == n * 4) out.col.insert(out.col.end(), &p.col[i * 4], &p.col[i * 4] + 4);
        return used[c];
    };
    for (size_t t = 0; t + 2 < p.idx.size(); t += 3) {
        std::array<uint32_t, 3> c = {cluster[p.idx[t]], cluster[p.idx[t + 1]], cluster[p.idx[t + 2]]};
        if (c[0] == c[1] || c[1] == c[2] || c[0] == c[2]) continue;
        while (c[0] > c[1] || c[0] > c[2]) std::rotate(c.begin(), c.begin() + 1, c.end());
        const uint64_t k = (uint64_t(c[0]) * 0x9E3779B97F4A7C15ull) ^ (uint64_t(c[1]) << 21) ^ (uint64_t(c[2]) * 0xC2B2AE3D27D4EB4Full);
        if (!seen.insert(k).second) continue;
        for (uint32_t ci : c) out.idx.push_back(vertexOf(ci));
    }
    return out;
}

void addCoarserLevels(Model& m) {
    if (m.lodCount > 1) return;
    size_t total = 0;
    for (const ModelPart& part : m.parts) total += trianglesOf(m, part);
    if (total < kCoarserFromTriangles) return;
    const size_t parts = m.parts.size();
    for (int level = 1; level <= 2; ++level)
        for (size_t i = 0; i < parts; ++i) {
            const ModelPart& part = m.parts[i];
            if (part.lod != 0 || part.prims.empty()) continue;
            // The level before it: what this one must beat.
            size_t before = trianglesOf(m, part);
            for (size_t j = parts; j < m.parts.size(); ++j)
                if (m.parts[j].name == part.name && m.parts[j].scope == part.scope && m.parts[j].kind == part.kind && m.parts[j].group == part.group)
                    before = trianglesOf(m, m.parts[j]);
            std::vector<ModelPrim> made;
            size_t after = 0;
            for (int pi : part.prims) {
                made.push_back(coarserPrim(m.prims[size_t(pi)], kCoarserCellM[level - 1]));
                after += made.back().idx.size() / 3;
            }
            if (after * 4 > before * 3) continue;
            ModelPart coarse = part;
            coarse.prims.clear();
            coarse.lod = level;
            for (ModelPrim& p : made) {
                if (p.idx.empty() && !coarse.prims.empty()) continue;   // one prim, even empty, stands for a part that vanishes
                coarse.prims.push_back(int(m.prims.size()));
                m.prims.push_back(std::move(p));
            }
            m.parts.push_back(std::move(coarse));
            m.lodCount = std::max(m.lodCount, level + 1);
        }
    if (m.lodCount > 1) std::copy_n(kCoarserFromM, 2, m.lodFromM);
}

}  // namespace wx::model
