// Advanced EVE Online-style 3D triangulation probe scanning engine.
//
// Pure, deterministic, zero-graphics C++ module for star-system cosmic signature
// generation, multi-probe tetrahedral formation geometry, 1/2/3/4-probe sphere
// intersection trilateration, progressive reveal tiers, and Find Earth clue bonuses.
#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "core/math.h"
#include "galaxy/system.h"
#include "planet/civilization.h"
#include "world/types.h"

namespace wx {

// How many probes cover a signature determines the geometric ambiguity of its position.
enum class TriangulationMode : uint8_t {
    None = 0,       // 0 probes cover target: no signal
    Sphere = 1,     // 1 probe: sphere ambiguity
    Ring = 2,       // 2 probes: 2-sphere intersection circle (ring ambiguity)
    DualPoint = 3,  // 3 probes: 3-sphere intersection collapses to 2 symmetric points
    Pinpoint = 4,   // 4+ probes: unique 3D trilateration lock
};
const char* triangulationModeName(TriangulationMode mode);
const char* triangulationModeTag(TriangulationMode mode);

// Progressive reveal tiers as signal strength climbs from 0% to 100%.
enum class RevealTier : uint8_t {
    Unresolved = 0,  // < 25%: anonymous SIG-XXX + rough sphere
    Category = 1,    // 25%-74%: signature category + coarse distance
    Identified = 2,  // 75%-99%: exact planet/body name + civilization era / type
    Locked = 3,      // 100%: warpable / bookmarkable lock + Find Earth clue bonus
};
RevealTier revealTierForPct(int lockPct);
const char* revealTierName(RevealTier tier);

// Cosmic signature archetypes generated deterministically per star system.
enum class CosmicSignatureKind : uint8_t {
    InhabitedWorld,
    DormantGate,
    AncientRuins,
    PlayerOutpost,
    OrbitalWormhole,
    RichAnomaly,
};
const char* cosmicSignatureKindName(CosmicSignatureKind kind);

// A deterministic cosmic signature inside a star system (coordinates in AU).
struct CosmicSignature {
    uint64_t uid = 0;
    std::string code;  // e.g. "SIG-4K9"
    CosmicSignatureKind kind = CosmicSignatureKind::RichAnomaly;
    CivilizationEra era = CivilizationEra::None;
    PlanetKey key;
    dvec3 posAU;
    std::string name;
    float baseRadiusAU = 1.0f;
    float signalStrength = 0.7f;
    bool clueEligible = false;
};

// Format a deterministic alphanumeric signature code from a 64-bit hash (e.g. "SIG-4K9").
std::string formatCosmicSignatureCode(uint64_t uid);

// Output of a single 3D multi-probe triangulation solve for one target.
struct TriangulationResult {
    int probeHits = 0;
    TriangulationMode mode = TriangulationMode::None;
    float signalStrength = 0.0f;         // 0.0f .. 1.0f
    int lockPct = 0;                     // 0 .. 100
    double centroidOffsetRatio = 1.0;    // dist(target, hitCentroid) / probeRadius
    double spreadQuality = 0.0;          // 0 .. 1, 3D tetrahedral spread of hitting probes
    dvec3 estimate;                      // best estimated 3D position
    bool hasMirrorCandidate = false;     // true when mode == DualPoint (3 probe hits)
    dvec3 mirrorEstimate;                // symmetric second candidate for 3-probe intersection
    double uncertainty = 0.0;            // uncertainty radius in scale units
    dvec3 suggestedCentre;               // recommended next formation center
    bool suggestTighten = false;         // true when pilot should step radius tighter
};

// Core 3D multi-probe trilateration solver (scale-agnostic: works in AU or ly).
// Caps by probe coverage: 1 probe <= 35%, 2 probes <= 65%, 3 probes <= 90%, 4+ probes up to 100%.
TriangulationResult solveTriangulation(const std::vector<dvec3>& probes, double probeRadius,
                                       const dvec3& formationCentre, const dvec3& targetPos,
                                       double effectiveSigRadius, uint64_t sigHash);

// Deterministic per-system cosmic signatures: inhabited worlds, dormant gates, ancient ruins,
// player outposts, orbital wormholes, and rich ore/debris anomalies.
std::vector<CosmicSignature> generateSystemCosmicSignatures(
    const StarSystem& system, const GalaxyCell& galaxyCell, const PlanetKey& hub,
    const std::vector<int>& outpostPlanets = {});

// Standard adjustable scan sphere radii (in AU), tightest to widest:
// 0.25, 0.5, 1.0, 2.0, 4.0, 8.0 AU.
inline constexpr int kProbeRadiusStepCount = 6;
inline constexpr double kProbeRadiusStepsAU[kProbeRadiusStepCount] = {0.25, 0.5, 1.0, 2.0, 4.0, 8.0};
double probeRadiusAU(int step);

// One deployed probe in a star system.
struct DeployedProbe {
    int index = 0;
    dvec3 posAU;
    double radiusAU = 1.0;
};

// Contact reported by ProbeArray::analyzePulse().
struct ProbeContact {
    CosmicSignature sig;
    float signalStrength = 0.0f;   // best accumulated signal 0.0f .. 1.0f
    int lockPct = 0;               // 0 .. 100
    int lastProbeHits = 0;         // probes that covered it on the latest pulse
    TriangulationMode mode = TriangulationMode::None;
    RevealTier tier = RevealTier::Unresolved;
    dvec3 estimateAU;
    bool hasMirrorCandidate = false;
    dvec3 mirrorEstimateAU;
    double uncertaintyAU = 0.0;
    bool warpable = false;         // true at 100% lock
    bool earthClueBonus = false;   // true at 100% 4-probe pinpoint lock on a clue-eligible world
    bool suggestTighten = false;
    dvec3 suggestedCentreAU;

    // Human-readable progressive reveal label appropriate for `tier`.
    std::string displayLabel(const dvec3& shipPosAU) const;
};

// Stateful multi-probe array (up to 4 probes in 3D tetrahedral / pinpoint formation).
class ProbeArray {
public:
    static constexpr int kMaxProbes = 4;

    // Deploy `probeCount` (clamped 1..4) probes around `centreAU` at `radiusStep` (0..5).
    void deploy(const dvec3& centreAU, int radiusStep = 3, int probeCount = kMaxProbes);
    void recall();

    bool deployed() const { return deployed_; }
    int probeCount() const { return deployed_ ? int(probes_.size()) : 0; }
    int radiusStep() const { return radiusStep_; }
    double radiusAU() const { return probeRadiusAU(radiusStep_); }
    const dvec3& centreAU() const { return centreAU_; }
    const std::vector<DeployedProbe>& probes() const { return probes_; }

    // Adjust scan sphere radius step (0 = 0.25 AU .. 5 = 8.0 AU).
    void setRadiusStep(int step);
    bool tightenRadius();  // step - 1
    bool widenRadius();    // step + 1

    // Reposition formation center while keeping probes deployed.
    void centreOn(const dvec3& posAU);
    void shiftCentre(const dvec3& deltaAU);

    // Run a triangulation pulse across `signatures`; accumulates best signal per signature.
    std::vector<ProbeContact> analyzePulse(const std::vector<CosmicSignature>& signatures);

    // Clear accumulated scan memory (e.g. when entering a new star system).
    void clearHistory();

    // Best accumulated lock percentage for a signature uid (0 if unseen).
    int bestLockPct(uint64_t uid) const;

private:
    struct Tracked {
        float bestSignal = 0.0f;
        int bestLockPct = 0;
        int bestHits = 0;
        TriangulationMode bestMode = TriangulationMode::None;
        dvec3 estimateAU;
        bool hasMirror = false;
        dvec3 mirrorAU;
        double uncertaintyAU = 1e9;
    };

    void rebuildFormation();

    bool deployed_ = false;
    int probeCount_ = kMaxProbes;
    int radiusStep_ = 3;  // default 2.0 AU
    dvec3 centreAU_;
    std::vector<DeployedProbe> probes_;
    std::unordered_map<uint64_t, Tracked> history_;
};

// Find Earth triangulation clue precision multiplier awarded for a 100% 4+ probe pinpoint lock.
inline constexpr double kPinpointCluePrecisionScale = 0.72;

}  // namespace wx
