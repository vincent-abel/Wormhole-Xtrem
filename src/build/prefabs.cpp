#include "build/prefabs.h"

#include <algorithm>
#include <cmath>

#include "model/build_catalog.h"

namespace wx::build {

namespace {

uint32_t multiplyRgba(uint32_t a, uint32_t b) {
    if (a == 0xFFFFFFFFu) return b;
    if (b == 0xFFFFFFFFu) return a;
    uint32_t out = 0;
    for (int shift = 0; shift <= 24; shift += 8) {
        const uint32_t ca = (a >> shift) & 0xFFu;
        const uint32_t cb = (b >> shift) & 0xFFu;
        const uint32_t c = (ca * cb + 127u) / 255u;
        out |= (c << shift);
    }
    return out;
}

}  // namespace

const std::vector<PrefabDesc>& allPrefabs() {
    // The pieces are data: data/prefabs/build.wxprefab, embedded when the programs are built.
    static const std::vector<PrefabDesc> kPrefabs = model::parseBuildCatalog(model::kBuildPrefabText);
    return kPrefabs;
}

const PrefabDesc* getPrefab(uint16_t id) {
    const auto& all = allPrefabs();
    return id < all.size() ? &all[id] : nullptr;
}

std::vector<WorldBox> structureBoxes(const StructureRecord& s) {
    std::vector<WorldBox> out;
    const PrefabDesc* desc = getPrefab(s.prefabId);
    if (!desc) return out;

    const double scale = double(std::clamp(s.scale, 0.25f, 4.0f));
    const double c = std::cos(double(s.yaw));
    const double sn = std::sin(double(s.yaw));
    const bool overrideMat = s.material < kBuiltMaterialCount && s.material != desc->defaultMaterial;

    out.reserve(desc->boxes.size());
    for (const LocalBox& lb : desc->boxes) {
        const double lx = double(lb.x) * scale;
        const double lz = double(lb.z) * scale;
        const double totalYaw = double(s.yaw) + double(lb.yaw);
        WorldBox wb;
        wb.cx = double(s.x) + lx * c - lz * sn;
        wb.cz = double(s.z) + lx * sn + lz * c;
        wb.bottom = double(s.y) + double(lb.bottom) * scale;
        wb.top = double(s.y) + double(lb.top) * scale;
        wb.halfW = double(lb.halfW) * scale;
        wb.halfD = double(lb.halfD) * scale;
        wb.cosYaw = std::cos(totalYaw);
        wb.sinYaw = std::sin(totalYaw);
        wb.material = (overrideMat && lb.material == desc->defaultMaterial &&
                       !(lb.flags & (kBoxGlass | kBoxEmissive | kBoxFoliage)))
                          ? s.material
                          : lb.material;
        wb.flags = lb.flags;
        wb.shape = lb.shape;
        wb.visualOnly = lb.visualOnly;
        wb.colorRgba = (lb.flags & (kBoxFoliage | kBoxEmissive)) ? lb.tintRgba
                       : multiplyRgba(s.colorRgba, lb.tintRgba);
        wb.structureId = s.id;
        out.push_back(wb);
    }
    return out;
}

}  // namespace wx::build
