// The bridges near the ship or the walker: which are drawn, and what they carry and stop.
#include "game/game.h"
#include "render/bridge_mesh.h"

namespace wx {

namespace {
constexpr double kDrawnWithinKm = 30.0;
constexpr size_t kDrawnAtOnce = 12;
constexpr double kSolidWithinKm = 1.5;
}  // namespace

void Game::updateBridges(const SettlementMap& map, const CivilizationProfile& civ, uint64_t key, const dvec3& camKm, const dvec3& shipKm) {
    const Planet& p = system_.planets[size_t(nearPlanet_)];
    const std::vector<Bridge>& all = map.bridges();
    std::vector<std::pair<double, int>> near;
    for (size_t i = 0; i < all.size(); ++i) {
        const dvec3 at = normalize(all[i].a + all[i].b) * (p.radiusKm + all[i].waterKm);
        const double km = std::min(length(camKm - at), length(shipKm - at));
        if (km < kDrawnWithinKm) near.emplace_back(km, int(i));
    }
    std::sort(near.begin(), near.end());
    if (near.size() > kDrawnAtOnce) near.resize(kDrawnAtOnce);
    std::vector<int> drawn;
    for (const auto& [km, i] : near) drawn.push_back(i);
    if (bridgeRenderer_) bridgeRenderer_->setBridges(key, all, drawn, p.radiusKm, civ.era, civ.state == SettlementState::Ruins);
    std::erase_if(bridges_, [&](const NearBridge& b) { return b.key != key || std::none_of(near.begin(), near.end(), [&](const auto& n) { return n.second == b.index && n.first < kSolidWithinKm; }); });
    for (const auto& [km, i] : near) {
        if (km >= kSolidWithinKm) break;
        if (std::any_of(bridges_.begin(), bridges_.end(), [&, index = i](const NearBridge& b) { return b.index == index; })) continue;
        const Bridge& b = all[size_t(i)];
        bridges_.push_back({key, i, b, b.frame(p.radiusKm), SiteCollision(bridgeSolids(b, civ.era))});
    }
}

// Height of the deck under the feet, in km from the planet's centre, or 0 where there is none.
double Game::bridgeRadiusKm(const dvec3& posKm) const {
    if (bridges_.empty() || nearPlanet_ < 0) return 0.0;
    const Planet& p = system_.planets[size_t(nearPlanet_)];
    const dvec3 body = spin(nearPlanet_).conjugate().rotate(posKm - p.posKm);
    double best = 0;
    for (const NearBridge& b : bridges_) {
        const dvec3 m = b.frame.local(body);
        const double along = m.x + b.shape.length * 0.5;
        if (along < 0 || along > b.shape.length || std::fabs(m.z) > b.shape.halfWidth + 0.3) continue;
        const double deck = b.shape.deckAt(along);
        if (m.y - kEyeM + 0.8 < deck) continue;      // under it
        best = std::max(best, length(body) + (deck - m.y) / 1000.0);
    }
    return best;
}

// The sides of the deck keep a walker on it, and those of its ramps in his way.
dvec3 Game::bridgeWalkerOut(const dvec3& posKm) const {
    if (bridges_.empty() || nearPlanet_ < 0) return posKm;
    const Planet& p = system_.planets[size_t(nearPlanet_)];
    const Quat turned = spin(nearPlanet_);
    dvec3 body = turned.conjugate().rotate(posKm - p.posKm);
    bool moved = false;
    for (const NearBridge& b : bridges_) {
        const dvec3 m = b.frame.local(body);
        const double along = m.x + b.shape.length * 0.5, half = b.shape.halfWidth;
        if (along < 1.5 || along > b.shape.length - 1.5 || std::fabs(m.z) > half + 0.9) continue;
        const double deck = b.shape.deckAt(along), over = m.y - kEyeM - deck, side = m.z < 0 ? -1.0 : 1.0;
        double z = m.z;
        if (over > -0.8 && over < 1.0 && std::fabs(m.z) < half + 0.3) z = side * std::min(std::fabs(m.z), half - 0.45);
        else if (over <= -0.8 && (along < b.shape.bankA || along > b.shape.bankB)) z = side * (half + 0.9);
        if (z == m.z) continue;
        body = body + b.frame.z * ((z - m.z) / 1000.0);
        moved = true;
    }
    return moved ? p.posKm + turned.rotate(body) : posKm;
}

// The ship against the bridges, as against the buildings.
bool Game::collideBridges(const dvec3& beforeKm, const std::vector<std::pair<dvec3, double>>& hull) {
    if (bridges_.empty() || nearPlanet_ < 0) return false;
    const Planet& p = system_.planets[size_t(nearPlanet_)];
    const Quat turned = spin(nearPlanet_), back = turned.conjugate();
    bool any = false;
    for (const NearBridge& b : bridges_) {
        const dvec3 to = b.frame.local(back.rotate(sysKm_ - p.posKm));
        if (length(to) > b.shape.length + 200.0) continue;
        dvec3 from = b.frame.local(back.rotate(beforeKm - p.posKm));
        if (length(to - from) > 5000.0) from = to;
        std::vector<BodyBall> balls;
        for (const auto& [offset, radius] : hull) {
            const dvec3 w = back.rotate(offset);
            balls.push_back({{dot(w, b.frame.x), dot(w, b.frame.y), dot(w, b.frame.z)}, radius});
        }
        bool hit = false;
        dvec3 normal;
        const dvec3 end = b.solid.moveBody(from, to, balls, &hit, &normal);
        if (!hit) continue;
        sysKm_ = p.posKm + turned.rotate(b.frame.origin + (b.frame.x * end.x + b.frame.y * end.y + b.frame.z * end.z) / 1000.0);
        altitudeKm_ = std::min(altitudeKm_, planets_->altitude(nearPlanet_, sysKm_));
        if (normal.y > 0.7) landed_ = onStructure_ = true;
        any = true;
    }
    return any;
}

std::vector<FlightObstacle> Game::bridgeObstacles(int planet, const dvec3& nearKm, double withinKm) const {
    std::vector<FlightObstacle> out;
    const Terrain* land = planets_->terrain(planet);
    if (!land || !land->hasSite()) return out;
    const Planet& p = system_.planets[size_t(planet)];
    const Quat turned = spin(planet);
    const dvec3 body = turned.conjugate().rotate(nearKm - p.posKm);
    const CivilizationEra era = planetCivilization(planet).era;
    for (const Bridge& b : land->settlements().bridges()) {
        const Bridge::Frame f = b.frame(p.radiusKm);
        if (length(body - f.origin) * 1000.0 > withinKm * 1000.0 + b.length) continue;
        // As high as the highest of what it is built of, its lamps on the deck as well.
        double top = 0;
        for (const SolidBox& box : bridgeSolids(b, era)) top = std::max(top, box.top);
        double deck = 0;
        for (double along = 0; along <= b.length; along += 4.0) deck = std::max(deck, b.deckAt(along));
        top = std::max(top, deck + bridgeLamps(b, era).highM + 0.5);
        out.push_back({p.posKm + turned.rotate(f.origin), turned.rotate(f.x), turned.rotate(f.y), turned.rotate(f.z), 0.5 * b.length, b.halfWidth + 1.0, top});
    }
    return out;
}

double Game::nearestBridgeM(int planet, const dvec3& posKm) const {
    double nearest = 1e30;
    for (const FlightObstacle& o : bridgeObstacles(planet, posKm, 1.0)) {
        const dvec3 d = (posKm - o.originKm) * 1000.0;
        nearest = std::min(nearest, std::hypot(std::max(std::fabs(dot(d, o.x)) - o.halfLengthM, 0.0), std::max(std::fabs(dot(d, o.z)) - o.halfWidthM, 0.0)));
    }
    return nearest;
}

double Game::BridgeCall::alongM() const { return end == 0 ? 0.5 * bridge->bankA : 0.5 * (bridge->length + bridge->bankB); }
double Game::BridgeCall::walkerM() const { return side * (bridge->halfWidth + 72.0); }
double Game::BridgeCall::shipM() const { return -side * (bridge->halfWidth + 32.0); }

// The bridge and the end of it where the bridge-call scene is played best: the banks there flat and dry
// from the walker to the ship, and no tree or rock between them to hide one from the other; nearer to
// the gate city, a little better.
Game::BridgeCall Game::bridgeCallPlace() const {
    const Terrain* terrain = planets_->terrain(sitePlanet_);
    const std::vector<Bridge>& all = terrain->settlements().bridges();
    const Planet& p = system_.planets[size_t(sitePlanet_)];
    const double radiusM = p.radiusKm * 1000.0;
    struct Scored {
        BridgeCall place;
        double score;
    };
    std::vector<Scored> scored;
    for (const Bridge& b : all) {
        const Bridge::Frame f = b.frame(p.radiusKm);
        const double cityKm = length(b.a - terrain->siteDir()) * p.radiusKm;
        for (int end = 0; end < 2; ++end)
            for (double side : {1.0, -1.0}) {
                const BridgeCall c{&b, end, side};
                // Heights of the ground over the river, across the bank from behind the walker to
                // beyond the ship, on three lines along the bridge; and how much of that is under water
                // (a river bends, a lake opens beside the bridge).
                double low = 1e9, high = -1e9, wet = 0;
                for (double alongOff : {-14.0, 0.0, 14.0}) {
                    const double x = c.alongM() + alongOff - 0.5 * b.length;
                    for (double t = -0.15; t <= 1.151; t += 0.1) {
                        const double z = c.walkerM() + (c.shipM() - c.walkerM()) * t;
                        // Under the deck and its ramp the ground does not matter.
                        if (std::fabs(z) < b.halfWidth + 6.0) continue;
                        const dvec3 at = f.origin + (f.x * x + f.z * z) / 1000.0;
                        const dvec3 dir = normalize(at);
                        const double h = (p.radiusKm + terrain->surfaceHeight(dir) - length(f.origin)) * 1000.0;
                        low = std::min(low, h);
                        high = std::max(high, h);
                        if (h < 0.6 || terrain->waterDepth(dir) > 0.0) wet += 1.0;
                    }
                }
                scored.push_back({c, (high - low) + 6.0 * wet + 0.15 * cityKm});
            }
    }
    std::sort(scored.begin(), scored.end(), [](const Scored& l, const Scored& r) { return l.score < r.score; });
    // The trees and the large rocks near the line from the walker to the ship, for the flattest: each
    // place of the wild costs a height of the ground.
    const size_t looked = std::min<size_t>(scored.size(), 40);
    for (size_t k = 0; k < looked; ++k) {
        const BridgeCall& c = scored[k].place;
        const Bridge::Frame f = c.bridge->frame(p.radiusKm);
        const double x = c.alongM() - 0.5 * c.bridge->length;
        const dvec3 from = normalize(f.origin + (f.x * x + f.z * (c.walkerM() + 6.0 * c.side)) / 1000.0);
        const dvec3 to = normalize(f.origin + (f.x * x + f.z * (c.shipM() - 10.0 * c.side)) / 1000.0);
        int blocking = 0;
        for (int tier : {0, 1, 3}) {
            const WildTier& t = wildTier(tier);
            const double cell = t.cellM / radiusM;
            std::vector<std::pair<int, std::pair<int64_t, int64_t>>> seen;
            const int steps = int(std::ceil(length(to - from) * radiusM / (0.5 * t.cellM))) + 1;
            for (int s = 0; s <= steps; ++s) {
                int face;
                double a, bb;
                wildFaceAngles(normalize(from + (to - from) * (double(s) / steps)), face, a, bb);
                const int64_t ci = int64_t(std::floor(a / cell)), cj = int64_t(std::floor(bb / cell));
                for (int64_t di = -1; di <= 1; ++di)
                    for (int64_t dj = -1; dj <= 1; ++dj) {
                        const auto key = std::make_pair(face, std::make_pair(ci + di, cj + dj));
                        if (std::find(seen.begin(), seen.end(), key) != seen.end()) continue;
                        seen.push_back(key);
                        WildThing w;
                        if (!wildThingAt(*terrain, p.seed, tier, face, ci + di, cj + dj, w)) continue;
                        if (w.kind != WildKind::Tree && !(w.kind == WildKind::Rock && w.sizeM > 1.2)) continue;
                        // Its distance from the line, in metres.
                        const dvec3 d = w.up - from, line = to - from;
                        const double u = std::clamp(dot(d, line) / std::max(dot(line, line), 1e-30), 0.0, 1.0);
                        if (length(d - line * u) * radiusM < (w.kind == WildKind::Tree ? 0.4 * w.sizeM + 3.0 : w.sizeM + 1.0)) ++blocking;
                    }
            }
        }
        scored[k].score += 25.0 * blocking;
    }
    std::sort(scored.begin(), scored.begin() + long(looked), [](const Scored& l, const Scored& r) { return l.score < r.score; });
    return scored.front().place;
}

// The `settlement` scene at a bridge: the ship hovers beside the one nearest to the gate city, the pilot
// stands on the road at its near end (onFoot), or calls the ship over it from the bank (call).
void Game::placeBridgeScene(bool onFoot, bool call) {
    const Terrain* terrain = planets_->terrain(sitePlanet_);
    const std::vector<Bridge>& all = terrain->settlements().bridges();
    if (all.empty()) throw std::runtime_error("the city world found has no bridge");
    const Bridge* best = &all[0];
    for (const Bridge& b : all)
        if (length(b.a - terrain->siteDir()) < length(best->a - terrain->siteDir())) best = &b;
    const Planet& p = system_.planets[size_t(sitePlanet_)];
    nearPlanet_ = sitePlanet_;
    const Quat turned = spin(sitePlanet_);
    BridgeCall place{best, 0, 1.0};
    if (call) place = bridgeCallPlace();
    best = place.bridge;
    const Bridge::Frame f = best->frame(p.radiusKm);
    const dvec3 centre = p.posKm + turned.rotate(f.origin), along = turned.rotate(f.x), up = turned.rotate(f.y), across = turned.rotate(f.z);
    if (call) {
        // The ship stands on the bank right beside a ramp. The walker, on the other side of it and
        // facing it, calls the ship a second in (--press call_ship): it lands between the walker and the
        // bridge, and its hop from the ground must lift over the deck (CalledFlight::lifts).
        const double alongM = place.alongM();
        auto ground = [&](double asideM, double heightKm) {
            const dvec3 at = centre + (along * (alongM - 0.5 * best->length) + across * asideM) / 1000.0;
            return p.posKm + normalize(at - p.posKm) * (groundRadiusKm(sitePlanet_, at) + heightKm);
        };
        onFoot_ = true;
        sysKm_ = ground(place.walkerM(), (kEyeM + 0.2) / 1000.0);
        parked_ = {true, frame_.cell, system_.id, sitePlanet_, ground(place.shipM(), kEyeHeightKm), quatLookAt(along, up)};
        footHeading_ = across * -place.side;
        footPitch_ = 0.12;
        rot_ = quatLookAt(footHeading_, up);
        bool called = false;
        for (const Options::KeyPress& press : opt_.presses) called = called || press.action == "call_ship";
        if (!called) {
            Options::KeyPress press;
            press.action = "call_ship";
            press.at = 1.0;
            opt_.presses.push_back(press);
        }
    } else if (onFoot) {
        const dvec3 end = turned.rotate(best->a);
        onFoot_ = true;
        sysKm_ = p.posKm + end * (p.radiusKm + best->waterKm + (best->groundA + kEyeM + 0.2) / 1000.0);
        footHeading_ = along;
        footPitch_ = 0.0;
        rot_ = quatLookAt(along, up);
    } else {
        const double away = opt_.settlementViewM > 0 ? opt_.settlementViewM : 0.55 * best->length;
        const double high = opt_.settlementViewHeightM > 0 ? opt_.settlementViewHeightM : 28.0;
        sysKm_ = centre + (normalize(across * 0.8 - along * 0.6) * away + up * high) / 1000.0;
        rot_ = quatLookAt(centre + up * 0.003 - sysKm_, up);
    }
    lastRot_ = rot_;
    gal_ = system_.starPos + sysKm_ / kLyKm;
    referenceDistanceLy(&nearPlanet_, &altitudeKm_);
    syncCurrentPlanetState();
}

}  // namespace wx
