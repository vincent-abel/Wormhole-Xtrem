// Parcels and the structures built on them.
#include "game/game.h"

namespace wx {

uint64_t Game::localOwnerId() const {
    if (netClient_ && netClient_->state() == net::ConnectionState::Connected && netClient_->localPlayerId() != 0) {
        return netClient_->localPlayerId();
    }
    return 1;
}

void Game::syncCurrentPlanetState() {
    const int cur = inSystem_ ? nearPlanet_ : -1;
    if (cur == parcelPlanet_) return;
    clearParcelState();
    parcelPlanet_ = cur;
    netSubscribed_ = false;
}

void Game::clearParcelState() {
    planetDiscovery_.reset();
    planetParcels_.clear();
    planetStructures_.clear();
    activeParcels_.clear();
    buildMode_ = false;
    buildPreview_.reset();
    activeBuildParcel_ = -1;
    renderedParcelId_ = 0;
    ++parcelVersion_;
}

void Game::rebuildParcelCache() {
    activeParcels_.clear();
    if (!inSystem_ || nearPlanet_ < 0 || !planets_) {
        ++parcelVersion_;
        return;
    }
    const Terrain* terrain = planets_->terrain(nearPlanet_);
    if (!terrain) {
        ++parcelVersion_;
        return;
    }
    for (const ParcelRecord& pr : planetParcels_) {
        ActiveParcel ap;
        ap.record = pr;
        ap.bodyFrame = build::makeParcelFrame(*terrain, pr.anchorDir, pr.anchorHeightKm);
        ap.frame = ap.bodyFrame;
        for (const StructureRecord& sr : planetStructures_) {
            if (sr.parcelId == pr.id) ap.structures.push_back(sr);
        }
        ap.collision.setStructures(ap.structures);
        activeParcels_.push_back(std::move(ap));
    }
    turnParcelFrames();
    renderedParcelId_ = 0;
    ++parcelVersion_;
}

// The parcels are anchored to the ground, which turns: their frames as they stand now.
void Game::turnParcelFrames() {
    if (activeParcels_.empty() || !inSystem_ || nearPlanet_ < 0) return;
    const Quat turned = spin(nearPlanet_);
    for (ActiveParcel& ap : activeParcels_) {
        ap.frame = ap.bodyFrame;
        ap.frame.originKm = turned.rotate(ap.bodyFrame.originKm);
        ap.frame.east = turned.rotate(ap.bodyFrame.east);
        ap.frame.up = turned.rotate(ap.bodyFrame.up);
        ap.frame.north = turned.rotate(ap.bodyFrame.north);
    }
}

void Game::claimParcelHere(const std::string& title) {
    if (!inSystem_ || nearPlanet_ < 0 || (!onFoot_ && !landed_)) {
        notify("Land or step on foot before claiming a parcel");
        return;
    }
    const Terrain* terrain = planets_->terrain(nearPlanet_);
    if (!terrain || !terrain->solid()) {
        notify("Cannot claim parcel: no solid surface");
        return;
    }
    const Planet& p = system_.planets[size_t(nearPlanet_)];
    // Anchored to the ground under the feet, in the planet's own frame.
    const dvec3 anchorDir = spin(nearPlanet_).conjugate().rotate(normalize(sysKm_ - p.posKm));
    const double anchorHeightKm = terrain->surfaceHeight(anchorDir);
    ParcelRecord cand;
    cand.planet = currentPlanetKey();
    cand.ownerId = localOwnerId();
    cand.ownerName = opt_.playerName;
    cand.title = title.empty() ? (opt_.playerName + " Outpost") : title.substr(0, kMaxTitleLen);
    cand.anchorDir = anchorDir;
    cand.anchorHeightKm = anchorHeightKm;
    cand.radiusM = kDefaultParcelRadiusM;
    cand.flags = kParcelPublicVisit;

    std::string reason;
    if (build::validateParcelClaim(*terrain, cand, planetParcels_, reason) != ActionError::Ok) {
        notify("Cannot claim parcel: " + reason);
        return;
    }
    if (netClient_ && netClient_->state() == net::ConnectionState::Connected) {
        netClient_->claimParcel(cand.planet, cand.title, cand.anchorDir, cand.anchorHeightKm, cand.radiusM, cand.flags);
        notify("Claiming parcel: " + cand.title);
    } else {
        cand.id = nextLocalParcelId_++;
        planetParcels_.push_back(cand);
        rebuildParcelCache();
        notify("Parcel claimed: " + cand.title + "  -  K to build");
    }
}

void Game::updateBuildPreview() {
    buildPreview_.reset();
    activeBuildParcel_ = -1;
    if (!buildMode_ || !onFoot_ || !inSystem_ || nearPlanet_ < 0) return;
    const Planet& p = system_.planets[size_t(nearPlanet_)];
    const dvec3 relKm = sysKm_ - p.posKm;
    const uint64_t owner = localOwnerId();
    double bestDist = 1e30;
    for (size_t i = 0; i < activeParcels_.size(); ++i) {
        const ActiveParcel& ap = activeParcels_[i];
        const bool canBuild = ap.record.ownerId == owner || (ap.record.flags & kParcelCommunityBuild) != 0;
        if (!canBuild) continue;
        const dvec3 m = build::worldKmToParcel(ap.frame, relKm);
        const double d = std::hypot(m.x, m.z);
        if (d <= double(ap.record.radiusM) + 40.0 && d < bestDist) {
            bestDist = d;
            activeBuildParcel_ = int(i);
        }
    }
    if (activeBuildParcel_ < 0) return;
    const ActiveParcel& ap = activeParcels_[size_t(activeBuildParcel_)];
    const dvec3 rayOriginM = build::worldKmToParcel(ap.frame, relKm);
    const dvec3 rayDirW = mouseLook_ ? viewBasis().fwd : cursorRay();
    const dvec3 rayDirLocal{dot(rayDirW, ap.frame.east), dot(rayDirW, ap.frame.up), dot(rayDirW, ap.frame.north)};
    buildPreview_ = build::computePlacement(ap.record, ap.structures, ap.collision, rayOriginM, rayDirLocal, buildPrefab_, buildYaw_,
                                            buildMaterial_, 0xFFFFFFFFu, owner);
}

void Game::placeBuiltStructure() {
    updateBuildPreview();
    if (!buildPreview_ || activeBuildParcel_ < 0) return;
    if (!buildPreview_->valid) {
        notify("Cannot place: " + buildPreview_->reason);
        return;
    }
    if (netClient_ && netClient_->state() == net::ConnectionState::Connected) {
        netClient_->placeStructure(currentPlanetKey(), buildPreview_->candidate);
    } else {
        StructureRecord s = buildPreview_->candidate;
        s.id = nextLocalStructId_++;
        s.ownerId = localOwnerId();
        planetStructures_.push_back(s);
        rebuildParcelCache();
        updateBuildPreview();
    }
    synth_->trigger(Sound::Click);
}

void Game::removeAimedStructure() {
    if (!buildMode_ || !onFoot_ || activeBuildParcel_ < 0 || activeBuildParcel_ >= int(activeParcels_.size()) || !inSystem_ || nearPlanet_ < 0)
        return;
    const ActiveParcel& ap = activeParcels_[size_t(activeBuildParcel_)];
    const Planet& p = system_.planets[size_t(nearPlanet_)];
    const dvec3 rayOriginM = build::worldKmToParcel(ap.frame, sysKm_ - p.posKm);
    const dvec3 rayDirW = mouseLook_ ? viewBasis().fwd : cursorRay();
    const dvec3 rayDirLocal = normalize(dvec3{dot(rayDirW, ap.frame.east), dot(rayDirW, ap.frame.up), dot(rayDirW, ap.frame.north)});
    double hitT = 0.0;
    dvec3 hitN;
    StructureId hitId = 0;
    if (!ap.collision.raycast(rayOriginM, rayDirLocal, 80.0, hitT, hitN, &hitId) || hitId == 0) {
        notify("No structure aimed");
        return;
    }
    (void)hitT;
    (void)hitN;
    if (netClient_ && netClient_->state() == net::ConnectionState::Connected) {
        netClient_->removeStructure(currentPlanetKey(), hitId);
        synth_->trigger(Sound::Click);
    } else {
        const uint64_t owner = localOwnerId();
        auto it = std::find_if(planetStructures_.begin(), planetStructures_.end(), [&](const StructureRecord& s) { return s.id == hitId; });
        if (it != planetStructures_.end() && (it->ownerId == owner || ap.record.ownerId == owner)) {
            planetStructures_.erase(it);
            rebuildParcelCache();
            updateBuildPreview();
            synth_->trigger(Sound::Click);
        } else {
            notify("Cannot remove structure");
        }
    }
}

// The site stands on a planet that turns: its place and its axes in the frame of the system, now.
Game::SiteFrame Game::siteFrame() const { return siteFrame(spin(sitePlanet_)); }
Game::SiteFrame Game::siteFrame(const Quat& turned) const {
    const Planet& p = system_.planets[size_t(sitePlanet_)];
    const SpunTerrain t(planets_->terrain(sitePlanet_), turned);
    return {p.posKm + t.siteDir() * (p.radiusKm + t.siteHeightKm()), t.siteEast(), t.siteDir(), t.siteNorth()};
}

// A position of the current system in the site's metres (x east, y up, z north), and back.
dvec3 Game::toSiteM(const dvec3& posKm) const {
    const SiteFrame f = siteFrame();
    const dvec3 rel = (posKm - f.originKm) * 1000.0;
    return {dot(rel, f.east), dot(rel, f.up), dot(rel, f.north)};
}
dvec3 Game::fromSiteM(const dvec3& m) const {
    const SiteFrame f = siteFrame();
    return f.originKm + (f.east * m.x + f.up * m.y + f.north * m.z) / 1000.0;
}

}  // namespace wx
