#include "game/scanner_view.h"

#include <algorithm>
#include <cmath>

#include "core/format.h"

namespace wx {

namespace {

// The colours of the lock tiers: red, yellow, amber, green.
Rgba lockColour(int lockPct) {
    switch (lockTier(lockPct)) {
        case LockTier::Red: return {1.00f, 0.38f, 0.32f, 1.0f};
        case LockTier::Yellow: return {1.00f, 0.92f, 0.36f, 1.0f};
        case LockTier::Amber: return {1.00f, 0.70f, 0.25f, 1.0f};
        case LockTier::Green: return {0.42f, 1.00f, 0.55f, 1.0f};
    }
    return {1, 1, 1, 1};
}

}  // namespace

float drawDScanPanel(ui::Canvas& ui, const Scanner& scanner, const ScanSituation& at, const Settings& settings, float x, float y) {
    if (!scanner.dscanOpen() || at.onFoot) return y;
    using ui::Align;
    using ui::Tone;
    using ui::Type;
    const std::vector<Signature>& dscan = scanner.dscan();
    const float lh = ui.lineHeight(), lhSmall = ui.lineHeight(Type::Small), lhLabel = ui.lineHeight(Type::Label);
    const float pad = ui.px(14), rowH = std::round(lh + ui.px(6)), width = std::round(ui.px(470));
    const int shown = std::min<int>(int(dscan.size()), 10);
    const float headH = std::round(lhLabel + ui.px(18)), hintH = lhSmall + ui.px(14);
    const float height = std::round(headH + float(std::max(shown, 1)) * rowH + hintH + ui.px(6));
    const ui::Rect box{x, y, width, height};
    ui.panel(box, 0.72f);
    const bool galactic = at.scale() == ScanScale::Galactic;
    const std::string title = galactic ? "D-SCAN  galactic" : "D-SCAN  " + at.system->name;
    ui.text(x + pad, y + ui.px(10), title, Type::Label, ui.tone(Tone::Accent));
    const std::string count = scanner.dscanMissing() > 0 ? "scanning..."
                            : fmt("%zu signature%s%s", dscan.size(), dscan.size() == 1 ? "" : "s", galactic ? " within 256 ly" : "");
    ui.text(x + width - pad, y + ui.px(10), count, Type::Small, ui.tone(Tone::Dim), Align::Right);
    const dvec3 ship = at.shipPos();
    float ry = y + headH;
    if (dscan.empty())
        ui.text(x + pad, ry + std::round((rowH - lh) / 2), scanner.dscanMissing() > 0 ? "Listening..." : "No signal", Type::Body, ui.tone(Tone::Dim));
    for (int i = 0; i < shown; ++i, ry += rowH) {
        const ScanResult r = scanner.view(dscan[size_t(i)], at);
        const float ty = ry + std::round((rowH - lh) / 2);
        const Rgba colour = r.lockPct > 0 ? lockColour(r.lockPct) : ui.tone(Tone::Text, 0.85f);
        ui.text(x + pad, ty, signatureName(r.sig), Type::Body, colour);
        const std::string dist = Scanner::distanceText(ship, r.sig.pos, at.scale());
        const std::string lock = r.lockPct > 0 ? fmt("%d %%", r.lockPct) : std::string();
        const float distX = x + width - pad, lockX = distX - ui.px(80);
        ui.text(distX, ty, dist, Type::Body, ui.tone(Tone::Dim), Align::Right);
        if (!lock.empty()) ui.text(lockX, ty, lock, Type::Body, colour, Align::Right);
        const float labelX = x + pad + ui.textWidth("SIG-000  ", Type::Body);
        const std::string label = r.lockPct >= 25 ? scanResultLabel(r, at.galaxy) : rawSignalText(r.sig);
        ui.text(labelX, ty, ui.fit(label, lockX - ui.px(60) - labelX, Type::Body), Type::Body, r.lockPct >= 25 ? colour : ui.tone(Tone::Text, 0.85f));
    }
    const std::string hint = keyName(settings.key[int(Action::DScan)]) + ": close";
    ui.hints(x + pad, y + height - hintH + ui.px(2), hint);
    return y + height;
}

float drawProbePanel(ui::Canvas& ui, const Scanner& scanner, const ScanSituation& at, const Settings& settings, float x, float y) {
    const Scanner::Probes& probes = scanner.probes();
    if (!probes.out || at.onFoot) return y;
    using ui::Align;
    using ui::Tone;
    using ui::Type;
    const float lh = ui.lineHeight(), lhSmall = ui.lineHeight(Type::Small), lhLabel = ui.lineHeight(Type::Label);
    const float pad = ui.px(14), rowH = std::round(lh + ui.px(10)), width = std::round(ui.px(470));
    const int shown = std::min<int>(int(probes.results.size()), 8);
    const float headH = std::round(lhLabel + ui.px(18)), barH = ui.px(14), hintH = 2 * lhSmall + ui.px(18);
    const float height = std::round(headH + barH + float(std::max(shown, 1)) * rowH + hintH + ui.px(4));
    ui.panel({x, y, width, height}, 0.72f);
    const double radius = scanRadius(probes.scale, probes.f.step);
    const int totalProbes = formationProbeCount(probes.f.kind);
    ui.text(x + pad, y + ui.px(10), fmt("PROBES  %s [%dP]", formationName(probes.f.kind), totalProbes), Type::Label, ui.tone(Tone::Accent));
    ui.text(x + width - pad, y + ui.px(10), fmt("radius %g %s", radius, scanUnit(probes.scale)), Type::Small, ui.tone(Tone::Text), Align::Right);
    // The scan under way.
    const float barY = y + headH;
    const bool busy = probes.scanLeft > 0 || probes.waiting;
    const float done = busy ? float(1.0 - probes.scanLeft / std::max(probes.scanLength, 1e-6)) : 0.0f;
    ui.progress({x + pad, barY + ui.px(4), width - 2 * pad, ui.px(3)}, busy ? done : 0.0f, Tone::Accent);
    float ry = barY + barH;
    const dvec3 ship = at.shipPos();
    if (probes.results.empty())
        ui.text(x + pad, ry + std::round((rowH - lh) / 2), busy ? "Scanning..." : "No scan yet", Type::Body, ui.tone(Tone::Dim));
    // The rows, scrolled so that the one the formation is on stays in sight.
    const int first = probes.selected >= shown ? probes.selected - shown + 1 : 0;
    for (int k = 0; k < shown; ++k, ry += rowH) {
        const int i = first + k;
        if (i >= int(probes.results.size())) break;
        const ScanResult& r = probes.results[size_t(i)];
        const Rgba c = lockColour(r.lockPct);
        const bool chosen = i == probes.selected;
        if (chosen) ui.button({x + ui.px(6), ry, width - ui.px(12), rowH - ui.px(2)}, "", "", true);
        const float ty = ry + ui.px(2);
        ui.text(x + pad, ty, signatureName(r.sig), Type::Body, c);
        const std::string triTag = r.lockPct >= 100
                                       ? std::string("LOCKED")
                                       : (r.hits > 0 ? fmt("%s %d/%d", triangulationModeTag(r.mode), r.hits, totalProbes)
                                                     : std::string("OUT"));
        const std::string right = fmt("%s  %d%%  ", triTag.c_str(), r.lockPct) + Scanner::distanceText(ship, r.estimate, at.scale());
        ui.text(x + width - pad, ty, right, Type::Body, c, Align::Right);
        const float labelX = x + pad + ui.textWidth("SIG-000  ", Type::Body);
        ui.text(labelX, ty, ui.fit(scanResultLabel(r, at.galaxy), x + width - pad - ui.textWidth(right, Type::Body) - ui.px(10) - labelX, Type::Body),
                Type::Body, r.lockPct >= 25 ? c : ui.tone(Tone::Text, 0.85f));
        // The lock as a bar in the colour of its tier.
        ui.progress({labelX, ry + rowH - ui.px(5), x + width - pad - labelX, ui.px(2)}, float(r.lockPct) / 100.0f,
                    r.lockPct >= 100 ? Tone::Accent : (r.lockPct >= 25 ? Tone::Warn : Tone::Danger));
    }
    auto k = [&](Action a) { return keyName(settings.key[int(a)]); };
    const float hy = y + height - hintH + ui.px(4);
    ui.hints(x + pad, hy, k(Action::ProbeScan) + ": scan   " + k(Action::ProbeWider) + " " + k(Action::ProbeTighter) + ": radius   " + k(Action::ProbeNext) +
                              ": centre on next");
    const bool lockedChosen = scanner.lockedChoice() != nullptr;
    ui.hints(x + pad, hy + lhSmall + ui.px(6), k(Action::ProbeFormation) + ": formation   " + k(Action::Probes) + ": recall" +
                                                   (lockedChosen ? "   " + k(Action::Bookmark) + ": bookmark it" : std::string()));
    return y + height;
}

void drawScanMarkers(ui::Canvas& ui, const Scanner& scanner, const ScanSituation& at, const ScreenProjector& project, float width, float height) {
    const Scanner::Probes& probes = scanner.probes();
    if (!probes.out || at.onFoot) return;
    const int shown = std::min<int>(int(probes.results.size()), 12);
    for (int i = 0; i < int(probes.results.size()); ++i) {
        if (i >= shown && i != probes.selected) continue;
        const ScanResult& r = probes.results[size_t(i)];
        float x, y;
        if (!project(Scanner::toCameraKm(r.estimate, probes.scale, at, dvec3()), x, y) || x < 0 || y < 0 || x > width || y > height) continue;
        const Rgba c = lockColour(r.lockPct);
        // Under the point, so as not to cover the target's own marker over it; the signatures of one
        // world are written one under the other.
        ui.text(x + ui.px(8), y + ui.px(8) + float(r.sig.category) * ui.lineHeight(ui::Type::Small), signatureName(r.sig) + fmt("  %d %%", r.lockPct), ui::Type::Small, {c.r, c.g, c.b, i == probes.selected ? 1.0f : 0.75f},
                ui::Align::Left, true);
    }
}

void addScanSpheres(const Scanner& scanner, const ScanSituation& at, const dvec3& cameraOffsetKm, std::vector<ScanSphere>& out) {
    const Scanner::Probes& probes = scanner.probes();
    const double unitKm = (probes.out ? probes.scale : at.scale()) == ScanScale::Galactic ? kLyKm : kAuKm;
    auto add = [&](const dvec3& centreKm, double radiusKm, Rgba c, bool limbOnly) {
        ScanSphere s;
        s.centreKm = centreKm;
        s.radiusKm = radiusKm;
        s.rgba[0] = c.r;
        s.rgba[1] = c.g;
        s.rgba[2] = c.b;
        s.rgba[3] = c.a;
        s.limbOnly = limbOnly;
        out.push_back(s);
    };
    if (scanner.dscanOpen() && at.scale() == ScanScale::Galactic) add(-cameraOffsetKm, dscanRange(ScanScale::Galactic) * kLyKm, {0.40f, 0.90f, 1.00f, 0.10f}, false);
    if (!probes.out) return;
    const double radius = scanRadius(probes.scale, probes.f.step);
    const float pulse = probes.scanLeft > 0 ? float(0.5 + 0.5 * std::sin(at.time * 9.0)) : 0.0f;
    for (const dvec3& p : probePositions(probes.f, probes.scale)) {
        const dvec3 c = Scanner::toCameraKm(p, probes.scale, at, cameraOffsetKm);
        add(c, radius * unitKm, {0.40f, 0.90f, 1.00f, 0.16f + 0.20f * pulse}, true);
        add(c, radius * 0.035 * unitKm, {0.55f, 0.95f, 1.00f, 0.9f}, true);
    }
    // The spheres where the best-locked signatures are, and the one the formation is on.
    const int shown = std::min<int>(int(probes.results.size()), 24);
    for (int i = 0; i < int(probes.results.size()); ++i) {
        if (i >= shown && i != probes.selected) continue;
        const ScanResult& r = probes.results[size_t(i)];
        Rgba c = lockColour(r.lockPct);
        c.a = i == probes.selected ? 0.85f : 0.45f;
        const double sphere = std::max(r.uncertainty, radius * 0.02);
        add(Scanner::toCameraKm(r.estimate, probes.scale, at, cameraOffsetKm), sphere * unitKm, c, i != probes.selected);
        // In 3-probe DualPoint mode, show the symmetric ghost mirror candidate for the selected signature.
        if (i == probes.selected && r.hasMirror && r.lockPct < 100) {
            Rgba ghost = c;
            ghost.a = 0.28f;
            add(Scanner::toCameraKm(r.mirrorEstimate, probes.scale, at, cameraOffsetKm), sphere * unitKm, ghost, true);
        }
    }
}

}  // namespace wx
