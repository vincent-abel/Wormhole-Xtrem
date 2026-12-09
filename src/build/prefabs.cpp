#include "build/prefabs.h"

#include <algorithm>
#include <cmath>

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

std::vector<PrefabDesc> makePrefabs() {
    std::vector<PrefabDesc> list;
    list.reserve(kPrefabCount);

    constexpr uint32_t kCeramicWhite = 0xF4F7FCFFu;
    constexpr uint32_t kTitanium = 0xC6D2E0FFu;
    constexpr uint32_t kSlateBase = 0x5D6775FFu;
    constexpr uint32_t kDarkPad = 0x3D4654FFu;
    constexpr uint32_t kCyanGlass = 0xA8DCFFFFu;
    constexpr uint32_t kCyanGlow = 0x56EEFFFFu;
    constexpr uint32_t kBarkBrown = 0x6E4C37FFu;
    constexpr uint32_t kLushGreen = 0x42924BFFu;

    // 0: FoundationSlab (8x8x0.5 m)
    list.push_back({0, "FoundationSlab", "Structure", 4.0f, 4.0f, 0.5f, kMatConcrete, false, {
        {0.0f, 0.0f, -1.5f, 0.12f, 4.0f, 4.0f, kMatStone, kBoxChamfer, ArchShape::BevelBox, 0.0f, kSlateBase},
        {0.0f, 0.0f, 0.12f, 0.50f, 3.96f, 3.96f, kMatConcrete, kBoxChamfer, ArchShape::BevelBox, 0.0f, kCeramicWhite},
        {0.0f, 3.93f, 0.22f, 0.36f, 3.2f, 0.06f, kMatCladding, kBoxEmissive, ArchShape::BevelBox, 0.0f, kCyanGlow, true},
    }});

    // 1: WallSolid (8x0.5x4 m)
    list.push_back({1, "WallSolid", "Structure", 4.0f, 0.25f, 4.0f, kMatStone, false, {
        {0.0f, 0.0f, 0.0f, 0.35f, 4.0f, 0.28f, kMatStone, kBoxChamfer, ArchShape::BevelBox, 0.0f, kSlateBase},
        {0.0f, 0.0f, 0.35f, 4.0f, 4.0f, 0.25f, kMatStone, kBoxChamfer, ArchShape::BevelBox, 0.0f, kCeramicWhite},
        {-2.6f, 0.0f, 0.35f, 3.85f, 0.22f, 0.30f, kMatHullPlate, kBoxChamfer, ArchShape::BevelBox, 0.0f, kTitanium, true},
        { 0.0f, 0.0f, 0.35f, 3.85f, 0.22f, 0.30f, kMatHullPlate, kBoxChamfer, ArchShape::BevelBox, 0.0f, kTitanium, true},
        { 2.6f, 0.0f, 0.35f, 3.85f, 0.22f, 0.30f, kMatHullPlate, kBoxChamfer, ArchShape::BevelBox, 0.0f, kTitanium, true},
    }});

    // 2: WallWindow (8x0.5x4 m)
    list.push_back({2, "WallWindow", "Structure", 4.0f, 0.25f, 4.0f, kMatCladding, false, {
        {-3.1f, 0.0f, 0.0f, 4.0f, 0.9f, 0.25f, kMatCladding, kBoxChamfer, ArchShape::BevelBox, 0.0f, kCeramicWhite},
        { 3.1f, 0.0f, 0.0f, 4.0f, 0.9f, 0.25f, kMatCladding, kBoxChamfer, ArchShape::BevelBox, 0.0f, kCeramicWhite},
        { 0.0f, 0.0f, 0.0f, 0.9f, 2.2f, 0.25f, kMatStone, kBoxChamfer, ArchShape::BevelBox, 0.0f, kSlateBase},
        { 0.0f, 0.0f, 3.2f, 4.0f, 2.2f, 0.25f, kMatCladding, kBoxChamfer, ArchShape::BevelBox, 0.0f, kCeramicWhite},
        { 0.0f, 0.0f, 0.9f, 3.2f, 2.2f, 0.07f, kMatCladding, kBoxGlass, ArchShape::BevelBox, 0.0f, kCyanGlass},
        { 0.0f, 0.0f, 0.9f, 3.2f, 0.14f, 0.16f, kMatHullPlate, kBoxChamfer, ArchShape::Cylinder, 0.0f, kTitanium, true},
    }});

    // 3: Pillar (1x1x4 m)
    list.push_back({3, "Pillar", "Structure", 0.5f, 0.5f, 4.0f, kMatHullPlate, false, {
        {0.0f, 0.0f, 0.0f, 0.38f, 0.62f, 0.62f, kMatStone, kBoxChamfer, ArchShape::TaperBox, 0.0f, kSlateBase},
        {0.0f, 0.0f, 0.38f, 3.65f, 0.46f, 0.46f, kMatHullPlate, kBoxSolid, ArchShape::Cylinder, 0.0f, kCeramicWhite},
        {0.0f, 0.0f, 3.65f, 4.0f, 0.56f, 0.56f, kMatHullPlate, kBoxChamfer, ArchShape::BevelBox, 0.0f, kTitanium},
    }});

    // 4: RoofDeck (8x8x0.4 m)
    list.push_back({4, "RoofDeck", "Structure", 4.0f, 4.0f, 0.4f, kMatRoofGravel, false, {
        {0.0f, 0.0f, 0.0f, 0.32f, 4.0f, 4.0f, kMatCladding, kBoxChamfer, ArchShape::BevelBox, 0.0f, kCeramicWhite},
        {0.0f, 0.0f, 0.32f, 0.40f, 3.72f, 3.72f, kMatRoofGravel, kBoxChamfer, ArchShape::BevelBox, 0.0f, kTitanium},
    }});

    // 5: Ramp (4x8x4 m) - 8 walkable steps ascending +Z + smooth swept side stringers
    {
        std::vector<LocalBox> steps;
        for (int i = 0; i < 8; ++i) {
            const float zCenter = -3.5f + float(i) * 1.0f;
            const float top = 0.5f * float(i + 1);
            steps.push_back({0.0f, zCenter, 0.0f, top, 2.0f, 0.5f, kMatAsphalt, kBoxChamfer, ArchShape::BevelBox,
                             0.0f, kTitanium});
        }
        steps.push_back({-1.9f, 0.0f, 0.0f, 0.35f, 0.1f, 4.0f, kMatStone, kBoxChamfer, ArchShape::BevelBox,
                         0.0f, kSlateBase});
        steps.push_back({ 1.9f, 0.0f, 0.0f, 0.35f, 0.1f, 4.0f, kMatStone, kBoxChamfer, ArchShape::BevelBox,
                         0.0f, kSlateBase});
        steps.push_back({-1.92f, 0.0f, 0.0f, 4.15f, 0.14f, 4.0f, kMatCladding, kBoxChamfer, ArchShape::SlantRoof,
                         0.0f, kCeramicWhite, true});
        steps.push_back({ 1.92f, 0.0f, 0.0f, 4.15f, 0.14f, 4.0f, kMatCladding, kBoxChamfer, ArchShape::SlantRoof,
                         0.0f, kCeramicWhite, true});
        list.push_back({5, "Ramp", "Structure", 2.0f, 4.0f, 4.0f, kMatAsphalt, false, std::move(steps)});
    }

    // 6: HabitatPod (10x10x4.5 m) - domed bio-pod with structural flying arches & panoramic glass
    list.push_back({6, "HabitatPod", "Building", 5.0f, 5.0f, 4.5f, kMatConcrete, false, {
        {0.0f, 0.0f, -1.0f, 0.4f, 5.15f, 5.15f, kMatStone, kBoxChamfer, ArchShape::BevelBox, 0.0f, kSlateBase},
        {0.0f, 0.0f, 0.4f, 3.6f, 4.65f, 4.65f, kMatConcrete, kBoxChamfer, ArchShape::BevelBox, 0.0f, kCeramicWhite},
        {0.0f, -4.68f, 1.15f, 2.95f, 3.45f, 0.07f, kMatCladding, kBoxGlass, ArchShape::BevelBox, 0.0f, kCyanGlass},
        {0.0f,  4.68f, 1.15f, 2.95f, 3.45f, 0.07f, kMatCladding, kBoxGlass, ArchShape::BevelBox, 0.0f, kCyanGlass},
        {-4.68f, 0.0f, 1.15f, 2.95f, 0.07f, 3.45f, kMatCladding, kBoxGlass, ArchShape::BevelBox, 0.0f, kCyanGlass, true},
        { 4.68f, 0.0f, 1.15f, 2.95f, 0.07f, 3.45f, kMatCladding, kBoxGlass, ArchShape::BevelBox, 0.0f, kCyanGlass, true},
        {0.0f, 0.0f, 3.6f, 4.1f, 4.9f, 4.9f, kMatCladding, kBoxChamfer, ArchShape::TaperBox, 0.0f, kTitanium},
        {0.0f, 0.0f, 4.1f, 6.2f, 3.4f, 3.4f, kMatCladding, kBoxGlass, ArchShape::Dome, 0.0f, kCyanGlass, true},
        {0.0f, 0.0f, 0.4f, 4.6f, 5.2f, 0.36f, kMatCladding, kBoxChamfer, ArchShape::Arch, 0.0f, kCeramicWhite, true},
        {0.0f, 0.0f, 0.4f, 4.6f, 5.2f, 0.36f, kMatCladding, kBoxChamfer, ArchShape::Arch, 1.5707963f, kCeramicWhite, true},
        {0.0f, 4.82f, 2.98f, 3.16f, 1.6f, 0.14f, kMatHullPlate, kBoxEmissive, ArchShape::BevelBox, 0.0f, kCyanGlow, true},
    }});

    // 7: WatchTower (6x6x18 m) - cylindrical spire, flared glass control crown, dome & radar beacon
    list.push_back({7, "WatchTower", "Building", 3.0f, 3.0f, 18.0f, kMatCladding, true, {
        {0.0f, 0.0f, -1.5f, 0.8f, 3.25f, 3.25f, kMatStone, kBoxChamfer, ArchShape::BevelBox, 0.0f, kSlateBase},
        {0.0f, 0.0f, 0.8f, 5.6f, 2.95f, 2.95f, kMatConcrete, kBoxChamfer, ArchShape::TaperBox, 0.0f, kCeramicWhite},
        {0.0f, 0.0f, 5.6f, 14.0f, 1.95f, 1.95f, kMatConcrete, kBoxSolid, ArchShape::Cylinder, 0.0f, kCeramicWhite},
        {-2.05f, 0.0f, 5.6f, 13.8f, 0.28f, 0.45f, kMatHullPlate, kBoxChamfer, ArchShape::BevelBox, 0.0f, kTitanium, true},
        { 2.05f, 0.0f, 5.6f, 13.8f, 0.28f, 0.45f, kMatHullPlate, kBoxChamfer, ArchShape::BevelBox, 0.0f, kTitanium, true},
        {0.0f, 0.0f, 14.0f, 14.6f, 3.05f, 3.05f, kMatCladding, kBoxSolid, ArchShape::Cylinder, 0.0f, kTitanium},
        {0.0f, 0.0f, 14.6f, 17.2f, 2.75f, 2.75f, kMatCladding, kBoxGlass, ArchShape::Cylinder, 0.0f, kCyanGlass},
        {0.0f, 0.0f, 17.2f, 18.5f, 2.90f, 2.90f, kMatCladding, kBoxSolid, ArchShape::Dome, 0.0f, kCeramicWhite},
        {0.0f, 0.0f, 18.5f, 20.6f, 0.24f, 0.24f, kMatHullPlate, kBoxSolid, ArchShape::Cylinder, 0.0f, kTitanium, true},
        {0.0f, 0.0f, 20.6f, 21.8f, 0.36f, 0.36f, kMatHullPlate, kBoxEmissive, ArchShape::Cone, 0.0f, kCyanGlow},
    }});

    // 8: LandingPad (32x32x1 m) - chamfered composite pad with H/circle markings & corner guide pylons
    list.push_back({8, "LandingPad", "Transit", 16.0f, 16.0f, 1.0f, kMatAsphalt, true, {
        {0.0f, 0.0f, -2.0f, 0.7f, 16.0f, 16.0f, kMatStone, kBoxChamfer, ArchShape::BevelBox, 0.0f, kSlateBase},
        {0.0f, 0.0f, 0.7f, 1.0f, 15.2f, 15.2f, kMatAsphalt, kBoxChamfer | kBoxMarkings, ArchShape::BevelBox, 0.0f, kDarkPad},
        {-14.8f, -14.8f, 1.0f, 1.45f, 0.58f, 0.58f, kMatHullPlate, kBoxSolid, ArchShape::Cylinder, 0.0f, kTitanium},
        { 14.8f, -14.8f, 1.0f, 1.45f, 0.58f, 0.58f, kMatHullPlate, kBoxSolid, ArchShape::Cylinder, 0.0f, kTitanium},
        {-14.8f,  14.8f, 1.0f, 1.45f, 0.58f, 0.58f, kMatHullPlate, kBoxSolid, ArchShape::Cylinder, 0.0f, kTitanium},
        { 14.8f,  14.8f, 1.0f, 1.45f, 0.58f, 0.58f, kMatHullPlate, kBoxSolid, ArchShape::Cylinder, 0.0f, kTitanium},
        {-14.8f, -14.8f, 1.45f, 1.85f, 0.38f, 0.38f, kMatHullPlate, kBoxEmissive, ArchShape::Dome, 0.0f, kCyanGlow, true},
        { 14.8f, -14.8f, 1.45f, 1.85f, 0.38f, 0.38f, kMatHullPlate, kBoxEmissive, ArchShape::Dome, 0.0f, kCyanGlow, true},
        {-14.8f,  14.8f, 1.45f, 1.85f, 0.38f, 0.38f, kMatHullPlate, kBoxEmissive, ArchShape::Dome, 0.0f, kCyanGlow, true},
        { 14.8f,  14.8f, 1.45f, 1.85f, 0.38f, 0.38f, kMatHullPlate, kBoxEmissive, ArchShape::Dome, 0.0f, kCyanGlow, true},
    }});

    // 9: BeaconPylon (2x2x12 m) - tapered obelisk crowned by open arch + glowing core
    list.push_back({9, "BeaconPylon", "Transit", 1.0f, 1.0f, 12.0f, kMatHullPlate, true, {
        {0.0f, 0.0f, -1.0f, 0.8f, 1.25f, 1.25f, kMatStone, kBoxChamfer, ArchShape::BevelBox, 0.0f, kSlateBase},
        {0.0f, 0.0f, 0.8f, 9.2f, 0.85f, 0.85f, kMatHullPlate, kBoxChamfer, ArchShape::TaperBox, 0.0f, kCeramicWhite},
        {0.0f, 0.0f, 9.2f, 12.2f, 1.15f, 0.36f, kMatCladding, kBoxChamfer, ArchShape::Arch, 0.0f, kTitanium, true},
        {0.0f, 0.0f, 9.3f, 11.7f, 0.30f, 0.30f, kMatCladding, kBoxEmissive, ArchShape::Cylinder, 0.0f, kCyanGlow},
    }});

    // 10: SignBoard (6x0.4x3 m)
    list.push_back({10, "SignBoard", "Utility", 3.0f, 0.25f, 3.0f, kMatPaver, true, {
        {-2.3f, 0.0f, 0.0f, 3.0f, 0.18f, 0.18f, kMatHullPlate, kBoxSolid, ArchShape::Cylinder, 0.0f, kTitanium},
        { 2.3f, 0.0f, 0.0f, 3.0f, 0.18f, 0.18f, kMatHullPlate, kBoxSolid, ArchShape::Cylinder, 0.0f, kTitanium},
        { 0.0f, 0.0f, 1.05f, 2.95f, 2.85f, 0.14f, kMatPaver, kBoxChamfer, ArchShape::BevelBox, 0.0f, kDarkPad},
        { 0.0f, -0.15f, 1.25f, 2.75f, 2.60f, 0.04f, kMatCladding, kBoxEmissive, ArchShape::BevelBox, 0.0f, kCyanGlow},
    }});

    // 11: ParkPlanter (6x6x1 m) - cylindrical basin + emerald lawn + tapered trunk + organic foliage crown
    list.push_back({11, "ParkPlanter", "Decor", 3.0f, 3.0f, 1.0f, kMatLawn, false, {
        {0.0f, 0.0f, -0.5f, 0.72f, 3.05f, 3.05f, kMatStone, kBoxSolid, ArchShape::Cylinder, 0.0f, kCeramicWhite},
        {0.0f, 0.0f, 0.72f, 0.96f, 2.72f, 2.72f, kMatLawn, kBoxFoliage, ArchShape::Cylinder, 0.0f, kLushGreen},
        {0.0f, 0.0f, 0.96f, 3.35f, 0.26f, 0.26f, kMatBrick, kBoxSolid, ArchShape::TaperBox, 0.0f, kBarkBrown},
        {0.0f, 0.0f, 2.75f, 5.75f, 2.15f, 2.15f, kMatLawn, kBoxFoliage, ArchShape::Foliage, 0.0f, kLushGreen, true},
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
