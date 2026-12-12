#include "model/draw_list.h"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace wx::model {

namespace {

float linearOf(uint32_t rgba, int shift) {
    const double c = double((rgba >> shift) & 0xFFu) / 255.0;
    return float(c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4));
}

}  // namespace

ModelInstance instanceOf(const DressedBuilding& d) {
    ModelInstance out;
    out.placed = d.composed.placed;
    // The columns of the transform are where the axes go.
    const float zero[3] = {0, 0, 0};
    float at[3];
    dressedPoint(d, zero, at);
    for (int axis = 0; axis < 3; ++axis) {
        float unit[3] = {0, 0, 0}, to[3];
        unit[axis] = 1.0f;
        DressedBuilding origin;
        origin.quarterTurns = d.quarterTurns;
        origin.scale = d.scale;
        origin.yaw = d.yaw;
        dressedPoint(origin, unit, to);
        for (int r = 0; r < 3; ++r) out.xform[r * 4 + axis] = to[r];
    }
    for (int r = 0; r < 3; ++r) out.xform[r * 4 + 3] = at[r];
    return out;
}

DrawView makeDrawView(const Mat4& viewProj, const dvec3& originKm, const dvec3& east, const dvec3& up, const dvec3& north, bool shadow) {
    DrawView v;
    v.shadow = shadow;
    v.camera = dvec3(dot(originKm, east), dot(originKm, up), dot(originKm, north)) * -1000.0;
    const dvec3* axes[3] = {&east, &up, &north};
    for (int r = 0; r < 4; ++r) {
        const dvec3 row(viewProj.m[r], viewProj.m[4 + r], viewProj.m[8 + r]);
        for (int c = 0; c < 3; ++c) v.clip[r][c] = dot(row, *axes[c]) * 0.001;
        v.clip[r][3] = dot(row, originKm) + double(viewProj.m[12 + r]);
    }
    return v;
}

std::vector<int> partsAtLod(const Model& m, const std::vector<int>& kept, int lod) {
    std::vector<int> out;
    for (int i : kept) {
        const ModelPart& p = m.parts[size_t(i)];
        if (p.lod > lod) continue;
        bool best = true;
        for (int j : kept) {
            const ModelPart& q = m.parts[size_t(j)];
            if (j != i && q.kind == p.kind && q.group == p.group && q.name == p.name && q.scope == p.scope && q.lod <= lod && q.lod > p.lod && !q.prims.empty()) best = false;
        }
        if (best) out.push_back(i);
    }
    return out;
}

DrawList::DrawList(const ModelCatalog& catalog) : catalog_(catalog) {
    int total = 0;
    for (const Model& m : catalog.models) {
        firstPrim_.push_back(total);
        total += int(m.prims.size());
    }
    firstPrim_.push_back(total);
}

void DrawList::setInstances(std::span<const ModelInstance> instances) {
    items_.clear();
    hasBlended_ = false;
    for (const ModelInstance& instance : instances)
        for (const Placed& placed : instance.placed) {
            const Model& m = catalog_.models[size_t(placed.model)];
            Item item;
            // instance.xform * placed.xform
            const float *a = instance.xform, *b = placed.xform;
            for (int r = 0; r < 3; ++r)
                for (int c = 0; c < 4; ++c)
                    item.record.row[r][c] = a[r * 4] * b[c] + a[r * 4 + 1] * b[4 + c] + a[r * 4 + 2] * b[8 + c] + (c == 3 ? a[r * 4 + 3] : 0.0f);
            for (int k = 0; k < 3; ++k) item.record.tint[k] = linearOf(instance.tint, 24 - 8 * k) * linearOf(placed.tint, 24 - 8 * k);
            item.record.builtLayer = float(instance.builtLayer);
            // The sphere round the model's box; the transforms only turn, mirror and scale evenly.
            const float mid[3] = {0.5f * (m.lo[0] + m.hi[0]), 0.5f * (m.lo[1] + m.hi[1]), 0.5f * (m.lo[2] + m.hi[2])};
            float centre[3];
            xformPoint(&item.record.row[0][0], mid, centre);
            item.centre = dvec3(centre[0], centre[1], centre[2]);
            const float(*row)[4] = item.record.row;
            const double scale = std::sqrt(double(row[0][0]) * row[0][0] + double(row[1][0]) * row[1][0] + double(row[2][0]) * row[2][0]);
            item.radius = 0.5 * scale * length(dvec3(m.hi[0] - m.lo[0], m.hi[1] - m.lo[1], m.hi[2] - m.lo[2]));
            for (int k = 0; k < 2; ++k) item.lodFromM[k] = double(m.lodFromM[k]) * scale;
            for (int lod = 0; lod < 3; ++lod)
                for (int part : partsAtLod(m, placed.parts, lod))
                    for (int prim : m.parts[size_t(part)].prims) {
                        const int material = m.prims[size_t(prim)].material;
                        const bool blend = material >= 0 && catalog_.materials[size_t(material)].alpha == AlphaMode::Blend;
                        (blend ? item.blended : item.solid)[lod].push_back(primIndex(placed.model, prim));
                        hasBlended_ = hasBlended_ || blend;
                    }
            items_.push_back(std::move(item));
        }
}

int DrawList::lodIn(const Item& item, const DrawView& view) const {
    const dvec3& c = item.centre;
    auto outside = [&](int row, double sign) {
        double p[4];
        for (int k = 0; k < 4; ++k) p[k] = view.clip[3][k] + sign * (row < 3 ? view.clip[row][k] : 0.0);
        return p[0] * c.x + p[1] * c.y + p[2] * c.z + p[3] < -item.radius * std::sqrt(p[0] * p[0] + p[1] * p[1] + p[2] * p[2]);
    };
    // The four sides, and what is behind the eye. (No far plane; casters of shadows beyond the near
    // one of a map still cast theirs.)
    if (outside(0, 1.0) || outside(0, -1.0) || outside(1, 1.0) || outside(1, -1.0) || outside(3, 0.0)) return -1;
    const double away = length(c - view.camera);
    if (item.radius < away * kSmallestRadians) return -1;
    const double gap = away - item.radius;
    const int lod = (gap > item.lodFromM[0] ? 1 : 0) + (gap > item.lodFromM[1] ? 1 : 0) + (view.shadow ? 1 : 0);
    return std::min(lod, 2);
}

void DrawList::solid(const DrawView& view, DrawSet& out) const {
    out.records.clear();
    out.batches.clear();
    // Counted, then placed: the instances of each primitive side by side.
    std::vector<int> lods(items_.size());
    std::vector<uint32_t> count(size_t(primCount()) + 1, 0);
    for (size_t i = 0; i < items_.size(); ++i) {
        lods[i] = lodIn(items_[i], view);
        if (lods[i] < 0) continue;
        for (int prim : items_[i].solid[lods[i]]) ++count[size_t(prim)];
    }
    uint32_t total = 0;
    std::vector<uint32_t> at(count.size());
    for (size_t p = 0; p < count.size(); ++p) {
        at[p] = total;
        if (count[p] > 0) out.batches.push_back({int(p), total, count[p]});
        total += count[p];
    }
    out.records.resize(total);
    for (size_t i = 0; i < items_.size(); ++i)
        if (lods[i] >= 0)
            for (int prim : items_[i].solid[lods[i]]) out.records[at[size_t(prim)]++] = items_[i].record;
}

void DrawList::blended(const DrawView& view, DrawSet& out) const {
    out.records.clear();
    out.batches.clear();
    if (!hasBlended_) return;
    std::vector<std::pair<double, size_t>> order;
    for (size_t i = 0; i < items_.size(); ++i) order.emplace_back(-length(items_[i].centre - view.camera), i);
    std::sort(order.begin(), order.end());
    for (const auto& [away, i] : order) {
        const int lod = lodIn(items_[i], view);
        if (lod < 0 || items_[i].blended[lod].empty()) continue;
        const uint32_t record = uint32_t(out.records.size());
        out.records.push_back(items_[i].record);
        for (int prim : items_[i].blended[lod]) out.batches.push_back({prim, record, 1});
    }
}

}  // namespace wx::model
