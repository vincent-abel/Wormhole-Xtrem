// What the pilot knows, the scanner and the probes.
#include "game/game.h"

namespace wx {

// ---- What the pilot knows ----------------------------------------------------------------------

bool Game::placeKnown(const GalaxyCell& galaxy, const StarId& star, int planet) const {
    if (galaxy == GalaxyCell{0, 0, 0} && star == kSolStarId) return true;
    const uint64_t seed = universe_.seed();
    if (planet < 0 ? known_.knowsSystem(seed, galaxy, star) : known_.knowsPlanet(seed, galaxy, star, planet)) return true;
    // A bookmark was taken there, or shared: its place is known.
    for (const Bookmark& b : bookmarks_)
        if (b.seed == seed && b.galaxy == galaxy && b.star == star && (planet < 0 || b.planet == planet)) return true;
    return false;
}

bool Game::markKnown(const GalaxyCell& galaxy, const StarId& star, int planet) {
    if (!known_.add({universe_.seed(), galaxy, star, planet})) return false;
    if (!knownPath_.empty()) {
        std::string error;
        if (!writeKnownPlaces(knownPath_, known_, error)) notify("Discoveries not saved: " + error);
    }
    return true;
}

// The system the ship is in is known, and so is a world once the ship comes within two of its radii
// of the ground, close enough to see its lights. A scripted scene knows its gate worlds beforehand,
// and so does the demonstration, which goes straight to their cities.
void Game::noteVisits() {
    if (!inWorld_ || !inSystem_) return;
    if (!systemKnown(system_.id)) markKnown(frame_.cell, system_.id, -1);
    if (nearPlanet_ >= 0 && nearPlanet_ < int(system_.planets.size()) &&
        (onFoot_ || altitudeKm_ < 2.0 * system_.planets[size_t(nearPlanet_)].radiusKm) && !planetKnown(nearPlanet_))
        markKnown(frame_.cell, system_.id, nearPlanet_);
    if ((sceneKnowsSites_ || tour_ != Tour::Off) && sitePlanet_ >= 0 && !planetKnown(sitePlanet_)) markKnown(frame_.cell, system_.id, sitePlanet_);
}

// ---- The scanner -------------------------------------------------------------------------------

std::vector<Signature> Game::galacticSignaturesNear(const dvec3& centreLy, double rangeLy, int& missing) {
    if (!(sigCellsGalaxy_ == frame_.cell) || sigCellsSeed_ != universe_.seed() || sigCells_.size() > 40000) {
        sigCells_.clear();
        sigCellsGalaxy_ = frame_.cell;
        sigCellsSeed_ = universe_.seed();
    }
    constexpr int kCellsPerCall = 40;     // about a millisecond
    int budget = kCellsPerCall;
    missing = 0;
    std::vector<Signature> out;
    const PlanetKey hub = hubPlanetKey();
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
                    if (systemSignatureOfCell(*galaxy_, frame_.cell, cell, hub, sig)) found = sig;
                    it = sigCells_.emplace(cell, found).first;
                }
                if (it->second && length(it->second->pos - centreLy) <= rangeLy) out.push_back(*it->second);
            }
    return out;
}

std::vector<Signature> Game::systemSignaturesHere() const {
    std::vector<Signature> out;
    if (!inSystem_) return out;
    for (const Planet& p : system_.planets) {
        Signature sig;
        if (planetSignature(p, PlanetKey{frame_.cell, system_.id, p.index}, planetCivilization(p.index), sig)) out.push_back(sig);
    }
    return out;
}

std::vector<Signature> Game::scanSignatures(const dvec3& centre, double range, int& missing) {
    missing = 0;
    if (scanScale() == ScanScale::Galactic) return galacticSignaturesNear(centre, range, missing);
    std::vector<Signature> out;
    for (const Signature& s : systemSignaturesHere())
        if (length(s.pos - centre) <= range) out.push_back(s);
    return out;
}

ScanResult Game::scanView(const Signature& sig) const {
    ScanResult r;
    r.sig = sig;
    r.estimate = sig.pos;
    if (placeKnown(sig.key.galaxy, sig.key.star, sig.key.planet)) {
        r.lockPct = 100;
        return r;
    }
    const ProbeScanner& scanner = scanScale() == ScanScale::Galactic ? galacticScanner_ : systemScanner_;
    int lock = 0;
    if (scanner.bestOf(sig.key, lock, r.estimate, r.uncertainty)) r.lockPct = lock;
    return r;
}

std::string Game::scanDistance(const dvec3& from, const dvec3& to) const {
    const double d = length(to - from);
    if (scanScale() == ScanScale::Galactic) return d < 10.0 ? fmt("%.1f ly", d) : fmt("%.0f ly", d);
    return d < 10.0 ? fmt("%.2f AU", d) : fmt("%.1f AU", d);
}

// The directional scanner looks again once a second, and every frame while it has cells to look at.
void Game::updateScanner() {
    if (!dscanOpen_) return;
    if (onFoot_ || !inWorld_) {
        dscanOpen_ = false;
        return;
    }
    if (dscanMissing_ == 0 && time_ - dscanAt_ < 1.0) return;
    dscanAt_ = time_;
    const dvec3 ship = scanShipPos();
    dscan_ = scanSignatures(ship, dscanRange(scanScale()), dscanMissing_);
    std::sort(dscan_.begin(), dscan_.end(), [&](const Signature& a, const Signature& b) { return length(a.pos - ship) < length(b.pos - ship); });
}

// The colours of the lock tiers: red, yellow, amber, green.
static Rgba lockColour(int lockPct) {
    switch (lockTier(lockPct)) {
        case LockTier::Red: return {1.00f, 0.38f, 0.32f, 1.0f};
        case LockTier::Yellow: return {1.00f, 0.92f, 0.36f, 1.0f};
        case LockTier::Amber: return {1.00f, 0.70f, 0.25f, 1.0f};
        case LockTier::Green: return {0.42f, 1.00f, 0.55f, 1.0f};
    }
    return {1, 1, 1, 1};
}

// The scanner's panel, on the left under the game's name: what the directional scanner sees round
// the ship, each signature with what is known of it, coloured by its lock.
float Game::drawScanPanel(float x, float y) {
    if (!dscanOpen_ || onFoot_) return y;
    ui::Canvas& ui = *ui_;
    using ui::Align;
    using ui::Tone;
    using ui::Type;
    const float lh = ui.lineHeight(), lhSmall = ui.lineHeight(Type::Small), lhLabel = ui.lineHeight(Type::Label);
    const float pad = ui.px(14), rowH = std::round(lh + ui.px(6)), width = std::round(ui.px(470));
    const int shown = std::min<int>(int(dscan_.size()), 10);
    const float headH = std::round(lhLabel + ui.px(18)), hintH = lhSmall + ui.px(14);
    const float height = std::round(headH + float(std::max(shown, 1)) * rowH + hintH + ui.px(6));
    const ui::Rect box{x, y, width, height};
    ui.panel(box, 0.72f);
    const bool galactic = scanScale() == ScanScale::Galactic;
    const std::string title = galactic ? "D-SCAN  galactic" : "D-SCAN  " + system_.name;
    ui.text(x + pad, y + ui.px(10), title, Type::Label, ui.tone(Tone::Accent));
    const std::string count = dscanMissing_ > 0 ? "scanning..."
                            : fmt("%zu signature%s%s", dscan_.size(), dscan_.size() == 1 ? "" : "s", galactic ? " within 256 ly" : "");
    ui.text(x + width - pad, y + ui.px(10), count, Type::Small, ui.tone(Tone::Dim), Align::Right);
    const dvec3 ship = scanShipPos();
    float ry = y + headH;
    if (dscan_.empty())
        ui.text(x + pad, ry + std::round((rowH - lh) / 2), dscanMissing_ > 0 ? "Listening..." : "No signal", Type::Body, ui.tone(Tone::Dim));
    for (int i = 0; i < shown; ++i, ry += rowH) {
        const ScanResult r = scanView(dscan_[size_t(i)]);
        const float ty = ry + std::round((rowH - lh) / 2);
        const Rgba colour = r.lockPct > 0 ? lockColour(r.lockPct) : ui.tone(Tone::Text, 0.85f);
        ui.text(x + pad, ty, signatureName(r.sig), Type::Body, colour);
        const std::string dist = scanDistance(ship, r.sig.pos);
        const std::string lock = r.lockPct > 0 ? fmt("%d %%", r.lockPct) : std::string();
        const float distX = x + width - pad, lockX = distX - ui.px(80);
        ui.text(distX, ty, dist, Type::Body, ui.tone(Tone::Dim), Align::Right);
        if (!lock.empty()) ui.text(lockX, ty, lock, Type::Body, colour, Align::Right);
        const float labelX = x + pad + ui.textWidth("SIG-000  ", Type::Body);
        const std::string label = r.lockPct >= 25 ? scanResultLabel(r, frame_.cell) : rawSignalText(r.sig);
        ui.text(labelX, ty, ui.fit(label, lockX - ui.px(60) - labelX, Type::Body), Type::Body, r.lockPct >= 25 ? colour : ui.tone(Tone::Text, 0.85f));
    }
    const std::string hint = keyName(settings_.key[int(Action::DScan)]) + ": close";
    ui.hints(x + pad, y + height - hintH + ui.px(2), hint);
    return y + height;
}

// ---- The probes --------------------------------------------------------------------------------

void Game::launchProbes() {
    if (drive_ != Drive::Normal) {
        notify("Probes cannot be launched in hyperspace");
        return;
    }
    probes_.out = true;
    probes_.scale = scanScale();
    probes_.f = {probes_.kind, scanShipPos(), 0};
    probes_.system = inSystem_ ? system_.id : StarId{};
    probes_.scanLeft = 0;
    probes_.waiting = false;
    probes_.results.clear();
    probes_.selected = -1;
    synth_->trigger(Sound::Click);
    const std::string k = keyName(settings_.key[int(Action::ProbeScan)]);
    notify(fmt("%s launched round the ship, radius %g %s  -  %s to scan", formationName(probes_.kind), scanRadius(probes_.scale, 0),
               scanUnit(probes_.scale), k.c_str()));
}

void Game::recallProbes(const std::string& why) {
    if (!probes_.out) return;
    probes_.out = false;
    probes_.scanLeft = 0;
    probes_.waiting = false;
    probes_.results.clear();
    probes_.selected = -1;
    if (!why.empty()) notify(why);
}

void Game::startProbeScan() {
    if (!probes_.out) {
        notify("No probes out  -  " + keyName(settings_.key[int(Action::Probes)]) + " launches them");
        return;
    }
    if (probes_.scanLeft > 0 || probes_.waiting) return;
    probes_.scanLength = probes_.scanLeft = scanCooldownSeconds(probes_.f.kind);
    synth_->trigger(Sound::Ping);
}

// The end of a scan: the formation's lock on every signature it can reach. A signature locked at 100 %
// is known from then on.
void Game::finishProbeScan() {
    const double radius = scanRadius(probes_.scale, probes_.f.step);
    int missing = 0;
    const std::vector<Signature> sigs = scanSignatures(probes_.f.centre, radius * 1.5, missing);
    if (missing > 0) {
        probes_.waiting = true;     // the signatures of a few cells are still to be worked out
        return;
    }
    probes_.waiting = false;
    std::vector<ScanResult> results = probeScanner().scan(probes_.f, probes_.scale, sigs);
    int locked = 0;
    std::string lastLocked;
    std::optional<PlanetKey> firstLocked;
    for (const ScanResult& r : results)
        if (r.lockPct >= 100 && !placeKnown(r.sig.key.galaxy, r.sig.key.star, r.sig.key.planet) &&
            markKnown(r.sig.key.galaxy, r.sig.key.star, r.sig.key.planet)) {
            ++locked;
            lastLocked = signatureName(r.sig) + "  " + scanResultLabel(r, frame_.cell);
            if (!firstLocked) firstLocked = r.sig.key;
            // Online, the discovery goes to the public directory; offline it stays the pilot's own.
            if (netClient_ && netClient_->state() == net::ConnectionState::Connected)
                if (const uint32_t id = netClient_->publishScan(r.sig.key)) publishRequests_.push_back(id);
        }
    // A signature whose world was already known is shown as locked.
    for (ScanResult& r : results)
        if (r.lockPct < 100 && placeKnown(r.sig.key.galaxy, r.sig.key.star, r.sig.key.planet)) {
            r.lockPct = 100;
            r.estimate = r.sig.pos;
            r.uncertainty = 0;
        }
    std::stable_sort(results.begin(), results.end(), [](const ScanResult& a, const ScanResult& b) { return a.lockPct > b.lockPct; });
    // The formation stays centred on the same signature in the new list.
    PlanetKey selectedKey;
    const bool hadSelection = probes_.selected >= 0 && probes_.selected < int(probes_.results.size());
    if (hadSelection) selectedKey = probes_.results[size_t(probes_.selected)].sig.key;
    probes_.results = std::move(results);
    probes_.selected = -1;
    if (hadSelection)
        for (size_t i = 0; i < probes_.results.size(); ++i)
            if (probes_.results[i].sig.key == selectedKey) probes_.selected = int(i);
    // What was just locked is chosen and targeted: the jump key goes there, the bookmark key keeps it.
    if (firstLocked) {
        for (size_t i = 0; i < probes_.results.size(); ++i)
            if (probes_.results[i].sig.key == *firstLocked) {
                probes_.selected = int(i);
                if (drive_ == Drive::Normal) targetPlace(scanPlace(probes_.results[i]));
            }
    }
    auto key = [&](Action a) { return keyName(settings_.key[int(a)]); };
    if (locked == 1) notify("Locked: " + lastLocked + "  -  " + key(Action::Jump) + ": jump   " + key(Action::Bookmark) + ": bookmark");
    else if (locked > 1) notify(fmt("%d signatures locked", locked));
    else if (probes_.results.empty()) notify("Scan complete  -  no signature within reach");
    else notify(fmt("Scan complete  -  %zu signature%s, best lock %d %%", probes_.results.size(), probes_.results.size() == 1 ? "" : "s",
                    probes_.results.front().lockPct));
    synth_->trigger(locked > 0 ? Sound::Target : Sound::Click);
}

void Game::updateProbes(double dt) {
    // Scripted checks: the probes go out once the scene has settled, then scan and close in.
    if (opt_.probeScans > 0 && inWorld_ && !onFoot_ && frameCount_ > 5 && scriptedScans_ < opt_.probeScans) {
        if (!probes_.out && scriptedScans_ == 0) {
            launchProbes();
            probes_.f.step = std::clamp(opt_.probeStep, 0, scanStepCount(probes_.scale) - 1);
        }
        if (probes_.out && probes_.scanLeft <= 0 && !probes_.waiting) {
            if (scriptedScans_ > 0 && !probes_.results.empty()) {
                // The best signature not yet locked, or the one followed so far.
                if (probes_.selected < 0 || probes_.results[size_t(probes_.selected)].lockPct >= 100) {
                    probes_.selected = -1;
                    centreOnNextResult();
                } else {
                    probes_.f.centre = probes_.results[size_t(probes_.selected)].estimate;
                }
                probes_.f.step = std::min(probes_.f.step + 1, scanStepCount(probes_.scale) - 1);
            }
            startProbeScan();
            ++scriptedScans_;
        }
    }
    if (!probes_.out) return;
    // Probes stay at their scale: leaving the system they were launched in, or entering one from
    // between the stars, brings them back.
    if (probes_.scale != scanScale() || (probes_.scale == ScanScale::System && !(probes_.system == system_.id))) {
        recallProbes("Probes recalled: out of range");
        return;
    }
    if (onFoot_) return;
    if (probes_.scanLeft > 0) {
        probes_.scanLeft = std::max(0.0, probes_.scanLeft - dt);
        // Meanwhile the cells round the formation are worked out, a few a frame.
        if (probes_.scale == ScanScale::Galactic) {
            int missing = 0;
            galacticSignaturesNear(probes_.f.centre, scanRadius(probes_.scale, probes_.f.step) * 1.5, missing);
        }
        if (probes_.scanLeft <= 0) finishProbeScan();
    } else if (probes_.waiting) {
        finishProbeScan();
    }
}

// Centres the formation on where the next signature of the list was placed, the best lock first.
void Game::centreOnNextResult() {
    if (!probes_.out) return;
    if (probes_.results.empty()) {
        notify("No signature yet  -  " + keyName(settings_.key[int(Action::ProbeScan)]) + " scans");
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
    notify(fmt("Probes centred on %s  (%d %%)", signatureName(r.sig).c_str(), r.lockPct));
}

void Game::changeProbeRadius(int delta) {
    if (!probes_.out) return;
    probes_.f.step = std::clamp(probes_.f.step + delta, 0, scanStepCount(probes_.scale) - 1);
    notify(fmt("Probe radius %g %s", scanRadius(probes_.scale, probes_.f.step), scanUnit(probes_.scale)));
}

void Game::toggleFormation() {
    probes_.kind = probes_.kind == Formation::Tetra4 ? Formation::Pinpoint8 : Formation::Tetra4;
    if (probes_.out) probes_.f.kind = probes_.kind;
    notify(fmt("Formation: %s  (%d probes, %.1f s a scan)", formationName(probes_.kind), formationProbeCount(probes_.kind),
               scanCooldownSeconds(probes_.kind)));
}

dvec3 Game::scanToCameraKm(const dvec3& p, ScanScale scale, const dvec3& cameraOffsetKm) const {
    if (scale == ScanScale::Galactic) return (p - gal_) * kLyKm - cameraOffsetKm;
    return p * kAuKm - sysKm_ - cameraOffsetKm;
}

// In space: the probes and their reach, the spheres round what they found, and the directional
// scanner's reach between the stars.
void Game::drawScanSpheres(const Mat4& viewProj, const Basis& basis, const dvec3& cameraOffsetKm) {
    ScanView view;
    view.viewProj = viewProj;
    view.camera = basis;
    const double unitKm = [&](ScanScale s) { return s == ScanScale::Galactic ? kLyKm : kAuKm; }(probes_.out ? probes_.scale : scanScale());
    auto add = [&](const dvec3& centreKm, double radiusKm, Rgba c, bool limbOnly) {
        ScanSphere s;
        s.centreKm = centreKm;
        s.radiusKm = radiusKm;
        s.rgba[0] = c.r;
        s.rgba[1] = c.g;
        s.rgba[2] = c.b;
        s.rgba[3] = c.a;
        s.limbOnly = limbOnly;
        view.spheres.push_back(s);
    };
    if (dscanOpen_ && scanScale() == ScanScale::Galactic) add(-cameraOffsetKm, dscanRange(ScanScale::Galactic) * kLyKm, {0.40f, 0.90f, 1.00f, 0.10f}, false);
    if (probes_.out) {
        const double radius = scanRadius(probes_.scale, probes_.f.step);
        const float pulse = probes_.scanLeft > 0 ? float(0.5 + 0.5 * std::sin(time_ * 9.0)) : 0.0f;
        for (const dvec3& p : probePositions(probes_.f, probes_.scale)) {
            const dvec3 at = scanToCameraKm(p, probes_.scale, cameraOffsetKm);
            add(at, radius * unitKm, {0.40f, 0.90f, 1.00f, 0.16f + 0.20f * pulse}, true);
            add(at, radius * 0.035 * unitKm, {0.55f, 0.95f, 1.00f, 0.9f}, true);
        }
        // The spheres where the best-locked signatures are, and the one the formation is on.
        const int shown = std::min<int>(int(probes_.results.size()), 24);
        for (int i = 0; i < int(probes_.results.size()); ++i) {
            if (i >= shown && i != probes_.selected) continue;
            const ScanResult& r = probes_.results[size_t(i)];
            Rgba c = lockColour(r.lockPct);
            c.a = i == probes_.selected ? 0.85f : 0.45f;
            const double sphere = std::max(r.uncertainty, radius * 0.02);
            add(scanToCameraKm(r.estimate, probes_.scale, cameraOffsetKm), sphere * unitKm, c, i != probes_.selected);
        }
    }
    if (view.spheres.empty()) return;
    WX_TRACE("scan-spheres");
    scanRenderer_->draw(view);
}

// On the HUD: the name and lock of what the probes found, over where they placed it.
void Game::drawScanMarkers() {
    if (!probes_.out || onFoot_) return;
    ui::Canvas& ui = *ui_;
    const int shown = std::min<int>(int(probes_.results.size()), 12);
    for (int i = 0; i < int(probes_.results.size()); ++i) {
        if (i >= shown && i != probes_.selected) continue;
        const ScanResult& r = probes_.results[size_t(i)];
        float x, y;
        if (!project(scanToCameraKm(r.estimate, probes_.scale, dvec3()), x, y) || x < 0 || y < 0 || x > fbW_ || y > fbH_) continue;
        const Rgba c = lockColour(r.lockPct);
        // Under the point, so as not to cover the target's own marker over it.
        ui.text(x + ui.px(8), y + ui.px(8), signatureName(r.sig) + fmt("  %d %%", r.lockPct), ui::Type::Small, {c.r, c.g, c.b, i == probes_.selected ? 1.0f : 0.75f},
                ui::Align::Left, true);
    }
}

// Under the directional scanner: the formation, the scan under way, and what it found.
float Game::drawProbePanel(float x, float y) {
    if (!probes_.out || onFoot_) return y;
    ui::Canvas& ui = *ui_;
    using ui::Align;
    using ui::Tone;
    using ui::Type;
    const float lh = ui.lineHeight(), lhSmall = ui.lineHeight(Type::Small), lhLabel = ui.lineHeight(Type::Label);
    const float pad = ui.px(14), rowH = std::round(lh + ui.px(10)), width = std::round(ui.px(470));
    const int shown = std::min<int>(int(probes_.results.size()), 8);
    const float headH = std::round(lhLabel + ui.px(18)), barH = ui.px(14), hintH = 2 * lhSmall + ui.px(18);
    const float height = std::round(headH + barH + float(std::max(shown, 1)) * rowH + hintH + ui.px(4));
    ui.panel({x, y, width, height}, 0.72f);
    const double radius = scanRadius(probes_.scale, probes_.f.step);
    ui.text(x + pad, y + ui.px(10), fmt("PROBES  %s", formationName(probes_.f.kind)), Type::Label, ui.tone(Tone::Accent));
    ui.text(x + width - pad, y + ui.px(10), fmt("radius %g %s", radius, scanUnit(probes_.scale)), Type::Small, ui.tone(Tone::Text), Align::Right);
    // The scan under way.
    const float barY = y + headH;
    const bool busy = probes_.scanLeft > 0 || probes_.waiting;
    const float done = busy ? float(1.0 - probes_.scanLeft / std::max(probes_.scanLength, 1e-6)) : 0.0f;
    ui.progress({x + pad, barY + ui.px(4), width - 2 * pad, ui.px(3)}, busy ? done : 0.0f, Tone::Accent);
    float ry = barY + barH;
    const dvec3 ship = scanShipPos();
    if (probes_.results.empty())
        ui.text(x + pad, ry + std::round((rowH - lh) / 2), busy ? "Scanning..." : "No scan yet", Type::Body, ui.tone(Tone::Dim));
    // The rows, scrolled so that the one the formation is on stays in sight.
    const int first = probes_.selected >= shown ? probes_.selected - shown + 1 : 0;
    for (int k = 0; k < shown; ++k, ry += rowH) {
        const int i = first + k;
        if (i >= int(probes_.results.size())) break;
        const ScanResult& r = probes_.results[size_t(i)];
        const Rgba c = lockColour(r.lockPct);
        const bool chosen = i == probes_.selected;
        if (chosen) ui.button({x + ui.px(6), ry, width - ui.px(12), rowH - ui.px(2)}, "", "", true);
        const float ty = ry + ui.px(2);
        ui.text(x + pad, ty, signatureName(r.sig), Type::Body, c);
        const std::string right = fmt("%d %%   ", r.lockPct) + scanDistance(ship, r.estimate);
        ui.text(x + width - pad, ty, right, Type::Body, c, Align::Right);
        const float labelX = x + pad + ui.textWidth("SIG-000  ", Type::Body);
        ui.text(labelX, ty, ui.fit(scanResultLabel(r, frame_.cell), x + width - pad - ui.textWidth(right, Type::Body) - ui.px(10) - labelX, Type::Body),
                Type::Body, r.lockPct >= 25 ? c : ui.tone(Tone::Text, 0.85f));
        // The lock as a bar in the colour of its tier.
        ui.progress({labelX, ry + rowH - ui.px(5), x + width - pad - labelX, ui.px(2)}, float(r.lockPct) / 100.0f,
                    r.lockPct >= 100 ? Tone::Accent : (r.lockPct >= 25 ? Tone::Warn : Tone::Danger));
    }
    auto k = [&](Action a) { return keyName(settings_.key[int(a)]); };
    const float hy = y + height - hintH + ui.px(4);
    ui.hints(x + pad, hy, k(Action::ProbeScan) + ": scan   " + k(Action::ProbeWider) + " " + k(Action::ProbeTighter) + ": radius   " + k(Action::ProbeNext) +
                              ": centre on next");
    const bool lockedChosen = probes_.selected >= 0 && probes_.selected < int(probes_.results.size()) &&
                              probes_.results[size_t(probes_.selected)].lockPct >= 100;
    ui.hints(x + pad, hy + lhSmall + ui.px(6), k(Action::ProbeFormation) + ": formation   " + k(Action::Probes) + ": recall" +
                                                   (lockedChosen ? "   " + k(Action::Bookmark) + ": bookmark it" : std::string()));
    return y + height;
}

}  // namespace wx
