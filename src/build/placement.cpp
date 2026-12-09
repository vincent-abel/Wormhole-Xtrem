#include "build/placement.h"

#include <cmath>

#include "build/prefabs.h"

namespace wx::build {

namespace {

float snapValue(double v, float step) {
    if (step <= 1e-6f) return float(v);
    return float(std::round(v / double(step)) * double(step));
}

}  // namespace

PlacementPreview computePlacement(const ParcelRecord& parcel, const std::vector<StructureRecord>& existing,
                                  const ParcelCollision& collision, const dvec3& rayOriginM, const dvec3& rayDir,
                                  uint16_t prefabId, float rawYawRad, uint8_t material, uint32_t colorRgba,
                                  uint64_t requesterId, const PlacementOptions& opts) {
    PlacementPreview preview;
    const PrefabDesc* desc = getPrefab(prefabId);
    if (!desc) {
        preview.error = ActionError::InvalidArgument;
        preview.reason = "unknown prefab";
        return preview;
    }

    const dvec3 dir = (length(rayDir) > 1e-9) ? normalize(rayDir) : dvec3{0, -1, 0};

    double bestT = opts.maxRangeM + 1.0;
    dvec3 hitPos = rayOriginM + dir * std::min(16.0, opts.maxRangeM);
    dvec3 hitNormal{0, 1, 0};
    bool hasHit = false;

    double boxT = 0.0;
    dvec3 boxN;
    if (collision.raycast(rayOriginM, dir, opts.maxRangeM, boxT, boxN)) {
        bestT = boxT;
        hitPos = rayOriginM + dir * boxT;
        hitNormal = boxN;
        hasHit = true;
    }

    if (dir.y < -1e-4 && rayOriginM.y >= 0.0) {
        const double groundT = -rayOriginM.y / dir.y;
        if (groundT > 0.0 && groundT <= opts.maxRangeM && groundT < bestT) {
            hitPos = rayOriginM + dir * groundT;
            hitPos.y = 0.0;
            hitNormal = {0, 1, 0};
            hasHit = true;
        }
    }

    if (!hasHit) {
        hitPos = rayOriginM + dir * std::min(16.0, opts.maxRangeM);
        hitPos.y = std::max(0.0, collision.floorUnder(hitPos.x, hitPos.z, hitPos.y));
    } else if (hitNormal.y <= 0.5 && std::fabs(hitNormal.y) < 0.5) {
        // Side wall hit: offset slightly along face normal so the placed box clears the wall cleanly.
        hitPos.x += hitNormal.x * double(desc->halfD);
        hitPos.z += hitNormal.z * double(desc->halfD);
        hitPos.y = collision.floorUnder(hitPos.x, hitPos.z, hitPos.y);
    }

    StructureRecord s;
    s.parcelId = parcel.id;
    s.prefabId = prefabId;
    s.x = snapValue(hitPos.x, opts.gridSnapM);
    s.y = float(std::round(hitPos.y * 100.0) / 100.0);
    s.z = snapValue(hitPos.z, opts.gridSnapM);
    s.yaw = snapValue(double(rawYawRad), opts.yawStepRad);
    s.scale = 1.0f;
    s.material = (material < kBuiltMaterialCount) ? material : desc->defaultMaterial;
    s.colorRgba = colorRgba;
    s.ownerId = requesterId;

    preview.candidate = s;
    preview.error = validateStructurePlacement(parcel, existing, s, requesterId, preview.reason);
    preview.valid = (preview.error == ActionError::Ok);
    return preview;
}

}  // namespace wx::build
