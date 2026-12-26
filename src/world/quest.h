// The "Find Earth" ("Retrouver la Terre") long-term exploration quest mode:
// start stranded on the Milky Way outer arm, collect triangulation clues from
// inhabited/ruins/ancient gate worlds and relit gates, and converge on Sol / Earth.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "core/math.h"
#include "galaxy/real_stars.h"
#include "planet/civilization.h"
#include "world/types.h"

namespace wx {

inline constexpr double kLostEarthMinStartLy = 1200.0;
inline constexpr double kLostEarthMaxStartLy = 2500.0;
inline constexpr double kSolNeighborhoodLy = 120.0;
inline constexpr size_t kTriangulationMinClues = 3;
inline constexpr int64_t kFindEarthCreditBonus = 2500;

struct EarthClue {
    PlanetKey source;
    dvec3 starPos;                // galactic position of the star (light-years)
    double distanceToSolLy = 0.0; // measured distance from starPos to Sol (ly)
    dvec3 bearingDir;             // unit vector roughly toward Sol, perturbed inside the bearing cone
    double coneHalfAngleDeg = 28.0;
    std::string sourceName;
};

struct EarthTriangulation {
    bool valid = false;                // true once kTriangulationMinClues or more clues are collected
    bool exactRevealed = false;        // true only in Sol's neighborhood (~120 ly) or after Earth is found
    int clueCount = 0;
    dvec3 estimatedPos;                // estimated Sol region (ly)
    double uncertaintyRadiusLy = 0.0;  // estimated region radius (ly)
    double estimatedDistanceLy = 0.0;  // distance from current ship position to estimatedPos (ly)
    dvec3 estimatedDir;                // unit vector from current ship position toward estimatedPos
    std::string sectorHint;            // human-readable bearing/sector hint without spoiling exact coordinates
};

struct FindEarthQuest {
    bool active = false;
    dvec3 startPos;
    std::vector<EarthClue> clues;
    bool earthFound = false;
    uint64_t completedAt = 0;
    int jumpsTaken = 0;
    int gatesRelit = 0;
};

// Deterministic outer-arm starting coordinates (~1,200 to 2,500 ly from Sol).
dvec3 lostEarthStartPosition(uint64_t seed);

// Initializes a fresh Find Earth quest for `seed`.
void startLostEarthQuest(FindEarthQuest& quest, uint64_t seed);

// True when a world is eligible to yield an Earth triangulation clue
// (inhabited settlement, ruins, or ancient ring gate world).
bool isClueEligibleWorld(const CivilizationProfile& civ, bool hasGate);

// Deterministically records a triangulation clue for `source` if active, not yet completed,
// and not already collected from `source`. `precisionScale` (< 1.0 for pinpoint probe locks)
// narrows the bearing cone and radial noise. Returns true if a new clue was added.
bool recordClue(FindEarthQuest& quest, uint64_t seed, const PlanetKey& source,
                const dvec3& starPos, const std::string& sourceName = {},
                double precisionScale = 1.0);

// Computes the current triangulated estimate of Sol's region from `currentGalPos`.
EarthTriangulation triangulateEarth(const FindEarthQuest& quest, const dvec3& currentGalPos);

// Checks whether the player has reached Sol / Earth orbit and completes the quest once.
// Returns true on the transition from incomplete to completed.
bool checkEarthFound(FindEarthQuest& quest, const GalaxyCell& galaxy, const StarId& currentStar,
                     int nearPlanet, bool inSystem, const dvec3& currentGalPos, uint64_t now);

}  // namespace wx
