#include "game/scanner.h"

#include <algorithm>
#include <cmath>

#include "core/format.h"

namespace wx {

void Scanner::script(int scans, int firstStep) {
    scriptScans_ = scans;
    scriptStep_ = firstStep;
}

void Scanner::update(double dt, const ScanSituation& at) {
    // The worlds of another universe have the same keys: their locks are not these.
    if (lockSeed_ != at.seed) {
        galacticScanner_.restore(host_.locks(ScanScale::Galactic));
        systemScanner_.restore(host_.locks(ScanScale::System));
        lockSeed_ = at.seed;
    }
    // The directional scanner looks again once a second, and every frame while it has cells to look at.
    if (dscanOpen_) {
        if (at.onFoot || !at.inWorld) {
            dscanOpen_ = false;
        } else if (dscanMissing_ != 0 || at.time - dscanAt_ >= 1.0) {
            dscanAt_ = at.time;
            const dvec3 ship = at.shipPos();
            dscan_ = signatures(ship, dscanRange(at.scale()), at, dscanMissing_);
            std::sort(dscan_.begin(), dscan_.end(), [&](const Signature& a, const Signature& b) { return length(a.pos - ship) < length(b.pos - ship); });
        }
    }

    updateScript(at);
    scanCooldownMult_ = std::max(0.2, at.scanCooldownMult);
    if (!probes_.out) return;
    // Probes stay at their scale: leaving the system they were launched in, or entering one from
    // between the stars, brings them back.
    if (probes_.scale != at.scale() || (probes_.scale == ScanScale::System && !(probes_.system == at.system->id))) {
        recall("Probes recalled: out of range");
        return;
    }
    if (at.onFoot) return;
    if (probes_.scanLeft > 0) {
        probes_.scanLeft = std::max(0.0, probes_.scanLeft - dt);
        // Meanwhile the cells round the formation are worked out, a few a frame.
        if (probes_.scale == ScanScale::Galactic) {
            int missing = 0;
            galacticSignaturesNear(probes_.f.centre, scanRadius(probes_.scale, probes_.f.step) * 1.5, at, missing);
        }
        if (probes_.scanLeft <= 0) finishScan(at);
    } else if (probes_.waiting) {
        finishScan(at);
    }
}

// Scripted checks: the probes go out once the scene has settled, then scan and close in.
void Scanner::updateScript(const ScanSituation& at) {
    if (scriptScans_ <= 0 || !at.inWorld || at.onFoot || at.frame <= 5 || scriptedScans_ >= scriptScans_) return;
    if (!probes_.out && scriptedScans_ == 0) {
        launch(at);
        probes_.f.step = std::clamp(scriptStep_, 0, scanStepCount(probes_.scale) - 1);
    }
    if (probes_.out && probes_.scanLeft <= 0 && !probes_.waiting) {
        if (scriptedScans_ > 0 && !probes_.results.empty()) {
            // The best signature not yet locked, or the one followed so far.
            if (probes_.selected < 0 || probes_.results[size_t(probes_.selected)].lockPct >= 100) {
                probes_.selected = -1;
                centreOnNext();
            } else {
                probes_.f.centre = probes_.results[size_t(probes_.selected)].estimate;
            }
            probes_.f.step = std::min(probes_.f.step + 1, scanStepCount(probes_.scale) - 1);
        }
        startScan();
        ++scriptedScans_;
    }
}

// ---- The directional scanner -------------------------------------------------------------------

void Scanner::toggleDScan() {
    dscanOpen_ = !dscanOpen_;
    dscanAt_ = -1e9;     // made again at once
}

std::vector<Signature> Scanner::galacticSignaturesNear(const dvec3& centreLy, double rangeLy, const ScanSituation& at, int& missing) {
    if (!(sigCellsGalaxy_ == at.galaxy) || sigCellsSeed_ != at.seed || sigCells_.size() > 40000) {
        sigCells_.clear();
        sigCellsGalaxy_ = at.galaxy;
        sigCellsSeed_ = at.seed;
    }
    constexpr int kCellsPerCall = 40;     // about a millisecond
    int budget = kCellsPerCall;
    missing = 0;
    std::vector<Signature> out;
    const CellKey lo = Galaxy::cellAt(1, centreLy - dvec3(rangeLy, rangeLy, rangeLy));
    const CellKey hi = Galaxy::cellAt(1, centreLy + dvec3(rangeLy, rangeLy, rangeLy));
    for (int z = lo.z; z <= hi.z; ++z)
        for (int y = lo.y; y <= hi.y; ++y)
            for (int x = lo.x; x <= hi.x; ++x) {
                const CellKey cell{1, x, y, z};
                auto it = sigCells_.find(cell);
                if (it == sigCells_.end()) {
                    if (budget <= 0) {
                        ++missing;
                        continue;
                    }
                    --budget;
                    Signature sig;
                    std::optional<Signature> found;
                    if (systemSignatureOfCell(*at.galaxyModel, at.galaxy, cell, at.hub, sig)) found = sig;
                    it = sigCells_.emplace(cell, found).first;
                }
                if (it->second && length(it->second->pos - centreLy) <= rangeLy) out.push_back(*it->second);
            }
    return out;
}

std::vector<Signature> Scanner::systemSignaturesHere(const ScanSituation& at) const {
    std::vector<Signature> out;
    if (!at.system) return out;
    for (const Planet& p : at.system->planets) {
        Signature sig;
        if (planetSignature(p, PlanetKey{at.galaxy, at.system->id, p.index}, host_.civilization(p.index), sig)) out.push_back(sig);
    }
    if (at.system->wormhole) out.push_back(wormholeSignature(*at.system, at.galaxy));
    for (int planetIdx : at.outpostPlanets) {
        if (planetIdx < 0 || planetIdx >= int(at.system->planets.size())) continue;
        const Planet& p = at.system->planets[size_t(planetIdx)];
        out.push_back(outpostSignature(p, PlanetKey{at.galaxy, at.system->id, planetIdx}));
    }
    for (Signature& a : richAnomalySignatures(*at.system, at.galaxy)) out.push_back(std::move(a));
    if (!at.resources) return out;
    for (const WorldResources& r : *at.resources) {
        if (r.planet < 0 || r.planet >= int(at.system->planets.size())) continue;
        const Planet& p = at.system->planets[size_t(r.planet)];
        const PlanetKey key{at.galaxy, at.system->id, r.planet};
        if (r.cores > 0) out.push_back(resourceSignature(p, key, SignatureCategory::Energy));
        if (r.minerals > 0) out.push_back(resourceSignature(p, key, SignatureCategory::Mineral));
    }
    return out;
}

std::vector<Signature> Scanner::signatures(const dvec3& centre, double range, const ScanSituation& at, int& missing) {
    missing = 0;
    if (at.scale() == ScanScale::Galactic) return galacticSignaturesNear(centre, range, at, missing);
    std::vector<Signature> out;
    for (const Signature& s : systemSignaturesHere(at))
        if (length(s.pos - centre) <= range) out.push_back(s);
    return out;
}

ScanResult Scanner::view(const Signature& sig, const ScanSituation& at) const {
    ScanResult r;
    r.sig = sig;
    r.estimate = sig.pos;
    if (sig.category == SignatureCategory::World && host_.knows(sig.key)) {
        r.lockPct = 100;
        return r;
    }
    const ProbeScanner& scanner = at.scale() == ScanScale::Galactic ? galacticScanner_ : systemScanner_;
    int lock = 0;
    if (scanner.bestOf(sig.key, lock, r.estimate, r.uncertainty, sig.category)) r.lockPct = lock;
    return r;
}

std::string Scanner::distanceText(const dvec3& from, const dvec3& to, ScanScale scale) {
    const double d = length(to - from);
    if (scale == ScanScale::Galactic) return d < 10.0 ? fmt("%.1f ly", d) : fmt("%.0f ly", d);
    return d < 10.0 ? fmt("%.2f AU", d) : fmt("%.1f AU", d);
}

dvec3 Scanner::toCameraKm(const dvec3& p, ScanScale scale, const ScanSituation& at, const dvec3& cameraOffsetKm) {
    if (scale == ScanScale::Galactic) return (p - at.galLy) * kLyKm - cameraOffsetKm;
    return p * kAuKm - at.sysKm - cameraOffsetKm;
}

// ---- The probes --------------------------------------------------------------------------------

void Scanner::toggleProbes(const ScanSituation& at) {
    if (probes_.out) recall("Probes recalled");
    else launch(at);
}

void Scanner::launch(const ScanSituation& at) {
    if (!at.normalSpace) {
        host_.notify("Probes cannot be launched in hyperspace");
        return;
    }
    probes_.out = true;
    probes_.scale = at.scale();
    probes_.f = {probes_.kind, at.shipPos(), 0};
    probes_.system = at.system ? at.system->id : StarId{};
    probes_.scanLeft = 0;
    probes_.waiting = false;
    probes_.results.clear();
    probes_.selected = -1;
    host_.sound(Sound::Click);
    const std::string k = host_.keyName(Action::ProbeScan);
    host_.notify(fmt("%s launched round the ship, radius %g %s  -  %s to scan", formationName(probes_.kind), scanRadius(probes_.scale, 0),
                     scanUnit(probes_.scale), k.c_str()));
}

void Scanner::recall(const std::string& why) {
    if (!probes_.out) return;
    probes_.out = false;
    probes_.scanLeft = 0;
    probes_.waiting = false;
    probes_.results.clear();
    probes_.selected = -1;
    if (!why.empty()) host_.notify(why);
}

void Scanner::startOver() {
    recall("");
    dscanOpen_ = false;
    lockSeed_.reset();
}

void Scanner::startScan() {
    if (!probes_.out) {
        host_.notify("No probes out  -  " + host_.keyName(Action::Probes) + " launches them");
        return;
    }
    if (probes_.scanLeft > 0 || probes_.waiting) return;
    probes_.scanLength = probes_.scanLeft = scanCooldownSeconds(probes_.f.kind) * scanCooldownMult_;
    host_.sound(Sound::Ping);
}

// The end of a scan: the formation's lock on every signature it can reach. A signature locked at 100 %
// is known from then on; that of a world's cores or materials shows where they lie, and tells nothing
// else of the world: it is no discovery.
void Scanner::finishScan(const ScanSituation& at) {
    const double radius = scanRadius(probes_.scale, probes_.f.step);
    int missing = 0;
    const std::vector<Signature> sigs = signatures(probes_.f.centre, radius * 1.5, at, missing);
    if (missing > 0) {
        probes_.waiting = true;     // the signatures of a few cells are still to be worked out
        return;
    }
    probes_.waiting = false;
    // The resources locked before this scan are no news.
    std::vector<Signature> had;
    for (const Signature& s : sigs)
        if (s.category != SignatureCategory::World && probeScanner().best(s.key, s.category) >= 100) had.push_back(s);
    std::vector<ScanResult> results = probeScanner().scan(probes_.f, probes_.scale, sigs);
    host_.keepLocks(probes_.scale, probeScanner().locks());
    int locked = 0;
    std::string lastLocked;
    std::optional<Signature> firstLocked;
    for (const ScanResult& r : results) {
        if (r.lockPct < 100) continue;
        const bool world = r.sig.category == SignatureCategory::World;
        if (world ? host_.knows(r.sig.key) || !host_.learn(r.sig.key)
                  : std::any_of(had.begin(), had.end(), [&](const Signature& s) { return s.same(r.sig); }))
            continue;
        ++locked;
        lastLocked = signatureName(r.sig) + "  " + scanResultLabel(r, at.galaxy);
        if (!firstLocked) firstLocked = r.sig;
        if (world) host_.discoveredPinpoint(r.sig.key, r.hits);
    }
    // A signature whose world was already known is shown as locked.
    for (ScanResult& r : results)
        if (r.lockPct < 100 && r.sig.category == SignatureCategory::World && host_.knows(r.sig.key)) {
            r.lockPct = 100;
            r.estimate = r.sig.pos;
            r.uncertainty = 0;
        }
    std::stable_sort(results.begin(), results.end(), [](const ScanResult& a, const ScanResult& b) { return a.lockPct > b.lockPct; });
    // Nothing within reach: what the scan before found stays listed, for the probes to go back to.
    if (results.empty() && !probes_.results.empty()) {
        host_.notify("Nothing within reach  -  " + host_.keyName(Action::ProbeWider) + ": wider radius");
        host_.sound(Sound::Click);
        return;
    }
    // The formation stays centred on the same signature in the new list, where it is now placed.
    Signature selected;
    const bool hadSelection = probes_.selected >= 0 && probes_.selected < int(probes_.results.size());
    if (hadSelection) selected = probes_.results[size_t(probes_.selected)].sig;
    probes_.results = std::move(results);
    probes_.selected = -1;
    if (hadSelection)
        for (size_t i = 0; i < probes_.results.size(); ++i)
            if (probes_.results[i].sig.same(selected)) {
                probes_.selected = int(i);
                probes_.f.centre = probes_.results[i].estimate;
            }
    // What was just locked is chosen and handed to the game, which targets it.
    if (firstLocked) {
        for (size_t i = 0; i < probes_.results.size(); ++i)
            if (probes_.results[i].sig.same(*firstLocked)) {
                probes_.selected = int(i);
                host_.lockedFirst(probes_.results[i]);
            }
    }
    if (locked == 1) host_.notify("Locked: " + lastLocked + "  -  " + host_.keyName(Action::Jump) + ": jump   " + host_.keyName(Action::Bookmark) + ": bookmark");
    else if (locked > 1) host_.notify(fmt("%d signatures locked", locked));
    else if (probes_.results.empty()) host_.notify("Scan complete  -  no signature within reach");
    else host_.notify(fmt("Scan complete  -  %zu signature%s, best lock %d %%", probes_.results.size(), probes_.results.size() == 1 ? "" : "s",
                          probes_.results.front().lockPct));
    host_.sound(locked > 0 ? Sound::Target : Sound::Click);
}

void Scanner::centreOnNext() {
    if (!probes_.out) return;
    if (probes_.results.empty()) {
        host_.notify("No signature yet  -  " + host_.keyName(Action::ProbeScan) + " scans");
        return;
    }
    // The next one not yet locked, or simply the next when all are.
    const int n = int(probes_.results.size());
    int next = (probes_.selected + 1) % n;
    for (int k = 0; k < n; ++k) {
        const int i = (probes_.selected + 1 + k) % n;
        if (probes_.results[size_t(i)].lockPct < 100) {
            next = i;
            break;
        }
    }
    probes_.selected = next;
    const ScanResult& r = probes_.results[size_t(probes_.selected)];
    probes_.f.centre = r.estimate;
    host_.notify(fmt("Probes centred on %s  (%d %%)", signatureName(r.sig).c_str(), r.lockPct));
}

void Scanner::recenterOnShip(const ScanSituation& at) {
    if (!probes_.out) return;
    probes_.f.centre = at.shipPos();
    probes_.selected = -1;
    host_.notify("Probes centred on ship");
}

void Scanner::nudgeFormation(const dvec3& delta) {
    if (!probes_.out) return;
    probes_.f.centre += delta;
}

void Scanner::changeRadius(int delta) {
    if (!probes_.out) return;
    probes_.f.step = std::clamp(probes_.f.step + delta, 0, scanStepCount(probes_.scale) - 1);
    host_.notify(fmt("Probe radius %g %s", scanRadius(probes_.scale, probes_.f.step), scanUnit(probes_.scale)));
}

void Scanner::toggleFormation() {
    probes_.kind = probes_.kind == Formation::Tetra4 ? Formation::Pinpoint8 : Formation::Tetra4;
    if (probes_.out) probes_.f.kind = probes_.kind;
    host_.notify(fmt("Formation: %s  (%d probes, %.1f s a scan)", formationName(probes_.kind), formationProbeCount(probes_.kind),
                     scanCooldownSeconds(probes_.kind)));
}

const ScanResult* Scanner::lockedChoice() const {
    if (!probes_.out || probes_.selected < 0 || probes_.selected >= int(probes_.results.size())) return nullptr;
    const ScanResult& r = probes_.results[size_t(probes_.selected)];
    return r.lockPct >= 100 ? &r : nullptr;
}

}  // namespace wx
