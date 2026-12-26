// Shared data types for the persistent public universe: planet/zone keys, real-time player states,
// planet discoveries, player-claimed parcels, placed structures, beacons, and chat messages.
// Header-only with no graphics or networking dependency so wx_core, the client, and the server
// share the exact same ABI.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>

#include "core/hash.h"
#include "core/math.h"
#include "galaxy/galaxy.h"
#include "galaxy/universe.h"

namespace wx {

constexpr uint64_t kOfficialSeed = 42;
constexpr int kMaxStructuresPerParcel = 256;
constexpr float kDefaultParcelRadiusM = 128.0f;
constexpr float kMinParcelRadiusM = 32.0f;
constexpr float kMaxParcelRadiusM = 256.0f;
constexpr double kGateProtectedMarginM = 24.0;
constexpr size_t kMaxPlayerNameLen = 31;
constexpr size_t kMaxTitleLen = 63;
constexpr size_t kMaxChatLen = 240;
constexpr uint16_t kPrefabCount = 12;
constexpr uint8_t kBuiltMaterialCount = 9;

using PlayerId = uint64_t;
using ParcelId = uint64_t;
using StructureId = uint64_t;

enum class ActionError : uint16_t {
    Ok = 0,
    InvalidArgument,
    NotFound,
    PermissionDenied,
    AlreadyExists,
    QuotaExceeded,
    ProtectedZone,
    Overlap,
    OutOfBounds,
    InternalError,
};

enum ParcelFlags : uint32_t {
    kParcelPrivate = 0,
    kParcelPublicVisit = 1u << 0,
    kParcelCommunityBuild = 1u << 1,
};

// Identifies a planet (planet >= 0) or a star system's space (planet == -1).
struct PlanetKey {
    GalaxyCell galaxy;
    StarId star;
    int32_t planet = -1;

    bool operator==(const PlanetKey& o) const {
        return galaxy == o.galaxy && star == o.star && planet == o.planet;
    }
    bool operator!=(const PlanetKey& o) const { return !(*this == o); }
};

struct PlanetKeyHash {
    size_t operator()(const PlanetKey& k) const {
        return size_t(hashCombine(
            uint64_t(k.galaxy.x), uint64_t(k.galaxy.y), uint64_t(k.galaxy.z),
            uint64_t(k.star.cell.level), uint64_t(k.star.cell.x),
            uint64_t(k.star.cell.y), uint64_t(k.star.cell.z),
            uint64_t(k.star.index), uint64_t(k.planet)));
    }
};

// Presence routing zone. When inSystem is false, star and planet are ignored.
struct ZoneKey {
    GalaxyCell galaxy;
    bool inSystem = false;
    StarId star;
    int32_t planet = -1;

    bool operator==(const ZoneKey& o) const {
        return galaxy == o.galaxy && inSystem == o.inSystem &&
               (!inSystem || (star == o.star && planet == o.planet));
    }
    bool operator!=(const ZoneKey& o) const { return !(*this == o); }

    bool sameSystem(const ZoneKey& o) const {
        return inSystem && o.inSystem && galaxy == o.galaxy && star == o.star;
    }
    PlanetKey planetKey() const {
        return inSystem ? PlanetKey{galaxy, star, planet} : PlanetKey{galaxy, StarId{}, -1};
    }
};

struct ZoneKeyHash {
    size_t operator()(const ZoneKey& k) const {
        if (!k.inSystem) {
            return size_t(hashCombine(uint64_t(k.galaxy.x), uint64_t(k.galaxy.y), uint64_t(k.galaxy.z), uint64_t(0)));
        }
        return size_t(hashCombine(
            uint64_t(k.galaxy.x), uint64_t(k.galaxy.y), uint64_t(k.galaxy.z), uint64_t(1),
            uint64_t(k.star.cell.level), uint64_t(k.star.cell.x),
            uint64_t(k.star.cell.y), uint64_t(k.star.cell.z),
            uint64_t(k.star.index), uint64_t(k.planet)));
    }
};

// Real-time state of a remote player.
// Frame convention for `posKm`:
// - !zone.inSystem: unused (interstellar/galactic flight has no local presence broadcast).
// - zone.inSystem && zone.planet < 0: km relative to the star (same frame as SaveGame::sysKm).
// - zone.inSystem && zone.planet >= 0: km relative to the planet's centre, in the planet's own frame,
//   which turns with it (galaxy/spin.h): someone who stands on the ground keeps the same posKm all
//   day, whatever the clocks of the two machines say. Works on any planet, with or without a gate;
//   double precision stays sub-millimetre even at 10,000 km radius.
// `rot` and `velKmS` are given in the same frame as `posKm`.
// The feet of a ship whose legs a player tells the others about (game/ship_rest.h's kMostFeet).
constexpr int kNetShipFeet = 4;

struct RemotePlayerState {
    PlayerId id = 0;
    char name[32]{};
    ZoneKey zone;
    bool onFoot = false;
    dvec3 posKm;
    Quat rot;
    dvec3 velKmS;
    float thrust = 0.0f;
    float gear = 0.0f;
    float walked = 0.0f;
    uint8_t avatarVariant = 0;
    // On foot: the ship left standing near by, placed as the player is.
    bool shipHere = false;
    dvec3 shipKm;
    Quat shipRot;
    // The design of the ship he chose (render/ship_design.h's ShipDesign), in which the others draw it.
    uint8_t shipDesign = 0;
    // How much longer than at rest each leg of that ship is, so that its feet stand on a slope as his do
    // (metres, in the order of the design's feet; negative: shorter). Sent to the half centimetre.
    float legM[kNetShipFeet] = {};
    uint64_t serverTimeMs = 0;
};

struct DiscoveryRecord {
    PlanetKey planet;
    std::string customName;
    std::string discovererName;
    uint64_t discoveredAt = 0;
};

struct ParcelRecord {
    ParcelId id = 0;
    PlanetKey planet;
    uint64_t ownerId = 0;
    std::string ownerName;
    std::string title;
    dvec3 anchorDir{0, 0, 1};   // unit direction from the planet's centre
    double anchorHeightKm = 0.0;  // ground height at anchor (Terrain::surfaceHeight)
    float radiusM = kDefaultParcelRadiusM;
    uint32_t flags = kParcelPublicVisit;
    uint64_t createdAt = 0;
    uint8_t style = 0;            // build::OutpostStyle (0=Orbital, 1=Frontier, 2=Monolith)
};

// Coordinates are in local parcel metres (x east, y up, z north).
struct StructureRecord {
    StructureId id = 0;
    ParcelId parcelId = 0;
    uint16_t prefabId = 0;
    float x = 0.0f, y = 0.0f, z = 0.0f;
    float yaw = 0.0f;           // radians around +Y
    float scale = 1.0f;
    uint8_t material = 0;       // index into wx::BuiltLayer (0..8)
    uint32_t colorRgba = 0xFFFFFFFFu;
    uint64_t ownerId = 0;
};

struct BeaconRecord {
    std::string code;
    PlanetKey planet;
    std::string title;
    std::string ownerName;
    uint32_t onlineCount = 0;
    uint32_t visits = 0;
    // The name a pilot gave the world, and who discovered it (who named it, or who published its scan
    // when it has no name yet). Both empty when nobody did.
    std::string worldName = {};
    std::string discoveredBy = {};
};

// A row of the table of the discoverers: how many worlds a pilot named, and how many gates he lit.
struct DiscovererRecord {
    std::string name;
    uint32_t worlds = 0;
    uint32_t gates = 0;
};

struct ChatMessage {
    PlayerId senderId = 0;
    std::string senderName;
    bool global = false;
    ZoneKey zone;
    std::string text;
    uint64_t timestampMs = 0;
};

}  // namespace wx
