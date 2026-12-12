// The settlements of the planet the ship is near, besides its gate city. The few nearest the ship
// are made in full on another thread as it comes within a few kilometres of them, at most kTownPool
// at once, and dropped when it leaves; each is drawn in full while the camera is near it and as blocks
// from further, where its houses are a few pixels wide; the one nearest the ship is solid and peopled.
// The others are drawn as blocks with their fields round them when near, and all of them as lights at
// night.
#include "game/game.h"
#include "model/site_dressing.h"

namespace wx {

namespace {
constexpr double kLoadWithinKm = 7.0;     // from the edge of the built area: it is made in full
constexpr double kDropBeyondKm = 9.0;     // and dropped beyond this
constexpr double kLoadBelowKm = 7.0;      // only below this altitude
constexpr double kFullWithinKm = 6.0;     // a town made in full is drawn so when the camera is this near
constexpr double kFullBeyondKm = 7.0;     // and as blocks beyond this (between, as it was)
constexpr double kBlocksWithinKm = 60.0;  // settlements nearer than this are drawn as blocks
constexpr double kBlocksBelowKm = 80.0;   // when the ship flies lower than this
constexpr int kNewBlocksPerUpdate = 3;    // settlements whose buildings are worked out in one frame

// The ground round a settlement, following the relief: rings of points out to the edge of its fields.
std::vector<PatchVertex> groundAround(const Terrain& terrain, const Settlement& s, double builtM, float& core) {
    const double fieldsM = fieldsRadiusM(s.kind) + 60.0, radiusM = terrain.radiusKm() * 1000.0;
    core = float(std::min(0.9, builtGroundM(builtM) / fieldsM));
    constexpr int kRings = 10, kAround = 36;
    double rings[kRings];
    rings[0] = 0.0;
    rings[1] = core * 0.5;
    rings[2] = core;
    for (int i = 3; i < kRings; ++i) rings[i] = core + (1 - core) * (i - 2) / double(kRings - 3);
    dvec3 east, north;
    settlementAxes(s.dir, east, north);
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

const Game::Town* Game::primaryTown() const {
    for (const Town& t : towns_)
        if (t.planet == settlementPlanet_ && t.index == settlementIndex_) return &t;
    return nullptr;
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

SiteShape Game::settlementShape(int planet, const Settlement& s, bool people) const {
    const CivilizationProfile here = settlementCivilization(planet, s);
    SiteShape shape{s.kind, float(settlementRadiusM(s.kind, here.era)), s.seed, people, {}};
    shape.exits.assign(s.exits, s.exits + s.exitCount);
    return shape;
}

Game::SiteFrame Game::townFrame(int planet, int index) const {
    const Planet& p = system_.planets[size_t(planet)];
    const Settlement& s = planets_->terrain(planet)->settlements().list()[size_t(index)];
    const Quat turned = spin(planet);
    dvec3 east, north;
    settlementAxes(s.dir, east, north);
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
    // A settlement made on another thread, once it is ready, if the ship is still on its planet.
    if (settlementLoading_.valid() && settlementLoading_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        SettlementLoad load = settlementLoading_.get();
        if (inSystem_ && loadingPlanet_ == nearPlanet_ && loadingPlanet_ >= 0 && !townPool_.empty()) {
            WX_TRACE("settlement-upload");
            Town town;
            town.planet = loadingPlanet_;
            town.index = loadingIndex_;
            town.renderer = std::move(townPool_.back());
            townPool_.pop_back();
            town.renderer->setSite(*load.mesh);
            town.site = std::move(load.site);
            town.dressing = std::move(load.dressing);
            town.solid = std::move(load.solid);
            towns_.push_back(std::move(town));
            blocksTime_ = -1e9;   // it leaves the blocks
        }
        loadingPlanet_ = loadingIndex_ = -1;
    }
    auto dropTown = [&](size_t i) {
        townPool_.push_back(std::move(towns_[i].renderer));
        towns_.erase(towns_.begin() + std::ptrdiff_t(i));
        blocksTime_ = -1e9;
    };
    const Terrain* terrain = inSystem_ && nearPlanet_ >= 0 && planets_ ? planets_->terrain(nearPlanet_) : nullptr;
    if (!terrain || !terrain->solid() || terrain->settlements().empty()) {
        while (!towns_.empty()) dropTown(towns_.size() - 1);
        settlementPlanet_ = settlementIndex_ = -1;
        if (!blockSlots_.empty() && farSettlements_) farSettlements_->setBlocks({}, {}, {}, CivilizationEra::None, SettlementState::Wild);
        blockSlots_.clear();
        blockBuildings_.clear();
        blocksPlanet_ = -1;
        settlementsPending_ = false;
        return;
    }
    const SettlementMap& map = terrain->settlements();
    const std::vector<Settlement>& list = map.list();
    const Planet& p = system_.planets[size_t(nearPlanet_)];
    const Quat turned = spin(nearPlanet_);
    const dvec3 dir = normalize(turned.conjugate().rotate(sysKm_ - p.posKm));
    auto edgeKm = [&](const Settlement& s) { return length(dir - s.dir) * p.radiusKm - double(s.radiusM) / 1000.0; };
    const CivilizationProfile civ = planetCivilization(nearPlanet_);

    // Their lights, for the whole planet.
    if (farSettlements_) {
        const uint64_t key = hashCombine(p.seed, uint64_t(civ.era), uint64_t(civ.state), 0x4C49474Bull);
        if (farSettlements_->lightsKey() != key) farSettlements_->setLights(key, list, p.radiusKm, civ.era, civ.state);
    }

    // The nearest settlements, which want to be made in full.
    std::vector<std::pair<double, int>> close;
    if (altitudeKm_ < kLoadBelowKm)
        for (size_t i = 0; i < list.size(); ++i) {
            if (list[i].gate) continue;
            const double km = edgeKm(list[i]);
            if (km < kDropBeyondKm) close.emplace_back(km, int(i));
        }
    std::sort(close.begin(), close.end());
    if (close.size() > size_t(kTownPool)) close.resize(size_t(kTownPool));
    auto wanted = [&](int index) {
        for (const auto& [km, i] : close)
            if (i == index) return true;
        return false;
    };
    // Those the ship has left, or that a nearer one needs the room of.
    for (size_t i = towns_.size(); i-- > 0;) {
        const Town& t = towns_[i];
        if (t.planet != nearPlanet_ || !wanted(t.index) || altitudeKm_ > kLoadBelowKm * 1.5) dropTown(i);
    }
    int next = -1;
    for (const auto& [km, i] : close) {
        bool have = false;
        for (const Town& t : towns_) have = have || t.index == i;
        if (!have && km < kLoadWithinKm) {
            next = i;
            break;
        }
    }
    settlementsPending_ = next >= 0;
    if (next >= 0 && !settlementLoading_.valid() && int(towns_.size()) < kTownPool && !townPool_.empty()) {
        const Settlement& s = list[size_t(next)];
        const CivilizationProfile here = settlementCivilization(nearPlanet_, s);
        const SiteShape shape = settlementShape(nearPlanet_, s, true);
        const bool trees = p.type == PlanetType::Terran || p.type == PlanetType::Ocean;
        loadingPlanet_ = nearPlanet_;
        loadingIndex_ = next;
        const model::ModelCatalog* catalog = &models_;
        settlementLoading_ = std::async(std::launch::async, [planet = p, here, shape, trees, catalog] {
            SettlementLoad load;
            load.site = generateSite(planet, &here, &shape);
            load.dressing = model::dressSite(load.site, *catalog);
            load.solid = SiteCollision(load.site, trees, &load.dressing);
            load.mesh = SiteRenderer::prepare(load.site, load.dressing);
            return load;
        });
    }

    // The one nearest the ship is solid and has its people.
    settlementPlanet_ = settlementIndex_ = -1;
    double nearestKm = 1e300;
    for (const Town& t : towns_) {
        const double km = edgeKm(list[size_t(t.index)]);
        if (km < nearestKm) {
            nearestKm = km;
            settlementPlanet_ = t.planet;
            settlementIndex_ = t.index;
        }
    }
    if (const Town* t = primaryTown(); t && townCrowd_ && (crowdPlanet_ != t->planet || crowdIndex_ != t->index)) {
        townCrowd_->setSite(t->site, t->dressing);
        crowdPlanet_ = t->planet;
        crowdIndex_ = t->index;
    }
    // Each drawn in full while the camera is near it.
    const dvec3 camKm = sysKm_ + cameraOffsetKm_;
    for (Town& t : towns_) {
        const SiteFrame f = townFrame(t.planet, t.index);
        const double km = std::max(0.0, length(camKm - f.originKm) - double(t.site.cityRadius) / 1000.0);
        const bool full = t.full ? km < kFullBeyondKm : km < kFullWithinKm;
        if (full != t.full) blocksTime_ = -1e9;
        t.full = full;
    }

    // The others near the ship, as blocks: the nearest first, a few more worked out at each update.
    if (!farSettlements_ || (time_ - blocksTime_ < 0.5 && blocksPlanet_ == nearPlanet_)) return;
    blocksTime_ = time_;
    if (blocksPlanet_ != nearPlanet_) blockBuildings_.clear();
    blocksPlanet_ = nearPlanet_;
    auto fullTown = [&](int index) {
        for (const Town& t : towns_)
            if (t.index == index && t.full) return true;
        return false;
    };
    std::vector<std::pair<double, int>> near;
    if (altitudeKm_ < kBlocksBelowKm)
        for (size_t i = 0; i < list.size(); ++i) {
            if (list[i].gate) continue;
            const double km = edgeKm(list[i]);
            if (km < kBlocksWithinKm) near.emplace_back(km, int(i));
        }
    std::sort(near.begin(), near.end());
    if (near.size() > size_t(SettlementRenderer::kMaxSlots)) near.resize(size_t(SettlementRenderer::kMaxSlots));
    int made = 0;
    std::unordered_map<int, FarSettlement> kept;
    std::vector<SettlementBlock> blocks;
    std::vector<PatchVertex> ground;
    std::vector<SettlementSlotInfo> slots;
    blockSlots_.clear();
    bool pending = false;
    for (const auto& [km, index] : near) {
        auto it = blockBuildings_.find(index);
        if (it == blockBuildings_.end()) {
            if (made >= kNewBlocksPerUpdate) {
                blocksTime_ = -1e9;   // the rest at the next frame
                pending = true;
                continue;
            }
            ++made;
            const Settlement& s = list[size_t(index)];
            const CivilizationProfile here = settlementCivilization(nearPlanet_, s);
            const SiteShape shape = settlementShape(nearPlanet_, s, false);
            FarSettlement far;
            Site site = generateSite(p, &here, &shape);
            far.buildings = std::move(site.buildings);
            far.lanes = std::move(site.lanes);
            far.ground = groundAround(*terrain, s, double(shape.radiusM), far.core);
            it = blockBuildings_.emplace(index, std::move(far)).first;
        }
        const Settlement& s = list[size_t(index)];
        const int slot = int(blockSlots_.size());
        blockSlots_.push_back(index);
        const bool full = fullTown(index);
        for (PatchVertex v : it->second.ground) {
            v.slot = float(slot);
            if (full) v.core = -v.core;
            ground.push_back(v);
        }
        SettlementSlotInfo info;
        info.seed = groundSeed(s.seed);
        info.kind = s.kind;
        info.builtM = float(builtGroundM(double(settlementShape(nearPlanet_, s, false).radiusM)));
        info.exitCount = s.exitCount;
        for (int k = 0; k < 3; ++k) info.exits[k] = s.exits[k];
        info.lanes = it->second.lanes;
        slots.push_back(std::move(info));
        if (!full)
            for (const Building& b : it->second.buildings) blocks.push_back({slot, b.x, b.z, b.halfW, b.halfD, b.height, b.seed, b.yaw});
        kept.emplace(index, std::move(it->second));
    }
    blockBuildings_ = std::move(kept);
    settlementsPending_ = settlementsPending_ || pending || settlementLoading_.valid();
    const SettlementState state = civ.state == SettlementState::Ruins ? SettlementState::Ruins : SettlementState::Outpost;
    farSettlements_->setFields(p.type != PlanetType::Ice && state != SettlementState::Ruins);
    farSettlements_->setBlocks(blocks, ground, slots, civ.era, state);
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
    v.atmosphere = p.atmosphere;
    for (int index : blockSlots_) {
        const Settlement& s = list[size_t(index)];
        dvec3 east, north;
        settlementAxes(s.dir, east, north);
        v.slots.push_back({v.centreKm + v.spin.rotate(s.dir) * (p.radiusKm + s.heightKm), v.spin.rotate(east), v.spin.rotate(s.dir), v.spin.rotate(north)});
    }
    farSettlements_->draw(v);
}

SiteView Game::townView(const Town& town, const FrameView& view) const {
    const SiteFrame f = townFrame(town.planet, town.index);
    const Planet& p = system_.planets[size_t(town.planet)];
    const Settlement& s = planets_->terrain(town.planet)->settlements().list()[size_t(town.index)];
    SiteView sv;
    sv.originKm = f.originKm - view.camKm;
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
    // The open country is veiled as the terrain round it is, much less than the streets of a great city.
    sv.hazeKm = 45.0f;
    sv.time = time_;
    sv.gateOpen = 0;
    sv.locks = 0;
    sv.planetRadiusM = (p.radiusKm + s.heightKm) * 1000.0;
    const float lawn[3][3] = {{0.17f, 0.21f, 0.095f}, {0.50f, 0.39f, 0.26f}, {0.72f, 0.76f, 0.80f}};
    const int ground = p.type == PlanetType::Desert ? 1 : (p.type == PlanetType::Ice ? 2 : 0);
    for (int i = 0; i < 3; ++i) sv.lawn[i] = lawn[ground][i];
    auto toTown = [&](const dvec3& posKm) {
        const dvec3 rel = (posKm - f.originKm) * 1000.0;
        return dvec3(dot(rel, f.east), dot(rel, f.up), dot(rel, f.north));
    };
    if (onFoot_ ? shipIsHere() : true) {
        const dvec3 at = onFoot_ ? parked_.posKm : sysKm_;
        const Basis hull = basisFromQuat(onFoot_ ? parked_.rot : rot_);
        sv.shipM = toTown(at);
        sv.shipDir = {dot(hull.fwd, f.east), 0.0, dot(hull.fwd, f.north)};
        sv.shipShadow = day * (1.0 - smoothstep(4.0, 60.0, sv.shipM.y));
    }
    sv.cameraM = toTown(view.camKm);
    return sv;
}

std::vector<std::pair<Game::Town*, SiteView>> Game::settlementViews(const FrameView& view) {
    std::vector<std::pair<Town*, SiteView>> out;
    if (!inSystem_) return out;
    for (Town& t : towns_) {
        if (!t.full || t.planet != nearPlanet_) continue;
        SiteView sv = townView(t, view);
        if (length(sv.originKm) > 25.0) continue;
        const bool primary = t.planet == settlementPlanet_ && t.index == settlementIndex_;
        if (primary) out.insert(out.begin(), {&t, std::move(sv)});
        else out.emplace_back(&t, std::move(sv));
    }
    return out;
}

// The `settlement` scene: the ship hovers by the settlement of the kind asked (--settlement) nearest
// to the gate city, looking at it.
void Game::placeSettlementScene() {
    if (sitePlanet_ < 0) throw std::runtime_error("the planet found has no gate");
    SettlementKind kind = SettlementKind::Village;
    const bool cluster = opt_.settlement == "cluster";   // the place with the most others near it
    if (!cluster && !parseSettlementKind(opt_.settlement.c_str(), kind))
        throw std::runtime_error("unknown settlement kind '" + opt_.settlement + "' (expected hamlet, village, town, city, metropolis or cluster)");
    const Terrain* terrain = planets_->terrain(sitePlanet_);
    const std::vector<Settlement>& list = terrain->settlements().list();
    int best = -1;
    double bestKm = 1e300;
    for (size_t i = 0; i < list.size(); ++i) {
        if (list[i].gate || (!cluster && list[i].kind != kind)) continue;
        double km = length(list[i].dir - terrain->siteDir());
        if (cluster) {
            int others = 0;
            for (size_t j = 0; j < list.size(); ++j) others += j != i && !list[j].gate && length(list[i].dir - list[j].dir) * terrain->radiusKm() < 4.5;
            km -= 100.0 * std::min(others, kTownPool - 1);
        }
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
    dvec3 from = normalize(-north * 0.8 - east * 0.6);
    if (cluster) {
        // From the side away from the others, so that they are in sight behind it.
        dvec3 others(0, 0, 0);
        for (const Settlement& o : list)
            if (!o.gate && length(o.dir - s.dir) * p.radiusKm < 4.5) others = others + turned.rotate(o.dir - s.dir);
        others = others - up * dot(others, up);
        if (length(others) * p.radiusKm > 0.1) from = normalize(others) * -1.0;
    }
    sysKm_ = centre + (from * away + up * high) / 1000.0;
    rot_ = quatLookAt(centre - sysKm_, up);
    lastRot_ = rot_;
    gal_ = system_.starPos + sysKm_ / kLyKm;
    referenceDistanceLy(&nearPlanet_, &altitudeKm_);
    syncCurrentPlanetState();
}

}  // namespace wx
