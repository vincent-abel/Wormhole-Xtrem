// Camera-raycasted, grid-snapped modular placement preview and validation.
// Pure C++20 (lives in wx_core) with no graphics dependency.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "build/parcel.h"
#include "core/math.h"
#include "world/types.h"

namespace wx::build {

struct PlacementOptions {
    float gridSnapM = 0.5f;
    float yawStepRad = float(kPi / 12.0);  // 15 deg
    double maxRangeM = 80.0;
};

struct PlacementPreview {
    StructureRecord candidate;
    bool valid = false;
    ActionError error = ActionError::Ok;
    std::string reason;
};

PlacementPreview computePlacement(const ParcelRecord& parcel, const std::vector<StructureRecord>& existing,
                                  const ParcelCollision& collision, const dvec3& rayOriginM, const dvec3& rayDir,
                                  uint16_t prefabId, float rawYawRad, uint8_t material, uint32_t colorRgba,
                                  uint64_t requesterId, const PlacementOptions& opts = {});

}  // namespace wx::build
