// Catalogue of modular player-buildable prefabs (12 architectural & utility modules), read from
// data/prefabs/build.wxprefab (embedded at build time, see model/build_catalog.h).
// Pure C++20 (lives in wx_core) with no graphics dependency.
#pragma once
#include <cstdint>
#include <cstring>
#include <vector>

#include "world/arch_shape.h"
#include "world/types.h"

namespace wx::build {

enum class OutpostStyle : uint8_t {
    Orbital = 0,
    Frontier = 1,
    Monolith = 2,
};

inline constexpr size_t kOutpostStyleCount = 3;

inline bool isValidOutpostStyle(uint8_t raw) { return raw < kOutpostStyleCount; }

inline OutpostStyle sanitizeOutpostStyle(uint8_t raw) {
    return raw < kOutpostStyleCount ? OutpostStyle(raw) : OutpostStyle::Orbital;
}

inline OutpostStyle nextOutpostStyle(OutpostStyle style) {
    return OutpostStyle((size_t(sanitizeOutpostStyle(uint8_t(style))) + 1) % kOutpostStyleCount);
}

inline const char* outpostStyleSlug(OutpostStyle style) {
    switch (style) {
        case OutpostStyle::Orbital: return "orbital";
        case OutpostStyle::Frontier: return "frontier";
        case OutpostStyle::Monolith: return "monolith";
    }
    return "orbital";
}

inline const char* outpostStyleName(OutpostStyle style) {
    switch (style) {
        case OutpostStyle::Orbital: return "Orbital Clean";
        case OutpostStyle::Frontier: return "Frontier Composite";
        case OutpostStyle::Monolith: return "Basalt Monolith";
    }
    return "Orbital Clean";
}

inline bool parseOutpostStyle(const char* name, OutpostStyle& out) {
    if (!name) return false;
    if (std::strcmp(name, "orbital") == 0) {
        out = OutpostStyle::Orbital;
        return true;
    }
    if (std::strcmp(name, "frontier") == 0) {
        out = OutpostStyle::Frontier;
        return true;
    }
    if (std::strcmp(name, "monolith") == 0) {
        out = OutpostStyle::Monolith;
        return true;
    }
    return false;
}

// Material indices matching wx::BuiltLayer (src/render/ground_textures.h).
constexpr uint8_t kMatHullPlate = 0;
constexpr uint8_t kMatConcrete = 1;
constexpr uint8_t kMatBrick = 2;
constexpr uint8_t kMatStone = 3;
constexpr uint8_t kMatAsphalt = 4;
constexpr uint8_t kMatPaver = 5;
constexpr uint8_t kMatCladding = 6;
constexpr uint8_t kMatRoofGravel = 7;
constexpr uint8_t kMatLawn = 8;

enum BoxFlags : uint8_t {
    kBoxSolid = 0,
    kBoxGlass = 1u << 0,
    kBoxEmissive = 1u << 1,
    kBoxChamfer = 1u << 2,
    kBoxFoliage = 1u << 3,
    kBoxMarkings = 1u << 4,
};

struct LocalBox {
    float x = 0.0f, z = 0.0f;
    float bottom = 0.0f, top = 1.0f;
    float halfW = 1.0f, halfD = 1.0f;
    uint8_t material = kMatConcrete;
    uint8_t flags = kBoxSolid;
    ArchShape shape = ArchShape::BevelBox;
    float yaw = 0.0f;
    uint32_t tintRgba = 0xFFFFFFFFu;
    bool visualOnly = false;
};

struct PrefabDesc {
    uint16_t id = 0;
    const char* name = "";
    const char* category = "";
    float halfW = 1.0f, halfD = 1.0f, height = 1.0f;
    uint8_t defaultMaterial = kMatConcrete;
    bool emissive = false;
    std::vector<LocalBox> boxes;
};

struct WorldBox {
    double cx = 0.0, cz = 0.0;
    double bottom = 0.0, top = 1.0;
    double halfW = 1.0, halfD = 1.0;
    double cosYaw = 1.0, sinYaw = 0.0;
    uint8_t material = kMatConcrete;
    uint8_t flags = kBoxSolid;
    ArchShape shape = ArchShape::BevelBox;
    bool visualOnly = false;
    uint32_t colorRgba = 0xFFFFFFFFu;
    StructureId structureId = 0;
};

const std::vector<PrefabDesc>& allPrefabs();
const PrefabDesc* getPrefab(uint16_t id);
std::vector<WorldBox> structureBoxes(const StructureRecord& s);

}  // namespace wx::build
