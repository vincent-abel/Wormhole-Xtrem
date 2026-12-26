// Probe scanning: what a pilot learns of the worlds round him without landing on them.
//
// Every world carries a signal profile (planet/civilization.h): life, heat, radio, and the gravity of
// a gate. Those signals are the signatures of this file. They are found at two scales: across the
// galaxy, where a signature is a whole star system and distances are in light-years, and inside a
// system, where a signature is one planet and distances are in astronomical units.
//
// A formation of four or eight probes is set round a centre with a radius chosen from fixed steps.
// Each scan counts, for every signature, how many probes reach it and how well the formation is
// centred and tightened on it; the result is a lock from 0 to 100 %. One probe can only tell that
// something is there (at most 20 %), two or three narrow it down (at most 60 %), four or more place
// it exactly. The best lock of each signature is kept until the scanner is reset. At 100 % the target
// is known: its civilization, its gate and its immutable code.
//
// Everything here is a pure function of the seeds and the formation, without graphics.
#pragma once
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "core/hash.h"
#include "core/math.h"
#include "galaxy/galaxy.h"
#include "galaxy/system.h"
#include "planet/civilization.h"
#include "world/probe_scan.h"
#include "world/types.h"

namespace wx {

enum class ScanScale : uint8_t { Galactic, System };

// Unit of positions and radii at a scale: light-years across the galaxy, astronomical units inside a system.
const char* scanUnit(ScanScale scale);

// The radius steps of a formation, largest first: 256 to 8 light-years, or 16 to 0.05 AU.
int scanStepCount(ScanScale scale);
double scanRadius(ScanScale scale, int step);    // step is clamped to the valid range
// How far the directional scanner reaches round the ship: 256 light-years, or the whole system.
double dscanRange(ScanScale scale);

enum class Formation : uint8_t { Tetra4, Pinpoint8 };
int formationProbeCount(Formation f);
const char* formationName(Formation f);
// Seconds between two scans of a formation: the small one is quicker.
double scanCooldownSeconds(Formation f);

struct ProbeFormation {
    Formation kind = Formation::Tetra4;
    dvec3 centre;            // in the scale's unit and frame (galactic light-years, or AU from the star)
    int step = 0;            // index into the radius steps
};
// Where the probes of a formation stand: a tetrahedron or a cube round the centre, half the radius away.
std::vector<dvec3> probePositions(const ProbeFormation& f, ScanScale scale);

enum class SignalBand : uint8_t { Biosphere, Thermal, EM, Gravitic };
const char* signalBandName(SignalBand band);

// What a signature turns out to be once it is identified.
enum class SignatureKind : uint8_t {
    Gate,          // a gate standing in the wild
    Ruins,         // a dead city
    Prehistoric,   // tribes round their fires
    Medieval,      // a kingdom of stone towns
    Industrial,    // factories and smoke
    SciFi,         // towers, aircars and radio
    Energy,        // energy cores lying on the ground
    Mineral,       // deposits of materials, or the debris of a dead city
    Wormhole,      // a stable orbital wormhole paired to another star
    PlayerOutpost, // a player-built outpost beacon on a world
    RichAnomaly,   // a rich ore / debris field drifting in the system
};
const char* signatureKindName(SignatureKind kind);

// A world gives at most one signature of each category: its own, with what lives and stands on it, and
// those of what lies there for a pilot to take. A system may also hold a stable orbital wormhole,
// player outposts, and rich orbital anomalies.
enum class SignatureCategory : uint8_t { World, Energy, Mineral, Wormhole, Outpost, Anomaly };

struct Signature {
    uint32_t number = 0;     // the anonymous number shown before it is identified: SIG-104
    PlanetKey key;           // the world it comes from (for a whole system, its strongest world)
    SignatureCategory category = SignatureCategory::World;
    dvec3 pos;               // in the scale's unit and frame
    SignalProfile signal;
    SignalBand band = SignalBand::Gravitic;   // the strongest band
    SignalBand second = SignalBand::Gravitic; // the next one, when it is strong enough (see hasSecond)
    bool hasSecond = false;
    float strength = 0.0f;   // 0..1, of the strongest band
    SignatureKind kind = SignatureKind::Gate;
    CivilizationEra era = CivilizationEra::None;
    SettlementState state = SettlementState::Wild;
    bool gate = false;
    std::string place;       // the star or planet's name, shown from 75 %
    bool same(const Signature& o) const { return key == o.key && category == o.category; }
};

// The signature a world gives, if it gives one: a world with a gate, or with a civilization, living
// or dead. `key` names the world.
bool planetSignature(const Planet& planet, const PlanetKey& key, const CivilizationProfile& civ, Signature& out);

// The signature of the energy cores or of the materials lying on a world. It says nothing of the rest
// of that world: locking it does not make the world known. Only found inside a system.
Signature resourceSignature(const Planet& planet, const PlanetKey& key, SignatureCategory category);

// The gravitic signature of a stable orbital wormhole inside a system.
Signature wormholeSignature(const StarSystem& system, const GalaxyCell& galaxyCell);

// The beacon signature of a player outpost on a planet inside a system.
Signature outpostSignature(const Planet& planet, const PlanetKey& key);

// Deterministic rich ore / debris field anomaly signatures inside a system.
std::vector<Signature> richAnomalySignatures(const StarSystem& system, const GalaxyCell& galaxyCell);

// The signatures of the galaxy within `rangeLy` of a point: the gate systems (the first star of each
// 64-light-year cell) whose worlds give a signature, one per system, at the star's position.
// `hub` names the official hub world, which is a sci-fi metropolis whatever its seed says.
std::vector<Signature> galacticSignatures(const Galaxy& galaxy, const GalaxyCell& galaxyCell, const dvec3& centreLy, double rangeLy,
                                          const PlanetKey& hub);
// The signature of one gate system, if it has one (see galacticSignatures).
bool systemSignatureOfCell(const Galaxy& galaxy, const GalaxyCell& galaxyCell, const CellKey& cell, const PlanetKey& hub, Signature& out);
// The signatures of the planets of a system, at their positions in AU from the star.
std::vector<Signature> systemSignatures(const StarSystem& system, const GalaxyCell& galaxyCell, const PlanetKey& hub);

struct ScanResult {
    Signature sig;
    int lockPct = 0;         // the best lock so far, 0..100
    int hits = 0;            // probes that reached it in the last scan
    TriangulationMode mode = TriangulationMode::None;
    dvec3 estimate;          // where the scan places it: nearer the truth as the lock grows
    bool hasMirror = false;  // true in DualPoint (3-probe) mode when a symmetric mirror candidate exists
    dvec3 mirrorEstimate;    // symmetric mirror candidate for 3-probe intersection
    double uncertainty = 0;  // radius of the sphere it is in, in the scale's unit
    bool suggestTighten = false;
};

// The lock one scan gives on a signature, 0..100, and how many probes reach it.
int scanLock(const ProbeFormation& f, ScanScale scale, const Signature& sig, int* hits = nullptr);
// Where a scan at this lock places a signature, and how sure it is: a point at most `uncertainty`
// from the truth, the same for the same signature and lock.
void scanEstimate(const Signature& sig, ScanScale scale, int lockPct, double formationRadius, dvec3& estimate, double& uncertainty);

enum class LockTier : uint8_t { Red, Yellow, Amber, Green };
LockTier lockTier(int lockPct);
// What the HUD says of a result at its lock: the band only (< 25 %), the kind (< 75 %), the place too
// (< 100 %), then the immutable code. A resource says what it is from the start, and never the code.
std::string scanResultLabel(const ScanResult& r, const GalaxyCell& relativeTo);
// The anonymous name of a signature: "SIG-104".
std::string signatureName(const Signature& sig);
// What the directional scanner says of a signature it sees: "Strong EM emission", "Biosphere + Thermal".
std::string rawSignalText(const Signature& sig);

// A lock worth keeping from one session to the next.
struct ScanLock {
    PlanetKey key;
    SignatureCategory category = SignatureCategory::World;
    int lock = 0;            // 1..100
    dvec3 estimate;          // in the scale's unit and frame
    double uncertainty = 0;
};

// Keeps the best lock of every signature of a scale between scans, until reset, with the surest
// place a scan gave it (that of the scan with the smallest sphere of uncertainty).
class ProbeScanner {
public:
    // Runs one scan of the formation over the signatures and returns the results of those it reached
    // or reached before, best lock first.
    std::vector<ScanResult> scan(const ProbeFormation& f, ScanScale scale, const std::vector<Signature>& sigs);
    int best(const PlanetKey& key, SignatureCategory category = SignatureCategory::World) const;    // 0 when never reached
    // The best lock of a signature and where that scan placed it; false when never reached.
    bool bestOf(const PlanetKey& key, int& lock, dvec3& estimate, double& uncertainty,
                SignatureCategory category = SignatureCategory::World) const;
    void reset();
    std::vector<ScanLock> locks() const;                  // all of them, in no order
    void restore(const std::vector<ScanLock>& locks);     // in place of those it has
    size_t tracked() const { return best_.size(); }

private:
    struct Best {
        int lock = 0;
        int hits = 0;
        dvec3 estimate;
        double uncertainty = 0;
    };
    struct Id {
        PlanetKey key;
        SignatureCategory category = SignatureCategory::World;
        bool operator==(const Id& o) const { return key == o.key && category == o.category; }
    };
    struct IdHash {
        size_t operator()(const Id& id) const { return size_t(hashCombine(uint64_t(PlanetKeyHash{}(id.key)), uint64_t(id.category))); }
    };
    std::unordered_map<Id, Best, IdHash> best_;
};

}  // namespace wx
