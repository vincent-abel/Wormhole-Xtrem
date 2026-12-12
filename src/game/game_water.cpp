// Walkers in the water of rivers, lakes and seas: the pilot's own strokes and steps and those of the
// other players (game/wading.h), what is heard of them, and the ripples they leave on the surface.
#include "game/game.h"

namespace wx {

namespace {
constexpr size_t kMostMarks = 96;
constexpr double kOthersWithinKm = 0.25;      // further, nothing shows of what another player does to the water
constexpr double kHeardWithinM = 45.0;

Sound soundOf(WaterBeat::Kind kind) {
    switch (kind) {
        case WaterBeat::Kind::Step: return Sound::Wade;
        case WaterBeat::Kind::Splash: return Sound::Splash;
        case WaterBeat::Kind::Leave: return Sound::Drip;
        default: return Sound::Stroke;
    }
}
}  // namespace

// The depth of the water at a place of a planet, for somebody whose feet would be at `standKm` from
// its centre on dry ground: none under a roof or a deck over the water.
double Game::waterDepthM(int planet, const dvec3& posKm, double standKm) const {
    const Planet& p = system_.planets[size_t(planet)];
    const dvec3 up = normalize(posKm - p.posKm);
    const SpunTerrain ground = planets_->ground(planet);
    return standKm > p.radiusKm + ground->surfaceHeight(up) + 1e-6 ? 0.0 : ground->waterDepth(up) * 1000.0;
}

// Lets hear and see what a walker whose eyes are at `eyesKm` just did to the water.
void Game::stirWater(int planet, const dvec3& eyesKm, const dvec3& heading, const std::vector<WaterBeat>& beats, double speedMS, double loudness) {
    if (beats.empty()) return;
    const Planet& p = system_.planets[size_t(planet)];
    const SpunTerrain ground = planets_->ground(planet);
    const dvec3 up = normalize(eyesKm - p.posKm), right = normalize(cross(heading, up)), ahead = normalize(cross(up, right));
    for (const WaterBeat& b : beats) {
        if (loudness > 0.02) synth_->trigger(soundOf(b.kind), float(loudness * (0.35 + 0.65 * b.strength) * (b.kind == WaterBeat::Kind::Tread ? 0.5 : 1.0)));
        if (b.kind == WaterBeat::Kind::Leave) continue;
        const bool hand = b.kind == WaterBeat::Kind::Stroke;
        // Ahead of where he is, the more the faster he goes, so that he sees what he does.
        const double forward = hand ? 0.55 + 0.30 * std::min(speedMS, 4.5) : b.kind == WaterBeat::Kind::Step ? 0.25 + 0.15 * std::min(speedMS, 6.0) : 0.0, aside = hand ? 0.30 : b.kind == WaterBeat::Kind::Splash ? 0.0 : 0.16;
        const dvec3 dir = normalize(eyesKm - p.posKm + (ahead * forward + right * (aside * b.side)) / 1000.0);
        WaterMark m;
        m.planet = planet;
        m.bodyKm = ground.toBody(dir) * (p.radiusKm + ground->surfaceHeight(dir));
        m.at = time_;
        m.strength = float(b.strength);
        m.seed = float(std::fmod(time_ * 7.31 + double(waterMarks_.size()) * 0.37, 1.0));
        m.splash = b.kind == WaterBeat::Kind::Splash || ((hand || b.kind == WaterBeat::Kind::Step) && b.strength > 0.6);
        if (waterMarks_.size() >= kMostMarks) waterMarks_.erase(waterMarks_.begin());
        waterMarks_.push_back(m);
    }
}

// The other players on foot in the water near by, and the ripples that have died away.
void Game::updateWaders(double dt) {
    std::erase_if(waterMarks_, [&](const WaterMark& m) { return m.planet != nearPlanet_ || time_ - m.at > RippleRenderer::kLifeSeconds || time_ < m.at; });
    if (!inSystem_ || !net_.online()) {
        otherWaders_.clear();
        return;
    }
    for (const OtherPlayer& o : otherPlayers()) {
        const int planet = o.state.zone.planet;
        const double away = length(o.posKm - sysKm_);
        if (!o.state.onFoot || planet != nearPlanet_ || planet < 0 || away > kOthersWithinKm) continue;
        const auto [it, fresh] = otherWaders_.try_emplace(o.state.id);
        OtherWader& w = it->second;
        Wader::Input in;
        in.depthM = waterDepthM(planet, o.posKm, groundRadiusKm(planet, o.posKm));
        in.movedM = fresh ? 0.0 : clampd(double(o.state.walked) - w.walkedM, 0.0, 1.0);
        in.dt = dt;
        w.walkedM = double(o.state.walked);
        w.seenAt = time_;
        const std::vector<WaterBeat>& beats = w.wader.update(in);
        if (!fresh) stirWater(planet, o.posKm, basisFromQuat(o.rot).fwd, beats, length(o.state.velKmS) * 1000.0, 0.8 * saturate(1.0 - away * 1000.0 / kHeardWithinM));
    }
    std::erase_if(otherWaders_, [&](const auto& kept) { return time_ - kept.second.seenAt > 2.0; });
}

// The pose of another player in the water.
void Game::putInWater(PilotFigure& f, PlayerId id) const {
    const auto it = otherWaders_.find(id);
    if (it == otherWaders_.end() || it->second.wader.footing() == Footing::Dry) return;
    const Wader& w = it->second.wader;
    f.waterM = w.sunkM();
    f.swimming = w.swimming();
    f.stroke = w.stroke();
    f.stroking = w.stroking();
    f.atM.y += w.bobM();
}

void Game::drawRipples(const dvec3& camKm, const Basis& camera, const Mat4& viewProj) {
    if (waterMarks_.empty() || nearPlanet_ < 0) return;
    const Planet& p = system_.planets[size_t(nearPlanet_)];
    const Quat turned = spin(nearPlanet_);
    const SiteView light = wildView(nearPlanet_, waterMarks_.back().bodyKm, camKm, viewProj);
    RippleView v;
    v.viewProj = viewProj;
    v.camera = camera;
    v.sunDir = light.sunDir;
    std::copy(light.sunColor, light.sunColor + 3, v.sunColor);
    std::copy(light.skyColor, light.skyColor + 3, v.skyColor);
    for (const WaterMark& m : waterMarks_) {
        Ripple r;
        r.atKm = p.posKm + turned.rotate(m.bodyKm) - camKm;
        r.up = turned.rotate(normalize(m.bodyKm));
        r.age = time_ - m.at;
        r.strength = m.strength;
        r.seed = m.seed;
        r.splash = m.splash;
        v.ripples.push_back(r);
    }
    WX_TRACE("ripples");
    ripplesRenderer_->draw(v);
}

// Over the prompts, while the walker is in the water: what he does, and how deep it is under him.
void Game::drawWading(float cx, float bottom) {
    ui::Canvas& ui = *ui_;
    using ui::Tone;
    using ui::Type;
    const Footing footing = wader_.footing();
    const float shown = ui.eased("wading", footing == Footing::Dry ? 0.0f : 1.0f, 9.0f);
    if (footing != Footing::Dry) wadingShown_ = footing;
    if (shown < 0.02f || wadingShown_ == Footing::Dry) return;
    const bool swims = wadingShown_ == Footing::Swimming;
    const std::string depth = wader_.depthM() < 10.0 ? fmt("%.1f m", wader_.depthM()) : fmt("%.0f m", wader_.depthM());
    const float w = ui.px(270), h = ui.lineHeight() + ui.px(24);
    const ui::Rect box{std::round(cx - w / 2), std::round(bottom - h + (1.0f - shown) * ui.px(8)), w, h};
    ui.panel(box, 0.68f * shown);
    const float y = box.y + ui.px(7), lh = ui.lineHeight(), lhLabel = ui.lineHeight(Type::Label), lhSmall = ui.lineHeight(Type::Small);
    const Tone tone = swims ? Tone::Accent : Tone::Text;
    ui.text(box.x + ui.px(18), y + std::round((lh - lhLabel) / 2), footingName(wadingShown_), Type::Label, ui.tone(tone, shown));
    const float right = box.x + box.w - ui.px(18), depthW = ui.textWidth(depth);
    ui.text(right, y, depth, Type::Body, ui.tone(Tone::Text, shown), ui::Align::Right);
    ui.text(right - depthW - ui.px(8), y + std::round((lh - lhSmall) * 0.6f), "depth", Type::Small, ui.tone(Tone::Dim, shown), ui::Align::Right);
    // How near the water is to carrying him; full when it does.
    ui.progress({box.x + ui.px(18), box.y + box.h - ui.px(10), box.w - 2 * ui.px(18), ui.px(3)}, ui.eased("wading-depth", float(wader_.sunkM() / kFloatM), 8.0f), tone);
}

// The water over the eyes after a plunge: what is left of the picture, through a dim green.
void Game::drawUnderwater() {
    const double under = smoothstep(-0.06, 0.05, wader_.underM());
    if (under <= 0.0 || nearPlanet_ < 0) return;
    const double day = 0.05 + 0.95 * smoothstep(-0.10, 0.30, dot(normalize(sysKm_ - system_.planets[size_t(nearPlanet_)].posKm), normalize(-system_.planets[size_t(nearPlanet_)].posKm)));
    const float a = float(0.95 * under), d = float(day);
    text_->box(0, 0, float(fbW_), float(fbH_), Corners{0, 0}, {0.10f * d, 0.40f * d, 0.44f * d, a}, {0.01f * d, 0.10f * d, 0.15f * d, a});
}

// On foot in the water the eyes are nearer to it than the usual near plane.
double Game::nearPlaneKm() const { return onFoot_ && wader_.sunkM() > 0.7 ? 0.15 * kNearKm : kNearKm; }

}  // namespace wx
