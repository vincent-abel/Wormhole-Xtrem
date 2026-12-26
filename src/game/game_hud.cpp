// The HUD: labels over stars, galaxies and worlds, the gate dial, notices and the controls.
#include "game/game.h"

namespace wx {

std::vector<std::string> Game::starLines(const StarHit& hit) const {
    StarSystem sys = generateSystem(*galaxy_, hit.id, hit.star);
    int landable = 0, giants = 0;
    for (const Planet& p : sys.planets) (isLandable(p.type) ? landable : giants)++;
    std::vector<std::string> lines;
    lines.push_back(sys.name);
    lines.push_back(fmt("Class        %s  (%s)", sys.star.spectral.c_str(), sys.star.description.c_str()));
    lines.push_back(fmt("Coordinates  %.2f  %.2f  %.2f ly", hit.pos.x, hit.pos.y, hit.pos.z));
    lines.push_back("Distance     " + formatDistanceKm(length(hit.pos - gal_) * kLyKm));
    if (sys.star.cls == StarClass::BlackHole) lines.push_back(fmt("Temperature  %.0f K (hottest ring of the disc, as seen)", holeModel(hit.id, sys.star.mass).discTemp));
    else lines.push_back(fmt("Temperature  %.0f K", sys.star.temp));
    lines.push_back(fmt("Luminosity   %.4g Lsun", sys.star.lum));
    if (sys.star.cls == StarClass::BlackHole) {
        const double horizonKm = sys.star.radius * kSolarRadiusKm;
        const BlackHoleModel model = holeModel(hit.id, sys.star.mass);
        lines.push_back(fmt("Mass         %.4g Msun", sys.star.mass));
        // Sizes of a hole that turns, in r_s: half of those of kerr.h, which are in units of M.
        lines.push_back(fmt("Spin         a = %.2f (prograde disc, innermost stable orbit %.2f r_s)", model.spin, model.discInner));
        lines.push_back("Horizon      " + formatDistanceKm(horizonKm * 0.5 * kerrHorizon(model.spin)) + " radius");
        lines.push_back("Shadow       " + formatDistanceKm(horizonKm * 0.5 * kerrCriticalLMin(model.spin)) + " to " +
                        formatDistanceKm(horizonKm * 0.5 * kerrCriticalLMax(model.spin)) + " across the equator, from the centre");
        lines.push_back("Disc         " + formatDistanceKm(horizonKm * model.discInner) + " to " + formatDistanceKm(horizonKm * model.discOuter) +
                        (model.jets ? ", jets" : ""));
        lines.push_back("No return    inside " + formatDistanceKm(horizonKm * kCaptureRadius) + " (innermost stable orbit without spin)");
        if (model.tidalRs > kCaptureRadius) lines.push_back("Tides        tear ships apart inside " + formatDistanceKm(horizonKm * model.tidalRs));
        lines.push_back(galaxy_->isCentralBlackHole(hit.id) ? "Wormhole     leads to another galaxy" : "Wormhole     leads elsewhere in this galaxy");
    } else {
        lines.push_back(fmt("Mass         %.2f Msun    Radius %.3g Rsun", sys.star.mass, sys.star.radius));
    }
    if (sys.planets.empty()) {
        lines.push_back("Planets      none");
    } else {
        lines.push_back(fmt("Planets      %zu  (%d landable, %d giant%s)", sys.planets.size(), landable, giants, giants == 1 ? "" : "s"));
        // A gate shows once the system is known, its city once its world is.
        const bool known = systemKnown(hit.id);
        for (const Planet& p : sys.planets) {
            const char* mark = "";
            if (known && p.gate) mark = p.city && placeKnown(frame_.cell, hit.id, p.index) ? "  gate, city" : "  gate";
            lines.push_back(fmt("  %-9s %-13s %7.2f AU  %6.0f km%s", planetShortLabel(sys.name, p).c_str(), planetTypeName(p.type), p.orbitAu,
                                p.radiusKm, mark));
        }
        GateAddress address;
        if (known) {
            for (const Planet& p : sys.planets)
                if (p.gate && encodeGateAddress(hit.id.cell, address)) lines.push_back("Gate code    " + gateCodeFormatted(address));
        } else {
            lines.push_back("Signals      unscanned, probe it to learn more");
        }
    }
    return lines;
}

std::vector<std::string> Game::galaxyLines(const GalaxyHit& hit) {
    auto it = starCounts_.find(hit.desc.cell);
    if (it == starCounts_.end()) it = starCounts_.emplace(hit.desc.cell, Galaxy(hit.desc.params).totalStars()).first;
    const GalaxyParams& p = hit.desc.params;
    return {
        hit.desc.name + " galaxy",
        fmt("Type         %s  (%s)", galaxyTypeName(p.type), hit.desc.classLabel.c_str()),
        fmt("Distance     %.0f ly", hit.distance),
        fmt("Diameter     %.0f ly", 2.0 * p.radius),
        it->second >= 1e9 ? fmt("Stars        %.1f billion", it->second / 1e9) : fmt("Stars        %.0f million", it->second / 1e6),
        fmt("Black hole   %s", p.centralBlackHole ? "supermassive, at the centre" : "none at the centre"),
        fmt("Universe     cell %lld  %lld  %lld", static_cast<long long>(hit.desc.cell.x), static_cast<long long>(hit.desc.cell.y),
            static_cast<long long>(hit.desc.cell.z)),
    };
}

std::vector<std::string> Game::nebulaLines(const Nebula& n) const {
    return {
        n.name,
        fmt("Type         %s", nebulaTypeName(n.type)),
        fmt("Coordinates  %.1f  %.1f  %.1f ly", n.pos.x, n.pos.y, n.pos.z),
        "Distance     " + formatDistanceKm(length(n.pos - gal_) * kLyKm),
        fmt("Diameter     %.1f ly", 2.0 * n.radius),
    };
}

std::vector<std::string> Game::planetLines(const Planet& p, double distKm) const {
    const PlanetKey pk{frame_.cell, system_.id, p.index};
    std::string pCode;
    encodePlanetCode(pk, frame_.cell, pCode);
    const bool known = planetKnown(p.index);
    const CivilizationProfile civ = planetCivilization(p.index);
    std::vector<std::string> lines;
    // Before it is known only a telescope's data: no code, civilization, gate or city.
    if (known) {
        lines.push_back(formatDisplayAddress(planetDisplayName(p), pCode));
        lines.push_back(fmt("Code         %s", pCode.c_str()));
        if (const DiscoveryRecord* given = worldName(pk)) lines.push_back("Discovered   by " + given->discovererName);
        else if (nameState(pk) == NameState::Free) lines.push_back("Name         none yet, " + keyName(settings_.key[int(Action::NameWorld)]) + " near it gives one");
        lines.push_back(fmt("Civilization %s (%s)", civilizationEraName(civ.era), settlementStateName(civ.state)));
        if (alienPeople(civ.people)) lines.push_back(fmt("People       the %s", peopleName(civ.people)));
    } else {
        lines.push_back(planetDisplayName(p));
        lines.push_back("Signals      unscanned, probe it to learn more");
    }
    const std::vector<std::string> passive = {
        fmt("Type         %s", planetTypeName(p.type)),
        fmt("Landing      %s", isLandable(p.type) ? "possible" : "impossible (no solid surface)"),
        "Distance     " + formatDistanceKm(distKm),
        fmt("Orbit        %.3f AU    Year %.1f days", p.orbitAu, p.periodDays),
        fmt("Radius       %.0f km    Mass %.3g Earth", p.radiusKm, p.massEarth),
        fmt("Gravity      %.2f g     Day %.1f h", p.gravity, p.dayHours),
        std::isfinite(solarDaySeconds(p)) ? fmt("Axis         tilted %.0f deg    Hour below %s", planetObliquity(p) * 180.0 / kPi, hourText(p.index, sysKm_).c_str())
                                          : fmt("Axis         tilted %.0f deg    Always the same face to its sun", planetObliquity(p) * 180.0 / kPi),
        fmt("Temperature  %.0f K", p.tempK),
        fmt("Atmosphere   %s        Moons %d", p.atmosphere ? "yes" : "no ", p.moons),
    };
    lines.insert(lines.end(), passive.begin(), passive.end());
    if (p.rings.present())
        lines.push_back(fmt("Ringed       %.2f to %.2f radii, tilt %.1f deg", p.rings.innerRadii, p.rings.outerRadii, planetObliquity(p) * 180.0 / kPi));
    if (!known) return lines;
    if (civ.lightPollution > 0.01f) {
        lines.push_back(fmt("Light glow   %d %%", int(std::lround(civ.lightPollution * 100.0f))));
    }
    if (p.gate) {
        GateAddress address;
        std::string gCode;
        encodeGateCode(system_.id.cell, gCode);
        if (encodeGateAddress(system_.id.cell, address)) {
            lines.push_back("Gate         " + gateCodeFormatted(address) + (gateLit(pk) ? "  lit" : "  dormant") + (gCode.empty() ? "" : "   [" + gCode + "]"));
        }
        const Site previewSite = generateSite(p, &civ);
        if (previewSite.city && previewSite.population > 0) {
            lines.push_back(fmt("City         %d inhabitants around the gate", previewSite.population));
        }
    }
    return lines;
}

bool Game::project(const dvec3& rel, float& x, float& y) const {
    const Basis b = viewBasis();
    double z = dot(rel, b.fwd);
    if (z <= 0) return false;
    const double tanY = std::tan(fovY() * 0.5), tanX = tanY * fbW_ / fbH_;
    x = float((dot(rel, b.right) / (z * tanX) * 0.5 + 0.5) * fbW_);
    y = float((0.5 - dot(rel, b.up) / (z * tanY) * 0.5) * fbH_);
    return x > -200 && x < fbW_ + 200 && y > -200 && y < fbH_ + 200;
}

// A symbol of the gates: strokes between the points of a 3x3 grid.
void Game::drawGlyph(int symbol, float x, float y, float size, Rgba color) {
    const float width = std::max(1.5f, 2.0f * ui_->scale());
    for (const GlyphStroke& stroke : gateGlyph(symbol)) {
        const float step = size / 2;
        text_->line(x + float(stroke.from % 3) * step, y + float(stroke.from / 3) * step, x + float(stroke.to % 3) * step,
                    y + float(stroke.to / 3) * step, width, color);
    }
}

namespace {
// Layout of the dialling console on screen, shared by drawing and clicking.
struct DialLayout {
    float x, y, cell, key;     // top-left of the 6x6 grid of symbols, the pitch of its keys and their size
    float slot;                // the pitch of the seven slots of the address, above the grid
    float bookX, bookY, bookW, bookRow, bookH;   // the list of known gates: its rows' pitch and height
    ui::Rect window;           // the panel round it all
};
DialLayout dialLayout(const ui::Canvas& ui, int width, int height, size_t entries) {
    DialLayout l;
    const float gap = ui.px(36), pad = ui.px(28);
    l.cell = ui.px(62);
    l.key = l.cell - ui.px(6);
    l.slot = std::floor(6 * l.cell / 7);
    l.bookW = ui.px(340);
    // The list is as tall as the grid: seven gates fit, more make the rows a little lower.
    l.bookRow = std::clamp(std::floor(6 * l.cell / float(std::max<size_t>(entries, 1))), ui.px(48), ui.px(60));
    l.bookH = l.bookRow - ui.px(6);
    const float total = 6 * l.cell + gap + l.bookW;
    l.x = std::round((float(width) - total) / 2);
    l.y = std::round(float(height) / 2 - 3 * l.cell + ui.px(56));
    l.bookX = l.x + 6 * l.cell + gap;
    l.bookY = l.y;
    l.window = {l.x - pad, l.y - ui.px(104) - ui.windowHeader(), total + 2 * pad, ui.windowHeader() + ui.px(104) + 6 * l.cell + ui.px(58)};
    return l;
}

// The compass tape, under the headline at the top of the view.
float headingTapeTop(const ui::Canvas& ui) { return ui.px(14) + ui.px(18) + ui.lineHeight(ui::Type::Title) + ui.lineHeight(ui::Type::Small) + ui.px(14); }
float headingTapeWidth(const ui::Canvas& ui) { return ui.px(460); }

// A time to go, short: "40 s", "12 min", "3.5 h", "2.1 days", "6.3 years"; empty beyond ten thousand years.
std::string formatEta(double seconds) {
    if (!(seconds >= 0) || seconds > 3.156e11) return {};
    if (seconds < 60) return fmt("%.0f s", seconds);
    if (seconds < 3600) return fmt("%.0f min", seconds / 60);
    if (seconds < 86400) return fmt("%.1f h", seconds / 3600);
    if (seconds < 3.156e7) return fmt("%.1f days", seconds / 86400);
    return fmt("%.1f years", seconds / 3.156e7);
}

// The tone of a notice, from what it says: a refusal or a failure is a warning.
ui::Tone noticeTone(const std::string& text) {
    for (const char* word : {"Cannot", "cannot", "failed", "not saved", "No ", "Not ", "refused", "denied", "lost", "is full"})
        if (text.find(word) != std::string::npos) return ui::Tone::Warn;
    return ui::Tone::Accent;
}

// How visible a notice is, from its age: it fades and slides in, stays, then fades out.
float noticeVisible(double age, double life) {
    if (age < 0 || age >= life) return 0.0f;
    const double in = saturate(age / 0.22), out = saturate((life - age) / 0.45);
    return float(std::min(in * in * (3.0 - 2.0 * in), out));
}
}  // namespace

// The console of a dormant gate: three sockets, the cores set in them and the button that sets one.
namespace {
ui::Rect dormantWindow(const ui::Canvas& ui, int width, int height) {
    const float w = ui.px(560), h = ui.windowHeader() + ui.px(300);
    return {std::round((float(width) - w) / 2), std::round((float(height) - h) / 2), w, h};
}
}  // namespace

ui::Rect Game::installButton() const {
    const ui::Rect w = dormantWindow(*ui_, fbW_, fbH_);
    return {w.x + ui_->px(28), w.y + w.h - ui_->px(74), w.w - 2 * ui_->px(28), ui_->px(46)};
}

void Game::drawDormantUi() {
    TextRenderer& t = *text_;
    ui::Canvas& ui = *ui_;
    using ui::Tone;
    using ui::Type;
    const ui::Rect w = dormantWindow(ui, fbW_, fbH_);
    const int set = ledger().coresSet(siteKey());
    ui.window(w, "Gate console", "dormant");
    const float cx = std::round(w.x + w.w / 2), top = w.y + ui.windowHeader() + ui.px(16);
    const int missing = play::kCoresPerGate - set;
    ui.text(cx, top, fmt("Dormant  -  %d energy core%s needed", missing, missing == 1 ? "" : "s"), Type::Body, ui.tone(Tone::Warn), ui::Align::Centre);
    const float size = ui.px(74), gap = ui.px(26);
    const float left = std::round(cx - (play::kCoresPerGate * size + (play::kCoresPerGate - 1) * gap) / 2), y = top + ui.lineHeight() + ui.px(18);
    for (int i = 0; i < play::kCoresPerGate; ++i) {
        const float x = left + float(i) * (size + gap);
        const bool full = i < set, next = i == set && hold().cores > 0;
        const Corners corners{ui.px(3), ui.px(9)};
        const float pulse = next ? 0.30f + 0.25f * float(std::sin(uiClock_ * 4.0)) : 0.0f;
        if (full) t.boxGlow(x, y, size, size, corners, ui.px(16), ui.tone(Tone::Accent, 0.35f));
        t.box(x, y, size, size, corners, full ? Rgba{0.10f, 0.42f, 0.52f, 0.95f} : Rgba{0.03f, 0.07f, 0.11f, 0.85f},
              full ? Rgba{0.04f, 0.20f, 0.30f, 0.95f} : Rgba{0.02f, 0.05f, 0.08f, 0.85f});
        t.boxOutline(x, y, size, size, corners, 1.0f, ui.tone(Tone::Accent, full ? 0.95f : 0.20f + pulse));
        ui.text(x + size / 2, y + std::round((size - ui.lineHeight(Type::Label)) / 2), full ? "SET" : "EMPTY", Type::Label,
                ui.tone(full ? Tone::Text : Tone::Dim, full ? 1.0f : 0.6f), ui::Align::Centre);
    }
    const ui::Rect button = installButton();
    ui.text(cx, button.y - ui.lineHeight(Type::Small) - ui.px(10),
            hold().cores > 0 ? std::string("The gate wakes when its three sockets are full") : std::string("Cores lie on the worlds of this system: scan it for energy signatures"),
            Type::Small, ui.tone(Tone::Dim), ui::Align::Centre);
    ui.button(button, "Install core", fmt("%d in the hold", hold().cores), button.contains(cursorX_, cursorY_), hold().cores > 0 ? Tone::Accent : Tone::Danger);
}

void Game::drawDialUi() {
    if (!siteLit()) {
        drawDormantUi();
        return;
    }
    TextRenderer& t = *text_;
    ui::Canvas& ui = *ui_;
    using ui::Tone;
    using ui::Type;
    const DialLayout l = dialLayout(ui, fbW_, fbH_, addressBook_.size());
    const float lh = ui.lineHeight(), lhSmall = ui.lineHeight(Type::Small);
    ui.window(l.window, "Prismatic Arch Console", "enter 7-character code");

    // The seven slots of the code being entered (3-3-1); the next one to fill breathes.
    const float slotW = l.slot - ui.px(6), slotH = ui.px(66), slotY = l.y - ui.px(88);
    for (int i = 0; i < kGateLength; ++i) {
        const float sx = l.x + float(i) * l.slot;
        const bool filled = i < int(gate_.dialled().size()), next = i == int(gate_.dialled().size());
        const float pulse = next ? 0.35f + 0.25f * float(std::sin(uiClock_ * 4.0)) : 0.0f;
        const Corners corners{ui.px(2), ui.px(7)};
        if (filled) t.boxGlow(sx, slotY, slotW, slotH, corners, ui.px(10), ui.tone(Tone::Accent, 0.16f));
        t.box(sx, slotY, slotW, slotH, corners, filled ? Rgba{0.08f, 0.26f, 0.35f, 0.92f} : Rgba{0.03f, 0.07f, 0.11f, 0.85f},
              filled ? Rgba{0.05f, 0.17f, 0.25f, 0.92f} : Rgba{0.02f, 0.05f, 0.08f, 0.85f});
        t.boxOutline(sx, slotY, slotW, slotH, corners, 1.0f, ui.tone(Tone::Accent, filled ? 0.80f : 0.18f + pulse));
        if (filled) {
            ui.text(sx + slotW / 2, slotY + std::round((slotH - lh) / 2), std::string(1, gateSymbolChar(gate_.dialled()[size_t(i)])), Type::Body,
                    ui.tone(Tone::Text), ui::Align::Centre);
        } else {
            ui.text(sx + slotW / 2, slotY + std::round((slotH - lhSmall) / 2), std::to_string(i + 1), Type::Small, ui.tone(Tone::Dim, 0.45f),
                    ui::Align::Centre);
        }
        if (i == 2 || i == 5) {
            ui.text(sx + slotW + ui.px(3), slotY + std::round((slotH - lh) / 2), "-", Type::Body, ui.tone(Tone::Dim, 0.7f), ui::Align::Centre);
        }
    }
    // The 36 alphanumeric keys (0-9, A-Z).
    for (int s = 0; s < kGateSymbols; ++s) {
        const ui::Rect key{l.x + float(s % 6) * l.cell, l.y + float(s / 6) * l.cell, l.key, l.key};
        const bool hot = key.contains(cursorX_, cursorY_);
        ui.button(key, "", "", hot);
        ui.text(key.x + l.key / 2, key.y + std::round((l.key - lh) / 2), std::string(1, gateSymbolChar(s)), Type::Body,
                ui.tone(hot ? Tone::Text : Tone::Accent), ui::Align::Centre);
    }
    // Known addresses: click one to dial it.
    ui.text(l.bookX, l.bookY - ui.px(84), rulesHold() ? "Gates you have found" : "Gates nearby", Type::Label, ui.tone(Tone::Accent, 0.9f));
    ui.text(l.bookX, l.bookY - ui.px(84) + ui.lineHeight(Type::Label) + ui.px(4), addressBook_.empty() ? "none yet: the probes find them" : "click one to dial it", Type::Small, ui.tone(Tone::Dim));
    for (size_t i = 0; i < addressBook_.size(); ++i) {
        const ui::Rect row{l.bookX, l.bookY + float(i) * l.bookRow, l.bookW, l.bookH};
        const bool hot = row.contains(cursorX_, cursorY_);
        ui.button(row, "", "", hot);
        const float top = row.y + std::round((row.h - lh - lhSmall) / 2);
        // Whether it is day at that gate is told now: its world turns.
        const KnownGate& known = addressBook_[i];
        const std::string status = std::string(known.lit ? "" : "dormant  ") + (sunHeight(known.world, clock_.now(), known.siteDir) > 0.15 ? "day" : "night");
        const float room = row.w - 2 * ui.px(14) - ui.textWidth(status, Type::Small) - ui.px(12);
        ui.text(row.x + ui.px(14), top, ui.fit(known.name, room, Type::Body), Type::Body, ui.tone(Tone::Text, hot ? 1.0f : 0.88f));
        ui.text(row.x + row.w - ui.px(14), top + std::round((lh - lhSmall) / 2), status, Type::Small, ui.tone(known.lit ? Tone::Accent : Tone::Dim), ui::Align::Right);
        const float ay = top + lh;
        const std::string code = gateCodeFormatted(addressBook_[i].address);
        ui.text(row.x + ui.px(14), ay, code, Type::Small, ui.tone(Tone::Accent));
    }
    GateAddress own;
    if (encodeGateAddress(system_.id.cell, own)) {
        const float fy = l.y + 6 * l.cell + ui.px(10);
        ui.text(l.x, fy + std::round(0.975f * (ui.style(Type::Body).size - ui.style(Type::Label).size)), "This arch", Type::Label, ui.tone(Tone::Dim));
        ui.text(l.x + ui.textWidth("THIS ARCH", Type::Label) + ui.px(12), fy, gateCodeFormatted(own), Type::Body, ui.tone(Tone::Text));
    }
}

// A click while the console is open: a symbol key or an entry of the address list.
bool Game::dialUiClick() {
    if (!siteLit()) {
        if (!installButton().contains(cursorX_, cursorY_)) return false;
        installCore();
        return true;
    }
    const DialLayout l = dialLayout(*ui_, fbW_, fbH_, addressBook_.size());
    for (int s = 0; s < kGateSymbols; ++s) {
        const ui::Rect key{l.x + float(s % 6) * l.cell, l.y + float(s / 6) * l.cell, l.key, l.key};
        if (key.contains(cursorX_, cursorY_)) {
            dialSymbol(s);
            return true;
        }
    }
    for (size_t i = 0; i < addressBook_.size(); ++i) {
        const ui::Rect row{l.bookX, l.bookY + float(i) * l.bookRow, l.bookW, l.bookH};
        if (row.contains(cursorX_, cursorY_)) {
            gate_.clearDialled();
            for (uint8_t symbol : addressBook_[i].address.symbol) dialSymbol(symbol);
            return true;
        }
    }
    return false;
}

void Game::drawHud() {
    if (opt_.noHud) return;       // for scripted checks: the place is seen clean, without the reticle over it
    TextRenderer& t = *text_;
    ui::Canvas& ui = *ui_;
    using ui::Align;
    using ui::Icon;
    using ui::Tone;
    using ui::Type;
    const float lh = ui.lineHeight(), lhSmall = ui.lineHeight(Type::Small);

    // Labels of the bodies of the current system, nearest first; a label that would overlap one already
    // placed is skipped. The digit that targets a body is shown as its key.
    if (inSystem_) {
        struct Box { float x, y, w, h; };
        std::vector<Box> placed;
        auto place = [&](float x, float y, bool centred, const std::string& key, const std::string& name, const std::string& detail, Tone tone) {
            const float keyW = key.empty() ? 0.0f : ui.keycapWidth(key) + ui.px(7);
            Box box{x, y, keyW + ui.tagWidth(name, detail), lh};
            if (centred) box.x = std::round(x - box.w / 2);
            // Whole, and clear of the bands of the headline at the top and of the panels at the bottom.
            if (box.x < ui.px(6) || box.x + box.w > float(fbW_) - ui.px(6) || box.y < ui.px(76) || box.y + box.h > float(fbH_) - ui.px(84)) return;
            for (const Box& o : placed)
                if (box.x < o.x + o.w + ui.px(8) && o.x < box.x + box.w + ui.px(8) && box.y < o.y + o.h && o.y < box.y + box.h) return;
            placed.push_back(box);
            if (!key.empty()) ui.keycap(box.x, box.y + std::round((lh - lhSmall) / 2), key, 0.85f);
            ui.tag(box.x + keyW, box.y, name, detail, tone);
        };
        // The two arcs of the flight instruments, with their marks and read-outs, and the compass tape
        // keep their room (see below).
        if (!onFoot_ && (chaseView_ || gate_.transit() > 0)) {
            const float W = float(fbW_), H = float(fbH_), radius = std::round(std::min(H * 0.37f, W * 0.30f));
            const float inner = radius * std::cos(0.5f) - ui.px(30), outer = radius + ui.px(110);
            const float top = H / 2 - radius * std::sin(0.5f) - ui.px(16), bottom = H / 2 + radius * std::sin(0.5f) + ui.px(100);
            placed.push_back({W / 2 - outer, top, outer - inner, bottom - top});
            placed.push_back({W / 2 + inner, top, outer - inner, bottom - top});
            const float tapeW = headingTapeWidth(ui);
            placed.push_back({W / 2 - tapeW / 2 - ui.px(60), headingTapeTop(ui), tapeW + ui.px(120), ui.headingTapeHeight()});
        }
        std::vector<const Planet*> order;
        for (const Planet& p : system_.planets) order.push_back(&p);
        std::sort(order.begin(), order.end(), [&](const Planet* a, const Planet* b) {
            return length(a->posKm - sysKm_) < length(b->posKm - sysKm_);
        });
        float x, y;
        for (const Planet* p : order) {
            dvec3 rel = p->posKm - sysKm_;
            double dist = length(rel);
            if (!project(rel, x, y)) continue;
            double pixels = p->radiusKm / dist * fbH_ / (2.0 * std::tan(fovY() * 0.5));
            if (pixels > fbH_ * 0.2) continue;
            place(x, y - float(pixels) - lh - ui.px(10), true, p->index < 9 ? std::to_string(p->index + 1) : std::string(),
                  planetKnown(p->index) && worldName({frame_.cell, system_.id, p->index}) ? planetDisplayName(*p) : planetShortLabel(system_.name, *p),
                  formatDistanceKm(dist), isLandable(p->type) ? Tone::Text : Tone::Dim);
        }
        if (project(-sysKm_, x, y)) place(x + ui.px(14), y + ui.px(10), false, "0", system_.name, "", Tone::Dim);
    }

    const float W = float(fbW_), H = float(fbH_), cx = std::round(W / 2), cy = std::round(H / 2);
    const double pixelsPerRadian = fbH_ / (2.0 * std::tan(fovY() * 0.5));
    const Basis basis = viewBasis();     // the instruments show what the camera sees

    // On foot: no flight instruments, just where one is and what can be done.
    if (onFoot_) {
        drawUnderwater();
        const Planet& p = system_.planets[size_t(nearPlanet_)];
        std::string pCode;
        encodePlanetCode({frame_.cell, system_.id, nearPlanet_}, frame_.cell, pCode);
        std::string where = "On foot  -  " + formatDisplayAddress(planetDisplayName(p), pCode) + "  -  " + planetTypeName(p.type);
        std::string second = frame_.name + " (" + frame_.classLabel + ")";
        GateAddress own;
        if (p.gate && encodeGateAddress(system_.id.cell, own)) second += "   arch code " + gateCodeFormatted(own);
        second += "   local time " + hourText(nearPlanet_, sysKm_);
        const ui::Rect head = ui.headline(cx, ui.px(14), Icon::Walker, where, second);
        drawBookmarkHud(head.x + head.w, head.y + head.h, H * 0.40f - ui.px(8));
        // What is aimed at: a dot in a faint ring.
        t.circle(cx, cy, ui.px(5), std::max(1.0f, 1.25f * ui.scale()), {0.0f, 0.012f, 0.03f, 0.35f});
        t.disc(cx, cy, std::max(1.5f, 2.0f * ui.scale()), ui.tone(Tone::Accent));
        // What can be done here, at the bottom.
        const std::string prompt = footPrompt();
        if (!prompt.empty()) {
            const float pw = ui.hintsWidth(prompt) + 2 * ui.px(24), ph = lhSmall + ui.px(20);
            const ui::Rect bar{std::round(cx - pw / 2), H - ph - ui.px(18), pw, ph};
            ui.panel(bar, 0.68f);
            ui.hints(cx, bar.y + ui.px(10), prompt, Align::Centre);
        }
        drawWading(cx, H - lhSmall - ui.px(20) - ui.px(18) - ui.px(8));
        const float holdBottom = drawHold(ui.px(12), ui.px(14));
        drawTradeBadge(ui.px(12), holdBottom + ui.px(10));
        ui.notice(cx, H * 0.16f, gateMessage_, noticeTone(gateMessage_), noticeVisible(time_ - gateMessageTime_, 4.0));
        drawResourceMarkers();
        // A marker over the parked ship.
        float x, y;
        if (shipIsHere() && gate_.transit() <= 0 && project(parked_.posKm - sysKm_, x, y) && x > 0 && x < W && y > 0 && y < H) {
            const std::string distance = formatDistanceKm(length(parked_.posKm - sysKm_));
            const float size = ui.px(16), w = size + ui.px(7) + ui.tagWidth("ship", distance), left = std::round(x - w / 2), top = y - ui.px(60);
            ui.icon(Icon::Ship, left + size / 2 + 1, top + lh / 2 + 1, size, {0.0f, 0.012f, 0.03f, 0.5f});
            ui.icon(Icon::Ship, left + size / 2, top + lh / 2, size, ui.tone(Tone::Accent));
            ui.tag(left + size + ui.px(7), top, "ship", distance, Tone::Accent);
        }
        drawMultiplayerOverlay();
        if (dialUi_) drawDialUi();
        else if (contractUi_) drawContractUi();
        else if (showHelp_) drawControls();
        t.flush(fbW_, fbH_);
        return;
    }

    // A marker round a place (rel: from the eye, km), or an arrow on the edge of the view when the
    // place is not in sight.
    auto marker = [&](const dvec3& rel, const std::string& name, Tone tone, float opacity) {
        float x, y;
        const std::string distance = formatDistanceKm(length(rel));
        if (project(rel, x, y) && x > 0 && x < W && y > 0 && y < H) {
            ui.marker(x, y, name, distance, tone, opacity);
            return;
        }
        ui.edgeArrow(cx, cy, float(dot(rel, basis.right)), float(-dot(rel, basis.up)), std::min(W, H) * 0.40f, name, distance, tone, opacity);
    };

    // Target marker.
    if (target_) marker(targetOffsetLy(*target_) * kLyKm, target_->name, Tone::Text, 1.0f);

    // Orbital wormhole marker when scanned or close enough to see (in flight).
    if (inSystem_ && system_.wormhole && !onFoot_) {
        const dvec3 rel = wormholePosKm() - sysKm_;
        if (scanner_.located({frame_.cell, system_.id, -1}, SignatureCategory::Wormhole) || length(rel) < 0.08 * kAuKm) {
            marker(rel, "Wormhole -> " + system_.wormhole->destName, Tone::Accent, 0.9f);
        }
    }

    // The city of a gate world, once known, from its planet's neighbourhood until one is in it.
    if (const std::optional<dvec3> city = citySiteKm()) {
        const Planet& p = system_.planets[size_t(sitePlanet_)];
        const double away = length(*city - sysKm_);
        if (away < p.radiusKm * 40.0 && away > 3.0) {
            // Beyond the horizon it is still shown, fainter: the planet hides it.
            const bool inView = dot(sysKm_ - *city, normalize(*city - p.posKm)) > 0;
            marker(*city - sysKm_, "City", Tone::Accent, inView ? 1.0f : 0.5f);
        }
    }

    // The settlements round the ship while it flies low, discreetly: their kind and how far, only
    // those in sight.
    if (inSystem_ && nearPlanet_ >= 0 && altitudeKm_ < 25.0 && planets_->terrain(nearPlanet_)->solid()) {
        const Planet& p = system_.planets[size_t(nearPlanet_)];
        const Quat turned = spin(nearPlanet_);
        std::vector<std::pair<double, size_t>> near;
        const std::vector<Settlement>& list = planets_->terrain(nearPlanet_)->settlements().list();
        for (size_t i = 0; i < list.size(); ++i) {
            if (list[i].gate) continue;
            const dvec3 at = p.posKm + turned.rotate(list[i].dir) * (p.radiusKm + list[i].heightKm);
            const double away = length(at - sysKm_);
            if (away < 30.0 && away > double(list[i].radiusM) / 1000.0 + 0.3) near.emplace_back(away, i);
        }
        std::sort(near.begin(), near.end());
        for (size_t k = 0; k < std::min<size_t>(near.size(), 6); ++k) {
            const Settlement& s = list[near[k].second];
            const dvec3 up = turned.rotate(s.dir), at = p.posKm + up * (p.radiusKm + s.heightKm + 0.03);
            float x, y;
            if (dot(sysKm_ - at, up) > 0 && project(at - sysKm_, x, y) && x > 0 && x < W && y > 0 && y < H)
                ui.marker(x, y, settlementKindName(s.kind), formatDistanceKm(near[k].first), Tone::Text, 0.55f);
        }
    }

    drawResourceMarkers();

    ui.reticle(cx, cy);

    // In the cockpit view the dashboard's screens show the speed, the throttle, the range, the horizon,
    // the drive and the target (cockpitInstruments): the HUD does not draw them a second time. Only the
    // pitch ladder is projected on the canopy.
    const bool cockpit = !chaseView_ && gate_.transit() <= 0;

    // Artificial horizon, pitch ladder and bank scale, close to a planet. From the cockpit the ladder
    // is shorter, to stay inside the canopy's frame, and the bank is on the dashboard.
    if (inSystem_ && nearPlanet_ >= 0 && altitudeKm_ < system_.planets[size_t(nearPlanet_)].radiusKm * 0.5 && !hole_.falling()) {
        const dvec3 up = normalize(sysKm_ - system_.planets[size_t(nearPlanet_)].posKm);
        const double pitch = std::asin(clampd(dot(basis.fwd, up), -1.0, 1.0));
        const double ux = dot(up, basis.right), uy = dot(up, basis.up);
        if (std::hypot(ux, uy) > 0.05) {
            const float roll = float(std::atan2(ux, uy));
            ui.pitchLadder(cx, cy, float(pitch), roll, float(pixelsPerRadian), H * (cockpit ? 0.20f : 0.27f));
            if (!cockpit) ui.rollScale(cx, cy, std::round(H * 0.31f), roll);
        }
    }

    // Where the engines take the ship, when it slides off its nose (strafing, climbing on the keys):
    // straight ahead it would sit in the reticle, which stands for it then.
    if (length(flyVel_) > 1e-9 && !landed_) {
        const Basis hull = basisFromQuat(rot_);
        const dvec3 going = hull.right * flyVel_.x + hull.up * flyVel_.y + hull.fwd * flyVel_.z;
        float x, y;
        if (project(going, x, y) && std::hypot(x - cx, y - cy) > ui.px(8) && x > ui.px(40) && x < W - ui.px(40) && y > ui.px(40) && y < H - ui.px(40))
            ui.flightPath(x, y, Tone::Accent, 0.9f);
    }

    // Two arcs round the centre, on a logarithmic scale: speed on the left, range or altitude on the
    // right, a mark at each power of ten (and at three times it, for the speed). Over them, the compass.
    const CockpitInstruments flight = cockpitInstruments();
    if (!cockpit) {
        auto along = [](double v, double lo, double hi) { return float(saturate(std::log10(std::max(v, lo) / lo) / std::log10(hi / lo))); };
        const float radius = std::round(std::min(H * 0.37f, W * 0.30f));
        ui::ArcGauge speed;
        speed.left = true;
        speed.title = "SPEED";
        speed.readout = formatSpeedKmS(speedKmS_);
        speed.note = fmt("thr x%.2f", throttle_);
        speed.value = along(speedKmS_, 1e-3, kLightSpeedKmS);
        speed.ticks = {{along(1e-3, 1e-3, kLightSpeedKmS), "1 m/s"}, {along(1.0, 1e-3, kLightSpeedKmS), "1 km/s"},
                       {along(1e3, 1e-3, kLightSpeedKmS), "1000"}, {1.0f, "c"}};
        for (int e = -3; e <= 5; ++e)
            for (double m : {1.0, 3.0}) {
                const double v = m * std::pow(10.0, e);
                if (v < kLightSpeedKmS && !(m == 1.0 && (e == -3 || e == 0 || e == 3))) speed.minor.push_back(along(v, 1e-3, kLightSpeedKmS));
            }
        // The throttle, on its own scale from x0.02 to x50.
        speed.inner = float(std::log(throttle_ / 0.02) / std::log(50.0 / 0.02));
        if (speedKmS_ > kLightSpeedKmS * 1.001) speed.tone = Tone::Warn;
        ui.arcGauge(cx, cy, radius, speed);

        const bool nearGround = flight.ground;
        const double rangeKm = nearGround ? altitudeKm_ : inSystem_ ? length(sysKm_) : nearestStar_ ? nearestStar_->distance * kLyKm : kLyKm * 1e6;
        ui::ArcGauge range;
        range.left = false;
        range.title = nearGround ? "ALT" : "RANGE";
        range.readout = flight.rangeText;
        range.note = nearGround ? (rest_.depthM > 0 ? "water" : "ground") : inSystem_ ? "star" : "nearest star";
        range.value = along(rangeKm, 1e-3, kLyKm);
        range.ticks = {{0.0f, "1 m"}, {along(1.0, 1e-3, kLyKm), "1 km"}, {along(1e3, 1e-3, kLyKm), "1000 km"}, {along(kAuKm, 1e-3, kLyKm), "1 AU"}, {1.0f, "1 ly"}};
        for (int e = -2; e <= 12; ++e)
            if (e != 0 && e != 3) range.minor.push_back(along(std::pow(10.0, e), 1e-3, kLyKm));
        if (flight.rangeAlert) range.tone = Tone::Warn;
        ui.arcGauge(cx, cy, radius, range);

        ui.headingTape(cx, headingTapeTop(ui), headingTapeWidth(ui), float(flight.heading), flight.ground ? "" : "GAL");
        // Corner brackets round the field the instruments frame.
        const float fw = radius + ui.px(200), fTop = headingTapeTop(ui) + ui.headingTapeHeight() + ui.px(26);
        ui.frame({cx - fw, fTop, 2 * fw, H - ui.px(150) - fTop}, ui.px(28), 0.9f);
    }

    // Top: where the ship is.
    {
        std::string where;
        Icon icon = Icon::Galaxy;
        if (inSystem_ && nearPlanet_ >= 0 && (landed_ || altitudeKm_ < system_.planets[size_t(nearPlanet_)].radiusKm * 4.0)) {
            const Planet& p = system_.planets[size_t(nearPlanet_)];
            std::string pCode;
            encodePlanetCode({frame_.cell, system_.id, nearPlanet_}, frame_.cell, pCode);
            // Its code is shown once the world is known.
            const std::string title = planetKnown(nearPlanet_) ? formatDisplayAddress(planetDisplayName(p), pCode) : planetDisplayName(p);
            where = landed_ ? ((rest_.afloat ? "AFLOAT ON " : "LANDED ON ") + title) : (title + "  -  " + planetTypeName(p.type));
            icon = Icon::Planet;
        } else if (inSystem_) {
            where = system_.name + " system  -  " + system_.star.spectral + " " + system_.star.description;
            icon = Icon::Star;
        } else if (galaxy_->distanceOutside(gal_) > 0) where = "Intergalactic space";
        else where = "Interstellar space";
        const std::string galaxyLine = frame_.name + " (" + frame_.classLabel + ")   " + fmt("%.2f  %.2f  %.2f ly", gal_.x, gal_.y, gal_.z);
        const ui::Rect head = ui.headline(cx, ui.px(14), icon, where, galaxyLine);
        // The bookmarks, in the top right corner, above the range gauge.
        drawBookmarkHud(head.x + head.w, head.y + head.h, cockpit ? H * 0.62f : H * 0.30f - lh - ui.px(22));
    }

    const JumpPlan plan = hyperdrive_.phase() == Drive::Normal ? planJump() : JumpPlan{};

    // Bottom: the hyperdrive and the target, in a panel flanked by the ship's lamps.
    if (!cockpit) {
        std::string state, detail, hint;
        double progress = -1;
        Tone tone = Tone::Accent;
        if (hole_.falling()) { state = "DRIVES OFFLINE"; tone = Tone::Danger; }
        else if (hyperdrive_.phase() == Drive::Charging) { state = "HYPERDRIVE CHARGING"; detail = hyperdrive_.label(); progress = hyperdrive_.progress(); tone = Tone::Warn; }
        else if (hyperdrive_.phase() == Drive::Hyper) {
            state = hyperdrive_.forced() ? "WORMHOLE" : "HYPERSPACE";
            detail = hyperdrive_.label();
            if (hyperdrive_.destinationGalaxy() && !loadReady()) detail += "  (generating galaxy)";
            progress = hyperdrive_.progress();
            tone = Tone::Warn;
        } else {
            state = !plan.possible ? "NOT ENOUGH FUEL" : plan.coil ? "TANK TOO LOW" : "HYPERDRIVE READY";
            if (!plan.possible || plan.coil) tone = plan.coil ? Tone::Warn : Tone::Danger;
            hint = keyName(settings_.key[int(Action::Jump)]) + (plan.coil ? ": emergency coil to " + (plan.to ? plan.to->name : std::string("there")) : target_ ? ": jump to target" : ": jump " + formatDistanceKm(hyperdrive_.freeJumpLy() * kLyKm) + " ahead");
            if (!plan.coil && rulesHold()) hint += "    " + planText(plan);
        }
        const std::string targetName = target_ ? target_->name : std::string();
        std::string targetDistance, targetKind, eta;
        if (target_) {
            const dvec3 rel = targetOffsetLy(*target_) * kLyKm;
            targetDistance = formatDistanceKm(length(rel));
            targetKind = target_->kind == Target::Kind::Star     ? "star"
                       : target_->kind == Target::Kind::Planet   ? "planet"
                       : target_->kind == Target::Kind::Galaxy   ? "galaxy"
                                                                 : "nebula";
            // At the speed the ship closes on it now.
            const double closing = speedKmS_ * dot(shipVelDir_, normalize(rel));
            if (closing > 1e-6) eta = formatEta(length(rel) / closing);
            if (!eta.empty()) eta = "eta " + eta;
        }
        const float pad = ui.px(20), iconSize = ui.px(16), textX = pad + iconSize + ui.px(10);
        const float labelDrop = std::round(0.975f * (ui.style(Type::Body).size - ui.style(Type::Label).size));
        const float smallDrop = std::round(0.975f * (ui.style(Type::Body).size - ui.style(Type::Small).size));
        const float stateW = ui.textWidth(state, Type::Label);
        const float labelW = ui.textWidth("NO TARGET", Type::Label);
        const float kindW = targetKind.empty() ? 0.0f : ui.textWidth(targetKind, Type::Small) + ui.px(14);
        const float etaW = eta.empty() ? 0.0f : ui.textWidth(eta, Type::Small) + ui.px(18);
        const float need1 = textX + stateW + ui.px(28) + std::max(ui.textWidth(detail), ui.hintsWidth(hint)) + pad;
        const float need2 = textX + labelW + ui.px(18) + ui.textWidth(targetName) + kindW + ui.px(28) + etaW + ui.textWidth(targetDistance) + pad;
        const float w = std::round(std::max({ui.px(600), need1, need2})), rowH = lh + ui.px(8);
        const float h = ui.px(10) + rowH + ui.px(6) + rowH + ui.px(8);
        const ui::Rect box{std::round(cx - w / 2), H - h - ui.px(16), w, h};
        ui.panel(box, 0.70f);
        const float valueX = box.x + textX + labelW + ui.px(18);
        // The drive: its state, and what the jump key does or where it goes.
        const float y1 = box.y + ui.px(10);
        ui.icon(Icon::Drive, box.x + pad + iconSize / 2, y1 + ui.px(4) + lh / 2, iconSize, ui.tone(tone));
        ui.text(box.x + textX, y1 + ui.px(4) + labelDrop, state, Type::Label, ui.tone(tone));
        if (!hint.empty()) ui.hints(box.x + w - pad, y1 + ui.px(4) + smallDrop - ui.px(1), hint, Align::Right);
        else ui.text(box.x + w - pad, y1 + ui.px(4), detail, Type::Body, ui.tone(Tone::Text), Align::Right);
        // Between the rows, the drive's progress in twenty segments, lit as it charges or travels.
        {
            const float sy = y1 + rowH + ui.px(2), sx = box.x + pad, sw = w - 2 * pad;
            constexpr int kSegs = 40;
            const float step = sw / kSegs;
            for (int i = 0; i < kSegs; ++i) {
                const bool lit = progress >= 0 && (float(i) + 0.5f) / kSegs <= float(progress);
                t.rect(std::round(sx + float(i) * step), sy, std::max(1.0f, std::round(step) - ui.px(2)), ui.px(3),
                       lit ? ui.tone(tone, 0.95f) : ui.tone(Tone::Accent, progress >= 0 ? 0.16f : 0.09f));
            }
            if (progress >= 0) t.boxGlow(sx, sy - 1, std::round(sw * float(progress)), ui.px(3) + 2, {1, 0}, ui.px(8), ui.tone(tone, 0.25f));
        }
        // The target: its name and kind, the time to reach it and how far it is.
        const float y2 = y1 + rowH + ui.px(6);
        ui.icon(Icon::Target, box.x + pad + iconSize / 2, y2 + ui.px(4) + lh / 2, iconSize, ui.tone(target_ ? Tone::Text : Tone::Dim, target_ ? 1.0f : 0.7f));
        if (target_) {
            ui.text(box.x + textX, y2 + ui.px(4) + labelDrop, "TARGET", Type::Label, ui.tone(Tone::Accent));
            ui.text(valueX, y2 + ui.px(4), targetName, Type::Body, ui.tone(Tone::Text));
            ui.text(valueX + ui.textWidth(targetName) + ui.px(10), y2 + ui.px(4) + smallDrop, targetKind, Type::Small, ui.tone(Tone::Dim));
            ui.text(box.x + w - pad, y2 + ui.px(4), targetDistance, Type::Body, ui.tone(Tone::Text), Align::Right);
            if (!eta.empty())
                ui.text(box.x + w - pad - ui.textWidth(targetDistance) - ui.px(18), y2 + ui.px(4) + smallDrop, eta, Type::Small, ui.tone(Tone::Accent, 0.85f),
                        Align::Right);
        } else {
            ui.text(box.x + textX, y2 + ui.px(4) + labelDrop, "NO TARGET", Type::Label, ui.tone(Tone::Dim));
            ui.text(box.x + w - pad, y2 + ui.px(4) + smallDrop, "click a star, planet, nebula or galaxy", Type::Small, ui.tone(Tone::Dim), Align::Right);
        }
        // The lamps, two on each side: the gear and the ground, the drive and the alarms.
        const float pillW = std::max({ui.pillWidth("GEAR"), ui.pillWidth("LANDED"), ui.pillWidth("AFLOAT"), ui.pillWidth("DRIVE"), ui.pillWidth("WARN")});
        const float ph = ui.pillHeight(), pgap = std::round((h - 2 * ph) / 3);
        const float leftX = box.x - ui.px(10) - pillW, rightX = box.x + w + ui.px(10);
        ui.pill(leftX, box.y + pgap, pillW, "GEAR", Tone::Accent, flight.gearDown);
        ui.pill(leftX, box.y + 2 * pgap + ph, pillW, rest_.afloat ? "AFLOAT" : "LANDED", Tone::Accent, flight.landed);
        ui.pill(rightX, box.y + pgap, pillW, "DRIVE", hole_.falling() ? Tone::Danger : Tone::Warn, flight.driveBusy);
        ui.pill(rightX, box.y + 2 * pgap + ph, pillW, "WARN", Tone::Danger, flight.warning);
    }

    // Top left: the game and the view.
    const float lhLabel = ui.lineHeight(Type::Label);
    ui::Rect status{ui.px(12), ui.px(14), 0, ui.px(9) + lhLabel + ui.px(8) + lhSmall + ui.px(10)};
    {
        auto key = [&](Action a) { return keyName(settings_.key[int(a)]); };
        const std::string seed = fmt("seed %llu", static_cast<unsigned long long>(universe_.seed()));
        const std::string keys = key(Action::View) + (chaseView_ ? ": chase view    " : ": cockpit view    ") + key(Action::Help) + ": controls    " +
                                 key(Action::Details) + ": details";
        const float mark = ui.px(18), pad = ui.px(14), nameX = pad + mark + ui.px(8), nameW = ui.textWidth("WORMHOLE XTREM", Type::Label);
        status.w = std::round(std::max(nameX + nameW + ui.px(14) + ui.textWidth(seed, Type::Label), pad + ui.hintsWidth(keys)) + pad);
        ui.panel(status, 0.55f);
        ui.icon(Icon::Gate, status.x + pad + mark / 2, status.y + ui.px(9) + lhLabel / 2, mark, ui.tone(Tone::Accent));
        ui.text(status.x + nameX, status.y + ui.px(9), "WORMHOLE XTREM", Type::Label, ui.tone(Tone::Accent));
        ui.text(status.x + nameX + nameW + ui.px(14), status.y + ui.px(9), seed, Type::Label, ui.tone(Tone::Dim));
        ui.hints(status.x + pad, status.y + ui.px(9) + lhLabel + ui.px(8), keys);
    }

    status.h = drawHold(status.x, status.y + status.h + ui.px(10)) - status.y - (rulesHold() ? 0.0f : ui.px(10));
    if (const float tradeTop = status.y + status.h + ui.px(10), tradeBot = drawTradeBadge(status.x, tradeTop); tradeBot > tradeTop) {
        status.h = tradeBot - status.y;
    }
    if (findEarth().active) {
        status.h = drawQuestTracker(status.x, status.y + status.h + ui.px(10)) - status.y;
    }

    // Details panel (F2), and the scanner's under it.
    ui::Rect scanTop;
    if (showDetails_) {
        std::vector<std::string> details;
        const double starCount = galaxy_->totalStars();
        details.push_back("Flight details");
        details.push_back("Galaxy     " + frame_.name + " (" + frame_.classLabel + "), " +
                         (starCount >= 1e9 ? fmt("%.1f billion stars", starCount / 1e9) : fmt("%.0f million stars", starCount / 1e6)));
        details.push_back(fmt("Position   %.3f  %.3f  %.3f ly", gal_.x, gal_.y, gal_.z));
        if (inSystem_) details.push_back("System     " + system_.name + ", " + formatDistanceKm(length(sysKm_)) + " from the star");
        if (nearestStar_ && !inSystem_)
            details.push_back("Nearest    " + galaxy_->starName(nearestStar_->id) + "  " + formatDistanceKm(nearestStar_->distance * kLyKm));
        details.push_back("Speed      " + formatSpeedKmS(speedKmS_) + fmt("   (throttle x%.2f)", throttle_));
        details.push_back(fmt("Loaded     %zu stars around the ship", stars_->loadedStars()));
        if (net_.active()) {
            const char* st = net_.state() == net::ConnectionState::Connected    ? "Connected"
                           : net_.state() == net::ConnectionState::Connecting   ? "Connecting"
                           : net_.state() == net::ConnectionState::Handshaking  ? "Handshaking"
                           : net_.state() == net::ConnectionState::Failed       ? "Failed"
                                                                                 : "Disconnected";
            details.push_back(fmt("Server     %s:%u (%s)", opt_.serverHost.c_str(), unsigned(opt_.serverPort), st));
        }
        scanTop = ui.infoPanel(status.x, status.y + status.h + ui.px(10), details);
    }
    const ScanSituation scanAt = scanSituation();
    const float scanBottom = drawDScanPanel(ui, scanner_, scanAt, settings_, status.x, (showDetails_ ? scanTop.y + scanTop.h : status.y + status.h) + ui.px(10));
    drawProbePanel(ui, scanner_, scanAt, settings_, status.x, scanBottom + ui.px(10));
    drawScanMarkers(ui, scanner_, scanAt, [this](const dvec3& p, float& x, float& y) { return project(p, x, y); }, float(fbW_), float(fbH_));

    // The chat and the beacons list, then the controls over them: F1 is asked for, it goes in front.
    drawMultiplayerOverlay();
    if (contractUi_) drawContractUi();
    if (showHelp_) drawControls();

    // Centre messages: a notice fades in and out with its age, a state of the flight stays while it lasts.
    {
        std::string message;
        Tone tone = Tone::Accent;
        float visible = 1.0f;
        if (time_ - noticeTime_ < 4.0) {
            message = notice_;
            tone = noticeTone(notice_);
            visible = noticeVisible(time_ - noticeTime_, 4.0);
        } else {
            if (hole_.falling()) { message = "CAPTURED BY THE BLACK HOLE"; tone = Tone::Danger; }
            else if (hyperdrive_.phase() == Drive::Hyper && hyperdrive_.forced()) message = "WORMHOLE";
            else if (hole_.danger()) {
                const bool tides = length(sysKm_) < blackHole().tidalRs * blackHoleRadiusKm();
                message = tides ? "DANGER - TIDAL FORCES - THE HULL IS BEING STRETCHED - FULL THRUST AWAY OR JUMP"
                                : "DANGER - INNERMOST STABLE ORBIT AHEAD - FULL THRUST AWAY OR JUMP";
                tone = Tone::Danger;
            }
            else if (inSystem_ && !onFoot_ && system_.star.cls != StarClass::BlackHole && length(sysKm_) < 1.5 * system_.star.radius * kSolarRadiusKm) {
                message = "DANGER - STELLAR HEAT - THE HULL HOLDS NO CLOSER THAN THE CORONA";
                tone = Tone::Danger;
            }
            else if (refuel_ == Refuel::Scoop) message = "SCOOPING FUEL FROM THE GIANT";
            else if (refuel_ == Refuel::Ice) message = "LANDED - MELTING ICE INTO FUEL";
            else if (landed_ && rest_.depthM > 0) message = fmt(rest_.depthM < 10.0 ? "%s - %.1f m OF WATER" : "%s - %.0f m OF WATER", rest_.afloat ? "AFLOAT" : "STANDING IN THE SHALLOWS", rest_.depthM);
            else if (landed_) message = "LANDED";
            else if (giantFloor_) { message = "GAS GIANT - NO SOLID SURFACE TO LAND ON"; tone = Tone::Warn; }
            visible = ui.appear("flight-state", message);
        }
        ui.notice(cx, H * 0.16f, message, tone, visible);
    }
    drawQuestCompletionBanner();

    // Info bubble under the cursor.
    const float bubbleX = float(cursorX_) + ui.px(20), bubbleY = float(cursorY_) + ui.px(20);
    if (hoverPlanet_ >= 0 && inSystem_) {
        const Planet& p = system_.planets[size_t(hoverPlanet_)];
        ui.infoPanel(bubbleX, bubbleY, planetLines(p, length(p.posKm - sysKm_)));
    } else if (hoverStar_) {
        ui.infoPanel(bubbleX, bubbleY, starLines(*hoverStar_));
    } else if (hoverNebula_) {
        ui.infoPanel(bubbleX, bubbleY, nebulaLines(stars_->nebulae()[hoverNebula_->index]));
    } else if (hoverGalaxy_) {
        ui.infoPanel(bubbleX, bubbleY, galaxyLines(*hoverGalaxy_));
    }
    t.flush(fbW_, fbH_);
}

// The controls (F1): the keys as they are bound now, two to a line, then what the mouse does. In
// flight and on foot, in front of the other panels.
void Game::drawControls() {
    TextRenderer& t = *text_;
    ui::Canvas& ui = *ui_;
    using ui::Tone;
    using ui::Type;
    const float lh = ui.lineHeight(), lhSmall = ui.lineHeight(Type::Small), H = float(fbH_), cx = std::round(float(fbW_) / 2);
    const std::vector<std::string> mouse = {
        "Right drag or arrows: steer    Left drag: look round the ship    Ctrl + wheel: camera distance",
        "Mouse wheel: throttle    Hover a star, planet, nebula or galaxy for details, click to target",
        "In a system: 0 targets its star, 1-9 its planets; the jump key then goes there"};
    const float pad = ui.px(26), colGap = ui.px(40), step = lhSmall + ui.px(11);
    float colW = ui.px(360), wide = 0;
    for (int i = 0; i < kActionCount; ++i)
        colW = std::max(colW, ui.textWidth(actionInfo(Action(i)).label) + ui.px(24) + ui.keycapWidth(keyName(settings_.key[i])));
    for (const std::string& line : mouse) wide = std::max(wide, ui.hintsWidth(line));
    const int tableRows = (kActionCount + 1) / 2;
    const float w = std::round(std::max(2 * colW + colGap, wide) + 2 * pad);
    const float h = ui.windowHeader() + ui.px(16) + float(tableRows) * step + ui.px(12) + float(mouse.size()) * (lhSmall + ui.px(5)) + ui.px(18);
    const ui::Rect inside = ui.window({std::round(cx - w / 2), std::round(std::max(ui.px(90), (H - h) / 2)), w, std::round(h)}, "Controls",
                                      keyName(settings_.key[int(Action::Help)]) + " hides this  -  Esc opens the menu to change the keys");
    const float tableW = 2 * colW + colGap, tableX = std::round(inside.x + (inside.w - tableW) / 2);
    for (int i = 0; i < kActionCount; ++i) {
        const float x = tableX + float(i % 2) * (colW + colGap), y = inside.y + float(i / 2) * step;
        if (i % 2 == 0 && (i / 2) % 2 == 1) t.rect(tableX - ui.px(8), y - ui.px(5), tableW + 2 * ui.px(8), step, ui.tone(Tone::Accent, 0.035f));
        const std::string name = keyName(settings_.key[i]);
        ui.text(x, y + std::round((lhSmall - lh) / 2), actionInfo(Action(i)).label, Type::Body, ui.tone(Tone::Text, 0.88f));
        ui.keycap(x + colW - ui.keycapWidth(name), y, name);
    }
    float y = inside.y + float(tableRows) * step + ui.px(6);
    t.rect(inside.x, y - ui.px(4), inside.w, 1, ui.tone(Tone::Accent, 0.20f));
    y += ui.px(8);
    for (const std::string& line : mouse) {
        ui.hints(inside.x, y, line);
        y += lhSmall + ui.px(5);
    }
}

// Shows a short message for a few seconds, in flight and on foot.
void Game::notify(const std::string& text) {
    notice_ = gateMessage_ = text;
    noticeTime_ = gateMessageTime_ = time_;
}

float Game::drawQuestTracker(float x, float y) {
    const FindEarthQuest& q = findEarth();
    if (!q.active) return y;
    ui::Canvas& ui = *ui_;
    using ui::Tone;
    using ui::Type;
    const float pad = ui.px(14), lh = ui.lineHeight(Type::Label), lhSmall = ui.lineHeight(Type::Small);
    const EarthTriangulation tri = triangulateEarth(q, gal_);

    const std::string title = q.earthFound ? "EARTH FOUND" : "QUEST: FIND EARTH";
    const std::string cluesStr = q.earthFound
        ? fmt("%zu clue%s", q.clues.size(), q.clues.size() == 1 ? "" : "s")
        : (q.clues.size() < kTriangulationMinClues
               ? fmt("%zu / %zu clues", q.clues.size(), kTriangulationMinClues)
               : fmt("%zu clues", q.clues.size()));
    const std::string statsStr = fmt("Jumps %d   Gates relit %d", q.jumpsTaken, q.gatesRelit);
    const float needW = std::max({ui.px(250),
                                  ui.textWidth(title, Type::Label) + ui.textWidth(cluesStr, Type::Label) + ui.px(36),
                                  ui.textWidth(tri.sectorHint, Type::Small) + 2 * pad,
                                  ui.textWidth(statsStr, Type::Small) + 2 * pad});
    const float h = ui.px(10) + lh + ui.px(6) + lhSmall + ui.px(4) + lhSmall + ui.px(10);
    const ui::Rect box{x, y, std::round(needW), std::round(h)};
    ui.panel(box, 0.55f);

    float at = box.y + ui.px(10);
    ui.text(box.x + pad, at, title, Type::Label, ui.tone(q.earthFound ? Tone::Accent : Tone::Warn));
    ui.text(box.x + box.w - pad, at, cluesStr, Type::Label, ui.tone(Tone::Text), ui::Align::Right);
    at += lh + ui.px(6);
    ui.text(box.x + pad, at, tri.sectorHint, Type::Small, ui.tone(tri.valid || tri.exactRevealed ? Tone::Accent : Tone::Dim));
    at += lhSmall + ui.px(4);
    ui.text(box.x + pad, at, statsStr, Type::Small, ui.tone(Tone::Dim));
    return box.y + box.h;
}

void Game::drawQuestCompletionBanner() {
    const double age = time_ - questCompleteBannerTime_;
    if (age < 0.0 || age >= 10.0) return;
    const FindEarthQuest& q = findEarth();
    if (!q.earthFound) return;
    const float alpha = noticeVisible(age, 10.0);
    if (alpha <= 0.01f) return;

    ui::Canvas& ui = *ui_;
    using ui::Tone;
    using ui::Type;
    const float cx = std::round(float(fbW_) / 2.0f);
    const float H = float(fbH_);
    const std::string heading = "EARTH FOUND  -  WELCOME HOME";
    const std::string sub = fmt("Jumps: %d   Gates relit: %d   Clues: %zu   Bonus: +%lld cr",
                                q.jumpsTaken, q.gatesRelit, q.clues.size(),
                                static_cast<long long>(kFindEarthCreditBonus));
    const float pad = ui.px(24);
    const float w = std::round(std::max(ui.textWidth(heading, Type::Title), ui.textWidth(sub, Type::Body)) + 2 * pad);
    const float h = std::round(ui.px(16) + ui.lineHeight(Type::Title) + ui.px(8) + ui.lineHeight(Type::Body) + ui.px(16));
    const ui::Rect box{std::round(cx - w / 2.0f), std::round(H * 0.22f), w, h};
    ui.panel(box, 0.78f * alpha);
    ui.text(cx, box.y + ui.px(16), heading, Type::Title, ui.tone(Tone::Accent, alpha), ui::Align::Centre);
    ui.text(cx, box.y + ui.px(16) + ui.lineHeight(Type::Title) + ui.px(8), sub, Type::Body, ui.tone(Tone::Text, alpha), ui::Align::Centre);
}

}  // namespace wx
