// The ship's scanner: the directional scanner (D-Scan), which lists the signatures round the ship,
// and the probes, a formation launched from the ship whose scans lock signatures down to their world.
// Between the stars it works at the galactic scale, in light-years round the ship; inside a system at
// the system scale, in AU from its star.
//
// The scanner keeps its own state. What it needs of the game comes in two ways: where the ship is,
// given with each call (ScanSituation), and a few questions and reports (ScanHost).
#pragma once

#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "audio/synth.h"
#include "core/math.h"
#include "galaxy/galaxy.h"
#include "galaxy/system.h"
#include "game/settings.h"
#include "planet/civilization.h"
#include "scan/probes.h"
#include "world/types.h"

namespace wx {

// What is left to take on a world of the current system, in nodes (game/gathering.h).
struct WorldResources {
    int planet = 0;
    int cores = 0;
    int minerals = 0;          // deposits and debris
};

// Where the ship is, as the scanner needs to know it.
struct ScanSituation {
    uint64_t seed = 0;                     // of the universe
    GalaxyCell galaxy;                     // the galaxy the ship is in
    const Galaxy* galaxyModel = nullptr;
    const StarSystem* system = nullptr;    // the system the ship is in; null between the stars
    const std::vector<WorldResources>* resources = nullptr;   // of that system; null when nothing lies there
    std::vector<int> outpostPlanets;                          // planet indices in this system with player outposts
    dvec3 galLy;                           // where the ship is in its galaxy
    dvec3 sysKm;                           // and in its system
    PlanetKey hub;                         // the world new players start on (scan/probes.h)
    bool inWorld = false;                  // a world is loaded (not the title menu)
    bool onFoot = false;
    bool normalSpace = true;               // not in hyperspace
    double time = 0;                       // seconds of game time
    uint64_t frame = 0;                    // frames drawn so far
    double scanCooldownMult = 1.0;         // ship upgrade multiplier for scan cooldown

    ScanScale scale() const { return system ? ScanScale::System : ScanScale::Galactic; }
    dvec3 shipPos() const { return system ? sysKm / kAuKm : galLy; }   // in the unit of the scale
};

// What the scanner asks of the game, and what it tells it.
class ScanHost {
public:
    virtual bool knows(const PlanetKey& place) const = 0;       // a world, or a system when planet is -1
    virtual bool learn(const PlanetKey& place) = 0;              // true when it was not known before
    virtual void discovered(const PlanetKey& place) = 0;         // a probe has just locked this world at 100 %
    // Called when a probe formation achieves a 100 % lock; defaults to discovered(place).
    virtual void discoveredPinpoint(const PlanetKey& place, int probeHits) {
        (void)probeHits;
        discovered(place);
    }
    // The locks of the probes, kept from one session to the next for the universe the ship is in.
    virtual const std::vector<ScanLock>& locks(ScanScale scale) const = 0;
    virtual void keepLocks(ScanScale scale, std::vector<ScanLock> locks) = 0;
    virtual void lockedFirst(const ScanResult& result) = 0;      // the first world a scan locked
    virtual CivilizationProfile civilization(int planetIndex) const = 0;   // of a world of the current system
    virtual std::string keyName(Action action) const = 0;
    virtual void notify(const std::string& text) = 0;
    virtual void sound(Sound sound) = 0;

protected:
    ~ScanHost() = default;
};

class Scanner {
public:
    // The probes: a formation that stays at the scale (and, inside a system, in the system) it was
    // launched in. A scan takes the formation's cooldown; its results come at the end.
    struct Probes {
        bool out = false;
        ScanScale scale = ScanScale::Galactic;
        ProbeFormation f;
        Formation kind = Formation::Tetra4;     // the one the next launch takes
        StarId system;                          // the system scale: the system they were launched in
        double scanLeft = 0;                    // seconds until the scan under way ends (0: none)
        double scanLength = 1;
        bool waiting = false;                   // the scan has ended, the signatures are still being worked out
        std::vector<ScanResult> results;        // of the last scan, best lock first
        int selected = -1;                      // the result the formation was last centred on
    };

    explicit Scanner(ScanHost& host) : host_(host) {}

    // For scripted checks (--probes): launch the probes once the scene has settled, then scan this
    // many times, following the best signature down the radius steps from the first step given.
    void script(int scans, int firstStep);

    // Each frame: the directional scanner's list, the scan under way, and the probes brought back
    // when the ship leaves their scale.
    void update(double dt, const ScanSituation& at);

    // The keys.
    void toggleDScan();
    void toggleProbes(const ScanSituation& at);     // launches them, or recalls them
    void startScan();
    void changeRadius(int delta);                   // in radius steps; positive tightens
    void centreOnNext();                            // on the next signature found, the best lock first
    void recenterOnShip(const ScanSituation& at);   // shift deployed probes back to the ship's position
    void nudgeFormation(const dvec3& delta);        // shift deployed probes by an offset in scale units
    void toggleFormation();
    // What is kept of the locks is no longer what it has: the probes come back and it is read again.
    void startOver();

    // What is shown.
    bool dscanOpen() const { return dscanOpen_; }
    const std::vector<Signature>& dscan() const { return dscan_; }     // nearest first
    int dscanMissing() const { return dscanMissing_; }                  // cells still to look at
    const Probes& probes() const { return probes_; }
    // The result the formation is on, when the probes are out and it is locked at 100 %.
    const ScanResult* lockedChoice() const;
    // What is known of a signature: its best lock (100 once its world is known) and where it was placed.
    ScanResult view(const Signature& sig, const ScanSituation& at) const;
    // Whether a scan has locked, since the game started, the cores or the materials of a world.
    bool located(const PlanetKey& world, SignatureCategory category) const { return systemScanner_.best(world, category) >= 100; }
    // A distance in the unit of the scale the ship is at.
    static std::string distanceText(const dvec3& from, const dvec3& to, ScanScale scale);
    // A point of a scale, from the camera, in km.
    static dvec3 toCameraKm(const dvec3& p, ScanScale scale, const ScanSituation& at, const dvec3& cameraOffsetKm);

private:
    // The signatures of the gate systems round a point of the galaxy. The cells are worked out a few
    // a call and kept, so that opening the scanner never stalls the picture: `missing` counts those
    // still to do.
    std::vector<Signature> galacticSignaturesNear(const dvec3& centreLy, double rangeLy, const ScanSituation& at, int& missing);
    std::vector<Signature> systemSignaturesHere(const ScanSituation& at) const;
    std::vector<Signature> signatures(const dvec3& centre, double range, const ScanSituation& at, int& missing);   // at the ship's scale
    ProbeScanner& probeScanner() { return probes_.scale == ScanScale::Galactic ? galacticScanner_ : systemScanner_; }
    void launch(const ScanSituation& at);
    void recall(const std::string& why);
    void finishScan(const ScanSituation& at);
    void updateScript(const ScanSituation& at);

    ScanHost& host_;
    bool dscanOpen_ = false;
    std::vector<Signature> dscan_;
    int dscanMissing_ = 0;
    double dscanAt_ = -1e9;                // when the list was last made
    std::unordered_map<CellKey, std::optional<Signature>, CellKeyHash> sigCells_;
    GalaxyCell sigCellsGalaxy_;
    uint64_t sigCellsSeed_ = 0;
    ProbeScanner galacticScanner_, systemScanner_;
    std::optional<uint64_t> lockSeed_;     // the universe the locks were made in
    Probes probes_;
    int scriptScans_ = 0, scriptStep_ = 0;
    int scriptedScans_ = 0;                // scans started by the script so far
    double scanCooldownMult_ = 1.0;
};

}  // namespace wx
