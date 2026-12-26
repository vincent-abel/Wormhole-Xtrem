#include "world/probe_scan.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "core/format.h"
#include "core/hash.h"
#include "world/quest.h"

namespace wx {

namespace {

// Deterministic unit direction from a 64-bit hash, used for reproducible offset ambiguity.
dvec3 unitDirFromHash(uint64_t h) {
    Rng rng(h);
    const double z = rng.range(-1.0, 1.0);
    const double a = rng.range(0.0, 2.0 * kPi);
    const double r = std::sqrt(std::max(0.0, 1.0 - z * z));
    return {r * std::cos(a), z, r * std::sin(a)};
}

// Orthonormal basis perpendicular to unit vector `n`.
void orthoBasis(const dvec3& n, dvec3& u, dvec3& v) {
    const dvec3 ref = std::fabs(n.y) < 0.9 ? dvec3{0.0, 1.0, 0.0} : dvec3{1.0, 0.0, 0.0};
    u = normalize(cross(n, ref));
    v = cross(n, u);
}

// Geometric 3D spread quality (0..1) for a set of hitting probes relative to `radius`.
double computeSpreadQuality(const std::vector<dvec3>& hits, const dvec3& centroid, double radius) {
    if (hits.size() < 2 || radius <= 1e-12) return 0.0;
    double meanDist = 0.0;
    for (const dvec3& p : hits) meanDist += length(p - centroid);
    meanDist /= double(hits.size());
    const double radialSpread = std::clamp(meanDist / (0.5 * radius), 0.0, 1.0);

    if (hits.size() < 4) return radialSpread;

    // For 4+ probes, check non-coplanarity via normalized tetrahedral volume of first 4 probes.
    const dvec3 a = hits[1] - hits[0];
    const dvec3 b = hits[2] - hits[0];
    const dvec3 c = hits[3] - hits[0];
    const double vol = std::fabs(dot(a, cross(b, c))) / 6.0;
    // Regular tetrahedron inscribed in sphere of radius d = 0.5 * R has volume (8 / (9*sqrt(3))) * d^3 ~= 0.5132 * d^3.
    const double d = std::max(0.5 * radius, 1e-12);
    const double idealVol = 0.5132 * d * d * d;
    const double volScore = std::clamp(vol / std::max(idealVol, 1e-18), 0.0, 1.0);
    return 0.5 * radialSpread + 0.5 * std::sqrt(volScore);
}

const char* eraLabel(CivilizationEra era) {
    switch (era) {
        case CivilizationEra::None: return "Uninhabited";
        case CivilizationEra::Prehistoric: return "Prehistoric";
        case CivilizationEra::Medieval: return "Medieval";
        case CivilizationEra::Industrial: return "Industrial";
        case CivilizationEra::SciFi: return "Sci-Fi";
    }
    return "Unknown";
}

uint64_t hashKeyTag(const PlanetKey& k, uint64_t tag) {
    return hashCombine(uint64_t(PlanetKeyHash{}(k)), tag);
}

}  // namespace

const char* triangulationModeName(TriangulationMode mode) {
    switch (mode) {
        case TriangulationMode::None: return "No Lock";
        case TriangulationMode::Sphere: return "Sphere (1P)";
        case TriangulationMode::Ring: return "Ring (2P)";
        case TriangulationMode::DualPoint: return "Dual-Point (3P)";
        case TriangulationMode::Pinpoint: return "Pinpoint (4P+)";
    }
    return "Unknown";
}

const char* triangulationModeTag(TriangulationMode mode) {
    switch (mode) {
        case TriangulationMode::None: return "---";
        case TriangulationMode::Sphere: return "SPH";
        case TriangulationMode::Ring: return "RNG";
        case TriangulationMode::DualPoint: return "DUAL";
        case TriangulationMode::Pinpoint: return "PIN";
    }
    return "---";
}

RevealTier revealTierForPct(int lockPct) {
    if (lockPct >= 100) return RevealTier::Locked;
    if (lockPct >= 75) return RevealTier::Identified;
    if (lockPct >= 25) return RevealTier::Category;
    return RevealTier::Unresolved;
}

const char* revealTierName(RevealTier tier) {
    switch (tier) {
        case RevealTier::Unresolved: return "Unresolved";
        case RevealTier::Category: return "Category";
        case RevealTier::Identified: return "Identified";
        case RevealTier::Locked: return "Locked";
    }
    return "Unknown";
}

const char* cosmicSignatureKindName(CosmicSignatureKind kind) {
    switch (kind) {
        case CosmicSignatureKind::InhabitedWorld: return "Inhabited World";
        case CosmicSignatureKind::DormantGate: return "Dormant Gate";
        case CosmicSignatureKind::AncientRuins: return "Ancient Ruins";
        case CosmicSignatureKind::PlayerOutpost: return "Player Outpost";
        case CosmicSignatureKind::OrbitalWormhole: return "Orbital Wormhole";
        case CosmicSignatureKind::RichAnomaly: return "Rich Anomaly";
    }
    return "Cosmic Signature";
}

std::string formatCosmicSignatureCode(uint64_t uid) {
    // Unambiguous alphanumeric alphabet (omits O/0 and I/1 for diegetic readability).
    static constexpr char kAlpha[] = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";
    constexpr uint64_t kBase = sizeof(kAlpha) - 1;
    const uint64_t h = mix64(uid ^ 0x534947434F444521ull);
    char buf[8];
    buf[0] = 'S';
    buf[1] = 'I';
    buf[2] = 'G';
    buf[3] = '-';
    buf[4] = kAlpha[h % kBase];
    buf[5] = kAlpha[(h / kBase) % kBase];
    buf[6] = kAlpha[(h / (kBase * kBase)) % kBase];
    buf[7] = '\0';
    return std::string(buf);
}

double probeRadiusAU(int step) {
    const int clamped = std::clamp(step, 0, kProbeRadiusStepCount - 1);
    return kProbeRadiusStepsAU[clamped];
}

TriangulationResult solveTriangulation(const std::vector<dvec3>& probes, double probeRadius,
                                       const dvec3& formationCentre, const dvec3& targetPos,
                                       double effectiveSigRadius, uint64_t sigHash) {
    TriangulationResult out;
    if (probes.empty() || probeRadius <= 1e-12) return out;

    std::vector<dvec3> hitting;
    hitting.reserve(probes.size());
    dvec3 hitCentroid;
    for (const dvec3& p : probes) {
        if (length(p - targetPos) <= probeRadius + 1e-9) {
            hitting.push_back(p);
            hitCentroid += p;
        }
    }

    const int n = int(hitting.size());
    out.probeHits = n;
    if (n == 0) return out;

    hitCentroid = hitCentroid / double(n);

    if (n == 1) out.mode = TriangulationMode::Sphere;
    else if (n == 2) out.mode = TriangulationMode::Ring;
    else if (n == 3) out.mode = TriangulationMode::DualPoint;
    else out.mode = TriangulationMode::Pinpoint;

    // Coverage caps: 1 probe ~35%, 2 probes ~65%, 3 probes ~90%, 4+ probes 100%.
    double cap = 0.35;
    if (n == 2) cap = 0.65;
    else if (n == 3) cap = 0.90;
    else if (n >= 4) cap = 1.00;

    // Centroid alignment & geometric tightness.
    const dvec3 refCentre = (n >= 4) ? formationCentre : hitCentroid;
    const double offsetRatio = length(targetPos - refCentre) / probeRadius;
    out.centroidOffsetRatio = offsetRatio;
    out.spreadQuality = computeSpreadQuality(hitting, hitCentroid, probeRadius);

    const double effRad = std::max(effectiveSigRadius, 1e-6);
    const double radiusTightness = std::sqrt(std::min(1.0, effRad / probeRadius));
    const double tolerance = n >= 8 ? 0.25 : 0.14;
    const double centring = offsetRatio <= tolerance
                                ? 1.0
                                : std::max(0.0, 1.0 - (offsetRatio - tolerance) / std::max(1.0 - tolerance, 1e-6));

    // Blend centring, radius tightness, and 3D spread quality.
    const double spreadTerm = (n >= 2) ? (0.75 + 0.25 * out.spreadQuality) : 1.0;
    const double quality = std::clamp(radiusTightness * (0.35 + 0.65 * centring) * spreadTerm, 0.0, 1.0);

    if (n >= 4 && radiusTightness >= 0.9999 && centring >= 0.9999 && out.spreadQuality >= 0.45) {
        out.signalStrength = 1.0f;
        out.lockPct = 100;
    } else {
        const double rawSig = std::clamp(cap * quality, 0.01, cap);
        out.signalStrength = float(rawSig);
        const int maxPct = (n >= 4) ? 99 : int(std::round(cap * 100.0));
        out.lockPct = std::clamp(int(std::floor(rawSig * 100.0)), 1, maxPct);
    }

    // Physically grounded 3D estimate & uncertainty based on sphere intersection geometry.
    const double remaining = 1.0 - double(out.lockPct) / 100.0;
    const dvec3 jitterDir = unitDirFromHash(hashCombine(sigHash, uint64_t(out.lockPct) * 131u + uint64_t(n)));

    if (out.lockPct >= 100) {
        out.estimate = targetPos;
        out.uncertainty = 0.0;
    } else if (n == 1) {
        // Sphere ambiguity: target lies inside hitting[0]'s sphere of radius probeRadius.
        out.uncertainty = probeRadius * std::max(0.25, remaining * 0.65);
        out.estimate = targetPos + jitterDir * (out.uncertainty * 0.55);
    } else if (n == 2) {
        // Ring ambiguity: intersection of two equal spheres of radius R centered at p0, p1.
        const dvec3 mid = (hitting[0] + hitting[1]) * 0.5;
        const dvec3 axisVec = hitting[1] - hitting[0];
        const double sep = length(axisVec);
        const double ringR = std::sqrt(std::max(0.0, probeRadius * probeRadius - 0.25 * sep * sep));
        out.uncertainty = std::min(probeRadius * remaining * 0.55, std::max(ringR * 0.65, probeRadius * 0.08));
        if (sep > 1e-9) {
            const dvec3 axis = axisVec / sep;
            dvec3 u, v;
            orthoBasis(axis, u, v);
            // Project jitter onto the intersection ring plane.
            const double angle = std::atan2(dot(jitterDir, v), dot(jitterDir, u));
            const dvec3 ringOffset = (u * std::cos(angle) + v * std::sin(angle)) * (out.uncertainty * 0.5);
            out.estimate = targetPos + ringOffset;
        } else {
            out.estimate = mid + jitterDir * (out.uncertainty * 0.5);
        }
    } else if (n == 3) {
        // Dual-point ambiguity: 3 probes define a plane; reflection across that plane gives mirror candidate.
        const dvec3 e1 = hitting[1] - hitting[0];
        const dvec3 e2 = hitting[2] - hitting[0];
        const dvec3 normalRaw = cross(e1, e2);
        const double normalLen = length(normalRaw);
        out.uncertainty = probeRadius * remaining * 0.40;
        out.estimate = targetPos + jitterDir * (out.uncertainty * 0.45);
        if (normalLen > 1e-9) {
            const dvec3 planeN = normalRaw / normalLen;
            const double signedDist = dot(targetPos - hitting[0], planeN);
            out.hasMirrorCandidate = true;
            out.mirrorEstimate = targetPos - planeN * (2.0 * signedDist) - jitterDir * (out.uncertainty * 0.45);
        }
    } else {
        // 4+ probes: unique 3D trilateration converging tightly on targetPos.
        out.uncertainty = probeRadius * remaining * 0.35;
        out.estimate = targetPos + jitterDir * (out.uncertainty * 0.45);
    }

    out.suggestedCentre = out.estimate;
    out.suggestTighten = (n >= 4 && offsetRatio <= 0.30 && out.lockPct < 100);
    return out;
}

std::vector<CosmicSignature> generateSystemCosmicSignatures(
    const StarSystem& system, const GalaxyCell& galaxyCell, const PlanetKey& hub,
    const std::vector<int>& outpostPlanets) {
    std::vector<CosmicSignature> out;

    // 1. Planet-based signatures: InhabitedWorld, AncientRuins, DormantGate.
    for (const Planet& p : system.planets) {
        const PlanetKey key{galaxyCell, system.id, p.index};
        const CivilizationProfile civ = classifyPlanet(p, key == hub);
        const bool civilized = civ.era != CivilizationEra::None;
        if (civilized || p.gate) {
            CosmicSignature sig;
            sig.key = key;
            sig.uid = hashKeyTag(key, 0x574F524C4401ull);
            sig.code = formatCosmicSignatureCode(sig.uid);
            sig.era = civ.era;
            sig.posAU = p.posKm / kAuKm;
            sig.name = p.name;
            sig.baseRadiusAU = std::clamp(civ.signal.signatureRadius, 0.55f, 1.35f);
            sig.signalStrength = std::max({civ.signal.biosphere, civ.signal.thermal,
                                           civ.signal.em, civ.signal.gravitic, 0.25f});
            sig.clueEligible = isClueEligibleWorld(civ, p.gate);

            if (!civilized) {
                sig.kind = CosmicSignatureKind::DormantGate;
            } else if (civ.state == SettlementState::Ruins) {
                sig.kind = CosmicSignatureKind::AncientRuins;
            } else {
                sig.kind = CosmicSignatureKind::InhabitedWorld;
            }
            out.push_back(std::move(sig));
        }
    }

    // 2. Player Outpost beacons on claimed planets in this system.
    for (int planetIdx : outpostPlanets) {
        if (planetIdx < 0 || planetIdx >= int(system.planets.size())) continue;
        const Planet& p = system.planets[size_t(planetIdx)];
        const PlanetKey key{galaxyCell, system.id, planetIdx};
        CosmicSignature sig;
        sig.key = key;
        sig.uid = hashKeyTag(key, 0x4F5554504F5354ull);
        sig.code = formatCosmicSignatureCode(sig.uid);
        sig.kind = CosmicSignatureKind::PlayerOutpost;
        sig.era = CivilizationEra::SciFi;
        sig.posAU = p.posKm / kAuKm;
        sig.name = p.name + " Outpost";
        sig.baseRadiusAU = 1.20f;
        sig.signalStrength = 0.85f;
        sig.clueEligible = false;
        out.push_back(std::move(sig));
    }

    // 3. Orbital Wormhole signature (if system has a stable wormhole).
    if (system.wormhole) {
        const PlanetKey key{galaxyCell, system.id, -1};
        CosmicSignature sig;
        sig.key = key;
        sig.uid = hashKeyTag(key, 0x574F524D484F4Cull);
        sig.code = formatCosmicSignatureCode(sig.uid);
        sig.kind = CosmicSignatureKind::OrbitalWormhole;
        sig.posAU = system.wormhole->posKm / kAuKm;
        sig.name = "Wormhole -> " + system.wormhole->destName;
        sig.baseRadiusAU = 1.20f;
        sig.signalStrength = 0.95f;
        sig.clueEligible = false;
        out.push_back(std::move(sig));
    }

    // 4. Deterministic Rich Anomaly (ore/debris field) generated from system seed.
    const uint64_t sysSeed = hashCombine(uint64_t(galaxyCell.x), uint64_t(galaxyCell.y),
                                         uint64_t(galaxyCell.z), uint64_t(system.id.cell.x),
                                         uint64_t(system.id.cell.y), uint64_t(system.id.cell.z),
                                         uint64_t(system.id.index), 0x414E4F4D414C59ull);
    Rng rng(sysSeed);
    const int anomalyCount = rng.uniform() < 0.55 ? 2 : 1;
    static constexpr const char* kAnomalyNames[] = {
        "Metallic Debris Field",
        "Rich Asteroid Pocket",
        "Drifting Ore Cluster",
        "Shattered Moon Belt",
    };
    for (int i = 0; i < anomalyCount; ++i) {
        const double distAU = rng.range(0.65, 6.5);
        const double angle = rng.range(0.0, 2.0 * kPi);
        const double incl = rng.range(-0.18, 0.18);
        const PlanetKey key{galaxyCell, system.id, -(10 + i)};
        CosmicSignature sig;
        sig.key = key;
        sig.uid = hashCombine(sysSeed, uint64_t(i + 1) * 0x9E3779B97F4A7C15ull);
        sig.code = formatCosmicSignatureCode(sig.uid);
        sig.kind = CosmicSignatureKind::RichAnomaly;
        sig.posAU = {distAU * std::cos(angle), distAU * incl, distAU * std::sin(angle)};
        sig.name = kAnomalyNames[rng.next() % 4];
        sig.baseRadiusAU = float(rng.range(0.75, 1.05));
        sig.signalStrength = float(rng.range(0.35, 0.70));
        sig.clueEligible = false;
        out.push_back(std::move(sig));
    }

    return out;
}

std::string ProbeContact::displayLabel(const dvec3& shipPosAU) const {
    const double distAU = length(estimateAU - shipPosAU);
    switch (tier) {
        case RevealTier::Unresolved:
            return fmt("%s  Unresolved cosmic signature", sig.code.c_str());
        case RevealTier::Category: {
            const double coarse = std::max(0.1, std::round(distAU * 2.0) * 0.5);
            return fmt("%s  ~%.1f AU", cosmicSignatureKindName(sig.kind), coarse);
        }
        case RevealTier::Identified:
            if (sig.kind == CosmicSignatureKind::InhabitedWorld && sig.era != CivilizationEra::None) {
                return fmt("%s (%s)  -  %s", cosmicSignatureKindName(sig.kind),
                           eraLabel(sig.era), sig.name.c_str());
            }
            return fmt("%s  -  %s", cosmicSignatureKindName(sig.kind), sig.name.c_str());
        case RevealTier::Locked:
            if (sig.kind == CosmicSignatureKind::InhabitedWorld && sig.era != CivilizationEra::None) {
                return fmt("[LOCKED] %s (%s)  -  %s  (%.2f AU)",
                           sig.name.c_str(), eraLabel(sig.era),
                           cosmicSignatureKindName(sig.kind), distAU);
            }
            return fmt("[LOCKED] %s  -  %s  (%.2f AU)",
                       sig.name.c_str(), cosmicSignatureKindName(sig.kind), distAU);
    }
    return sig.code;
}

// ---- ProbeArray --------------------------------------------------------------------------------

void ProbeArray::deploy(const dvec3& centreAU, int radiusStep, int probeCount) {
    deployed_ = true;
    probeCount_ = std::clamp(probeCount, 1, kMaxProbes);
    radiusStep_ = std::clamp(radiusStep, 0, kProbeRadiusStepCount - 1);
    centreAU_ = centreAU;
    rebuildFormation();
}

void ProbeArray::recall() {
    deployed_ = false;
    probes_.clear();
}

void ProbeArray::setRadiusStep(int step) {
    radiusStep_ = std::clamp(step, 0, kProbeRadiusStepCount - 1);
    if (deployed_) rebuildFormation();
}

bool ProbeArray::tightenRadius() {
    if (radiusStep_ <= 0) return false;
    --radiusStep_;
    if (deployed_) rebuildFormation();
    return true;
}

bool ProbeArray::widenRadius() {
    if (radiusStep_ >= kProbeRadiusStepCount - 1) return false;
    ++radiusStep_;
    if (deployed_) rebuildFormation();
    return true;
}

void ProbeArray::centreOn(const dvec3& posAU) {
    centreAU_ = posAU;
    if (deployed_) rebuildFormation();
}

void ProbeArray::shiftCentre(const dvec3& deltaAU) {
    centreAU_ += deltaAU;
    if (deployed_) rebuildFormation();
}

void ProbeArray::clearHistory() { history_.clear(); }

int ProbeArray::bestLockPct(uint64_t uid) const {
    const auto it = history_.find(uid);
    return it == history_.end() ? 0 : it->second.bestLockPct;
}

void ProbeArray::rebuildFormation() {
    probes_.clear();
    const double r = radiusAU();
    // 3D regular tetrahedral vertices at distance 0.5 * r from centreAU_.
    // When probeCount_ < 4, we deploy the first `probeCount_` vertices of the tetrahedron
    // (1 probe sits at centreAU_ for clean 1-probe sphere scanning).
    static const dvec3 kTetra[kMaxProbes] = {
        { 1.0,  1.0,  1.0},
        { 1.0, -1.0, -1.0},
        {-1.0,  1.0, -1.0},
        {-1.0, -1.0,  1.0},
    };
    const double s = (0.5 * r) / std::sqrt(3.0);
    probes_.reserve(size_t(probeCount_));
    for (int i = 0; i < probeCount_; ++i) {
        DeployedProbe dp;
        dp.index = i;
        dp.radiusAU = r;
        dp.posAU = (probeCount_ == 1) ? centreAU_ : (centreAU_ + kTetra[i] * s);
        probes_.push_back(dp);
    }
}

std::vector<ProbeContact> ProbeArray::analyzePulse(const std::vector<CosmicSignature>& signatures) {
    std::vector<ProbeContact> out;
    if (!deployed_ || probes_.empty()) return out;

    std::vector<dvec3> probePos;
    probePos.reserve(probes_.size());
    for (const DeployedProbe& p : probes_) probePos.push_back(p.posAU);
    const double r = radiusAU();

    for (const CosmicSignature& sig : signatures) {
        // Effective signature radius in AU (tightest step 0.25 AU locks even faint anomalies).
        const double effSigAU = double(sig.baseRadiusAU) * (0.6 + 0.4 * double(sig.signalStrength)) * 0.45;
        const TriangulationResult tri = solveTriangulation(probePos, r, centreAU_, sig.posAU, effSigAU, sig.uid);

        auto it = history_.find(sig.uid);
        if (tri.probeHits > 0) {
            if (it == history_.end()) {
                Tracked t;
                t.bestSignal = tri.signalStrength;
                t.bestLockPct = tri.lockPct;
                t.bestHits = tri.probeHits;
                t.bestMode = tri.mode;
                t.estimateAU = tri.estimate;
                t.hasMirror = tri.hasMirrorCandidate;
                t.mirrorAU = tri.mirrorEstimate;
                t.uncertaintyAU = tri.uncertainty;
                it = history_.emplace(sig.uid, t).first;
            } else {
                if (tri.signalStrength > it->second.bestSignal) {
                    it->second.bestSignal = tri.signalStrength;
                }
                if (tri.lockPct > it->second.bestLockPct) {
                    it->second.bestLockPct = tri.lockPct;
                }
                if (tri.probeHits > it->second.bestHits) {
                    it->second.bestHits = tri.probeHits;
                    it->second.bestMode = tri.mode;
                }
                if (tri.uncertainty < it->second.uncertaintyAU) {
                    it->second.estimateAU = tri.estimate;
                    it->second.hasMirror = tri.hasMirrorCandidate;
                    it->second.mirrorAU = tri.mirrorEstimate;
                    it->second.uncertaintyAU = tri.uncertainty;
                }
            }
            if (it->second.bestLockPct >= 100) {
                it->second.bestSignal = 1.0f;
                it->second.estimateAU = sig.posAU;
                it->second.hasMirror = false;
                it->second.uncertaintyAU = 0.0;
            }
        }

        if (it == history_.end()) continue;

        ProbeContact c;
        c.sig = sig;
        c.signalStrength = it->second.bestSignal;
        c.lockPct = it->second.bestLockPct;
        c.lastProbeHits = tri.probeHits;
        c.mode = (tri.probeHits > 0) ? tri.mode : it->second.bestMode;
        c.tier = revealTierForPct(c.lockPct);
        c.estimateAU = it->second.estimateAU;
        c.hasMirrorCandidate = it->second.hasMirror && c.lockPct < 100;
        c.mirrorEstimateAU = it->second.mirrorAU;
        c.uncertaintyAU = it->second.uncertaintyAU;
        c.warpable = (c.lockPct >= 100);
        c.earthClueBonus = (c.lockPct >= 100 && it->second.bestHits >= 4 && sig.clueEligible);
        c.suggestTighten = tri.suggestTighten;
        c.suggestedCentreAU = (tri.probeHits > 0) ? tri.suggestedCentre : it->second.estimateAU;
        out.push_back(std::move(c));
    }

    std::stable_sort(out.begin(), out.end(), [](const ProbeContact& a, const ProbeContact& b) {
        if (a.lockPct != b.lockPct) return a.lockPct > b.lockPct;
        return a.signalStrength > b.signalStrength;
    });
    return out;
}

}  // namespace wx
