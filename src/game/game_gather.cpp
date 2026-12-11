// Cores, deposits and debris on the ground (game/gathering.h) seen from the game: where the pilot
// is, what is taken, where things stand, and how they are drawn and marked.
#include "game/game.h"

namespace wx {

namespace {

constexpr double kDrawM = 800.0;         // further than this nothing of them shows
constexpr double kSiteFrameM = 3000.0;   // nearer than this to a gate they are placed in the frame of its site
constexpr double kTooNearM = 4.0;        // at one's feet a thing needs no marker

const char* resourceName(ResourceKind kind, bool many) {
    switch (kind) {
        case ResourceKind::Core: return many ? "Energy cores" : "Energy core";
        case ResourceKind::Deposit: return many ? "Ore deposits" : "Ore";
        case ResourceKind::Debris: return "Debris";
    }
    return "?";
}

}  // namespace

// ---- Gathering ---------------------------------------------------------------------------------

GatherSituation Game::gatherSituation() const {
    GatherSituation at;
    at.rules = rulesHold() && inWorld_;
    at.seed = universe_.seed();
    at.galaxy = frame_.cell;
    at.system = inSystem_ ? &system_ : nullptr;
    at.hub = hubPlanetKey();
    at.now = unixNow();
    if (!inSystem_ || nearPlanet_ < 0) return at;
    at.nearPlanet = nearPlanet_;
    at.pilotKm = spin(nearPlanet_).conjugate().rotate(sysKm_ - system_.planets[size_t(nearPlanet_)].posKm);
    if (!onFoot_) return at;
    at.pilotKm -= normalize(at.pilotKm) * (kEyeM / 1000.0);      // his feet
    at.handsFree = !dialUi_ && !builder_.building() && !typing() && !menu_.isOpen() && leavingShip_ <= 0 && gate_.transit() <= 0;
    at.holding = held(Action::Interact);
    // What else the key would do here: the console, the ship.
    if (nearPlanet_ == sitePlanet_ && gate_.state() == GateRing::State::Idle) {
        const double away = length(toSiteM(sysKm_) - dvec3(0, kEyeM, -kConsoleDistanceM - 1.2));
        if (away < kConsoleRangeM) at.otherM = std::min(at.otherM, away);
    }
    if (shipIsHere()) {
        const double away = shipAwayM();
        if (away < kBoardRangeM) at.otherM = std::min(at.otherM, away);
    }
    return at;
}

// Everything taken from the ground goes through here, the ledger being the pilot's own or the server's.
void Game::takeResource(const PlanetKey& planet, uint32_t id) {
    ledger().take(planet, id, unixNow());
    if (net_.online()) net_.takeResource(planet, id);      // refused, it comes back through NetLink::takeRefused
    keepProgress();
}

bool Game::GatherLink::taken(const PlanetKey& planet, uint32_t id, uint64_t now) const { return game_.ledger().taken(planet, id, now); }

void Game::GatherLink::take(const PlanetKey& planet, uint32_t id) { game_.takeResource(planet, id); }

bool Game::GatherLink::probed(const PlanetKey& planet, bool cores) const {
    return game_.scanner_.located(planet, cores ? SignatureCategory::Energy : SignatureCategory::Mineral);
}

GroundSpot Game::GatherLink::stand(const ResourceNode& node, double radiusM) const {
    GroundSpot spot{node.dir, game_.system_.planets[size_t(node.planet)].radiusKm, node.dir};
    const Terrain* t = game_.planets_->terrain(node.planet);
    if (!t) return spot;
    if (node.kind == ResourceKind::Debris && node.planet == game_.sitePlanet_ && t->hasSite()) {
        // In a dead city: out of the walls and off the steps, in the metres of the site.
        const double r = t->radiusKm() + t->siteHeightKm();
        const dvec3 rel = (spot.dir - t->siteDir()) * (r * 1000.0);
        dvec3 m(dot(rel, t->siteEast()), 0.1, dot(rel, t->siteNorth()));
        for (int i = 0; i < 6; ++i) {       // out of one wall may be into the next
            const dvec3 out = game_.solid_.pushWalkerOut(m, radiusM + 0.5);
            const bool clear = std::hypot(out.x - m.x, out.z - m.z) < 1e-3;
            m.x = out.x;
            m.z = out.z;
            if (clear) break;
        }
        spot.dir = normalize(t->siteDir() * r + (t->siteEast() * m.x + t->siteNorth() * m.z) / 1000.0);
    }
    spot.groundKm = t->radiusKm() + t->surfaceHeight(spot.dir);
    // The slope, from the ground two metres away on each side (the ground is drawn no finer).
    const dvec3 side = normalize(cross(std::fabs(spot.dir.y) < 0.9 ? dvec3(0, 1, 0) : dvec3(1, 0, 0), spot.dir)), ahead = cross(spot.dir, side);
    auto ground = [&](const dvec3& way) {
        const dvec3 d = normalize(spot.dir + way * (0.002 / spot.groundKm));
        return d * (t->radiusKm() + t->surfaceHeight(d));
    };
    const dvec3 n = cross(ground(side) - ground(-side), ground(ahead) - ground(-ahead));
    spot.normal = normalize(dot(n, spot.dir) < 0 ? -n : n);
    return spot;
}

NodeNotes& Game::GatherLink::notes() { return game_.progress_.here().notes; }

Hold& Game::GatherLink::hold() { return game_.hold(); }

void Game::GatherLink::holdChanged() { game_.progress_.touch(); }

std::string Game::GatherLink::keyName(Action action) const { return wx::keyName(game_.settings_.key[int(action)]); }

void Game::GatherLink::notify(const std::string& text) { game_.notify(text); }

void Game::GatherLink::sound(Sound sound) { game_.synth_->trigger(sound); }

// ---- Drawing -----------------------------------------------------------------------------------

// The view of what stands by itself on the ground of a world, with its origin at a point of that
// ground given from the planet's centre in its own turning frame.
SiteView Game::wildView(int planet, const dvec3& groundKm, const dvec3& camKm, const Mat4& viewProj) const {
    const Planet& p = system_.planets[size_t(planet)];
    const Quat turned = spin(planet);
    SiteView v;
    v.originKm = p.posKm + turned.rotate(groundKm) - camKm;
    const dvec3 up = normalize(groundKm), east = normalize(cross(std::fabs(up.y) < 0.9 ? dvec3(0, 1, 0) : dvec3(1, 0, 0), up));
    v.up = turned.rotate(up);
    v.east = turned.rotate(east);
    v.north = cross(v.up, v.east);
    v.viewProj = viewProj;
    v.sunDir = normalize(-p.posKm);
    // The light of the star and of the air, as for the site and the parcels.
    float rgb[3];
    temperatureToRgb(system_.star.temp, rgb);
    const bool dusty = p.type == PlanetType::Desert;
    const float air[3] = {dusty ? 0.85f : 0.35f, dusty ? 0.62f : 0.55f, dusty ? 0.45f : 1.0f};
    const double day = smoothstep(-0.15, 0.25, dot(v.up, v.sunDir));
    for (int i = 0; i < 3; ++i) {
        v.sunColor[i] = 0.6f + 0.4f * rgb[i];
        v.skyColor[i] = p.atmosphere ? float(air[i] * (0.08 + 0.92 * day)) : 0.03f;
    }
    v.time = time_;
    v.planetRadiusM = length(groundKm) * 1000.0;
    v.cameraM = dvec3(dot(v.originKm, v.east), dot(v.originKm, v.up), dot(v.originKm, v.north)) * -1000.0;
    return v;
}

// The things near the camera, and the view they are drawn with: that of the gate site when they lie
// by it, else one of their own, on the ground under the nearest.
std::optional<SiteView> Game::resourceView(const dvec3& camKm, const Mat4& viewProj, const std::optional<SiteView>& site, std::vector<ResourceItem>& items) const {
    items.clear();
    if (nearPlanet_ < 0 || gathering_.nodes().empty()) return std::nullopt;
    const Planet& p = system_.planets[size_t(nearPlanet_)];
    const Quat turned = spin(nearPlanet_);
    const dvec3 cam = turned.conjugate().rotate(camKm - p.posKm);
    const GroundNode* nearest = nullptr;
    double best = kDrawM;
    for (const GroundNode& n : gathering_.nodes()) {
        const double away = length(n.atKm() - cam) * 1000.0;
        if (n.gone || n.node.planet != nearPlanet_ || away > best) continue;
        best = away;
        nearest = &n;
    }
    if (!nearest) return std::nullopt;
    auto fromCamera = [&](const GroundNode& n) { return p.posKm + turned.rotate(n.atKm()) - camKm; };
    SiteView v;
    if (site && nearPlanet_ == sitePlanet_ && length(fromCamera(*nearest) - site->originKm) * 1000.0 < kSiteFrameM) {
        v = *site;
    } else {
        v = wildView(nearPlanet_, nearest->atKm(), camKm, viewProj);
    }
    for (const GroundNode& n : gathering_.nodes()) {
        if (n.gone || n.node.planet != nearPlanet_ || length(n.atKm() - cam) * 1000.0 > kDrawM) continue;
        auto axes = [&](const dvec3& d) { return dvec3(dot(d, v.east), dot(d, v.up), dot(d, v.north)); };
        items.push_back({n.node.kind, axes(fromCamera(n) - v.originKm) * 1000.0, axes(turned.rotate(n.spot.normal)), n.sizeM, n.left / play::kDeposit, n.node.look});
    }
    return v;
}

// Where the located ones are: a small mark with the distance, for each when near, for the whole
// cluster from further.
void Game::drawResourceMarkers() {
    if (gathering_.nodes().empty() || gate_.transit() > 0 || hyperdrive_.phase() == Drive::Hyper) return;
    const GatherSituation at = gatherSituation();
    const Quat turned = at.nearPlanet >= 0 ? spin(at.nearPlanet) : Quat();
    ui::Canvas& ui = *ui_;
    std::vector<ui::Rect> written;
    for (const GroundMarker& m : gathering_.markers(at)) {
        if (m.distanceM < kTooNearM) continue;
        const bool core = m.kind == ResourceKind::Core;
        const ui::Tone tone = core ? ui::Tone::Accent : ui::Tone::Warn;
        const dvec3 above = normalize(m.atKm) * ((core ? 0.85 : 1.2) / 1000.0);
        float x, y;
        if (!project(system_.planets[size_t(at.nearPlanet)].posKm + turned.rotate(m.atKm + above) - sysKm_ - cameraOffsetKm_, x, y)) continue;
        if (x < 0 || y < 0 || x > float(fbW_) || y > float(fbH_)) continue;
        const std::string name = std::string(resourceName(m.kind, m.count > 1)) + (m.count > 1 ? fmt(" (%d)", m.count) : std::string());
        const std::string distance = formatDistanceKm(m.distanceM / 1000.0);
        if (m.distanceM > 20000.0) {
            ui.marker(x, y, name, distance, tone);
            continue;
        }
        const float dot = std::max(2.0f, 3.0f * ui.scale()), lh = ui.lineHeight(), w = ui.tagWidth(name, distance);
        y -= dot;
        text_->disc(x + 1, y + 1, dot, {0.0f, 0.012f, 0.03f, 0.5f});
        text_->disc(x, y, dot, ui.tone(tone));
        // The name over the mark, unless a nearer one is written there.
        const ui::Rect box{x - w / 2, y - lh - ui.px(6), w, lh};
        if (std::any_of(written.begin(), written.end(), [&](const ui::Rect& o) {
                return box.x < o.x + o.w && o.x < box.x + box.w && box.y < o.y + o.h && o.y < box.y + box.h;
            }))
            continue;
        written.push_back(box);
        ui.tag(x, box.y, name, distance, tone, ui::Align::Centre);
    }
}

}  // namespace wx
