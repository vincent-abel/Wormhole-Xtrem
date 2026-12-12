// The settlements of the planet the ship is near, besides its gate city: the nearest is made in full
// on another thread when the ship comes within a few kilometres of it, drawn and solid as the gate
// city is, and dropped when the ship leaves; the others are drawn as blocks when near, and all of
// them as lights at night.
#include "game/game.h"
#include "model/site_dressing.h"

namespace wx {

namespace {
constexpr double kLoadWithinKm = 4.0;     // from the edge of the built area: it is made in full
constexpr double kDropBeyondKm = 7.0;     // and dropped beyond this
constexpr double kLoadBelowKm = 8.0;      // only below this altitude
constexpr double kBlocksWithinKm = 32.0;  // settlements nearer than this are drawn as blocks
constexpr double kBlocksBelowKm = 40.0;   // when the ship flies lower than this
constexpr int kNewBlocksPerUpdate = 6;    // settlements whose buildings are worked out at a time

// The ground round a settlement, following the relief: rings of points out to the edge of its fields.
std::vector<PatchVertex> groundAround(const Terrain& terrain, const Settlement& s, double builtM, float& core) {
    const double fieldsM = builtM * 3.2 + 200.0, radiusM = terrain.radiusKm() * 1000.0;
    core = float(std::min(0.9, (builtM * 1.1 + 15.0) / fieldsM));
    const double rings[] = {0.0, core * 0.5, core, core + (1 - core) * 0.25, core + (1 - core) * 0.5, core + (1 - core) * 0.75, 1.0};
    constexpr int kRings = 7, kAround = 28;
    const dvec3 east = normalize(cross(dvec3(0, 1, 0), s.dir)), north = cross(s.dir, east);
    std::vector<PatchVertex> points(size_t(kRings * kAround));
    for (int i = 0; i < kRings; ++i)
        for (int j = 0; j < kAround; ++j) {
            const double r = rings[i] * fieldsM, a = 2 * kPi * j / kAround;
            const dvec3 dir = normalize(s.dir + (east * std::cos(a) + north * std::sin(a)) * (r / radiusM));
            const double h = i == 0 || r < s.flatKm * 1000.0 ? s.heightKm : terrain.rawHeight(dir, 11);
            PatchVertex& v = points[size_t(i * kAround + j)];
            v.x = float(r * std::cos(a));
            v.z = float(r * std::sin(a));
            v.y = float((h - s.heightKm) * 1000.0 - r * r / (2.0 * radiusM));
            v.edge = float(rings[i]);
            v.core = core;
        }
    std::vector<PatchVertex> triangles;
    triangles.reserve(size_t((kRings - 1) * kAround * 6));
    for (int i = 0; i + 1 < kRings; ++i)
        for (int j = 0; j < kAround; ++j) {
            const int k = (j + 1) % kAround;
            const PatchVertex &a = points[size_t(i * kAround + j)], &b = points[size_t(i * kAround + k)];
            const PatchVertex &c = points[size_t((i + 1) * kAround + j)], &d = points[size_t((i + 1) * kAround + k)];
            triangles.insert(triangles.end(), {a, c, d, a, d, b});
        }
    return triangles;
}
}  // namespace

const Settlement& Game::settlementData() const {
    return planets_->terrain(settlementPlanet_)->settlements().list()[size_t(settlementIndex_)];
}

CivilizationProfile Game::settlementCivilization(int planet, const Settlement& s) const {
    const CivilizationProfile civ = planetCivilization(planet);
    SettlementState state = civ.state;
    // Only the cities of a world of metropolises have its towers; a settlement of a world whose
    // people are given as wild is an outpost.
    if (state == SettlementState::Metropolis && s.kind < SettlementKind::City) state = SettlementState::Outpost;
    if (state == SettlementState::Wild && civ.era != CivilizationEra::None) state = SettlementState::Outpost;
    return civilizationProfile(system_.planets[size_t(planet)], civ.era, state);
}

Game::SiteFrame Game::settlementFrame() const {
    const Planet& p = system_.planets[size_t(settlementPlanet_)];
    const Settlement& s = settlementData();
    const Quat turned = spin(settlementPlanet_);
    const dvec3 east = normalize(cross(dvec3(0, 1, 0), s.dir)), north = cross(s.dir, east);
    return {p.posKm + turned.rotate(s.dir) * (p.radiusKm + s.heightKm), turned.rotate(east), turned.rotate(s.dir), turned.rotate(north)};
}

dvec3 Game::toSettlementM(const dvec3& posKm) const {
    const SiteFrame f = settlementFrame();
    const dvec3 rel = (posKm - f.originKm) * 1000.0;
    return {dot(rel, f.east), dot(rel, f.up), dot(rel, f.north)};
}

dvec3 Game::fromSettlementM(const dvec3& m) const {
    const SiteFrame f = settlementFrame();
    return f.originKm + (f.east * m.x + f.up * m.y + f.north * m.z) / 1000.0;
}

void Game::updateSettlements() {
    // The settlement made on another thread, once it is ready, if the ship is still on its planet.
    if (settlementLoading_.valid() && settlementLoading_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        SettlementLoad load = settlementLoading_.get();
        if (inSystem_ && loadingPlanet_ == nearPlanet_ && loadingPlanet_ >= 0) {
            WX_TRACE("settlement-upload");
            settlementRenderer_->setSite(load.site, load.dressing);
            settlementSite_ = std::move(load.site);
            settlementSolid_ = std::move(load.solid);
            settlementPlanet_ = loadingPlanet_;
            settlementIndex_ = loadingIndex_;
            blocksTime_ = -1e9;   // it leaves the blocks
        }
        loadingPlanet_ = loadingIndex_ = -1;
    }
    const Terrain* terrain = inSystem_ && nearPlanet_ >= 0 && planets_ ? planets_->terrain(nearPlanet_) : nullptr;
    if (!terrain || !terrain->solid() || terrain->settlements().empty()) {
        settlementPlanet_ = settlementIndex_ = -1;
        if (!blockSlots_.empty() && farSettlements_) farSettlements_->setBlocks({}, {}, CivilizationEra::None, SettlementState::Wild);
        blockSlots_.clear();
        blockBuildings_.clear();
        blocksPlanet_ = -1;
        return;
    }
    const SettlementMap& map = terrain->settlements();
    const std::vector<Settlement>& list = map.list();
    const Planet& p = system_.planets[size_t(nearPlanet_)];
    const dvec3 dir = normalize(spin(nearPlanet_).conjugate().rotate(sysKm_ - p.posKm));
    auto edgeKm = [&](const Settlement& s) { return length(dir - s.dir) * p.radiusKm - double(s.radiusM) / 1000.0; };
    const CivilizationProfile civ = planetCivilization(nearPlanet_);

    // Their lights, for the whole planet.
    if (farSettlements_) {
        const uint64_t key = hashCombine(p.seed, uint64_t(civ.era), uint64_t(civ.state), 0x4C49474Bull);
        if (farSettlements_->lightsKey() != key) farSettlements_->setLights(key, list, p.radiusKm, civ.era, civ.state);
    }

    // The one drawn in full: dropped when the ship has left it, made when the ship comes near one.
    if (settlementIndex_ >= 0 && (settlementPlanet_ != nearPlanet_ || edgeKm(list[size_t(settlementIndex_)]) > kDropBeyondKm || altitudeKm_ > kLoadBelowKm * 1.5)) {
        settlementPlanet_ = settlementIndex_ = -1;
        settlementSite_ = Site{};
        settlementSolid_ = SiteCollision{};
        blocksTime_ = -1e9;
    }
    int nearest = -1;
    double nearestKm = 1e300;
    for (size_t i = 0; i < list.size(); ++i) {
        if (list[i].gate) continue;
        const double km = edgeKm(list[i]);
        if (km < nearestKm) {
            nearestKm = km;
            nearest = int(i);
        }
    }
    const bool loaded = settlementPlanet_ == nearPlanet_ && settlementIndex_ == nearest;
    if (nearest >= 0 && nearestKm < kLoadWithinKm && altitudeKm_ < kLoadBelowKm && !loaded && !settlementLoading_.valid() && settlementRenderer_) {
        const Settlement& s = list[size_t(nearest)];
        const CivilizationProfile here = settlementCivilization(nearPlanet_, s);
        const SiteShape shape{s.kind, float(settlementRadiusM(s.kind, here.era)), s.seed, true};
        const bool trees = p.type == PlanetType::Terran || p.type == PlanetType::Ocean;
        loadingPlanet_ = nearPlanet_;
        loadingIndex_ = nearest;
        const model::ModelCatalog* catalog = &models_;
        settlementLoading_ = std::async(std::launch::async, [planet = p, here, shape, trees, catalog] {
            SettlementLoad load;
            load.site = generateSite(planet, &here, &shape);
            load.dressing = model::dressSite(load.site, *catalog);
            load.solid = SiteCollision(load.site, trees, &load.dressing);
            return load;
        });
    }

    // The others near the ship, as blocks: the nearest first, a few more worked out at each update.
    if (!farSettlements_ || (time_ - blocksTime_ < 0.5 && blocksPlanet_ == nearPlanet_)) return;
    blocksTime_ = time_;
    if (blocksPlanet_ != nearPlanet_) blockBuildings_.clear();
    blocksPlanet_ = nearPlanet_;
    std::vector<std::pair<double, int>> near;
    if (altitudeKm_ < kBlocksBelowKm)
        for (size_t i = 0; i < list.size(); ++i) {
            if (list[i].gate || (settlementHere() && int(i) == settlementIndex_)) continue;   // that one first, below
            const double km = edgeKm(list[i]);
            if (km < kBlocksWithinKm) near.emplace_back(km, int(i));
        }
    std::sort(near.begin(), near.end());
    const size_t room = size_t(SettlementRenderer::kMaxSlots) - (settlementHere() ? 1 : 0);
    if (near.size() > room) near.resize(room);
    int made = 0;
    std::unordered_map<int, FarSettlement> kept;
    std::vector<SettlementBlock> blocks;
    std::vector<PatchVertex> ground;
    blockSlots_.clear();
    // The one drawn in full keeps its fields; its own renderer draws the rest.
    if (settlementHere()) near.insert(near.begin(), {0.0, settlementIndex_});
    for (const auto& [km, index] : near) {
        auto it = blockBuildings_.find(index);
        if (it == blockBuildings_.end()) {
            if (made >= kNewBlocksPerUpdate) {
                blocksTime_ = time_ - 0.45;   // the rest at the next frame
                continue;
            }
            ++made;
            const Settlement& s = list[size_t(index)];
            const CivilizationProfile here = settlementCivilization(nearPlanet_, s);
            const SiteShape shape{s.kind, float(settlementRadiusM(s.kind, here.era)), s.seed, false};
            FarSettlement far;
            far.buildings = generateSite(p, &here, &shape).buildings;
            far.ground = groundAround(*terrain, s, double(shape.radiusM), far.core);
            it = blockBuildings_.emplace(index, std::move(far)).first;
        }
        const int slot = int(blockSlots_.size());
        blockSlots_.push_back(index);
        const bool full = settlementHere() && index == settlementIndex_;
        for (PatchVertex v : it->second.ground) {
            v.slot = float(slot);
            if (full) v.core = -v.core;
            ground.push_back(v);
        }
        if (!full)
            for (const Building& b : it->second.buildings) blocks.push_back({slot, b.x, b.z, b.halfW, b.halfD, b.height, b.seed});
        kept.emplace(index, std::move(it->second));
    }
    blockBuildings_ = std::move(kept);
    const SettlementState state = civ.state == SettlementState::Ruins ? SettlementState::Ruins : SettlementState::Outpost;
    farSettlements_->setFields(p.type != PlanetType::Ice && state != SettlementState::Ruins);
    farSettlements_->setBlocks(blocks, ground, civ.era, state);
}

void Game::drawSettlements(const FrameView& view) {
    if (!farSettlements_ || !inSystem_ || nearPlanet_ < 0 || nearPlanet_ != blocksPlanet_) return;
    WX_TRACE("settlements");
    const Planet& p = system_.planets[size_t(nearPlanet_)];
    const Terrain* terrain = planets_->terrain(nearPlanet_);
    const std::vector<Settlement>& list = terrain->settlements().list();
    SettlementView v;
    v.viewProj = view.viewProj;
    v.centreKm = p.posKm - view.camKm;
    v.spin = spin(nearPlanet_);
    v.sunDir = normalize(-p.posKm);
    v.pixelsPerRadian = view.pixelsPerRadian;
    v.planetRadiusKm = p.radiusKm;
    float rgb[3];
    temperatureToRgb(system_.star.temp, rgb);
    for (int i = 0; i < 3; ++i) v.sunColor[i] = 0.6f + 0.4f * rgb[i];
    const float air[3] = {p.type == PlanetType::Desert ? 0.85f : 0.35f, p.type == PlanetType::Desert ? 0.62f : 0.55f, p.type == PlanetType::Desert ? 0.45f : 1.0f};
    const dvec3 up = normalize(view.camKm - p.posKm);
    const double day = smoothstep(-0.15, 0.25, dot(up, v.sunDir));
    for (int i = 0; i < 3; ++i) v.skyColor[i] = p.atmosphere ? float(air[i] * (0.08 + 0.92 * day)) : 0.03f;
    for (int index : blockSlots_) {
        const Settlement& s = list[size_t(index)];
        const dvec3 east = normalize(cross(dvec3(0, 1, 0), s.dir)), north = cross(s.dir, east);
        v.slots.push_back({v.centreKm + v.spin.rotate(s.dir) * (p.radiusKm + s.heightKm), v.spin.rotate(east), v.spin.rotate(s.dir), v.spin.rotate(north)});
    }
    farSettlements_->draw(v);
}

std::optional<SiteView> Game::settlementView(const FrameView& view) const {
    if (!settlementHere()) return std::nullopt;
    const SiteFrame f = settlementFrame();
    const dvec3 origin = f.originKm - view.camKm;
    if (length(origin) > 25.0) return std::nullopt;
    const Planet& p = system_.planets[size_t(settlementPlanet_)];
    SiteView sv;
    sv.originKm = origin;
    sv.east = f.east;
    sv.up = f.up;
    sv.north = f.north;
    sv.viewProj = view.viewProj;
    sv.sunDir = normalize(-p.posKm);
    float rgb[3];
    temperatureToRgb(system_.star.temp, rgb);
    for (int i = 0; i < 3; ++i) sv.sunColor[i] = 0.6f + 0.4f * rgb[i];
    const float air[3] = {p.type == PlanetType::Desert ? 0.85f : 0.35f, p.type == PlanetType::Desert ? 0.62f : 0.55f, p.type == PlanetType::Desert ? 0.45f : 1.0f};
    const double day = smoothstep(-0.15, 0.25, dot(f.up, sv.sunDir));
    for (int i = 0; i < 3; ++i) sv.skyColor[i] = p.atmosphere ? float(air[i] * (0.08 + 0.92 * day)) : 0.03f;
    sv.time = time_;
    sv.gateOpen = 0;
    sv.locks = 0;
    sv.planetRadiusM = (p.radiusKm + settlementData().heightKm) * 1000.0;
    const float lawn[3][3] = {{0.16f, 0.30f, 0.10f}, {0.50f, 0.39f, 0.26f}, {0.72f, 0.76f, 0.80f}};
    const int ground = p.type == PlanetType::Desert ? 1 : (p.type == PlanetType::Ice ? 2 : 0);
    for (int i = 0; i < 3; ++i) sv.lawn[i] = lawn[ground][i];
    if (onFoot_ ? shipIsHere() : true) {
        const dvec3 at = onFoot_ ? parked_.posKm : sysKm_;
        const Basis hull = basisFromQuat(onFoot_ ? parked_.rot : rot_);
        sv.shipM = toSettlementM(at);
        sv.shipDir = {dot(hull.fwd, f.east), 0.0, dot(hull.fwd, f.north)};
        sv.shipShadow = day * (1.0 - smoothstep(4.0, 60.0, sv.shipM.y));
    }
    sv.cameraM = toSettlementM(view.camKm);
    return sv;
}

// The `settlement` scene: the ship hovers by the settlement of the kind asked (--settlement) nearest
// to the gate city, looking at it.
void Game::placeSettlementScene() {
    if (sitePlanet_ < 0) throw std::runtime_error("the planet found has no gate");
    SettlementKind kind = SettlementKind::Village;
    if (!parseSettlementKind(opt_.settlement.c_str(), kind))
        throw std::runtime_error("unknown settlement kind '" + opt_.settlement + "' (expected hamlet, village, town, city or metropolis)");
    const Terrain* terrain = planets_->terrain(sitePlanet_);
    const std::vector<Settlement>& list = terrain->settlements().list();
    int best = -1;
    double bestKm = 1e300;
    for (size_t i = 0; i < list.size(); ++i) {
        if (list[i].gate || list[i].kind != kind) continue;
        const double km = length(list[i].dir - terrain->siteDir());
        if (km < bestKm) {
            bestKm = km;
            best = int(i);
        }
    }
    if (best < 0) throw std::runtime_error("the city world found has no settlement of the kind '" + opt_.settlement + "'");
    const Settlement& s = list[size_t(best)];
    const Planet& p = system_.planets[size_t(sitePlanet_)];
    nearPlanet_ = sitePlanet_;
    const Quat turned = spin(sitePlanet_);
    const dvec3 east = turned.rotate(normalize(cross(dvec3(0, 1, 0), s.dir))), up = turned.rotate(s.dir), north = cross(up, east);
    const dvec3 centre = p.posKm + up * (p.radiusKm + s.heightKm);
    // South-west of it, as far as its size asks, looking down at its middle.
    const double away = opt_.settlementViewM > 0 ? opt_.settlementViewM : double(s.radiusM) * 1.6 + 180.0;
    const double high = opt_.settlementViewHeightM > 0 ? opt_.settlementViewHeightM : 60.0 + double(s.radiusM) * 0.35;
    const dvec3 from = normalize(-north * 0.8 - east * 0.6);
    sysKm_ = centre + (from * away + up * high) / 1000.0;
    rot_ = quatLookAt(centre - sysKm_, up);
    lastRot_ = rot_;
    gal_ = system_.starPos + sysKm_ / kLyKm;
    referenceDistanceLy(&nearPlanet_, &altitudeKm_);
    syncCurrentPlanetState();
}

}  // namespace wx
