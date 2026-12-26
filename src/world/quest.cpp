// The "Find Earth" long-term exploration quest mode (world/quest.h).
#include "world/quest.h"

#include <algorithm>
#include <cmath>

#include "core/format.h"
#include "core/hash.h"

namespace wx {

namespace {

uint64_t hashPlanetKey(uint64_t seed, const PlanetKey& k) {
    return hashCombine(seed,
                       uint64_t(k.galaxy.x), uint64_t(k.galaxy.y), uint64_t(k.galaxy.z),
                       uint64_t(k.star.cell.level), uint64_t(k.star.cell.x),
                       uint64_t(k.star.cell.y), uint64_t(k.star.cell.z),
                       uint64_t(k.star.index), uint64_t(k.planet));
}

// Builds a unit vector deflected from `axis` by polar angle `thetaRad` and azimuth `phiRad`.
dvec3 deflectDirection(const dvec3& axis, double thetaRad, double phiRad) {
    const dvec3 ref = std::fabs(axis.y) < 0.9 ? dvec3{0.0, 1.0, 0.0} : dvec3{1.0, 0.0, 0.0};
    const dvec3 t1 = normalize(cross(axis, ref));
    const dvec3 t2 = cross(axis, t1);
    const double s = std::sin(thetaRad);
    return normalize(axis * std::cos(thetaRad) + (t1 * std::cos(phiRad) + t2 * std::sin(phiRad)) * s);
}

std::string galacticCompassLabel(const dvec3& currentGalPos, const dvec3& dir) {
    const double rHoriz = std::hypot(currentGalPos.x, currentGalPos.z);
    const dvec3 radOut = rHoriz > 1e-3 ? dvec3{currentGalPos.x / rHoriz, 0.0, currentGalPos.z / rHoriz} : dvec3{1.0, 0.0, 0.0};
    const dvec3 coreward = -radOut;
    const dvec3 spinward = normalize(cross(dvec3{0.0, 1.0, 0.0}, radOut));

    const double cDot = dot(dir, coreward);
    const double sDot = dot(dir, spinward);
    const double yDot = dir.y;

    std::string label;
    if (std::fabs(cDot) >= 0.30) label += (cDot > 0.0 ? "Coreward" : "Rimward");
    if (std::fabs(sDot) >= 0.30) {
        if (!label.empty()) label += "-";
        label += (sDot > 0.0 ? "Spinward" : "Trailing");
    }
    if (label.empty()) {
        label = std::fabs(cDot) >= std::fabs(sDot) ? (cDot >= 0.0 ? "Coreward" : "Rimward")
                                                   : (sDot >= 0.0 ? "Spinward" : "Trailing");
    }
    if (std::fabs(yDot) >= 0.45) {
        label += (yDot > 0.0 ? " (High)" : " (Low)");
    }
    return label;
}

}  // namespace

dvec3 lostEarthStartPosition(uint64_t seed) {
    Rng rng(hashCombine(seed, 0x4C4F535445415254ull));  // "LOSTEART"
    const double distLy = rng.range(1350.0, 2350.0);
    // Outward along the Milky Way outer arm (+x from Sol, tangential spread along z).
    const double azRad = rng.range(-0.85, 0.85);
    const double yOffset = rng.range(-90.0, 90.0);
    const dvec3 dir = normalize(dvec3{std::cos(azRad), yOffset / distLy, std::sin(azRad)});
    return kSolGalacticPos + dir * distLy;
}

void startLostEarthQuest(FindEarthQuest& quest, uint64_t seed) {
    quest = FindEarthQuest{};
    quest.active = true;
    quest.startPos = lostEarthStartPosition(seed);
}

bool isClueEligibleWorld(const CivilizationProfile& civ, bool hasGate) {
    if (hasGate) return true;
    return civ.state == SettlementState::Outpost ||
           civ.state == SettlementState::Metropolis ||
           civ.state == SettlementState::Ruins;
}

bool recordClue(FindEarthQuest& quest, uint64_t seed, const PlanetKey& source,
                const dvec3& starPos, const std::string& sourceName,
                double precisionScale) {
    if (!quest.active || quest.earthFound) return false;
    for (const EarthClue& existing : quest.clues) {
        if (existing.source == source) return false;
    }

    const double prec = std::clamp(precisionScale, 0.5, 1.0);
    const dvec3 toSol = kSolGalacticPos - starPos;
    const double trueDist = length(toSol);
    const size_t clueIndex = quest.clues.size();

    EarthClue clue;
    clue.source = source;
    clue.starPos = starPos;
    clue.sourceName = sourceName;

    if (trueDist < 1e-6) {
        clue.distanceToSolLy = 0.0;
        clue.bearingDir = {1.0, 0.0, 0.0};
        clue.coneHalfAngleDeg = 0.0;
    } else {
        // Bearing cone narrows progressively with each clue collected (and with pinpoint probe lock bonus).
        const double floorDeg = prec < 1.0 ? 2.5 : 3.5;
        clue.coneHalfAngleDeg = std::max(floorDeg, 28.0 * std::pow(0.70, double(clueIndex)) * prec);
        const double coneRad = clue.coneHalfAngleDeg * kPi / 180.0;
        Rng rng(hashPlanetKey(seed ^ 0x434C5545534F4Cull, source));
        const double theta = rng.range(0.30, 0.85) * coneRad;
        const double phi = rng.range(0.0, 2.0 * kPi);
        const dvec3 trueDir = toSol / trueDist;
        clue.bearingDir = deflectDirection(trueDir, theta, phi);
        // Narrowing radial measurement noise so triangulation converges smoothly.
        const double relNoise = (clue.coneHalfAngleDeg / 28.0) * 0.03 * rng.range(-1.0, 1.0);
        clue.distanceToSolLy = std::max(0.0, trueDist * (1.0 + relNoise));
    }

    quest.clues.push_back(std::move(clue));
    return true;
}

EarthTriangulation triangulateEarth(const FindEarthQuest& quest, const dvec3& currentGalPos) {
    EarthTriangulation out;
    out.clueCount = int(quest.clues.size());
    const double trueDistNow = length(kSolGalacticPos - currentGalPos);
    out.exactRevealed = quest.earthFound || (quest.active && trueDistNow <= kSolNeighborhoodLy);

    if (quest.clues.empty()) {
        if (out.exactRevealed) {
            out.estimatedPos = kSolGalacticPos;
            out.uncertaintyRadiusLy = 0.0;
            out.estimatedDistanceLy = trueDistNow;
            out.estimatedDir = trueDistNow > 1e-6 ? (kSolGalacticPos - currentGalPos) / trueDistNow : dvec3{1.0, 0.0, 0.0};
            out.sectorHint = quest.earthFound ? "Sol system (Earth found)" : fmt("Sol neighborhood (~%.0f ly)", trueDistNow);
        } else {
            out.sectorHint = "Scan worlds or relight gates for clues";
        }
        return out;
    }

    dvec3 weightedPos{0.0, 0.0, 0.0};
    double totalWeight = 0.0;
    double weightedUnc = 0.0;
    for (const EarthClue& c : quest.clues) {
        const dvec3 implied = c.starPos + c.bearingDir * c.distanceToSolLy;
        const double coneRad = std::max(c.coneHalfAngleDeg, 1.0) * kPi / 180.0;
        const double w = 1.0 / (coneRad * coneRad);
        weightedPos += implied * w;
        weightedUnc += (c.distanceToSolLy * std::sin(coneRad)) * w;
        totalWeight += w;
    }

    const dvec3 estPos = totalWeight > 0.0 ? weightedPos / totalWeight : kSolGalacticPos;
    const double rawUnc = totalWeight > 0.0 ? (weightedUnc / totalWeight) / std::sqrt(double(quest.clues.size())) : 0.0;
    out.valid = quest.clues.size() >= kTriangulationMinClues;

    if (out.exactRevealed) {
        out.estimatedPos = kSolGalacticPos;
        out.uncertaintyRadiusLy = 0.0;
        out.estimatedDistanceLy = trueDistNow;
        out.estimatedDir = trueDistNow > 1e-6 ? (kSolGalacticPos - currentGalPos) / trueDistNow : dvec3{1.0, 0.0, 0.0};
        out.sectorHint = quest.earthFound ? "Sol system (Earth found)" : fmt("Sol neighborhood (~%.0f ly)", trueDistNow);
        return out;
    }

    out.estimatedPos = estPos;
    out.uncertaintyRadiusLy = std::max(25.0, rawUnc);
    const dvec3 toEst = estPos - currentGalPos;
    out.estimatedDistanceLy = length(toEst);
    out.estimatedDir = out.estimatedDistanceLy > 1e-6 ? toEst / out.estimatedDistanceLy : dvec3{1.0, 0.0, 0.0};

    const std::string compass = galacticCompassLabel(currentGalPos, out.estimatedDir);
    const double coarseDist = out.estimatedDistanceLy > 300.0
        ? std::round(out.estimatedDistanceLy / 50.0) * 50.0
        : std::round(out.estimatedDistanceLy / 10.0) * 10.0;
    const double coarseUnc = std::max(20.0, std::round(out.uncertaintyRadiusLy / 10.0) * 10.0);

    if (out.valid) {
        out.sectorHint = fmt("%s  ~%.0f ly (+/-%.0f ly)", compass.c_str(), coarseDist, coarseUnc);
    } else {
        const size_t need = kTriangulationMinClues - quest.clues.size();
        out.sectorHint = fmt("Rough bearing: %s (%zu more clue%s to triangulate)",
                             compass.c_str(), need, need == 1 ? "" : "s");
    }
    return out;
}

bool checkEarthFound(FindEarthQuest& quest, const GalaxyCell& galaxy, const StarId& currentStar,
                     int nearPlanet, bool inSystem, const dvec3& currentGalPos, uint64_t now) {
    if (!quest.active || quest.earthFound) return false;
    if (!(galaxy == GalaxyCell{0, 0, 0})) return false;
    const bool inSol = inSystem && currentStar == kSolStarId;
    const bool atEarth = inSol && nearPlanet == kEarthPlanetKey.planet;
    const bool veryCloseToSol = length(currentGalPos - kSolGalacticPos) < 0.5;
    if (!inSol && !atEarth && !veryCloseToSol) return false;
    quest.earthFound = true;
    quest.completedAt = now;
    return true;
}

}  // namespace wx
