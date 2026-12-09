#include "build/parcel.h"

#include <algorithm>
#include <cmath>
#include <unordered_set>

#include "planet/site.h"

namespace wx::build {

namespace {

constexpr double kCellM = 16.0;

uint64_t cellKey(int cx, int cz) { return (uint64_t(uint32_t(cx)) << 32) | uint64_t(uint32_t(cz)); }
int cellOf(double v) { return int(std::floor(v / kCellM)); }

double surfaceDistM(const dvec3& a, const dvec3& b, double radiusKm) {
    return std::acos(clampd(dot(a, b), -1.0, 1.0)) * radiusKm * 1000.0;
}

void toBoxLocal(const WorldBox& b, double x, double z, double& lx, double& lz) {
    const double dx = x - b.cx;
    const double dz = z - b.cz;
    lx = dx * b.cosYaw + dz * b.sinYaw;
    lz = -dx * b.sinYaw + dz * b.cosYaw;
}

void toWorldXZ(const WorldBox& b, double lx, double lz, double& wx, double& wz) {
    wx = lx * b.cosYaw - lz * b.sinYaw;
    wz = lx * b.sinYaw + lz * b.cosYaw;
}

bool pushCircleOutOfRectLocal(double& x, double& z, double radius, double halfW, double halfD) {
    const double nx = clampd(x, -halfW, halfW);
    const double nz = clampd(z, -halfD, halfD);
    const double ox = x - nx;
    const double oz = z - nz;
    const double dist2 = ox * ox + oz * oz;
    if (dist2 >= radius * radius) return false;
    if (dist2 > 1e-12) {
        const double dist = std::sqrt(dist2);
        x = nx + ox / dist * radius;
        z = nz + oz / dist * radius;
        return true;
    }
    const double toX = halfW - std::fabs(x);
    const double toZ = halfD - std::fabs(z);
    if (toX < toZ) x = (x < 0 ? -1.0 : 1.0) * (halfW + radius);
    else z = (z < 0 ? -1.0 : 1.0) * (halfD + radius);
    return true;
}

}  // namespace

ParcelFrame makeParcelFrame(const Terrain& terrain, const dvec3& anchorDir, double anchorHeightKm) {
    ParcelFrame f;
    f.up = (length(anchorDir) > 1e-9) ? normalize(anchorDir) : dvec3{0, 1, 0};
    const dvec3 ref = std::fabs(f.up.y) < 0.9 ? dvec3{0, 1, 0} : dvec3{0, 0, 1};
    f.east = normalize(cross(ref, f.up));
    f.north = cross(f.up, f.east);
    f.planetRadiusKm = terrain.radiusKm();
    f.originKm = f.up * (terrain.radiusKm() + anchorHeightKm);
    return f;
}

dvec3 parcelToWorldKm(const ParcelFrame& frame, const dvec3& metres) {
    const dvec3 km = metres * 0.001;
    return frame.originKm + frame.east * km.x + frame.up * km.y + frame.north * km.z;
}

dvec3 worldKmToParcel(const ParcelFrame& frame, const dvec3& relPlanetKm) {
    const dvec3 d = relPlanetKm - frame.originKm;
    return {dot(d, frame.east) * 1000.0, dot(d, frame.up) * 1000.0, dot(d, frame.north) * 1000.0};
}

ActionError validateParcelClaim(const Terrain& terrain, const ParcelRecord& candidate,
                                const std::vector<ParcelRecord>& existing, std::string& reason) {
    if (!terrain.solid()) {
        reason = "planet has no solid surface";
        return ActionError::InvalidArgument;
    }
    if (candidate.title.empty() || candidate.title.size() > kMaxTitleLen) {
        reason = "invalid parcel title";
        return ActionError::InvalidArgument;
    }
    if (!std::isfinite(candidate.radiusM) || candidate.radiusM < kMinParcelRadiusM || candidate.radiusM > kMaxParcelRadiusM) {
        reason = "parcel radius out of range";
        return ActionError::InvalidArgument;
    }
    if (!std::isfinite(candidate.anchorDir.x) || !std::isfinite(candidate.anchorDir.y) ||
        !std::isfinite(candidate.anchorDir.z) || length(candidate.anchorDir) < 1e-9) {
        reason = "invalid anchor direction";
        return ActionError::InvalidArgument;
    }

    const dvec3 dir = normalize(candidate.anchorDir);
    if (terrain.hasSite()) {
        const double distM = surfaceDistM(dir, terrain.siteDir(), terrain.radiusKm());
        const double minSafeM = kPlazaRadiusM + kGateProtectedMarginM + double(candidate.radiusM);
        if (distM < minSafeM) {
            reason = "too close to gate plaza";
            return ActionError::ProtectedZone;
        }
    }

    for (const ParcelRecord& other : existing) {
        if (other.id == candidate.id && candidate.id != 0) continue;
        if (length(other.anchorDir) < 1e-9) continue;
        const double distM = surfaceDistM(dir, normalize(other.anchorDir), terrain.radiusKm());
        if (distM < double(other.radiusM) + double(candidate.radiusM)) {
            reason = "overlaps an existing parcel";
            return ActionError::Overlap;
        }
    }

    reason = "ok";
    return ActionError::Ok;
}

ActionError validateStructurePlacement(const ParcelRecord& parcel, const std::vector<StructureRecord>& existing,
                                       const StructureRecord& candidate, uint64_t requesterId, std::string& reason) {
    if (parcel.ownerId != requesterId && !(parcel.flags & kParcelCommunityBuild)) {
        reason = "parcel owned by another player";
        return ActionError::PermissionDenied;
    }
    if (!getPrefab(candidate.prefabId) || candidate.material >= kBuiltMaterialCount ||
        !std::isfinite(candidate.x) || !std::isfinite(candidate.y) || !std::isfinite(candidate.z) ||
        !std::isfinite(candidate.yaw) || !std::isfinite(candidate.scale) ||
        candidate.scale < 0.25f || candidate.scale > 4.0f) {
        reason = "invalid structure parameters";
        return ActionError::InvalidArgument;
    }
    if (std::hypot(double(candidate.x), double(candidate.z)) > double(parcel.radiusM) ||
        candidate.y < -16.0f || candidate.y > 512.0f) {
        reason = "outside parcel bounds";
        return ActionError::OutOfBounds;
    }
    if (int(existing.size()) >= kMaxStructuresPerParcel) {
        reason = "parcel structure quota exceeded";
        return ActionError::QuotaExceeded;
    }

    reason = "ok";
    return ActionError::Ok;
}

ParcelCollision::ParcelCollision(const std::vector<StructureRecord>& structures) { setStructures(structures); }

void ParcelCollision::setStructures(const std::vector<StructureRecord>& structures) {
    boxes_.clear();
    cells_.clear();
    for (const StructureRecord& s : structures) {
        for (const WorldBox& wb : structureBoxes(s)) {
            if (wb.visualOnly) continue;
            const uint32_t idx = uint32_t(boxes_.size());
            boxes_.push_back(wb);
            const double rx = wb.halfW * std::fabs(wb.cosYaw) + wb.halfD * std::fabs(wb.sinYaw);
            const double rz = wb.halfW * std::fabs(wb.sinYaw) + wb.halfD * std::fabs(wb.cosYaw);
            for (int cx = cellOf(wb.cx - rx); cx <= cellOf(wb.cx + rx); ++cx) {
                for (int cz = cellOf(wb.cz - rz); cz <= cellOf(wb.cz + rz); ++cz) {
                    cells_[cellKey(cx, cz)].push_back(idx);
                }
            }
        }
    }
}

template <typename Fn>
void ParcelCollision::forBoxesNear(double x, double z, double reach, Fn&& fn) const {
    if (boxes_.empty()) return;
    std::vector<uint32_t> visited;
    visited.reserve(16);
    for (int cx = cellOf(x - reach); cx <= cellOf(x + reach); ++cx) {
        for (int cz = cellOf(z - reach); cz <= cellOf(z + reach); ++cz) {
            const auto it = cells_.find(cellKey(cx, cz));
            if (it == cells_.end()) continue;
            for (uint32_t idx : it->second) {
                if (std::find(visited.begin(), visited.end(), idx) != visited.end()) continue;
                visited.push_back(idx);
                fn(boxes_[idx]);
            }
        }
    }
}

double ParcelCollision::floorUnder(double x, double z, double feetY) const {
    double floor = 0.0;
    forBoxesNear(x, z, 0.0, [&](const WorldBox& b) {
        if (b.top > feetY + kStepM) return;
        double lx = 0, lz = 0;
        toBoxLocal(b, x, z, lx, lz);
        if (std::fabs(lx) <= b.halfW && std::fabs(lz) <= b.halfD) {
            floor = std::max(floor, b.top);
        }
    });
    return floor;
}

dvec3 ParcelCollision::pushWalkerOut(dvec3 pos, double radius) const {
    for (int round = 0; round < 3; ++round) {
        bool moved = false;
        forBoxesNear(pos.x, pos.z, radius, [&](const WorldBox& b) {
            if (b.top <= pos.y + kStepM || b.bottom >= pos.y + 1.8) return;
            double lx = 0, lz = 0;
            toBoxLocal(b, pos.x, pos.z, lx, lz);
            if (pushCircleOutOfRectLocal(lx, lz, radius, b.halfW, b.halfD)) {
                double wx = 0, wz = 0;
                toWorldXZ(b, lx, lz, wx, wz);
                pos.x = b.cx + wx;
                pos.z = b.cz + wz;
                moved = true;
            }
        });
        if (!moved) break;
    }
    return pos;
}

bool ParcelCollision::pushBallOut(dvec3& centre, double radius, dvec3* normal) const {
    bool touched = false;
    auto applyPush = [&](const dvec3& n, double depth) {
        centre += n * depth;
        if (normal) *normal = n;
        touched = true;
    };

    forBoxesNear(centre.x, centre.z, radius, [&](const WorldBox& b) {
        if (centre.y - radius >= b.top || centre.y + radius <= b.bottom) return;
        double lx = 0, lz = 0;
        toBoxLocal(b, centre.x, centre.z, lx, lz);
        const double ly = centre.y;
        const double nx = clampd(lx, -b.halfW, b.halfW);
        const double ny = clampd(ly, b.bottom, b.top);
        const double nz = clampd(lz, -b.halfD, b.halfD);
        const double ox = lx - nx, oy = ly - ny, oz = lz - nz;
        const double dist = std::sqrt(ox * ox + oy * oy + oz * oz);
        if (dist >= radius) return;
        if (dist > 1e-9) {
            double wx = 0, wz = 0;
            toWorldXZ(b, ox / dist, oz / dist, wx, wz);
            applyPush({wx, oy / dist, wz}, radius - dist);
            return;
        }
        const double toX = b.halfW - std::fabs(lx);
        const double toZ = b.halfD - std::fabs(lz);
        const double toTop = b.top - ly;
        const double toBot = ly - b.bottom;
        if (toTop <= toX && toTop <= toZ && toTop <= toBot) {
            applyPush({0, 1, 0}, toTop + radius);
        } else if (toBot <= toX && toBot <= toZ) {
            applyPush({0, -1, 0}, toBot + radius);
        } else if (toX < toZ) {
            double wx = 0, wz = 0;
            toWorldXZ(b, lx < 0 ? -1.0 : 1.0, 0.0, wx, wz);
            applyPush({wx, 0, wz}, toX + radius);
        } else {
            double wx = 0, wz = 0;
            toWorldXZ(b, 0.0, lz < 0 ? -1.0 : 1.0, wx, wz);
            applyPush({wx, 0, wz}, toZ + radius);
        }
    });
    return touched;
}

double ParcelCollision::highestWithin(double x, double z, double radius) const {
    double highest = 0.0;
    forBoxesNear(x, z, radius, [&](const WorldBox& b) {
        double lx = 0, lz = 0;
        toBoxLocal(b, x, z, lx, lz);
        if (std::fabs(lx) <= b.halfW + radius && std::fabs(lz) <= b.halfD + radius) {
            highest = std::max(highest, b.top);
        }
    });
    return highest;
}

double ParcelCollision::freeFraction(const dvec3& from, const dvec3& to, double radius) const {
    const double span = length(to - from);
    const int steps = std::clamp(int(std::ceil(span / std::max(0.5 * radius, 0.25))), 1, 600);
    for (int i = 1; i <= steps; ++i) {
        dvec3 c = from + (to - from) * (double(i) / steps);
        if (pushBallOut(c, radius)) return double(i - 1) / steps;
    }
    return 1.0;
}

dvec3 ParcelCollision::moveBody(const dvec3& from, const dvec3& to, const std::vector<BodyBall>& balls,
                                bool* hit, dvec3* normal) const {
    if (hit) *hit = false;
    if (balls.empty()) return to;
    double smallest = 1e9;
    for (const BodyBall& b : balls) smallest = std::min(smallest, b.radius);
    const double stride = std::max(0.5 * smallest, 0.05);
    const int steps = std::clamp(int(std::ceil(length(to - from) / stride)), 1, 4000);
    const dvec3 delta = (to - from) / double(steps);
    dvec3 pushed;
    dvec3 pos = from;
    for (int i = 0; i < steps; ++i) {
        pos = (i + 1 == steps ? to : from + delta * double(i + 1)) + pushed;
        for (int round = 0; round < 2; ++round) {
            bool moved = false;
            for (const BodyBall& b : balls) {
                dvec3 c = pos + b.offset;
                dvec3 n;
                if (!pushBallOut(c, b.radius, &n)) continue;
                pushed += c - b.offset - pos;
                pos = c - b.offset;
                moved = true;
                if (hit) *hit = true;
                if (normal) *normal = n;
            }
            if (!moved) break;
        }
    }
    return pos;
}

bool ParcelCollision::raycast(const dvec3& origin, const dvec3& dir, double maxDist,
                              double& outT, dvec3& outNormal, StructureId* outHitId) const {
    if (maxDist <= 0.0 || length(dir) < 1e-12) return false;
    const dvec3 d = normalize(dir);
    double bestT = maxDist + 1.0;
    dvec3 bestNormal{0, 1, 0};
    StructureId bestId = 0;
    bool hit = false;

    for (const WorldBox& b : boxes_) {
        double lx = 0, lz = 0;
        toBoxLocal(b, origin.x, origin.z, lx, lz);
        const double ldx = d.x * b.cosYaw + d.z * b.sinYaw;
        const double ldz = -d.x * b.sinYaw + d.z * b.cosYaw;

        const double o[3] = {lx, origin.y, lz};
        const double v[3] = {ldx, d.y, ldz};
        const double lo[3] = {-b.halfW, b.bottom, -b.halfD};
        const double hi[3] = {b.halfW, b.top, b.halfD};

        double tmin = 0.0, tmax = bestT;
        int hitAxis = -1;
        double hitSign = 1.0;
        bool miss = false;
        for (int ax = 0; ax < 3; ++ax) {
            if (std::fabs(v[ax]) < 1e-12) {
                if (o[ax] < lo[ax] || o[ax] > hi[ax]) {
                    miss = true;
                    break;
                }
                continue;
            }
            double t1 = (lo[ax] - o[ax]) / v[ax];
            double t2 = (hi[ax] - o[ax]) / v[ax];
            double s = -1.0;
            if (t1 > t2) {
                std::swap(t1, t2);
                s = 1.0;
            }
            if (t1 > tmin) {
                tmin = t1;
                hitAxis = ax;
                hitSign = s;
            }
            tmax = std::min(tmax, t2);
            if (tmin > tmax) {
                miss = true;
                break;
            }
        }
        if (miss || tmin <= 0.0 || tmin > maxDist || tmin >= bestT || hitAxis < 0) continue;

        bestT = tmin;
        bestId = b.structureId;
        hit = true;
        if (hitAxis == 1) {
            bestNormal = {0.0, hitSign, 0.0};
        } else {
            double wx = 0, wz = 0;
            toWorldXZ(b, hitAxis == 0 ? hitSign : 0.0, hitAxis == 2 ? hitSign : 0.0, wx, wz);
            bestNormal = {wx, 0.0, wz};
        }
    }

    if (!hit) return false;
    outT = bestT;
    outNormal = bestNormal;
    if (outHitId) *outHitId = bestId;
    return true;
}

}  // namespace wx::build
