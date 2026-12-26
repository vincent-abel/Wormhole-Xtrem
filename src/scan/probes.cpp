#include "scan/probes.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "core/hash.h"
#include "world/address.h"

namespace wx {

namespace {

constexpr double kGalacticSteps[] = {256.0, 128.0, 64.0, 32.0, 16.0, 8.0};
constexpr double kSystemSteps[] = {16.0, 8.0, 4.0, 2.0, 1.0, 0.5, 0.25, 0.05};
constexpr int kGalacticStepCount = int(sizeof kGalacticSteps / sizeof kGalacticSteps[0]);
constexpr int kSystemStepCount = int(sizeof kSystemSteps / sizeof kSystemSteps[0]);

// The size a signature of radius 1 has at a scale: a formation tightened to it places the signature
// exactly. A metropolis (radius 1.3) is pinned down a step or two before a ruin (0.6); the smallest
// and faintest signature still locks at the last step.
double baseUnit(ScanScale scale) { return scale == ScanScale::Galactic ? 24.0 : 0.25; }

float bandValue(const SignalProfile& s, SignalBand b) {
    switch (b) {
        case SignalBand::Biosphere: return s.biosphere;
        case SignalBand::Thermal: return s.thermal;
        case SignalBand::EM: return s.em;
        case SignalBand::Gravitic: return s.gravitic;
    }
    return 0.0f;
}

const char* bandShortName(SignalBand b) {
    switch (b) {
        case SignalBand::Biosphere: return "Biosphere";
        case SignalBand::Thermal: return "Thermal";
        case SignalBand::EM: return "EM";
        case SignalBand::Gravitic: return "Gravitic";
    }
    return "?";
}

// How much a signature is worth finding, to choose the one a whole system shows at the galactic scale.
int notability(const Signature& s) {
    switch (s.kind) {
        case SignatureKind::Wormhole: return 0;
        case SignatureKind::RichAnomaly: return 0;
        case SignatureKind::PlayerOutpost: return 4;
        case SignatureKind::Gate: return 1;
        case SignatureKind::Ruins: return 2;
        default: return s.state == SettlementState::Metropolis ? 5 : (s.state == SettlementState::Outpost ? 4 : 3);
    }
}

void fillBands(Signature& sig) {
    constexpr SignalBand kBands[] = {SignalBand::Gravitic, SignalBand::EM, SignalBand::Thermal, SignalBand::Biosphere};
    SignalBand best = SignalBand::Gravitic, next = SignalBand::Gravitic;
    float bestV = -1.0f, nextV = -1.0f;
    for (SignalBand b : kBands) {
        const float v = bandValue(sig.signal, b);
        if (v > bestV) {
            next = best;
            nextV = bestV;
            best = b;
            bestV = v;
        } else if (v > nextV) {
            next = b;
            nextV = v;
        }
    }
    sig.band = best;
    sig.second = next;
    sig.strength = std::max(0.0f, bestV);
    sig.hasSecond = nextV >= 0.15f && nextV >= 0.4f * bestV;
}

// What a signature draws its number and its estimates from: its world, and its category when it is
// not the world's own.
uint64_t signatureHash(const PlanetKey& k, SignatureCategory category) {
    const uint64_t world = PlanetKeyHash{}(k);
    return category == SignatureCategory::World ? world : hashCombine(world, uint64_t(category));
}

uint32_t signatureNumber(const PlanetKey& k, SignatureCategory category) { return 100u + uint32_t(signatureHash(k, category) % 900u); }

// A direction of its own for each signature, so that its estimates line up from one scan to the next.
dvec3 hashDirection(uint64_t h) {
    Rng rng(h);
    const double z = rng.range(-1.0, 1.0), a = rng.range(0.0, 2.0 * kPi);
    const double r = std::sqrt(std::max(0.0, 1.0 - z * z));
    return {r * std::cos(a), z, r * std::sin(a)};
}

}  // namespace

const char* scanUnit(ScanScale scale) { return scale == ScanScale::Galactic ? "ly" : "AU"; }

int scanStepCount(ScanScale scale) { return scale == ScanScale::Galactic ? kGalacticStepCount : kSystemStepCount; }

double scanRadius(ScanScale scale, int step) {
    step = std::clamp(step, 0, scanStepCount(scale) - 1);
    return scale == ScanScale::Galactic ? kGalacticSteps[step] : kSystemSteps[step];
}

double dscanRange(ScanScale scale) { return scale == ScanScale::Galactic ? 256.0 : 1.0e9; }

int formationProbeCount(Formation f) { return f == Formation::Tetra4 ? 4 : 8; }
const char* formationName(Formation f) { return f == Formation::Tetra4 ? "Tetra 4" : "Pinpoint 8"; }
double scanCooldownSeconds(Formation f) { return f == Formation::Tetra4 ? 1.5 : 2.5; }

std::vector<dvec3> probePositions(const ProbeFormation& f, ScanScale scale) {
    const double d = 0.5 * scanRadius(scale, f.step);
    std::vector<dvec3> out;
    if (f.kind == Formation::Tetra4) {
        const double s = d / std::sqrt(3.0);
        for (const dvec3& v : {dvec3(1, 1, 1), dvec3(1, -1, -1), dvec3(-1, 1, -1), dvec3(-1, -1, 1)}) out.push_back(f.centre + v * s);
    } else {
        const double s = d / std::sqrt(3.0);
        for (int i = 0; i < 8; ++i) out.push_back(f.centre + dvec3((i & 1) ? s : -s, (i & 2) ? s : -s, (i & 4) ? s : -s));
    }
    return out;
}

const char* signalBandName(SignalBand band) {
    switch (band) {
        case SignalBand::Biosphere: return "Biosphere";
        case SignalBand::Thermal: return "Thermal emission";
        case SignalBand::EM: return "EM emission";
        case SignalBand::Gravitic: return "Gravitic distortion";
    }
    return "Unknown";
}

const char* signatureKindName(SignatureKind kind) {
    switch (kind) {
        case SignatureKind::Gate: return "Gate in the wild";
        case SignatureKind::Ruins: return "Ruins";
        case SignatureKind::Prehistoric: return "Prehistoric tribes";
        case SignatureKind::Medieval: return "Medieval civilization";
        case SignatureKind::Industrial: return "Industrial world";
        case SignatureKind::SciFi: return "Sci-fi civilization";
        case SignatureKind::Energy: return "Energy signature";
        case SignatureKind::Mineral: return "Mineral signature";
        case SignatureKind::Wormhole: return "Stable wormhole";
        case SignatureKind::PlayerOutpost: return "Player outpost";
        case SignatureKind::RichAnomaly: return "Rich anomaly";
    }
    return "Unknown";
}

bool planetSignature(const Planet& planet, const PlanetKey& key, const CivilizationProfile& civ, Signature& out) {
    const bool civilized = civ.era != CivilizationEra::None;
    if (!civilized && !planet.gate) return false;
    Signature s;
    s.key = key;
    s.number = signatureNumber(key, SignatureCategory::World);
    s.signal = civ.signal;
    s.era = civ.era;
    s.state = civ.state;
    s.gate = planet.gate;
    s.place = planet.name;
    s.pos = planet.posKm / kAuKm;
    if (!civilized) s.kind = SignatureKind::Gate;
    else if (civ.state == SettlementState::Ruins) s.kind = SignatureKind::Ruins;
    else {
        switch (civ.era) {
            case CivilizationEra::Prehistoric: s.kind = SignatureKind::Prehistoric; break;
            case CivilizationEra::Medieval: s.kind = SignatureKind::Medieval; break;
            case CivilizationEra::Industrial: s.kind = SignatureKind::Industrial; break;
            default: s.kind = SignatureKind::SciFi; break;
        }
    }
    fillBands(s);
    out = s;
    return true;
}

Signature resourceSignature(const Planet& planet, const PlanetKey& key, SignatureCategory category) {
    Signature s;
    s.key = key;
    s.category = category;
    s.number = signatureNumber(key, category);
    const bool energy = category == SignatureCategory::Energy;
    s.kind = energy ? SignatureKind::Energy : SignatureKind::Mineral;
    // The cores shine clear across a system; ore is duller, and wants the tightest formation.
    if (energy) {
        s.signal.em = 0.65f;
        s.signal.gravitic = 0.20f;
        s.signal.signatureRadius = 1.3f;
    } else {
        s.signal.gravitic = 0.40f;
        s.signal.thermal = 0.15f;
        s.signal.signatureRadius = 1.0f;
    }
    s.place = planet.name;
    s.pos = planet.posKm / kAuKm;
    fillBands(s);
    return s;
}

Signature wormholeSignature(const StarSystem& system, const GalaxyCell& galaxyCell) {
    Signature s;
    s.key = PlanetKey{galaxyCell, system.id, -1};
    s.category = SignatureCategory::Wormhole;
    s.number = signatureNumber(s.key, SignatureCategory::Wormhole);
    s.kind = SignatureKind::Wormhole;
    s.signal.gravitic = 0.95f;
    s.signal.em = 0.30f;
    s.signal.signatureRadius = 1.2f;
    if (system.wormhole) {
        s.place = system.wormhole->destName;
        s.pos = system.wormhole->posKm / kAuKm;
    }
    fillBands(s);
    return s;
}

Signature outpostSignature(const Planet& planet, const PlanetKey& key) {
    Signature s;
    s.key = key;
    s.category = SignatureCategory::Outpost;
    s.number = signatureNumber(key, SignatureCategory::Outpost);
    s.kind = SignatureKind::PlayerOutpost;
    s.signal.em = 0.85f;
    s.signal.thermal = 0.40f;
    s.signal.signatureRadius = 1.2f;
    s.place = planet.name + " Outpost";
    s.pos = planet.posKm / kAuKm;
    fillBands(s);
    return s;
}

std::vector<Signature> richAnomalySignatures(const StarSystem& system, const GalaxyCell& galaxyCell) {
    std::vector<Signature> out;
    const uint64_t sysSeed = hashCombine(uint64_t(galaxyCell.x), uint64_t(galaxyCell.y),
                                         uint64_t(galaxyCell.z), uint64_t(system.id.cell.x),
                                         uint64_t(system.id.cell.y), uint64_t(system.id.cell.z),
                                         uint64_t(system.id.index), 0x414E4F4D414C59ull);
    Rng rng(sysSeed);
    const int count = rng.uniform() < 0.55 ? 2 : 1;
    static constexpr const char* kNames[] = {
        "Metallic Debris Field",
        "Rich Asteroid Pocket",
        "Drifting Ore Cluster",
        "Shattered Moon Belt",
    };
    for (int i = 0; i < count; ++i) {
        const double distAU = rng.range(0.65, 6.5);
        const double angle = rng.range(0.0, 2.0 * kPi);
        const double incl = rng.range(-0.18, 0.18);
        Signature s;
        s.key = PlanetKey{galaxyCell, system.id, -(10 + i)};
        s.category = SignatureCategory::Anomaly;
        s.number = signatureNumber(s.key, SignatureCategory::Anomaly);
        s.kind = SignatureKind::RichAnomaly;
        s.signal.gravitic = float(rng.range(0.35, 0.65));
        s.signal.thermal = float(rng.range(0.20, 0.45));
        s.signal.signatureRadius = float(rng.range(0.80, 1.10));
        s.place = kNames[rng.next() % 4];
        s.pos = {distAU * std::cos(angle), distAU * incl, distAU * std::sin(angle)};
        fillBands(s);
        out.push_back(std::move(s));
    }
    return out;
}

std::vector<Signature> systemSignatures(const StarSystem& system, const GalaxyCell& galaxyCell, const PlanetKey& hub) {
    std::vector<Signature> out;
    for (const Planet& p : system.planets) {
        const PlanetKey key{galaxyCell, system.id, p.index};
        Signature s;
        if (planetSignature(p, key, classifyPlanet(p, key == hub), s)) out.push_back(s);
    }
    if (system.wormhole) out.push_back(wormholeSignature(system, galaxyCell));
    return out;
}

bool systemSignatureOfCell(const Galaxy& galaxy, const GalaxyCell& galaxyCell, const CellKey& cell, const PlanetKey& hub, Signature& out) {
    if (cell.level != 1 || !galaxy.cellInsideGalaxy(cell)) return false;
    const std::vector<Star> stars = galaxy.generateCell(cell);
    if (stars.empty()) return false;
    const StarId id{cell, 0};
    const StarSystem sys = generateSystem(galaxy, id, stars[0]);
    const std::vector<Signature> sigs = systemSignatures(sys, galaxyCell, hub);
    if (sigs.empty()) return false;
    // The system shows its most notable world, with the strongest of each band of all its worlds.
    const Signature* top = &sigs[0];
    for (const Signature& s : sigs)
        if (notability(s) > notability(*top)) top = &s;
    Signature merged = *top;
    for (const Signature& s : sigs) {
        merged.signal.biosphere = std::max(merged.signal.biosphere, s.signal.biosphere);
        merged.signal.thermal = std::max(merged.signal.thermal, s.signal.thermal);
        merged.signal.em = std::max(merged.signal.em, s.signal.em);
        merged.signal.gravitic = std::max(merged.signal.gravitic, s.signal.gravitic);
        merged.signal.signatureRadius = std::max(merged.signal.signatureRadius, s.signal.signatureRadius);
    }
    merged.pos = sys.starPos;
    fillBands(merged);
    out = merged;
    return true;
}

std::vector<Signature> galacticSignatures(const Galaxy& galaxy, const GalaxyCell& galaxyCell, const dvec3& centreLy, double rangeLy,
                                          const PlanetKey& hub) {
    std::vector<Signature> out;
    const CellKey lo = Galaxy::cellAt(1, centreLy - dvec3(rangeLy, rangeLy, rangeLy));
    const CellKey hi = Galaxy::cellAt(1, centreLy + dvec3(rangeLy, rangeLy, rangeLy));
    for (int z = lo.z; z <= hi.z; ++z)
        for (int y = lo.y; y <= hi.y; ++y)
            for (int x = lo.x; x <= hi.x; ++x) {
                Signature s;
                if (!systemSignatureOfCell(galaxy, galaxyCell, CellKey{1, x, y, z}, hub, s)) continue;
                if (length(s.pos - centreLy) <= rangeLy) out.push_back(s);
            }
    return out;
}

int scanLock(const ProbeFormation& f, ScanScale scale, const Signature& sig, int* hits) {
    const double radius = scanRadius(scale, f.step);
    int n = 0;
    for (const dvec3& p : probePositions(f, scale))
        if (length(p - sig.pos) <= radius) ++n;
    if (hits) *hits = n;
    if (n == 0) return 0;
    const double cap = n == 1 ? 20.0 : (n <= 3 ? 60.0 : 100.0);
    // How tight the formation is round the signature: a strong, wide signature is pinned down with a
    // larger radius than a faint, small one.
    const double effRadius = double(sig.signal.signatureRadius) * (0.6 + 0.4 * double(sig.strength)) * baseUnit(scale);
    const double size = std::sqrt(std::min(1.0, effRadius / radius));
    // How well it is centred: the eight probes forgive more than the four.
    const double tolerance = f.kind == Formation::Pinpoint8 ? 0.25 : 0.12;
    const double offset = length(sig.pos - f.centre) / radius;
    const double centring = offset <= tolerance ? 1.0 : std::max(0.0, 1.0 - (offset - tolerance) / (1.0 - tolerance));
    const double quality = size * (0.35 + 0.65 * centring);
    if (cap >= 100.0 && quality >= 0.9999) return 100;
    return std::clamp(int(std::floor(cap * quality)), n > 0 ? 1 : 0, 99);
}

void scanEstimate(const Signature& sig, ScanScale scale, int lockPct, double formationRadius, dvec3& estimate, double& uncertainty) {
    (void)scale;
    const double left = 1.0 - std::clamp(lockPct, 0, 100) / 100.0;
    uncertainty = formationRadius * left * 0.5;
    const dvec3 dir = hashDirection(hashCombine(signatureHash(sig.key, sig.category), uint64_t(lockPct)));
    estimate = sig.pos + dir * (uncertainty * 0.6);
}

LockTier lockTier(int lockPct) {
    if (lockPct >= 100) return LockTier::Green;
    if (lockPct >= 75) return LockTier::Amber;
    if (lockPct >= 25) return LockTier::Yellow;
    return LockTier::Red;
}

std::string signatureName(const Signature& sig) {
    char buf[16];
    std::snprintf(buf, sizeof buf, "SIG-%03u", unsigned(sig.number % 1000u));
    return buf;
}

std::string rawSignalText(const Signature& sig) {
    if (sig.category != SignatureCategory::World && sig.category != SignatureCategory::Wormhole) return signatureKindName(sig.kind);
    if (sig.hasSecond) return std::string(bandShortName(sig.band)) + " + " + bandShortName(sig.second);
    const char* strength = sig.strength >= 0.7f ? "Strong" : (sig.strength >= 0.35f ? "Moderate" : "Faint");
    const char* phrase = "";
    switch (sig.band) {
        case SignalBand::Biosphere: phrase = "biosphere"; break;
        case SignalBand::Thermal: phrase = "thermal emission"; break;
        case SignalBand::EM: phrase = "EM emission"; break;
        case SignalBand::Gravitic: phrase = "gravitic distortion"; break;
    }
    return std::string(strength) + " " + phrase;
}

std::string scanResultLabel(const ScanResult& r, const GalaxyCell& relativeTo) {
    switch (lockTier(r.lockPct)) {
        case LockTier::Red: return rawSignalText(r.sig);
        case LockTier::Yellow: return signatureKindName(r.sig.kind);
        case LockTier::Amber: return std::string(signatureKindName(r.sig.kind)) + ", " + r.sig.place;
        case LockTier::Green: {
            std::string code;
            if (r.sig.category == SignatureCategory::World) encodePlanetCode(r.sig.key, relativeTo, code);
            return std::string(signatureKindName(r.sig.kind)) + ", " + r.sig.place + (code.empty() ? "" : "  [" + code + "]");
        }
    }
    return {};
}

std::vector<ScanResult> ProbeScanner::scan(const ProbeFormation& f, ScanScale scale, const std::vector<Signature>& sigs) {
    std::vector<ScanResult> out;
    const double radius = scanRadius(scale, f.step);
    const std::vector<dvec3> probes = probePositions(f, scale);
    for (const Signature& s : sigs) {
        int hits = 0;
        const int lock = scanLock(f, scale, s, &hits);
        const double effRadius = double(s.signal.signatureRadius) * (0.6 + 0.4 * double(s.strength)) * baseUnit(scale);
        const TriangulationResult tri = solveTriangulation(probes, radius, f.centre, s.pos, effRadius, signatureHash(s.key, s.category));
        const Id id{s.key, s.category};
        auto it = best_.find(id);
        if (lock > 0) {
            // The lock is the best so far; the place is that of the scan that placed it most surely,
            // which may be a tighter scan with a lower lock.
            dvec3 estimate;
            double uncertainty = 0;
            scanEstimate(s, scale, lock, radius, estimate, uncertainty);
            if (it == best_.end()) it = best_.emplace(id, Best{lock, hits, estimate, uncertainty}).first;
            else {
                it->second.lock = std::max(it->second.lock, lock);
                if (uncertainty < it->second.uncertainty) {
                    it->second.estimate = estimate;
                    it->second.uncertainty = uncertainty;
                }
            }
            if (it->second.lock >= 100) {
                it->second.estimate = s.pos;
                it->second.uncertainty = 0;
            }
        }
        if (it == best_.end()) continue;
        it->second.hits = hits;
        ScanResult r;
        r.sig = s;
        r.lockPct = it->second.lock;
        r.hits = hits;
        r.mode = tri.mode;
        r.estimate = it->second.estimate;
        r.hasMirror = tri.hasMirrorCandidate && r.lockPct < 100;
        r.mirrorEstimate = tri.mirrorEstimate;
        r.uncertainty = it->second.uncertainty;
        r.suggestTighten = tri.suggestTighten && r.lockPct < 100;
        out.push_back(r);
    }
    std::stable_sort(out.begin(), out.end(), [](const ScanResult& a, const ScanResult& b) { return a.lockPct > b.lockPct; });
    return out;
}

int ProbeScanner::best(const PlanetKey& key, SignatureCategory category) const {
    const auto it = best_.find(Id{key, category});
    return it == best_.end() ? 0 : it->second.lock;
}

bool ProbeScanner::bestOf(const PlanetKey& key, int& lock, dvec3& estimate, double& uncertainty, SignatureCategory category) const {
    const auto it = best_.find(Id{key, category});
    if (it == best_.end()) return false;
    lock = it->second.lock;
    estimate = it->second.estimate;
    uncertainty = it->second.uncertainty;
    return true;
}

void ProbeScanner::reset() { best_.clear(); }

std::vector<ScanLock> ProbeScanner::locks() const {
    std::vector<ScanLock> out;
    out.reserve(best_.size());
    for (const auto& [id, b] : best_) out.push_back({id.key, id.category, b.lock, b.estimate, b.uncertainty});
    return out;
}

void ProbeScanner::restore(const std::vector<ScanLock>& locks) {
    best_.clear();
    for (const ScanLock& l : locks) best_.insert_or_assign(Id{l.key, l.category}, Best{l.lock, 0, l.estimate, l.uncertainty});
}

}  // namespace wx
