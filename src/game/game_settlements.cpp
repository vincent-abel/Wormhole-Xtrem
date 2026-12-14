// The settlements of the planet the ship is near, besides its gate city. The few nearest the ship
// are made in full on another thread as it comes within a few kilometres of them, at most kTownPool
// at once, and dropped when it leaves; each is drawn in full while the camera is near it, and dissolves
// into its blocks further off; the one nearest the ship is solid, the one nearest the camera peopled.
// The others near the camera are drawn as blocks with their fields and the roads between them, worked
// out on another thread too; the rest of the planet's as patches of ground, and all of them as lights
// at night.
#include "game/game.h"
#include "core/thread_priority.h"
#include "model/site_dressing.h"
#include "planet/alien_parts.h"

namespace wx {

namespace {
constexpr double kLoadWithinKm = 7.0;     // from the edge of the built area: it is made in full
constexpr double kDropBeyondKm = 9.0;     // and dropped beyond this
constexpr double kLoadBelowKm = 7.0;      // only below this altitude
constexpr double kFullWithinKm = 4.2;     // a town made in full is drawn so when the camera is this near
constexpr double kFullBeyondKm = 5.0;     // and as blocks beyond this (between, as it was), which read better
                                          // where a house is only two or three pixels wide
constexpr double kDissolveSeconds = 1.4;  // from one to the other
constexpr double kPlacesWithinKm = 60.0;  // settlements nearer the camera than this are drawn as blocks,
constexpr double kPatchesFromKm = 55.0;   // and dissolve into patches of ground at about this distance,
constexpr int kPlaces = 64;               // or nearer where there are more of them than this
constexpr int kPlacesKept = 84;           // kept in memory a little longer, while the ship comes and goes
constexpr int kPlacesPerBatch = 6, kRoadsPerBatch = 10;   // worked out in one go on the other thread
constexpr double kCastWithinM = 800.0;    // towns this near the camera throw the sun's shadows
constexpr int kFarWalkers = 600;          // people drawn as small shapes, over all the towns
constexpr double kFarWalkersM = 1600.0;   // as far as they are more than a pixel high

// The ground round a settlement, following the relief closely enough for its fields to lie on it:
// rings of points out to the edge of the fields.
void groundAround(const Terrain& terrain, const Settlement& s, double builtM, SettlementPlace& place) {
    const double outer = std::max(fieldsRadiusM(s.kind), builtGroundM(builtM)) + 60.0, radiusM = terrain.radiusKm() * 1000.0;
    const double flat = std::min(s.flatKm * 1000.0, outer * 0.8);
    constexpr int kRings = 40, kAround = 120;
    const bool dunes = terrain.type() == PlanetType::Desert;
    dvec3 east, north;
    settlementAxes(s.dir, east, north);
    std::vector<PatchVertex>& points = place.ground;
    points.resize(size_t(kRings * kAround));
    std::vector<Terrain::Cover> covers(points.size());
    for (int i = 0; i < kRings; ++i) {
        const double r = i == 0 ? 0.0 : i == 1 ? flat * 0.6 : flat + (outer - flat) * (i - 2) / double(kRings - 3);
        for (int j = 0; j < kAround; ++j) {
            const double a = 2 * kPi * j / kAround;
            const dvec3 dir = normalize(s.dir + (east * std::cos(a) + north * std::sin(a)) * (r / radiusM));
            double water = -1e9;      // none on the levelled ground
            double h = i <= 2 ? s.heightKm : terrain.rawHeight(dir, kMaxOctaves, water);
            if (dunes && i > 2)
                // Over the crests between its own points, which would come up through the fields.
                for (int k = 0; k < 4; ++k) {
                    const double aside = k * kPi / 2, half = 0.5 * (outer - flat) / (kRings - 3), wide = kPi * r / kAround;
                    const dvec3 across = east * -std::sin(a) + north * std::cos(a), out = east * std::cos(a) + north * std::sin(a);
                    h = std::max(h, terrain.rawHeight(normalize(dir + (out * (half * std::cos(aside)) + across * (wide * std::sin(aside))) / radiusM), kMaxOctaves));
                }
            PatchVertex& v = points[size_t(i * kAround + j)];
            v.x = float(r * std::cos(a));
            v.z = float(r * std::sin(a));
            v.y = float((h - s.heightKm) * 1000.0 - r * r / (2.0 * radiusM));
            v.fertile = h < water + 0.0005 ? -1.0f : 1.0f - terrain.cover(dir, h).bare;
            // In a desert the fields go as far as the water of the place does, and dry out into the sand.
            if (dunes && v.fertile > 0) v.fertile *= float(1.0 - smoothstep(0.45, 0.85, r / outer));
        }
    }
    // Nothing is sown on the steep stretches, where the terrain shows its rock.
    for (int i = 2; i + 1 < kRings; ++i)
        for (int j = 0; j < kAround; ++j) {
            auto at = [&](int ring, int k) { const PatchVertex& v = points[size_t(ring * kAround + (k + kAround) % kAround)]; return dvec3(v.x, v.y, v.z); };
            const dvec3 n = normalize(cross(at(i, j + 1) - at(i, j - 1), at(i + 1, j) - at(i - 1, j)));
            float& fertile = points[size_t(i * kAround + j)].fertile;
            if (fertile > 0) fertile *= float(1.0 - smoothstep(0.02, 0.12, 1.0 - std::fabs(n.y)));
        }
    // They thin out towards them over a parcel or so, instead of being cut off along the rock.
    for (int pass = 0; pass < 2; ++pass) {
        const std::vector<PatchVertex> was = points;
        for (int i = 3; i + 1 < kRings; ++i)
            for (int j = 0; j < kAround; ++j) {
                auto at = [&](int ring, int k) { return was[size_t(ring * kAround + (k + kAround) % kAround)].fertile; };
                float& fertile = points[size_t(i * kAround + j)].fertile;
                if (fertile < 0) continue;       // the sea keeps its shore
                float mean = 0;
                for (float f : {at(i - 1, j), at(i + 1, j), at(i, j - 1), at(i, j + 1)}) mean += 0.25f * std::max(f, 0.0f);
                fertile = std::min(fertile, 0.4f * fertile + 0.6f * mean);
            }
    }
    place.groundIndices.reserve(size_t((kRings - 1) * kAround * 6));
    for (int i = 0; i + 1 < kRings; ++i)
        for (int j = 0; j < kAround; ++j) {
            const uint32_t k = uint32_t((j + 1) % kAround), in = uint32_t(i * kAround), out = in + kAround;
            place.groundIndices.insert(place.groundIndices.end(), {in + uint32_t(j), out + uint32_t(j), out + k, in + uint32_t(j), out + k, in + k});
        }
}

// The buildings of a site as blocks, as high as the models some of them are drawn from. The church on the square of an old place, which is what one
// looks for from afar, is its nave and its tower.
std::vector<SettlementBlock> blocksOf(const Site& site, const model::SiteDressing& dressing) {
    std::vector<SettlementBlock> out;
    out.reserve(site.buildings.size() + 1);
    for (size_t i = 0; i < site.buildings.size(); ++i) {
        const Building& b = site.buildings[i];
        const model::DressedBuilding* model = dressing.of(i);
        SettlementBlock block{b.x, b.z, b.halfW, b.halfD, b.height, 0.0f, b.seed, b.yaw};
        block.model = model != nullptr;
        const bool church = site.era == CivilizationEra::Medieval && b.style == 3 && site.state != SettlementState::Ruins && !alienPeople(site.people);
        if (site.people == People::Vessik) {
            // Crystals: a spire for the upper half.
            block.halfW = block.halfD = std::min(b.halfW, b.halfD) * 0.55f;
            block.height = b.height * 0.5f;
            block.spire = b.height * 0.5f;
        }
        if (church && model) {
            // The tower over the front, which faces the square, half of it a spire of stone.
            const float narrow = std::min(b.halfW, b.halfD), half = narrow * 0.46f, front = b.halfD - half;
            SettlementBlock tower = block;
            tower.x = b.x - front * std::sin(b.yaw);
            tower.z = b.z + front * std::cos(b.yaw);
            tower.halfW = tower.halfD = half;
            tower.height = model->top * 0.56f;
            tower.spire = model->top * 0.44f;
            out.push_back(tower);
            block.height = model->top * 0.26f;
            block.halfW = narrow * 0.8f;
        } else if (model) {
            // Its walls, under the roof the block gets.
            block.height = std::max(model->top - 0.8f * std::min(b.halfW, b.halfD), 0.5f * model->top);
        } else if (church) {
            const float half = std::min(b.halfW, b.halfD) * 0.4f, back = b.halfD * 0.9f - half;
            SettlementBlock tower = block;
            tower.x = b.x + back * std::sin(b.yaw);
            tower.z = b.z - back * std::cos(b.yaw);
            tower.halfW = tower.halfD = half;
            tower.height = b.height * 0.86f;
            tower.spire = b.height * 0.14f + 14.0f;
            out.push_back(tower);
            block.height = b.height * 0.42f;
            block.halfW *= 0.62f;
        }
        out.push_back(block);
    }
    return out;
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
    return civilizationProfile(system_.planets[size_t(planet)], civ.era, state, civ.people);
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
            town.madeAt = time_;
            town.renderer = std::move(townPool_.back());
            townPool_.pop_back();
            town.renderer->setSite(*load.mesh);
            town.site = std::move(load.site);
            town.dressing = std::move(load.dressing);
            town.solid = std::move(load.solid);
            towns_.push_back(std::move(town));
        }
        loadingPlanet_ = loadingIndex_ = -1;
    }
    auto dropTown = [&](size_t i) {
        townPool_.push_back(std::move(towns_[i].renderer));
        towns_.erase(towns_.begin() + std::ptrdiff_t(i));
    };
    const Terrain* terrain = inSystem_ && nearPlanet_ >= 0 && planets_ ? planets_->terrain(nearPlanet_) : nullptr;
    if (!terrain || !terrain->solid() || terrain->settlements().empty()) {
        while (!towns_.empty()) dropTown(towns_.size() - 1);
        settlementPlanet_ = settlementIndex_ = -1;
        placesNear_.clear();
        bridges_.clear();
        placesPlanet_ = -1;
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
    // Each dissolves between its blocks and itself as the camera comes and goes; at once if
    // the clock has not moved since it was made, as at the start of a scene.
    const dvec3 camKm = sysKm_ + cameraOffsetKm_;
    const double passed = std::clamp(time_ - dissolveTime_, 0.0, 0.2);
    dissolveTime_ = time_;
    const Town* peopled = nullptr;
    double peopledKm = 1e300;
    for (Town& t : towns_) {
        const double km = std::max(0.0, length(camKm - townFrame(t.planet, t.index).originKm) - double(t.site.cityRadius) / 1000.0);
        t.full = t.full ? km < kFullBeyondKm : km < kFullWithinKm;
        const double step = t.madeAt < time_ ? passed / kDissolveSeconds : 1.0;
        t.shown = std::clamp(t.shown + (t.full ? step : -step), 0.0, 1.0);
        if (km < peopledKm) {
            peopledKm = km;
            peopled = &t;
        }
    }
    if (peopled && townCrowd_ && (crowdPlanet_ != peopled->planet || crowdIndex_ != peopled->index)) {
        townCrowd_->setSite(peopled->site, peopled->dressing);
        crowdPlanet_ = peopled->planet;
        crowdIndex_ = peopled->index;
    }
    updatePlaces(*terrain, civ);
}

// The settlements drawn as blocks, with their fields and their roads: the nearest to the camera.
void Game::updatePlaces(const Terrain& terrain, const CivilizationProfile& civ) {
    if (!farSettlements_) return;
    const Planet& p = system_.planets[size_t(nearPlanet_)];
    const SettlementMap& map = terrain.settlements();
    const std::vector<Settlement>& list = map.list();
    const uint64_t key = hashCombine(p.seed, uint64_t(civ.era), uint64_t(civ.state), uint64_t(civ.people), 0x4C49474Bull);
    if (farSettlements_->planetKey() != key) {
        farSettlements_->setPlanet(key, list, p.radiusKm, civ.era, civ.state, civ.people);
        farSettlements_->setFields(p.type != PlanetType::Ice && civ.state != SettlementState::Ruins);
        patchesKm_ = 0;
        placesTime_ = -1e9;
    }
    updateFarLights(key, civ);
    // Those worked out on the other thread, if they are still of this planet.
    if (placesLoading_.valid() && placesLoading_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        const PlacesLoad load = placesLoading_.get();
        if (load.key == key) {
            WX_TRACE("places-upload");
            for (const auto& [id, place] : load.places) farSettlements_->addPlace(id, place);
            for (const auto& [id, road] : load.roads) farSettlements_->addRoad(id, road);
        }
        placesTime_ = -1e9;
    }
    const dvec3 cam = spin(nearPlanet_).conjugate().rotate(sysKm_ + cameraOffsetKm_ - p.posKm);
    auto awayKm = [&](int i) { return length(cam - list[size_t(i)].dir * (p.radiusKm + list[size_t(i)].heightKm)); };
    if (time_ - placesTime_ > 0.5 || time_ < placesTime_ || placesPlanet_ != nearPlanet_) {
        placesTime_ = time_;
        placesPlanet_ = nearPlanet_;
        std::vector<std::pair<double, int>> near;
        for (size_t i = 0; i < list.size(); ++i) {
            if (list[i].gate) continue;
            const double km = awayKm(int(i));
            if (km < kPlacesWithinKm * 1.1) near.emplace_back(km, int(i));
        }
        std::sort(near.begin(), near.end());
        if (near.size() > size_t(kPlacesKept)) near.resize(size_t(kPlacesKept));
        placesNear_.clear();
        for (const auto& [km, i] : near) placesNear_.push_back(i);
        std::unordered_set<int> keptPlaces(placesNear_.begin(), placesNear_.end()), keptRoads;
        for (int i : placesNear_)
            for (uint32_t link : map.roadsOf(size_t(i))) keptRoads.insert(int(link));
        updateBridges(map, civ, key, cam, spin(nearPlanet_).conjugate().rotate(sysKm_ - p.posKm));
        farSettlements_->keep([&](int id) { return keptPlaces.count(id) > 0; }, [&](int id) { return keptRoads.count(id) > 0; });
    }
    // The patches of ground stand in for every place further than the first that is not drawn as blocks.
    double reach = kPatchesFromKm;
    std::vector<int> missing;
    std::vector<int> roads;
    for (size_t k = 0; k < placesNear_.size(); ++k) {
        const int i = placesNear_[k];
        const double km = awayKm(i);
        if (k >= size_t(kPlaces)) {
            reach = std::min(reach, km);
            break;
        }
        if (km > kPlacesWithinKm) break;
        if (!farSettlements_->hasPlace(i)) {
            reach = std::min(reach, km);
            if (missing.size() < size_t(kPlacesPerBatch)) missing.push_back(i);
        }
        for (uint32_t link : map.roadsOf(size_t(i)))
            if (roads.size() < size_t(kRoadsPerBatch) && !farSettlements_->hasRoad(int(link)) && std::find(roads.begin(), roads.end(), int(link)) == roads.end())
                roads.push_back(int(link));
    }
    const double passed = std::clamp(time_ - patchesTime_, 0.0, 0.1);
    patchesKm_ = reach < patchesKm_ || time_ <= patchesTime_ ? reach : patchesKm_ + (reach - patchesKm_) * (1.0 - std::exp(-passed * 2.0));
    patchesTime_ = time_;

    settlementsPending_ = settlementsPending_ || !missing.empty() || !roads.empty();
    if ((missing.empty() && roads.empty()) || placesLoading_.valid()) return;
    std::vector<std::pair<int, std::pair<CivilizationProfile, SiteShape>>> jobs;
    for (int i : missing) jobs.push_back({i, {settlementCivilization(nearPlanet_, list[size_t(i)]), settlementShape(nearPlanet_, list[size_t(i)], false)}});
    // A copy of the terrain: the planet may be left before this is done. It shares the plan.
    placesLoading_ = std::async(std::launch::async, [key, planet = p, land = Terrain(terrain), jobs = std::move(jobs), roads = std::move(roads), catalog = &models_] {
        PlacesLoad load;
        load.key = key;
        const SettlementMap& plan = land.settlements();
        for (const auto& [i, made] : jobs) {
            const auto& [here, shape] = made;
            const Settlement& s = plan.list()[size_t(i)];
            const Site site = generateSite(planet, &here, &shape);
            SettlementPlace place;
            place.seed = groundSeed(s.seed);
            place.kind = s.kind;
            place.builtM = float(builtGroundM(double(shape.radiusM)));
            place.exitCount = s.exitCount;
            place.joined = s.joined;
            std::copy(s.exits, s.exits + kMaxExits, place.exits);
            land.color(s.dir, s.heightKm, 0.0, place.soil);
            place.mapLanes(site.lanes);
            // The streets of the newer quarters, or of the whole of a city without an old core.
            const bool grown = !site.lanes.empty() && site.organicRadius > site.cityRadius * 0.8f;
            if (s.kind >= SettlementKind::Town && !grown && site.block >= 40.0f) {
                place.gridM = site.block;
                place.gridFromM = site.lanes.empty() ? 0.0f : site.organicRadius * 1.1f;
            }
            place.blocks = blocksOf(site, model::dressSite(site, *catalog));
            for (const AlienLight& l : alienLights(site)) place.lights.push_back({l.x, l.z, {l.rgb[0], l.rgb[1], l.rgb[2]}});
            groundAround(land, s, double(shape.radiusM), place);
            load.places.emplace_back(i, std::move(place));
        }
        for (int link : roads) load.roads.emplace_back(link, roadRibbon(plan.road(size_t(link)), land));
        return load;
    });
}

// The lights of the settlements of another people from afar: each where its streets are lit, from the
// layout of its own lights rather than from points at random. Worked out on another thread for the
// whole planet (some seconds of work for a couple of thousand places), the gate city from its site.
void Game::updateFarLights(uint64_t key, const CivilizationProfile& civ) {
    if (farLightsLoading_.valid() && farLightsLoading_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        const FarLightsLoad load = farLightsLoading_.get();
        if (load.key == key && load.complete) {
            WX_TRACE("far-lights-upload");
            for (const auto& [id, lights] : load.lights) farSettlements_->setFarLights(id, lights);
        }
    }
    if (farLightsKey_ == key) return;
    // Another planet: what is being worked out for the last one is of no use. It is stopped (the
    // destructor stops it the same way), and worked out again from the start should the ship come back
    // before it has ended: what it leaves is only part of the lights.
    if (farLightsCancel_) farLightsCancel_->store(true);
    farLightsKey_ = 0;
    if (farLightsLoading_.valid()) return;
    WX_TRACE("far-lights-start");
    farLightsKey_ = key;
    if (!alienPeople(civ.people) || civ.state == SettlementState::Ruins || civ.state == SettlementState::Wild || civ.era == CivilizationEra::None) return;
    const std::vector<Settlement>& list = planets_->terrain(nearPlanet_)->settlements().list();
    std::vector<std::pair<int, std::pair<CivilizationProfile, SiteShape>>> jobs;
    std::optional<std::pair<int, Site>> gate;
    for (size_t i = 0; i < list.size(); ++i) {
        if (!list[i].gate) jobs.push_back({int(i), {settlementCivilization(nearPlanet_, list[i]), settlementShape(nearPlanet_, list[i], false)}});
        else if (nearPlanet_ == sitePlanet_) gate.emplace(int(i), site_);
    }
    farLightsCancel_ = std::make_shared<std::atomic<bool>>(false);
    farLightsLoading_ = std::async(std::launch::async, [key, planet = system_.planets[size_t(nearPlanet_)], jobs = std::move(jobs), gate = std::move(gate),
                                                        cancel = farLightsCancel_] {
        // Seconds of one core, wanted only some time later: the chunks of the terrain go first.
        LowThreadPriority low;
        FarLightsLoad load;
        load.key = key;
        auto keep = [&](int id, const Site& site) {
            std::vector<SettlementPlace::Light> lights;
            for (const AlienLight& l : alienLights(site)) lights.push_back({l.x, l.z, {l.rgb[0], l.rgb[1], l.rgb[2]}});
            if (!lights.empty()) load.lights.emplace_back(id, std::move(lights));
        };
        if (gate) keep(gate->first, gate->second);
        for (const auto& [i, made] : jobs) {
            if (cancel->load()) return load;
            keep(i, generateSite(planet, &made.first, &made.second));
        }
        load.complete = true;
        return load;
    });
}

// The people of the towns drawn in full who are too far from the camera to be drawn as figures, or who
// are not in the town whose figures are: the nearest towns first.
void Game::addFarWalkers(SettlementView& v, const FrameView& view) const {
    std::vector<std::pair<double, const Town*>> order;
    for (const Town& t : towns_) {
        if (t.planet != nearPlanet_ || t.shown < 1.0) continue;
        const double away = length(townFrame(t.planet, t.index).originKm - view.camKm) * 1000.0 - double(t.site.cityRadius);
        if (away < kFarWalkersM) order.emplace_back(away, &t);
    }
    std::sort(order.begin(), order.end());
    for (const auto& [away, t] : order) {
        const SiteFrame f = townFrame(t->planet, t->index);
        const dvec3 origin = f.originKm - view.camKm;
        const bool figures = t->planet == crowdPlanet_ && t->index == crowdIndex_;
        v.walkersUp = t == order.front().second ? f.up : v.walkersUp;
        for (const Walker& w : t->site.walkers) {
            if (v.walkers.size() >= size_t(kFarWalkers)) return;
            const WalkerState at = walkerState(w, time_);
            const double sag = (double(at.x) * at.x + double(at.z) * at.z) / (2.0 * system_.planets[size_t(t->planet)].radiusKm * 1000.0);
            const dvec3 rel = origin + (f.east * at.x - f.up * sag + f.north * at.z) / 1000.0;
            const double dist = length(rel) * 1000.0;
            if (dist > kFarWalkersM || (figures && dist < CrowdRenderer::kFiguresWithinM)) continue;
            v.walkers.push_back({float(rel.x), float(rel.y), float(rel.z), float(w.seed % 4096) / 4096.0f});
        }
    }
}

std::optional<SettlementView> Game::settlementView(const FrameView& view) const {
    if (!farSettlements_ || !inSystem_ || nearPlanet_ < 0 || nearPlanet_ != placesPlanet_) return std::nullopt;
    const Planet& p = system_.planets[size_t(nearPlanet_)];
    const std::vector<Settlement>& list = planets_->terrain(nearPlanet_)->settlements().list();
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
    v.time = view.time;
    v.cloudSeed = p.seed;
    v.clouds = p.type == PlanetType::Terran || p.type == PlanetType::Ocean;
    v.farKm = std::max(patchesKm_, 0.05);
    v.gateFarKm = kSiteWithinKm * 0.94;
    for (int index : placesNear_) {
        if (!farSettlements_->hasPlace(index)) continue;
        const Settlement& s = list[size_t(index)];
        dvec3 east, north;
        settlementAxes(s.dir, east, north);
        double full = 0;
        for (const Town& t : towns_)
            if (t.planet == nearPlanet_ && t.index == index) full = t.shown;
        v.places.push_back({index, v.centreKm + v.spin.rotate(s.dir) * (p.radiusKm + s.heightKm), v.spin.rotate(east), v.spin.rotate(s.dir), v.spin.rotate(north), full});
    }
    addFarWalkers(v, view);
    const CivilizationProfile civ = planetCivilization(nearPlanet_);
    v.era = civ.era;
    v.ruins = civ.state == SettlementState::Ruins;
    return v;
}

void Game::drawSettlements(const SettlementView& view) {
    WX_TRACE("settlements");
    farSettlements_->draw(view);
    bridgeRenderer_->draw(view);       // over the line of their roads
}

bool Game::castsShadows(const Town& town, const SiteView& view) const {
    return length(view.originKm) * 1000.0 - double(town.site.cityRadius) < kCastWithinM;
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
    sv.hazeKm = float(p.radiusKm * 0.014 / 0.22);
    sv.fade = town.shown;
    sv.lampPeople = int(town.site.people);
    sv.time = time_;
    sv.gateOpen = 0;
    sv.locks = 0;
    sv.planetRadiusM = (p.radiusKm + s.heightKm) * 1000.0;
    const float lawn[3][3] = {{0.17f, 0.21f, 0.095f}, {0.50f, 0.39f, 0.26f}, {0.72f, 0.76f, 0.80f}};
    const int ground = p.type == PlanetType::Desert ? 1 : (p.type == PlanetType::Ice ? 2 : 0);
    for (int i = 0; i < 3; ++i) sv.lawn[i] = lawn[ground][i];
    // Thin on stony ground, whose colour shows through it.
    const Terrain* land = planets_->terrain(town.planet);
    Terrain::Cover cover;
    float soil[3];
    land->color(s.dir, s.heightKm, 0.0, soil, cover);
    for (int i = 0; i < 3; ++i) sv.lawn[i] = lerp(sv.lawn[i], soil[i], 0.25f + 0.5f * cover.bare);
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
        sv.shipHere = true;
    }
    sv.cameraM = toTown(view.camKm);
    return sv;
}

std::vector<std::pair<Game::Town*, SiteView>> Game::settlementViews(const FrameView& view) {
    std::vector<std::pair<Town*, SiteView>> out;
    if (!inSystem_) return out;
    for (Town& t : towns_) {
        if (t.shown <= 0.0 || t.planet != nearPlanet_) continue;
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
    if (opt_.settlement == "bridge" || opt_.settlement == "bridge-foot" || opt_.settlement == "bridge-call")
        return placeBridgeScene(opt_.settlement != "bridge", opt_.settlement == "bridge-call");
    if (opt_.settlement == "shore") return placeShoreScene();
    SettlementKind kind = SettlementKind::Village;
    const bool cluster = opt_.settlement == "cluster";   // the place with the most others near it
    const bool gateCity = opt_.settlement == "gate";
    if (!cluster && !gateCity && !parseSettlementKind(opt_.settlement.c_str(), kind))
        throw std::runtime_error("unknown settlement kind '" + opt_.settlement + "' (expected hamlet, village, town, city, metropolis, cluster, gate, bridge, bridge-foot, bridge-call or shore)");
    const Terrain* terrain = planets_->terrain(sitePlanet_);
    const std::vector<Settlement>& list = terrain->settlements().list();
    int best = -1;
    double bestKm = 1e300;
    for (size_t i = 0; i < list.size(); ++i) {
        if (list[i].gate != gateCity || (!cluster && !gateCity && list[i].kind != kind)) continue;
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

// The `settlement` scene by the water: the ship hovers low past the edge of the water a settlement looks
// down on, the one that stands nearest to water (the larger the better), a kilometre from it
// (or --settlement-view), facing it across the water, where the lamps along its edge are mirrored at night.
void Game::placeShoreScene() {
    const Terrain* terrain = planets_->terrain(sitePlanet_);
    const std::vector<Settlement>& list = terrain->settlements().list();
    const double radiusKm = terrain->radiusKm();
    constexpr int kBearings = 16;
    int best = -1, bestBearing = 0;
    double bestShoreM = 0, bestScore = 1e300;
    for (size_t i = 0; i < list.size(); ++i) {
        const Settlement& s = list[i];
        // The one whose edge is nearest to water, a larger place counting as a few hundred metres nearer.
        if (s.gate) continue;
        const double bonusM = 250.0 * double(int(s.kind));
        dvec3 east, north;
        settlementAxes(s.dir, east, north);
        for (int k = 0; k < kBearings; ++k) {
            const double angle = k * 2.0 * kPi / kBearings;
            auto wet = [&](double metres) {
                double water = 0;
                const dvec3 dir = normalize(s.dir + (east * std::cos(angle) + north * std::sin(angle)) * (metres / (radiusKm * 1000.0)));
                return terrain->rawHeight(dir, 14, water) < water;
            };
            // Within reach of its lamps (ShoreLights).
            for (double m = 0.0; m <= 1500.0 && m - bonusM < bestScore; m += m < 200.0 ? 25.0 : 60.0)
                if (wet(double(s.radiusM) + m)) {
                    best = int(i);
                    bestBearing = k;
                    bestShoreM = m;
                    bestScore = m - bonusM;
                    break;
                }
        }
    }
    if (best < 0) throw std::runtime_error("the city world found has no settlement by the water");
    const Settlement& s = list[size_t(best)];
    const Planet& p = system_.planets[size_t(sitePlanet_)];
    nearPlanet_ = sitePlanet_;
    const Quat turned = spin(sitePlanet_);
    dvec3 east, north;
    settlementAxes(s.dir, east, north);
    // Past the near edge of the water, a kilometre from the place at least.
    const double angle = bestBearing * 2.0 * kPi / kBearings;
    const double away = opt_.settlementViewM > 0 ? opt_.settlementViewM : std::max(1000.0, double(s.radiusM) + bestShoreM + 250.0);
    const dvec3 bodyDir = normalize(s.dir + (east * std::cos(angle) + north * std::sin(angle)) * (away / (radiusKm * 1000.0)));
    double water = 0;
    const double ground = std::max(terrain->rawHeight(bodyDir, 14, water), water);
    const double high = opt_.settlementViewHeightM > 0 ? opt_.settlementViewHeightM : 25.0;
    sysKm_ = p.posKm + turned.rotate(bodyDir) * (radiusKm + ground + high / 1000.0);
    const dvec3 centre = p.posKm + turned.rotate(s.dir) * (radiusKm + s.heightKm);
    const dvec3 up = turned.rotate(bodyDir);
    rot_ = quatLookAt(centre - sysKm_, up);
    lastRot_ = rot_;
    gal_ = system_.starPos + sysKm_ / kLyKm;
    referenceDistanceLy(&nearPlanet_, &altitudeKm_);
    syncCurrentPlanetState();
}

}  // namespace wx
