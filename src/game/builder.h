// Building: the parcels claimed on the world the player is near, the structures built on them, and
// build mode, where the player aims a prefab at the ground of a parcel and places or removes it.
// The rules themselves (frames, claims, snapping, validation, collision) are those of src/build.
//
// The builder keeps its own state. What it needs of the game comes in two ways: where the player is,
// given with each call (BuildSituation), and a few questions, requests and reports (BuildHost).
// Every placement goes through Builder::place, which alone decides whether it goes ahead.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "audio/synth.h"
#include "build/parcel.h"
#include "build/placement.h"
#include "core/math.h"
#include "game/settings.h"
#include "planet/terrain.h"
#include "world/types.h"

namespace wx {

// Where the player is, as building needs to know it.
struct BuildSituation {
    bool nearWorld = false;             // in a system, near one of its worlds
    PlanetKey planet;                   // that world (planet -1 when none)
    const Terrain* terrain = nullptr;   // its ground, when it is there
    Quat spin;                          // how far it has turned, now
    dvec3 relKm;                        // the player from its centre, with the axes of the system
    dvec3 aim;                          // where the player aims, with the axes of the system
    bool onFoot = false;
    bool landed = false;
    uint64_t ownerId = 1;               // who the player is to the parcels
    std::string playerName;
};

// A parcel of the world the player is near, with what stands on it.
struct ActiveParcel {
    ParcelRecord record;
    build::ParcelFrame bodyFrame;    // in the planet's own frame, which turns
    build::ParcelFrame frame;        // the same as it stands now, with the axes of the system
    std::vector<StructureRecord> structures;
    build::ParcelCollision collision;
};

// What the builder asks of the game, and what it tells it. Online the server decides: a claim, a
// placement or a removal is sent as a request, and what the server accepts comes back to the game,
// which hands it on (Builder::replace, addParcel, addStructure, removeStructure).
class BuildHost {
public:
    virtual bool online() const = 0;
    virtual void requestParcel(const ParcelRecord& candidate) = 0;
    virtual void requestParcelStyle(const PlanetKey& planet, ParcelId parcelId, uint8_t style) = 0;
    virtual void requestPlacement(const PlanetKey& planet, const StructureRecord& structure) = 0;
    virtual void requestRemoval(const PlanetKey& planet, StructureId structure) = 0;
    virtual std::string keyName(Action action) const = 0;
    virtual void notify(const std::string& text) = 0;
    virtual void sound(Sound sound) = 0;
    virtual double materials() const = 0;                 // in the hold; as good as endless when nothing has a price
    virtual void useMaterials(double units) = 0;          // negative: given back
    virtual void changed() = 0;                           // played alone: something was claimed, built or removed

protected:
    ~BuildHost() = default;
};

class Builder {
public:
    explicit Builder(BuildHost& host) : host_(host) {}

    // The world the parcels belong to (its index in the system, -1 for none). Following another one
    // forgets everything: true when it changed.
    bool follow(int planetIndex);
    void clear();                       // forgets everything, and the world followed

    // What the world has: all of it at once (a snapshot, a scene), or one change at a time, each
    // true when it changed something. The changes are seen once refresh() is called.
    void replace(std::vector<ParcelRecord> parcels, std::vector<StructureRecord> structures, const BuildSituation& at);
    bool addParcel(const ParcelRecord& parcel);
    bool updateParcelStyle(ParcelId parcelId, uint8_t style);
    bool addStructure(const StructureRecord& structure);
    const StructureRecord* structure(StructureId id) const;   // null when it is not on this world
    bool removeStructure(StructureId id);
    void refresh(const BuildSituation& at);
    // The ground has turned: the parcels' frames as they stand now.
    void turn(const Quat& spin);

    // Claims a parcel under the player's feet.
    void claim(const std::string& title, const BuildSituation& at);

    // Build mode.
    bool building() const { return building_; }
    void toggleBuilding(const BuildSituation& at);
    void stopBuilding();
    void updatePreview(const BuildSituation& at);
    void place(const BuildSituation& at);           // what the preview shows
    void removeAimed(const BuildSituation& at);
    void selectPrefab(uint16_t prefab);             // with its own material
    void stepPrefab(int step);
    void turnPrefab(int steps);                     // in steps of 15 degrees
    void nextMaterial();
    void nextStyle(const BuildSituation& at);       // cycles architectural style of the active owned parcel
    void setDefaultStyle(build::OutpostStyle style) { defaultStyle_ = style; }
    build::OutpostStyle defaultStyle() const { return defaultStyle_; }
    build::OutpostStyle activeStyle() const;

    // What is shown.
    const std::vector<ActiveParcel>& parcels() const { return parcels_; }
    const std::vector<ParcelRecord>& claimed() const { return records_; }       // all there is to keep of this world
    const std::vector<StructureRecord>& built() const { return structures_; }
    uint64_t version() const { return version_; }   // changes whenever the parcels or their structures do
    uint16_t prefab() const { return prefab_; }
    uint8_t material() const { return material_; }
    const std::optional<build::PlacementPreview>& preview() const { return preview_; }
    // The structure to show unbuilt on a parcel (by its index in parcels()), or null.
    const build::PlacementPreview* ghost(size_t parcel) const;

private:
    void rebuild(const BuildSituation& at);
    // Whether a placement goes ahead; when not, why.
    bool mayPlace(const build::PlacementPreview& preview, std::string& why) const;
    dvec3 toParcel(const ActiveParcel& parcel, const dvec3& v) const;   // a direction, in the parcel's axes

    BuildHost& host_;
    int planet_ = -1;                     // the world followed
    std::vector<ParcelRecord> records_;
    std::vector<StructureRecord> structures_;
    std::vector<ActiveParcel> parcels_;
    uint64_t version_ = 0;
    bool building_ = false;
    uint16_t prefab_ = 0;
    uint8_t material_ = 0;
    build::OutpostStyle defaultStyle_ = build::OutpostStyle::Orbital;
    float yaw_ = 0.0f;
    int buildParcel_ = -1;                // the parcel the preview is on
    std::optional<build::PlacementPreview> preview_;
    ParcelId nextLocalParcelId_ = 100000;
    StructureId nextLocalStructId_ = 100000;
};

}  // namespace wx
