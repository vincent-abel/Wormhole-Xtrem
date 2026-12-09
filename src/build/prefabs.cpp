#include "build/prefabs.h"

#include <algorithm>
#include <cmath>

namespace wx::build {

namespace {

std::vector<PrefabDesc> makePrefabs() {
    std::vector<PrefabDesc> list;
    list.reserve(kPrefabCount);

    // 0: FoundationSlab (8x8x0.5 m)
    list.push_back({0, "FoundationSlab", "Structure", 4.0f, 4.0f, 0.5f, kMatConcrete, false, {
        {0.0f, 0.0f, -1.5f, 0.12f, 4.0f, 4.0f, kMatStone, kBoxChamfer},
        {0.0f, 0.0f, 0.12f, 0.50f, 3.92f, 3.92f, kMatConcrete, kBoxChamfer},
    }});

    // 1: WallSolid (8x0.5x4 m)
    list.push_back({1, "WallSolid", "Structure", 4.0f, 0.25f, 4.0f, kMatStone, false, {
        {0.0f, 0.0f, 0.0f, 0.35f, 4.0f, 0.28f, kMatStone, kBoxChamfer},
        {0.0f, 0.0f, 0.35f, 4.0f, 4.0f, 0.25f, kMatStone, kBoxChamfer},
    }});

    // 2: WallWindow (8x0.5x4 m) - left/right piers, sill, header, reflective center glass
    list.push_back({2, "WallWindow", "Structure", 4.0f, 0.25f, 4.0f, kMatCladding, false, {
        {-3.1f, 0.0f, 0.0f, 4.0f, 0.9f, 0.25f, kMatCladding, kBoxChamfer},
        {3.1f, 0.0f, 0.0f, 4.0f, 0.9f, 0.25f, kMatCladding, kBoxChamfer},
        {0.0f, 0.0f, 0.0f, 0.9f, 2.2f, 0.25f, kMatStone, kBoxChamfer},
        {0.0f, 0.0f, 3.2f, 4.0f, 2.2f, 0.25f, kMatCladding, kBoxChamfer},
        {0.0f, 0.0f, 0.9f, 3.2f, 2.2f, 0.06f, kMatCladding, kBoxGlass},
    }});

    // 3: Pillar (1x1x4 m)
    list.push_back({3, "Pillar", "Structure", 0.5f, 0.5f, 4.0f, kMatHullPlate, false, {
        {0.0f, 0.0f, 0.0f, 0.35f, 0.58f, 0.58f, kMatStone, kBoxChamfer},
        {0.0f, 0.0f, 0.35f, 4.0f, 0.48f, 0.48f, kMatHullPlate, kBoxChamfer},
    }});

    // 4: RoofDeck (8x8x0.4 m)
    list.push_back({4, "RoofDeck", "Structure", 4.0f, 4.0f, 0.4f, kMatRoofGravel, false, {
        {0.0f, 0.0f, 0.0f, 0.32f, 4.0f, 4.0f, kMatCladding, kBoxChamfer},
        {0.0f, 0.0f, 0.32f, 0.40f, 3.85f, 3.85f, kMatRoofGravel, kBoxSolid},
    }});

    // 5: Ramp (4x8x4 m) - 8 walkable steps ascending +Z (0.5 m per step <= kStepM)
    {
        std::vector<LocalBox> steps;
        for (int i = 0; i < 8; ++i) {
            const float zCenter = -3.5f + float(i) * 1.0f;
            const float top = 0.5f * float(i + 1);
            steps.push_back({0.0f, zCenter, 0.0f, top, 2.0f, 0.5f, kMatAsphalt, kBoxSolid});
        }
        steps.push_back({-1.9f, 0.0f, 0.0f, 0.35f, 0.1f, 4.0f, kMatStone, kBoxChamfer});
        steps.push_back({1.9f, 0.0f, 0.0f, 0.35f, 0.1f, 4.0f, kMatStone, kBoxChamfer});
        list.push_back({5, "Ramp", "Structure", 2.0f, 4.0f, 4.0f, kMatAsphalt, false, std::move(steps)});
    }

    // 6: HabitatPod (10x10x4.5 m)
    list.push_back({6, "HabitatPod", "Building", 5.0f, 5.0f, 4.5f, kMatConcrete, false, {
        {0.0f, 0.0f, -1.0f, 0.4f, 5.1f, 5.1f, kMatStone, kBoxChamfer},
        {0.0f, 0.0f, 0.4f, 4.1f, 4.85f, 4.85f, kMatConcrete, kBoxChamfer},
        {0.0f, -4.88f, 1.3f, 3.1f, 3.4f, 0.06f, kMatCladding, kBoxGlass},
        {0.0f, 4.88f, 1.3f, 3.1f, 3.4f, 0.06f, kMatCladding, kBoxGlass},
        {0.0f, 0.0f, 4.1f, 4.5f, 5.0f, 5.0f, kMatCladding, kBoxChamfer},
    }});

    // 7: WatchTower (6x6x18 m)
    list.push_back({7, "WatchTower", "Building", 3.0f, 3.0f, 18.0f, kMatCladding, true, {
        {0.0f, 0.0f, -1.5f, 0.6f, 3.15f, 3.15f, kMatStone, kBoxChamfer},
        {0.0f, 0.0f, 0.6f, 10.5f, 2.8f, 2.8f, kMatConcrete, kBoxChamfer},
        {0.0f, 0.0f, 10.5f, 14.5f, 2.2f, 2.2f, kMatCladding, kBoxChamfer},
        {0.0f, 0.0f, 14.5f, 17.2f, 2.6f, 2.6f, kMatCladding, kBoxGlass},
        {0.0f, 0.0f, 17.2f, 17.8f, 2.8f, 2.8f, kMatCladding, kBoxChamfer},
        {0.0f, 0.0f, 17.8f, 18.3f, 0.35f, 0.35f, kMatHullPlate, kBoxEmissive},
    }});

    // 8: LandingPad (32x32x1 m)
    list.push_back({8, "LandingPad", "Transit", 16.0f, 16.0f, 1.0f, kMatAsphalt, true, {
        {0.0f, 0.0f, -2.0f, 0.7f, 16.0f, 16.0f, kMatStone, kBoxChamfer},
        {0.0f, 0.0f, 0.7f, 1.0f, 15.2f, 15.2f, kMatAsphalt, kBoxChamfer},
        {-14.8f, -14.8f, 1.0f, 1.3f, 0.6f, 0.6f, kMatHullPlate, kBoxEmissive},
        {14.8f, -14.8f, 1.0f, 1.3f, 0.6f, 0.6f, kMatHullPlate, kBoxEmissive},
        {-14.8f, 14.8f, 1.0f, 1.3f, 0.6f, 0.6f, kMatHullPlate, kBoxEmissive},
        {14.8f, 14.8f, 1.0f, 1.3f, 0.6f, 0.6f, kMatHullPlate, kBoxEmissive},
    }});

    // 9: BeaconPylon (2x2x12 m)
    list.push_back({9, "BeaconPylon", "Transit", 1.0f, 1.0f, 12.0f, kMatHullPlate, true, {
        {0.0f, 0.0f, -1.0f, 0.8f, 1.1f, 1.1f, kMatStone, kBoxChamfer},
        {0.0f, 0.0f, 0.8f, 9.0f, 0.75f, 0.75f, kMatHullPlate, kBoxChamfer},
        {0.0f, 0.0f, 9.0f, 12.0f, 0.35f, 0.35f, kMatCladding, kBoxEmissive},
    }});

    // 10: SignBoard (6x0.4x3 m)
    list.push_back({10, "SignBoard", "Utility", 3.0f, 0.25f, 3.0f, kMatPaver, true, {
        {-2.3f, 0.0f, 0.0f, 3.0f, 0.2f, 0.2f, kMatHullPlate, kBoxChamfer},
        {2.3f, 0.0f, 0.0f, 3.0f, 0.2f, 0.2f, kMatHullPlate, kBoxChamfer},
        {0.0f, 0.0f, 1.1f, 2.9f, 2.8f, 0.14f, kMatPaver, kBoxChamfer},
        {0.0f, -0.15f, 2.55f, 2.80f, 2.6f, 0.04f, kMatCladding, kBoxEmissive},
    }});

    // 11: ParkPlanter (6x6x1 m)
    list.push_back({11, "ParkPlanter", "Decor", 3.0f, 3.0f, 1.0f, kMatLawn, false, {
        {0.0f, 0.0f, -0.5f, 0.65f, 3.0f, 3.0f, kMatStone, kBoxChamfer},
        {0.0f, 0.0f, 0.65f, 1.0f, 2.65f, 2.65f, kMatLawn, kBoxSolid},
        {0.0f, 0.0f, 1.0f, 3.2f, 0.22f, 0.22f, kMatBrick, kBoxSolid},
        {0.0f, 0.0f, 3.0f, 5.2f, 1.45f, 1.45f, kMatLawn, kBoxChamfer},
    }});

    return list;
}

}  // namespace

const std::vector<PrefabDesc>& allPrefabs() {
    static const std::vector<PrefabDesc> kPrefabs = makePrefabs();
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
        WorldBox wb;
        wb.cx = double(s.x) + lx * c - lz * sn;
        wb.cz = double(s.z) + lx * sn + lz * c;
        wb.bottom = double(s.y) + double(lb.bottom) * scale;
        wb.top = double(s.y) + double(lb.top) * scale;
        wb.halfW = double(lb.halfW) * scale;
        wb.halfD = double(lb.halfD) * scale;
        wb.cosYaw = c;
        wb.sinYaw = sn;
        wb.material = (overrideMat && lb.material == desc->defaultMaterial && !(lb.flags & (kBoxGlass | kBoxEmissive)))
                          ? s.material
                          : lb.material;
        wb.flags = lb.flags;
        wb.colorRgba = s.colorRgba;
        wb.structureId = s.id;
        out.push_back(wb);
    }
    return out;
}

}  // namespace wx::build
