// Building on parcels (game/builder.h).
#include "game/builder.h"

#include <algorithm>
#include <cmath>

#include "build/prefabs.h"
#include "core/format.h"
#include "world/resources.h"

namespace wx {

// ---- The parcels of the world followed ---------------------------------------------------------

bool Builder::follow(int planetIndex) {
    if (planetIndex == planet_) return false;
    clear();
    planet_ = planetIndex;
    return true;
}

void Builder::clear() {
    records_.clear();
    structures_.clear();
    parcels_.clear();
    building_ = false;
    preview_.reset();
    buildParcel_ = -1;
    planet_ = -1;
    ++version_;
}

void Builder::replace(std::vector<ParcelRecord> parcels, std::vector<StructureRecord> structures, const BuildSituation& at) {
    records_ = std::move(parcels);
    structures_ = std::move(structures);
    for (const ParcelRecord& p : records_) nextLocalParcelId_ = std::max(nextLocalParcelId_, p.id + 1);
    for (const StructureRecord& s : structures_) nextLocalStructId_ = std::max(nextLocalStructId_, s.id + 1);
    rebuild(at);
}

bool Builder::addParcel(const ParcelRecord& parcel) {
    if (std::any_of(records_.begin(), records_.end(), [&](const ParcelRecord& p) { return p.id == parcel.id; })) return false;
    records_.push_back(parcel);
    return true;
}

bool Builder::updateParcelStyle(ParcelId parcelId, uint8_t style) {
    const uint8_t clean = uint8_t(build::sanitizeOutpostStyle(style));
    for (ParcelRecord& p : records_) {
        if (p.id == parcelId) {
            if (p.style == clean) return false;
            p.style = clean;
            return true;
        }
    }
    return false;
}

bool Builder::addStructure(const StructureRecord& structure) {
    if (std::any_of(structures_.begin(), structures_.end(), [&](const StructureRecord& s) { return s.id == structure.id; })) return false;
    structures_.push_back(structure);
    return true;
}

const StructureRecord* Builder::structure(StructureId id) const {
    const auto it = std::find_if(structures_.begin(), structures_.end(), [&](const StructureRecord& s) { return s.id == id; });
    return it == structures_.end() ? nullptr : &*it;
}

bool Builder::removeStructure(StructureId id) {
    return std::erase_if(structures_, [&](const StructureRecord& s) { return s.id == id; }) > 0;
}

void Builder::refresh(const BuildSituation& at) {
    rebuild(at);
    if (building_) updatePreview(at);
}

void Builder::rebuild(const BuildSituation& at) {
    parcels_.clear();
    ++version_;
    if (!at.terrain) return;
    for (const ParcelRecord& pr : records_) {
        ActiveParcel ap;
        ap.record = pr;
        ap.bodyFrame = build::makeParcelFrame(*at.terrain, pr.anchorDir, pr.anchorHeightKm);
        ap.frame = ap.bodyFrame;
        for (const StructureRecord& sr : structures_) {
            if (sr.parcelId == pr.id) ap.structures.push_back(sr);
        }
        ap.collision.setStructures(ap.structures);
        parcels_.push_back(std::move(ap));
    }
    turn(at.spin);
}

// The parcels are anchored to the ground, which turns.
void Builder::turn(const Quat& spin) {
    for (ActiveParcel& ap : parcels_) {
        ap.frame = ap.bodyFrame;
        ap.frame.originKm = spin.rotate(ap.bodyFrame.originKm);
        ap.frame.east = spin.rotate(ap.bodyFrame.east);
        ap.frame.up = spin.rotate(ap.bodyFrame.up);
        ap.frame.north = spin.rotate(ap.bodyFrame.north);
    }
}

dvec3 Builder::toParcel(const ActiveParcel& parcel, const dvec3& v) const {
    return {dot(v, parcel.frame.east), dot(v, parcel.frame.up), dot(v, parcel.frame.north)};
}

// ---- Claiming ----------------------------------------------------------------------------------

void Builder::claim(const std::string& title, const BuildSituation& at) {
    if (!at.nearWorld || (!at.onFoot && !at.landed)) {
        host_.notify("Land or step on foot before claiming a parcel");
        return;
    }
    if (!at.terrain || !at.terrain->solid()) {
        host_.notify("Cannot claim parcel: no solid surface");
        return;
    }
    // Anchored to the ground under the feet, in the planet's own frame.
    const dvec3 anchorDir = at.spin.conjugate().rotate(normalize(at.relKm));
    ParcelRecord cand;
    cand.planet = at.planet;
    cand.ownerId = at.ownerId;
    cand.ownerName = at.playerName;
    cand.title = title.empty() ? (at.playerName + " Outpost") : title.substr(0, kMaxTitleLen);
    cand.anchorDir = anchorDir;
    cand.anchorHeightKm = at.terrain->surfaceHeight(anchorDir);
    cand.radiusM = kDefaultParcelRadiusM;
    cand.flags = kParcelPublicVisit;
    cand.style = uint8_t(defaultStyle_);

    std::string reason;
    if (build::validateParcelClaim(*at.terrain, cand, records_, reason) != ActionError::Ok) {
        host_.notify("Cannot claim parcel: " + reason);
        return;
    }
    if (host_.online()) {
        host_.requestParcel(cand);
        host_.notify("Claiming parcel: " + cand.title);
    } else {
        cand.id = nextLocalParcelId_++;
        records_.push_back(cand);
        rebuild(at);
        host_.changed();
        host_.notify("Parcel claimed: " + cand.title + "  -  K to build");
    }
}

// ---- Build mode --------------------------------------------------------------------------------

void Builder::toggleBuilding(const BuildSituation& at) {
    if (building_) {
        stopBuilding();
        return;
    }
    if (parcels_.empty()) {
        host_.notify("No parcel here - press " + host_.keyName(Action::ClaimParcel) + " to claim a parcel first");
        return;
    }
    building_ = true;
    updatePreview(at);
    if (buildParcel_ < 0) {
        stopBuilding();
        host_.notify("Move inside an owned parcel to build (" + host_.keyName(Action::ClaimParcel) + " to claim)");
    }
}

void Builder::stopBuilding() {
    building_ = false;
    preview_.reset();
}

// The preview is on the nearest parcel the player may build on, where the aim meets it.
void Builder::updatePreview(const BuildSituation& at) {
    preview_.reset();
    buildParcel_ = -1;
    if (!building_ || !at.onFoot || !at.nearWorld) return;
    double bestDist = 1e30;
    for (size_t i = 0; i < parcels_.size(); ++i) {
        const ActiveParcel& ap = parcels_[i];
        const bool canBuild = ap.record.ownerId == at.ownerId || (ap.record.flags & kParcelCommunityBuild) != 0;
        if (!canBuild) continue;
        const dvec3 m = build::worldKmToParcel(ap.frame, at.relKm);
        const double d = std::hypot(m.x, m.z);
        if (d <= double(ap.record.radiusM) + 40.0 && d < bestDist) {
            bestDist = d;
            buildParcel_ = int(i);
        }
    }
    if (buildParcel_ < 0) return;
    const ActiveParcel& ap = parcels_[size_t(buildParcel_)];
    preview_ = build::computePlacement(ap.record, ap.structures, ap.collision, build::worldKmToParcel(ap.frame, at.relKm), toParcel(ap, at.aim),
                                       prefab_, yaw_, material_, 0xFFFFFFFFu, at.ownerId);
}

// The one place that decides whether a placement goes ahead.
bool Builder::mayPlace(const build::PlacementPreview& preview, std::string& why) const {
    if (!preview.valid) {
        why = preview.reason;
        return false;
    }
    const double cost = moduleCost(preview.candidate.prefabId);
    if (cost > host_.materials()) {
        why = fmt("it takes %.0f materials, the hold has %.0f", cost, std::floor(host_.materials()));
        return false;
    }
    return true;
}

void Builder::place(const BuildSituation& at) {
    updatePreview(at);
    if (!preview_ || buildParcel_ < 0) return;
    std::string why;
    if (!mayPlace(*preview_, why)) {
        host_.notify("Cannot place: " + why);
        return;
    }
    if (host_.online()) {
        host_.requestPlacement(at.planet, preview_->candidate);
    } else {
        StructureRecord s = preview_->candidate;
        s.id = nextLocalStructId_++;
        s.ownerId = at.ownerId;
        structures_.push_back(s);
        host_.useMaterials(moduleCost(s.prefabId));
        rebuild(at);
        host_.changed();
        updatePreview(at);
    }
    host_.sound(Sound::Click);
}

void Builder::removeAimed(const BuildSituation& at) {
    if (!building_ || !at.onFoot || buildParcel_ < 0 || buildParcel_ >= int(parcels_.size()) || !at.nearWorld) return;
    const ActiveParcel& ap = parcels_[size_t(buildParcel_)];
    const dvec3 rayOriginM = build::worldKmToParcel(ap.frame, at.relKm);
    const dvec3 rayDirLocal = normalize(toParcel(ap, at.aim));
    double hitT = 0.0;
    dvec3 hitN;
    StructureId hitId = 0;
    if (!ap.collision.raycast(rayOriginM, rayDirLocal, 80.0, hitT, hitN, &hitId) || hitId == 0) {
        host_.notify("No structure aimed");
        return;
    }
    if (host_.online()) {
        host_.requestRemoval(at.planet, hitId);
        host_.sound(Sound::Click);
        return;
    }
    auto it = std::find_if(structures_.begin(), structures_.end(), [&](const StructureRecord& s) { return s.id == hitId; });
    if (it != structures_.end() && (it->ownerId == at.ownerId || ap.record.ownerId == at.ownerId)) {
        host_.useMaterials(-moduleRefund(it->prefabId));
        structures_.erase(it);
        rebuild(at);
        host_.changed();
        updatePreview(at);
        host_.sound(Sound::Click);
    } else {
        host_.notify("Cannot remove structure");
    }
}

void Builder::selectPrefab(uint16_t prefab) {
    prefab_ = prefab;
    if (const auto* pd = build::getPrefab(prefab_)) material_ = pd->defaultMaterial;
}

void Builder::stepPrefab(int step) { selectPrefab(uint16_t((int(prefab_) + step + kPrefabCount) % kPrefabCount)); }

void Builder::turnPrefab(int steps) { yaw_ += float(steps) * float(kPi / 12.0); }

void Builder::nextMaterial() { material_ = uint8_t((material_ + 1) % kBuiltMaterialCount); }

build::OutpostStyle Builder::activeStyle() const {
    if (buildParcel_ >= 0 && buildParcel_ < int(parcels_.size())) {
        return build::sanitizeOutpostStyle(parcels_[size_t(buildParcel_)].record.style);
    }
    return defaultStyle_;
}

void Builder::nextStyle(const BuildSituation& at) {
    if (!building_ || !at.onFoot || !at.nearWorld) return;
    if (buildParcel_ < 0 || buildParcel_ >= int(parcels_.size())) return;
    ActiveParcel& ap = parcels_[size_t(buildParcel_)];
    if (ap.record.ownerId != at.ownerId) {
        host_.notify("Only the parcel owner can change its outpost style");
        return;
    }
    const build::OutpostStyle next = build::nextOutpostStyle(build::sanitizeOutpostStyle(ap.record.style));
    defaultStyle_ = next;
    const uint8_t nextRaw = uint8_t(next);
    ap.record.style = nextRaw;
    for (ParcelRecord& pr : records_) {
        if (pr.id == ap.record.id) {
            pr.style = nextRaw;
            break;
        }
    }
    ++version_;
    if (host_.online()) {
        host_.requestParcelStyle(at.planet, ap.record.id, nextRaw);
    } else {
        host_.changed();
    }
    host_.sound(Sound::Click);
    host_.notify(std::string("Outpost style: ") + build::outpostStyleName(next));
}

const build::PlacementPreview* Builder::ghost(size_t parcel) const {
    return building_ && int(parcel) == buildParcel_ && preview_ ? &*preview_ : nullptr;
}

}  // namespace wx
