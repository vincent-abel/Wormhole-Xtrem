// Parcel local tangent coordinate frames, claim/structure validation, and OBB collision queries.
// Pure C++20 (lives in wx_core) with no graphics dependency.
#pragma once
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "build/prefabs.h"
#include "core/math.h"
#include "planet/collision.h"
#include "planet/terrain.h"
#include "world/types.h"

namespace wx::build {

struct ParcelFrame {
    dvec3 originKm;
    dvec3 east;
    dvec3 up;
    dvec3 north;
    double planetRadiusKm = 0.0;
};

ParcelFrame makeParcelFrame(const Terrain& terrain, const dvec3& anchorDir, double anchorHeightKm);
dvec3 parcelToWorldKm(const ParcelFrame& frame, const dvec3& metres);
dvec3 worldKmToParcel(const ParcelFrame& frame, const dvec3& relPlanetKm);

ActionError validateParcelClaim(const Terrain& terrain, const ParcelRecord& candidate,
                                const std::vector<ParcelRecord>& existing, std::string& reason);

ActionError validateStructurePlacement(const ParcelRecord& parcel, const std::vector<StructureRecord>& existing,
                                       const StructureRecord& candidate, uint64_t requesterId, std::string& reason);

class ParcelCollision {
public:
    ParcelCollision() = default;
    explicit ParcelCollision(const std::vector<StructureRecord>& structures);

    void setStructures(const std::vector<StructureRecord>& structures);

    static constexpr double kStepM = 0.6;

    double floorUnder(double x, double z, double feetY) const;
    dvec3 pushWalkerOut(dvec3 pos, double radius) const;
    bool pushBallOut(dvec3& centre, double radius, dvec3* normal = nullptr) const;
    dvec3 moveBody(const dvec3& from, const dvec3& to, const std::vector<BodyBall>& balls,
                   bool* hit = nullptr, dvec3* normal = nullptr) const;
    double freeFraction(const dvec3& from, const dvec3& to, double radius) const;
    double highestWithin(double x, double z, double radius) const;

    bool raycast(const dvec3& origin, const dvec3& dir, double maxDist,
                 double& outT, dvec3& outNormal, StructureId* outHitId = nullptr) const;

    size_t boxCount() const { return boxes_.size(); }

private:
    template <typename Fn>
    void forBoxesNear(double x, double z, double reach, Fn&& fn) const;

    std::vector<WorldBox> boxes_;
    std::unordered_map<uint64_t, std::vector<uint32_t>> cells_;
};

}  // namespace wx::build
