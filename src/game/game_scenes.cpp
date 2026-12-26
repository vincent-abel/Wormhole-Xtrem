// The scenes chosen on the command line and the guided tour.
#include "game/game.h"

namespace wx {

// How good a gate world looks to a visitor, from 1 to 3: does the sun climb well above the gate in
// the course of its day, and is the sky blue?
int Game::gateWorldAppeal(const Planet& p) {
    const Terrain there(p);
    double lowest, highest;
    sunHeightRange(p, there.siteDir(), lowest, highest);
    if (highest < 0.5) return 1;
    return p.type == PlanetType::Terran || p.type == PlanetType::Ocean ? 3 : 2;
}

// Finds, near the default starting point, a star with the planet the scenes need: the type asked with
// --planet, or else a landable planet with an atmosphere (a terran one if possible).
// The stellar black hole nearest to the starting point, for the stellarhole scene; with `activeOnly`,
// the nearest one that blows jets, for the activehole scene.
bool Game::findStellarHole(StarHit& hit, bool activeOnly) const {
    const dvec3 from = startPosition();
    const CellKey center = Galaxy::cellAt(2, from);
    double best = 1e300;
    for (int dx = -6; dx <= 6; ++dx)
        for (int dy = -1; dy <= 1; ++dy)
            for (int dz = -6; dz <= 6; ++dz) {
                const CellKey key{2, center.x + dx, center.y + dy, center.z + dz};
                const std::vector<Star> cell = galaxy_->generateCell(key);
                for (uint32_t i = 0; i < cell.size(); ++i) {
                    const StarId id{key, i};
                    if (galaxy_->isCentralBlackHole(id)) continue;
                    const StarInfo info = galaxy_->describe(id, cell[i]);
                    if (info.cls != StarClass::BlackHole || (activeOnly && !holeModel(id, info.mass).jets)) continue;
                    const dvec3 pos = Galaxy::starPosition(key, cell[i]);
                    if (length(pos - from) < best) {
                        best = length(pos - from);
                        hit = {id, cell[i], pos, 0.0, 0.0};
                    }
                }
            }
    return best < 1e300;
}

bool Game::findDemoSystem(StarHit& hit, int& planetIndex) const {
    static const char* const names[] = {"lava", "barren", "desert", "terran", "ocean", "ice", "gas", "icegiant"};
    const bool wantNight = opt_.planetType == "nightcity";
    const bool wantCity = opt_.planetType == "city" || wantNight, wantGate = opt_.planetType == "gate";
    const bool wantRings = opt_.planetType == "ringed";
    // A planet of the Solar System, by its name.
    static const char* const solar[] = {"mercury", "venus", "earth", "mars", "jupiter", "saturn", "uranus", "neptune"};
    for (int i = 0; i < 8; ++i)
        if (opt_.planetType == solar[i] && galaxy_->params().isMilkyWay) {
            const std::vector<Star> sol = galaxy_->generateCell(kSolCell);
            if (sol.empty()) return false;
            hit = {kSolStarId, sol[0], Galaxy::starPosition(kSolCell, sol[0]), 0.0, 0.0};
            planetIndex = i;
            return true;
        }
    int wanted = wantCity || wantGate || wantRings ? 100 : -1;
    for (int i = 0; i < 8; ++i)
        if (opt_.planetType == names[i]) wanted = i;
    if (!opt_.planetType.empty() && wanted < 0)
        throw std::runtime_error("unknown planet type '" + opt_.planetType + "' (expected lava, barren, desert, terran, ocean, ice, gas, icegiant, ringed, city, nightcity, gate, or in the Milky Way a planet of the Solar System by its name, mercury to neptune)");
    const CellKey center = Galaxy::cellAt(1, startPosition());
    // Gates stand only on a world of the first star of a cell, so those are looked for further away.
    // So are the settlements, which the `settlement` scene shows round the gate city of a world.
    const bool settled = wanted >= 0 && wanted < 8 && opt_.scene == "settlement";
    const bool site = wantCity || wantGate || settled;
    const int reach = settled ? 24 : site ? 8 : (wanted >= 0 ? 4 : 1);
    int bestRank = 0;
    for (int dx = -reach; dx <= reach; ++dx)
        for (int dz = -reach; dz <= reach; ++dz) {
            CellKey key{1, center.x + dx, center.y, center.z + dz};
            auto cell = galaxy_->generateCell(key);
            for (uint32_t i = 0; i < (site ? std::min<uint32_t>(1, uint32_t(cell.size())) : uint32_t(cell.size())); ++i) {
                StarSystem sys = generateSystem(*galaxy_, {key, i}, cell[i]);
                for (const Planet& p : sys.planets) {
                    int rank = p.type == PlanetType::Terran ? 3 : (isLandable(p.type) && p.atmosphere ? 2 : (isLandable(p.type) ? 1 : 0));
                    if (wanted >= 0) rank = int(p.type) == wanted && (p.city || !settled) ? 3 : 0;
                    // Any city will do, but one in daylight is the better sight, and best under a blue sky.
                    if (wantCity) rank = p.city ? gateWorldAppeal(p) : 0;
                    // A city in the dark: one where night falls. The scene then starts at night.
                    if (wantNight) {
                        double lowest = 1.0, highest = 1.0;
                        if (p.city) sunHeightRange(p, Terrain(p).siteDir(), lowest, highest);
                        rank = p.city && lowest < -0.3 ? 3 : 0;
                    }
                    if (wantGate) rank = p.gate && !p.city ? 3 : 0;
                    // Broad bright rings are the finest sight, then any rings.
                    if (wantRings) rank = p.rings.style == RingStyle::Icy ? 3 : p.rings.present() ? 2 : 0;
                    if (rank > bestRank) {
                        bestRank = rank;
                        hit = {{key, i}, cell[i], sys.starPos, 0.0, 0.0};
                        planetIndex = p.index;
                    }
                }
                if (bestRank == 3) return true;
            }
        }
    return bestRank > 0;
}

// Where a planet of the current system is landed on: on a gate world the plaza, a little south-east
// of the gate; elsewhere the planet's vista (Terrain::vista), a valley at the foot of its heights.
dvec3 Game::landingDirection(int planetIndex) const {
    const Planet& p = system_.planets[size_t(planetIndex)];
    const SpunTerrain terrain = planets_->ground(planetIndex);
    if (terrain->hasSite()) return normalize(terrain->siteDir() + (terrain->siteEast() * 0.024 - terrain->siteNorth() * 0.046) / p.radiusKm);
    return terrain->fromBody(terrain->body().vista().dir);
}

// Attitude of a ship standing at that point: looking along the ground, the sun off to one side.
Quat Game::groundView(int planetIndex, const dvec3& dir) const {
    const dvec3 sunDir = normalize(-system_.planets[size_t(planetIndex)].posKm);
    const dvec3 toSun = normalize(sunDir - dir * dot(sunDir, dir));
    const dvec3 east = normalize(cross(dir, toSun));
    return quatLookAt(normalize(toSun * 0.75 + east * 0.66 - dir * 0.04), dir);
}

// Attitude of the ship when the demonstration lands it. On a gate world it stands with the gate on
// its right, the side the pilot steps out on, so that the way to the console is clear; elsewhere it
// faces the heights of the vista.
Quat Game::landingView(int planetIndex, const dvec3& dir) const {
    const SpunTerrain terrain = planets_->ground(planetIndex);
    if (!terrain->hasSite()) {
        // Towards the heights of the vista.
        const Terrain::Vista v = terrain->body().vista();
        if (length(terrain->fromBody(v.dir) - dir) * terrain->radiusKm() > 1.0) return groundView(planetIndex, dir);
        return quatLookAt(terrain->fromBody(v.toward), dir);
    }
    const dvec3 toGate = terrain->siteDir() - dir * dot(terrain->siteDir(), dir);
    if (length(toGate) < 1e-9) return groundView(planetIndex, dir);
    return quatLookAt(cross(dir, normalize(toGate)), dir);
}

// The demonstration flight, one step per frame.
void Game::updateTour(double dt) {
    tourTime_ += dt;
    switch (tour_) {
        case Tour::Off:
        case Tour::Done: break;
        case Tour::FootStart:
            if (tourTime_ > 2.5 && leavingShip_ <= 0) { tour_ = Tour::FootToConsole; tourTime_ = 0; }
            break;
        case Tour::FootToConsole:
        case Tour::FootThrough:
        case Tour::FootArrived: {
            // Walk towards a point of the site, turning to face it.
            const SiteFrame f = siteFrame();
            const dvec3 here = toSiteM(sysKm_);
            // To the gate, the way goes round the console, which is solid.
            const dvec3 throughM = here.z < -kConsoleDistanceM + 0.6 ? dvec3(2.6, 0, -kConsoleDistanceM + 1.4) : dvec3(0, 0, 3.0);
            const dvec3 goalM = tour_ == Tour::FootToConsole ? dvec3(0, 0, -kConsoleDistanceM - 2.2)
                              : tour_ == Tour::FootThrough ? throughM : dvec3(-9.0, 0, -34.0);
            dvec3 to(goalM.x - here.x, 0, goalM.z - here.z);
            const double left = length(to);
            if (left > 0.4) {
                const dvec3 wish = normalize(f.east * to.x + f.north * to.z);
                footHeading_ = normalize(footHeading_ + (wish - footHeading_) * std::min(1.0, 3.5 * dt));
                // A brisk pace across the plaza, a slower one for the last steps.
                const double pace = kWalkMS * (left > 22.0 ? 1.5 : 0.75);
                sysKm_ += footHeading_ * (std::min(pace * dt, left) / 1000.0);
            } else if (tour_ == Tour::FootToConsole) {
                // The address is composed once the eyes are on the ring.
                if (tourLookAtGate(dt) && tourTime_ > 1.0 && tourDestination(tourAddress_)) {
                    dialUi_ = true;
                    gate_.clearDialled();
                    tour_ = Tour::FootDial;
                    tourTime_ = 0;
                }
            } else if (tour_ == Tour::FootArrived) {
                // Turn round for a last look at the gate.
                const dvec3 back = normalize(f.north * 0.95 + f.east * 0.3);
                footHeading_ = normalize(footHeading_ + (back - footHeading_) * std::min(1.0, 2.0 * dt));
                footPitch_ += (0.12 - footPitch_) * std::min(1.0, 1.5 * dt);
                if (tourTime_ > 14.0) { tour_ = Tour::Done; tourTime_ = 0; }
            }
            if (tour_ == Tour::FootThrough && !(system_.id == tourStar_.id)) { tour_ = Tour::FootArrived; tourTime_ = 0; }
            break;
        }
        case Tour::FootDial:
            tourLookAtGate(dt);
            // One symbol every half second, as a player would.
            if (tourTime_ > 0.5 && dialUi_) {
                dialSymbol(tourAddress_.symbol[gate_.dialled().size()]);
                tourTime_ = 0;
            }
            if (!dialUi_) { tour_ = Tour::FootWait; tourTime_ = 0; }
            break;
        case Tour::FootWait:
            tourLookAtGate(dt);
            // The eruption is watched from the console, then the pool for a moment once it is at rest.
            if (gate_.state() == GateRing::State::Open && gate_.open() > 0.95 && gate_.age() > 5.0) {
                tourStar_.id = system_.id;      // remembered, to notice the arrival on another world
                tour_ = Tour::FootThrough;
                tourTime_ = 0;
            }
            break;
        case Tour::Start:
            if (tourTime_ > 2.0) {
                Target t;
                t.kind = Target::Kind::Star;
                t.star = tourStar_;
                t.name = galaxy_->starName(tourStar_.id);
                target_ = t;
                startJump();
                tour_ = Tour::ToStar;
            }
            break;
        case Tour::ToStar:
            if (hyperdrive_.phase() == Drive::Normal && inSystem_) { tour_ = Tour::AtStar; tourTime_ = 0; }
            break;
        case Tour::AtStar:
            if (tourTime_ > 2.5) {
                Target t;
                t.kind = Target::Kind::Planet;
                t.planetIndex = tourPlanet_;
                t.name = system_.planets[size_t(tourPlanet_)].name;
                target_ = t;
                startJump();
                tour_ = Tour::ToPlanet;
            }
            break;
        case Tour::ToPlanet:
            if (hyperdrive_.phase() == Drive::Normal) { tour_ = Tour::AtPlanet; tourTime_ = 0; }
            break;
        case Tour::AtPlanet:
            if (tourTime_ > 2.0) {
                const Planet& p = system_.planets[size_t(tourPlanet_)];
                tourStartDir_ = normalize(sysKm_ - p.posKm);
                tourStartAltKm_ = length(sysKm_ - p.posKm) - p.radiusKm;
                tourEndDir_ = landingDirection(tourPlanet_);
                target_.reset();
                tour_ = Tour::Descent;
                tourTime_ = 0;
            }
            break;
        case Tour::Descent: {
            const Planet& p = system_.planets[size_t(tourPlanet_)];
            const double u = std::min(tourTime_ / kDescentSeconds, 1.0);
            // The altitude shrinks by the same factor every second, while the ship slides round the
            // planet towards the landing point.
            const double alt = tourStartAltKm_ * std::pow(kEyeHeightKm / tourStartAltKm_, smoothstep(0.0, 1.0, u));
            // It is over the landing ground by mid-course, then glides to it, three metres forward for
            // one down, so that the place comes into sight ahead and grows.
            const double slide = smoothstep(0.0, 0.5, u);
            const Basis landing = basisFromQuat(landingView(tourPlanet_, tourEndDir_));
            const double glideKm = 3.0 * std::min(alt, 6.0) * slide;
            const dvec3 dir = normalize(tourStartDir_ * (1.0 - slide) + tourEndDir_ * slide - landing.fwd * (glideKm / p.radiusKm));
            const double ground = planets_->ground(tourPlanet_)->surfaceHeight(dir);
            // Over a city the glide stays above every roof between the ship and its landing ground: it
            // comes down in steps, each tower once passed.
            double clearKm = 0.0;
            if (sitePlanet_ == tourPlanet_ && slide > 0.97 && glideKm < 3.0) {
                const SiteFrame f = siteFrame();
                const dvec3 spot = toSiteM(p.posKm + tourEndDir_ * (p.radiusKm + ground));
                const double fx = dot(landing.fwd, f.east), fz = dot(landing.fwd, f.north);
                // Only the roofs it still has to pass over count: none behind the start of what is left of the glide.
                for (double back = 0.0; back <= glideKm * 1000.0 + 8.0; back += 8.0) {
                    const double roof = solid_.highestWithin(spot.x - fx * back, spot.z - fz * back, 27.0);
                    if (roof > 0) clearKm = std::max(clearKm, (roof + 14.0) / 1000.0);
                }
            }
            tourClearKm_ = clearKm > tourClearKm_ ? clearKm : tourClearKm_ + (clearKm - tourClearKm_) * std::min(1.0, 1.6 * dt);
            sysKm_ = p.posKm + dir * (p.radiusKm + ground + std::max(alt, tourClearKm_));
            gal_ = system_.starPos + sysKm_ / kLyKm;
            // Nose down from orbit, level with the horizon near the ground.
            const double level = 1.0 - smoothstep(std::log10(4.0), std::log10(2500.0), std::log10(std::max(alt, 1e-3)));
            // The heading it will stand on, carried to where it is now.
            const dvec3 ahead = normalize(landing.fwd - dir * dot(landing.fwd, dir));
            const dvec3 fwd = normalize(-dir * (1.0 - level) + ahead * level);
            const dvec3 up = normalize(ahead * (1.0 - level) + dir * level);
            rot_ = quatLookAt(fwd, up);
            // The engines brake the last kilometres, hardest just above the ground.
            thrust_ = std::max(thrust_, 0.85 * (1.0 - smoothstep(0.0, 3.5, std::log10(std::max(alt, 1e-3)) + 3.0)) * (u < 1.0 ? 1.0 : 0.0) + 0.25 * (alt < 8.0 && u < 0.97 ? 1.0 : 0.0));
            if (u >= 1.0) { tour_ = Tour::Landed; tourTime_ = 0; }
            break;
        }
        case Tour::Landed:
            // On a gate world the pilot gets out and goes to dial; elsewhere the flight ends here.
            if (tourTime_ > 2.5) {
                tourTime_ = 0;
                if (sitePlanet_ == tourPlanet_ && landed_) {
                    leaveShip();
                    tour_ = Tour::FootStart;
                } else {
                    tour_ = Tour::Done;
                }
            }
            break;
    }
}

// Default starting point: in the disk, a little under half-way out (the Sun's place in the home galaxy).
dvec3 Game::startPosition() const { return {galaxy_->radius() * (26.0 / 60.0), 20.0, galaxy_->radius() * 0.005}; }

// Centre of another galaxy, in the frame of the current one.
dvec3 Game::galaxyCenter(const GalaxyDesc& other) const {
    return frame_.rot.conjugate().rotate(Universe::separation(frame_, other));
}

// The `model` scene: an empty plaza with the model or the prefab asked for, and the eye where the
// preview's camera is (game/model_preview.h).
void Game::placeModelScene() {
    const std::string& target = opt_.modelFile.empty() ? opt_.prefab : opt_.modelFile;
    if (target.empty()) throw std::runtime_error("the model scene needs --model FILE or --prefab NAME");
    ModelPreview preview(models_, target, opt_.modelSeed);
    if (!preview.valid()) throw std::runtime_error(preview.error());
    std::string shown = "models: showing '" + preview.prefabName() + "'";
    for (size_t i = 0; i < preview.others().size(); ++i) shown += (i ? ", '" : "; also in this file (--prefab NAME): '") + preview.others()[i] + "'";
    std::fprintf(stderr, "%s\n", shown.c_str());
    if (PreviewCamera asked; parsePreviewCamera(opt_.modelCamera, asked)) preview.setCamera(asked);
    useSite(preview.site(), preview.dressing(), false);
    const PreviewCamera camera = preview.camera();
    const SiteFrame f = siteFrame();
    const double yaw = double(camera.yaw) * kPi / 180.0;
    sysKm_ = fromSiteM({camera.x, camera.y, camera.z});
    footHeading_ = normalize(f.north * std::cos(yaw) + f.east * std::sin(yaw));
    footPitch_ = clampd(double(camera.pitch) * kPi / 180.0, -1.5, 1.5);
    previewFovY_ = double(camera.fovDeg) * kPi / 180.0;
    eyeHeld_ = true;
}

// The `resource` scenes: on foot a few steps from energy cores, a deposit or debris, on a world of one
// of the gate systems nearest to the starting place (to Sol, in the Milky Way). They are played by the
// rules, without which nothing lies on the ground.
void Game::placeResourceScene(ResourceKind kind, int atLeast) {
    opt_.playRules = true;
    const CellKey from = galaxy_->params().isMilkyWay ? kSolStarId.cell : Galaxy::cellAt(1, startPosition());
    static const char* const names[] = {"lava", "barren", "desert", "terran", "ocean", "ice"};
    int best = 0;
    StarHit hit{};
    ResourceNode chosen;
    for (int ring = 1; ring <= 8 && best < 3; ++ring)
        for (int dx = -ring; dx <= ring && best < 3; ++dx)
            for (int dz = -ring; dz <= ring && best < 3; ++dz) {
                if (std::max(std::abs(dx), std::abs(dz)) != ring) continue;
                GateWorld gate;
                if (!gateWorldOfCell(*galaxy_, {1, from.x + dx, from.y, from.z + dz}, gate)) continue;
                const StarSystem sys = generateSystem(*galaxy_, gate.star, gate.starData);
                if (gateLitAtStart(universe_.seed(), {frame_.cell, sys.id, gate.planet}, hubPlanetKey())) continue;
                const std::vector<ResourceNode> nodes = systemResources(sys, frame_.cell, hubPlanetKey(), false);
                for (const ResourceNode& n : nodes) {
                    const Planet& p = sys.planets[size_t(n.planet)];
                    if (n.kind != kind || !std::isfinite(solarDaySeconds(p))) continue;
                    if (std::count_if(nodes.begin(), nodes.end(), [&](const ResourceNode& m) { return m.kind == kind && m.planet == n.planet; }) < atLeast) continue;
                    if (!opt_.planetType.empty() && (int(p.type) >= 6 || opt_.planetType != names[int(p.type)])) continue;
                    // One where the sun climbs, and best under a sky.
                    double lowest = 0, highest = 0;
                    sunHeightRange(p, n.dir, lowest, highest);
                    const int rank = highest < 0.5 ? 1 : p.atmosphere ? 3 : 2;
                    if (rank <= best) continue;
                    best = rank;
                    hit = {gate.star, gate.starData, sys.starPos, 0.0, 0.0};
                    chosen = n;
                }
            }
    if (best == 0) throw std::runtime_error("nothing of that kind lies near the starting point for this seed");
    gal_ = hit.pos;
    enterSystem(hit);
    nearPlanet_ = chosen.planet;
    gathering_.update(0.0, gatherSituation());
    // The one chosen and the middle of its cluster, behind it as the pilot sees it.
    dvec3 one, middle;
    int count = 0;
    for (const GroundNode& n : gathering_.nodes()) {
        if (n.node.planet != chosen.planet || n.node.kind != kind) continue;
        if (n.node.id == chosen.id) one = n.atKm();
        middle += n.atKm();
        ++count;
    }
    middle = middle / std::max(count, 1);
    const Planet& p = system_.planets[size_t(chosen.planet)];
    const Quat turned = spin(chosen.planet);
    dvec3 up = normalize(one);
    auto level = [](const dvec3& v, const dvec3& n) { return v - n * dot(v, n); };
    dvec3 outwards = level(one - middle, up);
    outwards = length(outwards) > 1e-6 ? normalize(outwards) : normalize(cross(up, dvec3(0.3, 0.9, 0.2)));
    outwards = Quat::axisAngle(up, 0.35).rotate(outwards);        // a little aside, so that none hides another
    auto standing = [&](const dvec3& bodyKm, double aboveKm) {
        const dvec3 dir = normalize(turned.rotate(bodyKm));
        return p.posKm + dir * (p.radiusKm + planets_->ground(chosen.planet)->surfaceHeight(dir) + aboveKm);
    };
    sysKm_ = standing(one + outwards * 0.008, kEyeM / 1000.0);
    up = normalize(sysKm_ - p.posKm);
    footHeading_ = normalize(level(turned.rotate(-outwards), up));
    footPitch_ = -0.12;
    const dvec3 aside = normalize(cross(normalize(one), outwards));
    parked_ = {true, frame_.cell, system_.id, chosen.planet, standing(one + outwards * 0.045 + aside * 0.02, kEyeHeightKm), quatLookAt(footHeading_, up)};
    rampDown_ = 1.0;
    onFoot_ = true;
    altitudeKm_ = kEyeM / 1000.0;
    gal_ = system_.starPos + sysKm_ / kLyKm;
    syncCurrentPlanetState();
}

// The `lake`, `river` and `sea` scenes: the pilot stands on the bank of the water of that kind nearest to
// the landing place of the world, facing it, the ship behind him.
void Game::placeWaterScene(const std::string& scene) {
    const Planet& p = system_.planets[size_t(nearPlanet_)];
    const Terrain& land = *planets_->terrain(nearPlanet_);
    const dvec3 from = spin(nearPlanet_).conjugate().rotate(landingDirection(nearPlanet_));
    dvec3 east, north;
    settlementAxes(from, east, north);
    auto beside = [&](const dvec3& dir, double angle, double metres) {
        dvec3 e, n;
        settlementAxes(dir, e, n);
        return normalize(dir + (e * std::cos(angle) + n * std::sin(angle)) * (metres / (p.radiusKm * 1000.0)));
    };
    auto shoreM = [&](const dvec3& dir, double angle, double most) {       // how far the water goes that way
        double m = 0;
        while (m < most && land.waterDepth(beside(dir, angle, m + 4.0)) > 0) m += 4.0;
        return m;
    };
    const bool sea = scene == "sea";
    // Landing at sea, the ship faces the finest horizon in sight: a coast or an island that rises well over
    // it across a stretch of open water, with no beach or rock near the edges of the view. Out of the first
    // places with one fine enough, the first; else the best of them.
    struct Skyline {
        double angle = -1.0, bearing = 0.0;
    };
    auto skyline = [&](const dvec3& dir, double eyeKm) {
        constexpr int kBearings = 36;              // ten degrees apart
        constexpr int kHalfView = 5;               // the view spans some ninety degrees across
        double angles[kBearings], nearest[kBearings];
        const double here = land.surfaceHeight(dir);
        for (int k = 0; k < kBearings; ++k) {
            const double bearing = k * 2.0 * kPi / kBearings;
            double highest = -1.0, first = 1e9;
            for (double d = 0.3; d < 90.0; d *= 1.3) {
                const double rise = land.surfaceHeight(beside(dir, bearing, d * 1000.0)) - here;
                if (rise > 0.0005 && first > 1e8) first = d;
                highest = std::max(highest, (rise - eyeKm) / d - d / (2.0 * p.radiusKm));
            }
            angles[k] = highest;
            nearest[k] = first;
        }
        Skyline best;
        for (int k = 0; k < kBearings; ++k) {
            // Open water all across the view: no land nearer than a kilometre and a half ahead, nor than
            // one at its edges, where a beach would stand cut in half.
            bool open = true;
            for (int j = -kHalfView; j <= kHalfView && open; ++j)
                open = nearest[(k + j + kBearings) % kBearings] >= (std::abs(j) < kHalfView ? 1.5 : 1.0);
            if (!open) continue;
            // Broad land rather than one peak: the mean with the bearings on each side. Past ten degrees or
            // so a coast fills the view more than it makes a horizon.
            const double broad = (angles[(k + kBearings - 1) % kBearings] + 2.0 * angles[k] + angles[(k + 1) % kBearings]) / 4.0;
            double steepest = -1.0;
            for (int j = -kHalfView + 1; j < kHalfView; ++j) steepest = std::max(steepest, angles[(k + j + kBearings) % kBearings]);
            const double fine = std::min(broad, 0.17) - 2.0 * std::max(steepest - 0.2, 0.0);
            if (fine > best.angle) best = {fine, k * 2.0 * kPi / kBearings};
        }
        return best;
    };
    constexpr double kFineSkyline = 0.06;       // radians over the horizon: a range or a cliff well in view
    Skyline bestSea;
    dvec3 bestDir;
    double bestLeast = 0;
    int seaTried = 0;
    std::vector<dvec3> seaTriedAt;
    const Quat turned = spin(nearPlanet_);
    auto bearingFrom = [&](const dvec3& dir, double bearing) {
        dvec3 e, n;
        settlementAxes(dir, e, n);
        const dvec3 facing = turned.rotate(e * std::cos(bearing) + n * std::sin(bearing)), up = turned.rotate(dir);
        return normalize(facing - up * dot(facing, up));
    };
    auto placeAfloat = [&](const dvec3& dir, const dvec3& heading, double least, double skylineAngle) {
        const dvec3 up = turned.rotate(dir);
        footHeading_ = heading;
        sysKm_ = p.posKm + up * (p.radiusKm + land.surfaceHeight(dir) + opt_.fromHeightKm);
        rot_ = quatLookAt(normalize(Quat::axisAngle(up, opt_.lookYaw * kPi / 180.0).rotate(footHeading_)), up);
        onFoot_ = false;
        parked_ = {};
        referenceDistanceLy(&nearPlanet_, &altitudeKm_);
        std::printf("%s: over water %.1f m deep, %.0f m from the nearest bank", scene.c_str(), land.waterDepth(dir) * 1000.0, least);
        if (skylineAngle > -1.0) std::printf(", facing land %.2f degrees over the horizon", skylineAngle * 180.0 / kPi);
        std::printf("\n");
    };
    for (int i = 0; i < 700000; ++i) {
        // A spiral outwards, a point for about every square kilometre, and wider ones past 380 km.
        const double r = i < 400000 ? 0.6 * std::sqrt(double(i)) : 1.6 * std::sqrt(double(i) - 343750.0), a = double(i) * 2.399963229728653;
        if (r > 0.9 * p.radiusKm) break;
        const dvec3 dir = normalize(from + (east * std::cos(a) + north * std::sin(a)) * (r / p.radiusKm));
        if (!sea && !land.nearWater(dir, 0.0)) continue;
        double water = 0;
        const double h = land.rawHeight(dir, kMaxOctaves, water);
        if (land.waterDepth(dir) < 0.0018 || (sea ? water > 0.001 || h < -0.05 : water < 0.003)) continue;
        double least = 1e9, narrow = 1e9, bank = 0;
        for (int k = 0; k < 16; ++k) {
            const double m = shoreM(dir, k * kPi / 8, sea ? 1600.0 : 500.0);
            if (m < least) least = m, bank = k * kPi / 8;
            if (k < 8) narrow = std::min(narrow, m + shoreM(dir, k * kPi / 8 + kPi, 500.0));
        }
        if (sea ? least > 1500.0 || (opt_.fromHeightKm > 0 && least < 150.0) : scene == "lake" ? narrow < 500.0 || least > 480.0 : narrow > 320.0) continue;
        // On the bank, a few steps from the water, where it is not steep.
        const dvec3 stand = beside(dir, bank, least + 12.0), ship = beside(dir, bank, least + 48.0);
        const double level = std::max(water, 0.0), up = land.surfaceHeight(stand) - level;
        if (land.waterDepth(stand) > 0 || up > 0.0025) continue;
        auto at = [&](const dvec3& d, double aboveKm) { return p.posKm + turned.rotate(d * (p.radiusKm + land.surfaceHeight(d) + aboveKm)); };
        sysKm_ = at(stand, kEyeM / 1000.0);
        const dvec3 vertical = turned.rotate(stand), ahead = turned.rotate(dir - stand);
        footHeading_ = normalize(ahead - vertical * dot(ahead, vertical));
        if (opt_.fromHeightKm > 0) {
            // In the ship instead, over the water, for the flight down to it.
            if (!sea) return placeAfloat(dir, footHeading_, least, -1.0);
            // Each place tried a few kilometres from the others, to look at other coasts; from there, and
            // further out to sea, away from the nearest bank, which rises higher in the view the nearer it is
            // as long as it leaves open water in front.
            bool apart = true;
            for (const dvec3& t : seaTriedAt) apart = apart && length(t - dir) * p.radiusKm > 4.0;
            if (!apart) continue;
            seaTriedAt.push_back(dir);
            for (double out : {0.0, 1200.0, 2400.0}) {
                const dvec3 afloat = out > 0.0 ? beside(dir, bank + kPi, out) : dir;
                if (out > 0.0 && land.waterDepth(afloat) < 0.003) break;
                const Skyline seen = skyline(afloat, opt_.fromHeightKm);
                if (seen.angle > bestSea.angle) bestSea = seen, bestDir = afloat, bestLeast = least + out;
            }
            if (bestSea.angle < kFineSkyline && ++seaTried < 60) continue;
            return placeAfloat(bestDir, bearingFrom(bestDir, bestSea.bearing), bestLeast, bestSea.angle);
        }
        // Behind him the ship, on ground that is level under the whole of it.
        onFoot_ = true;
        double uneven = 0;
        const dvec3 berth = findBerth(nearPlanet_, at(ship, kEyeHeightKm), footHeading_, 440.0, true, &uneven);
        onFoot_ = false;
        if (uneven > (sea ? 2.0 : 4.0) * kBerthSlackM) continue;
        parked_ = {true, frame_.cell, system_.id, nearPlanet_, berth, quatLookAt(footHeading_, normalize(berth - p.posKm))};
        footHeading_ = normalize(Quat::axisAngle(vertical, opt_.lookYaw * kPi / 180.0).rotate(footHeading_));
        footPitch_ = -0.06 + opt_.lookPitch * kPi / 180.0;
        rampDown_ = 1.0;
        onFoot_ = true;
        altitudeKm_ = kEyeM / 1000.0;
        std::printf("%s: %.0f m across at the narrowest, %.1f m deep, %.0f km from the landing place\n", scene.c_str(), narrow, land.waterDepth(dir) * 1000.0, r);
        return;
    }
    if (bestSea.angle > -1.0) return placeAfloat(bestDir, bearingFrom(bestDir, bestSea.bearing), bestLeast, bestSea.angle);
    throw std::runtime_error("this world has no water of the kind '" + scene + "' near its landing place");
}

void Game::placeScene(const std::string& scene) {
    const double radius = galaxy_->radius();
    if (scene == "far") {
        gal_ = {0.0, 0.75 * radius, 1.5833 * radius};
        rot_ = quatLookAt(-gal_, dvec3(0, 1, 0));
        return;
    }
    if (scene == "disk") {
        gal_ = startPosition();
        rot_ = quatLookAt(dvec3(-1, 0.05, 0.2), dvec3(0, 1, 0));
        return;
    }
    if (scene == "nebula") {
        // The nearest large emission nebula, seen from a little more than two radii away.
        const Nebula* best = nullptr;
        for (const Nebula& n : stars_->nebulae()) {
            if (n.type != NebulaType::Emission || n.radius < 30.0) continue;
            if (!best || length(n.pos - startPosition()) < length(best->pos - startPosition())) best = &n;
        }
        if (!best) throw std::runtime_error("this galaxy has no large emission nebula");
        gal_ = best->pos + normalize(dvec3(0.6, 0.35, 0.7)) * (best->radius * 2.4);
        rot_ = quatLookAt(best->pos - gal_, dvec3(0, 1, 0));
        return;
    }
    if (scene == "blackhole" || scene == "capture" || scene == "stellarhole" || scene == "activehole") {
        StarHit hit{};
        const StarId centre{{kLevels - 1, 0, 0, 0}, 0};
        Star centreStar{};
        // activehole: the galaxy's central hole if it is active, else the nearest active stellar hole.
        const bool activeCentre = scene == "activehole" && galaxy_->isCentralBlackHole(centre) && stars_->find(centre, centreStar) &&
                                  holeModel(centre, galaxy_->describe(centre, centreStar).mass).jets;
        if (scene == "stellarhole" || (scene == "activehole" && !activeCentre)) {
            if (!findStellarHole(hit, scene == "activehole"))
                throw std::runtime_error(scene == "activehole" ? "no active black hole found near the starting point for this seed"
                                                               : "no stellar black hole found near the starting point for this seed");
        } else {
            hit.id = {{kLevels - 1, 0, 0, 0}, 0};
            if (!galaxy_->isCentralBlackHole(hit.id) || !stars_->find(hit.id, hit.star)) throw std::runtime_error("this galaxy has no central black hole");
            hit.pos = {0, 0, 0};
        }
        gal_ = hit.pos;
        enterSystem(hit);
        const dvec3 n = blackHoleDiskNormal();
        const dvec3 side = normalize(cross(n, dvec3(0.2, 0.1, 1.0)));
        // "capture" starts just inside the point of no return, to watch the fall and the wormhole; the
        // others --bh-radii from the centre, by default where a jump to the hole ends.
        const double radii = scene == "capture" ? 2.9 : (opt_.bhRadii > 0.0 ? std::max(opt_.bhRadii, 1.05) : blackHole().arrivalRs);
        sysKm_ = (side * std::cos(0.2) + n * std::sin(0.2)) * (radii * blackHoleRadiusKm());
        rot_ = quatLookAt(-sysKm_, n);
        gal_ = system_.starPos + sysKm_ / kLyKm;
        return;
    }
    if (scene == "star") {
        // In front of a star, --star-radii from its centre: the Sun in the home galaxy, elsewhere the
        // star of the demonstration.
        StarHit hit{};
        int planetIndex = 0;
        const std::vector<Star> cell = galaxy_->params().isMilkyWay ? galaxy_->generateCell(kSolCell) : std::vector<Star>{};
        if (!cell.empty()) hit = {kSolStarId, cell[0], Galaxy::starPosition(kSolCell, cell[0]), 0.0, 0.0};
        if (!opt_.starName.empty()) {
            // A real star of the Milky Way by its name, looked for in the cells of every level at its place.
            bool found = false;
            const std::optional<dvec3> at = galaxy_->params().isMilkyWay ? realStarPosition(opt_.starName) : std::nullopt;
            for (int level = 0; at && level < kLevels && !found; ++level) {
                const CellKey key = Galaxy::cellAt(level, *at);
                const std::vector<Star> stars = galaxy_->generateCell(key);
                for (uint32_t i = 0; i < stars.size() && !found; ++i) {
                    std::string name;
                    if (realStarName({key, i}, name) && name == opt_.starName) {
                        hit = {{key, i}, stars[i], Galaxy::starPosition(key, stars[i]), 0.0, 0.0};
                        found = true;
                    }
                }
            }
            if (!found) throw std::runtime_error("no real star named '" + opt_.starName + "' in this galaxy");
        } else if (cell.empty() && !findDemoSystem(hit, planetIndex)) {
            throw std::runtime_error("no star found near the starting point for this seed");
        }
        gal_ = hit.pos;
        enterSystem(hit);
        const dvec3 away = normalize(dvec3(0.75, 0.2, 0.63));
        sysKm_ = away * (std::max(opt_.starRadii, 1.03) * system_.star.radius * kSolarRadiusKm);
        rot_ = quatLookAt(-away, dvec3(0, 1, 0));
        gal_ = system_.starPos + sysKm_ / kLyKm;
        return;
    }
    if (scene == "intergalactic") {
        // In the void, in front of the nearest large neighbour.
        std::optional<GalaxyDesc> best;
        for (int64_t x = -2; x <= 2; ++x)
            for (int64_t y = -2; y <= 2; ++y)
                for (int64_t z = -2; z <= 2; ++z) {
                    auto d = universe_.galaxyAt({frame_.cell.x + x, frame_.cell.y + y, frame_.cell.z + z});
                    if (!d || d->cell == frame_.cell || d->params.radius < 20000.0) continue;
                    if (!best || length(galaxyCenter(*d)) < length(galaxyCenter(*best))) best = d;
                }
        if (!best) throw std::runtime_error("no large galaxy near this one");
        const dvec3 center = galaxyCenter(*best);
        gal_ = center * (1.0 - 4.5 * best->params.radius / length(center));
        rot_ = quatLookAt(center - gal_, dvec3(0, 1, 0));
        return;
    }
    if (scene == "outpost" || scene == "outpost-night" || scene == "outpost-closeup") {
        const bool nightScene = scene == "outpost-night";
        const bool closeupScene = scene == "outpost-closeup";
        StarHit hit{};
        int planetIndex = 0;
        bool haveHit = false;
        if (galaxy_->params().isMilkyWay) {
            const std::vector<Star> cell = galaxy_->generateCell(kSolCell);
            if (!cell.empty()) {
                hit = {kSolStarId, cell[0], Galaxy::starPosition(kSolCell, cell[0]), 0.0, 0.0};
                planetIndex = 2;
                haveHit = true;
            }
        }
        if (!haveHit) {
            if (opt_.planetType.empty()) opt_.planetType = "terran";
            if (!findDemoSystem(hit, planetIndex)) throw std::runtime_error("no suitable planet found for outpost scene");
        }
        enterSystem(hit);
        if (planetIndex < 0 || planetIndex >= int(system_.planets.size())) planetIndex = 0;
        const Planet& p = system_.planets[size_t(planetIndex)];
        const SpunTerrain terrain = planets_->ground(planetIndex);
        const dvec3 sunDir = normalize(-p.posKm);
        const dvec3 wantSun = nightScene ? -sunDir : sunDir;
        const dvec3 ref = std::abs(wantSun.y) < 0.9 ? dvec3(0, 1, 0) : dvec3(1, 0, 0);
        const dvec3 uAxis = normalize(cross(ref, wantSun));
        const dvec3 vAxis = cross(wantSun, uAxis);

        dvec3 bestDir = wantSun;
        double bestSlope = 1e9;
        dvec3 fallbackDir = wantSun;
        double fallbackSlope = 1e9;
        const int sampleCount = nightScene ? 240 : 420;
        for (int i = 0; i < sampleCount; ++i) {
            const double t = double(i) / double(sampleCount - 1);
            // Day scenes target crisp golden-morning 3/4 front-side sunlight (25..38 deg elevation,
            // from South-Southeast) so hero front facades are warmly lit with diagonal shadow relief.
            const double cosT = nightScene ? (0.48 + 0.48 * t) : (0.42 + 0.22 * t);
            const double sinT = std::sqrt(std::max(0.0, 1.0 - cosT * cosT));
            const double phi = double(i) * 2.399963229728653;
            const dvec3 dir = normalize(wantSun * cosT + (uAxis * std::cos(phi) + vAxis * std::sin(phi)) * sinT);
            if (!nightScene) {
                const dvec3 fRef = std::abs(dir.y) < 0.9 ? dvec3(0, 1, 0) : dvec3(0, 0, 1);
                const dvec3 candEast = normalize(cross(fRef, dir));
                const dvec3 candNorth = cross(dir, candEast);
                const double sunNorth = dot(candNorth, sunDir);
                const double sunEast = dot(candEast, sunDir);
                if (sunNorth > -0.35 || sunEast < 0.25) continue;
            }
            if (terrain->hasSite()) {
                const double gateDistM = std::acos(clampd(dot(dir, terrain->siteDir()), -1.0, 1.0)) * p.radiusKm * 1000.0;
                if (gateDistM <= 500.0) continue;
            }
            if (terrain->nearWater(dir, 0.5)) continue;      // nor in a lake or a river
            const double rawH = terrain->rawHeight(dir, kMaxOctaves);
            const dvec3 rRef = std::abs(dir.y) < 0.9 ? dvec3(0, 1, 0) : dvec3(1, 0, 0);
            const dvec3 tangentA = normalize(cross(rRef, dir));
            const dvec3 tangentB = cross(dir, tangentA);
            const double delta = 0.020 / p.radiusKm;
            const double h0 = terrain->surfaceHeight(dir);
            const double slope = std::max({std::abs(terrain->surfaceHeight(normalize(dir + tangentA * delta)) - h0),
                                           std::abs(terrain->surfaceHeight(normalize(dir - tangentA * delta)) - h0),
                                           std::abs(terrain->surfaceHeight(normalize(dir + tangentB * delta)) - h0),
                                           std::abs(terrain->surfaceHeight(normalize(dir - tangentB * delta)) - h0)});
            if (rawH > 0.08 && slope < bestSlope) {
                bestSlope = slope;
                bestDir = dir;
            } else if (rawH >= 0.0 && slope < fallbackSlope) {
                fallbackSlope = slope;
                fallbackDir = dir;
            }
        }
        // The parcel is anchored to the ground, in the planet's own frame.
        const dvec3 anchorDir = terrain.toBody(bestSlope < 1e8 ? bestDir : fallbackDir);

        nearPlanet_ = planetIndex;
        syncCurrentPlanetState();

        ParcelRecord parcel;
        parcel.id = 1;
        parcel.planet = currentPlanetKey();
        parcel.ownerId = localOwnerId();
        parcel.ownerName = opt_.playerName;
        parcel.title = "New Geneva Outpost";
        parcel.anchorDir = anchorDir;
        parcel.anchorHeightKm = terrain.body().surfaceHeight(anchorDir);
        parcel.radiusM = 128.0f;
        parcel.flags = kParcelPublicVisit | kParcelCommunityBuild;
        parcel.style = uint8_t(outpostStyle_);
        std::vector<StructureRecord> structures;
        uint64_t nextSid = 1;
        auto addStruct = [&](uint16_t prefabId, float x, float y, float z, float yaw = 0.0f, float scale = 1.0f, int mat = -1) {
            StructureRecord s;
            s.id = nextSid++;
            s.parcelId = parcel.id;
            s.prefabId = prefabId;
            s.x = x;
            s.y = y;
            s.z = z;
            s.yaw = yaw;
            s.scale = scale;
            const auto* pd = build::getPrefab(prefabId);
            s.material = mat >= 0 ? uint8_t(mat) : (pd ? pd->defaultMaterial : uint8_t(build::kMatConcrete));
            s.colorRgba = 0xFFFFFFFFu;
            s.ownerId = parcel.ownerId;
            structures.push_back(s);
        };

        const float quarter = float(kPi * 0.5);
        // Foundation terrace (24x16 m, top at y=0.5)
        for (float fx : {-8.0f, 0.0f, 8.0f}) {
            for (float fz : {-8.0f, 0.0f}) addStruct(0, fx, 0.0f, fz);
        }
        // Glazed pavilion on east deck
        addStruct(2, 8.0f, 0.5f, -4.0f, 0.0f);
        addStruct(2, 12.0f, 0.5f, 0.0f, quarter);
        addStruct(1, 8.0f, 0.5f, 4.0f, 0.0f);
        addStruct(3, 4.0f, 0.5f, -4.0f);
        addStruct(3, 4.0f, 0.5f, 4.0f);
        addStruct(4, 8.0f, 4.5f, 0.0f);
        // Elevated skybridge & ramp
        addStruct(5, 0.0f, 0.5f, 8.0f, 0.0f);
        addStruct(4, 0.0f, 4.5f, 16.0f);
        addStruct(3, -3.5f, 0.5f, 12.5f);
        addStruct(3, 3.5f, 0.5f, 12.5f);
        addStruct(3, -3.5f, 0.5f, 19.5f);
        addStruct(3, 3.5f, 0.5f, 19.5f);
        // Stacked habitats & west quarters
        addStruct(6, -16.0f, 0.0f, 4.0f, 0.0f);
        addStruct(6, -16.0f, 4.5f, 4.0f, quarter, 1.0f, build::kMatCladding);
        addStruct(6, -16.0f, 0.0f, 16.0f, 0.0f);
        // Watchtowers
        addStruct(7, -8.0f, 0.0f, 18.0f, 0.0f, 1.25f);
        addStruct(7, 14.0f, 0.0f, 18.0f, 0.0f, 1.0f);
        // Landing pad & beacons & forecourt decor (non-overlapping footprints)
        addStruct(8, 30.0f, 0.0f, -2.0f, 0.0f);
        addStruct(9, -10.0f, 0.0f, -18.0f);
        addStruct(9, 10.0f, 0.0f, -18.0f);
        addStruct(10, 0.0f, 0.5f, -11.5f);
        addStruct(11, -14.5f, 0.0f, -10.0f);
        addStruct(11, -14.5f, 0.0f, -20.5f);
        addStruct(11, 6.5f, 0.0f, -20.5f);
        addStruct(11, 13.0f, 0.0f, 10.0f);

        if (buildRenderer_) buildRenderer_->setStyle(outpostStyle_);
        builder_.replace({parcel}, std::move(structures), buildSituation());
        const build::ParcelFrame& f = builder_.parcels()[0].frame;
        parked_ = {true, frame_.cell, system_.id, planetIndex, p.posKm + build::parcelToWorldKm(f, {30.0, 2.8, -2.0}),
                   quatLookAt(normalize(f.north * 0.55 - f.east * 0.84), f.up)};
        rampDown_ = 1.0;
        onFoot_ = true;
        eyeHeld_ = true;
        if (closeupScene) {
            // Close-up architectural hero shot down the promenade: Beacon, Planter, SignBoard, HabitatPod & glazed pavilion
            sysKm_ = p.posKm + build::parcelToWorldKm(f, {-4.5, 4.0, -28.5});
            footHeading_ = normalize(f.north * 26.5 + f.east * 3.5);
            footPitch_ = -0.040;
            altitudeKm_ = 4.0 / 1000.0;
        } else {
            // Elevated 3/4 architectural angle showcasing all silhouettes, terrace depth, and landing pad cleanly
            sysKm_ = p.posKm + build::parcelToWorldKm(f, {-22.0, 11.5, -46.0});
            footHeading_ = normalize(f.north * 46.0 + f.east * 28.0);
            footPitch_ = -0.138;
            altitudeKm_ = 11.5 / 1000.0;
        }
        gal_ = system_.starPos + sysKm_ / kLyKm;
        return;
    }
    if (scene == "resource" || scene == "resource-ore" || scene == "resource-debris") {
        placeResourceScene(scene == "resource" ? ResourceKind::Core : scene == "resource-ore" ? ResourceKind::Deposit : ResourceKind::Debris);
        return;
    }
    if (scene.rfind("wild-", 0) == 0) {
        placeWildScene(scene.substr(5));
        return;
    }
    const bool footScene = scene == "city" || scene == "gate" || scene == "gatetour" || scene == "ship" || scene == "portrait" || scene == "model";
    // The scenes on foot need a world with a gate and a city, and the tour ends on one.
    const bool waterScene = scene == "lake" || scene == "river" || scene == "sea";
    if (waterScene && opt_.planetType.empty()) opt_.planetType = "terran";
    if ((footScene || scene == "tour" || scene == "settlement") && opt_.planetType.empty()) opt_.planetType = "city";
    if (scene != "system" && scene != "orbit" && scene != "surface" && scene != "tour" && scene != "settlement" && !footScene && !waterScene)
        throw std::runtime_error("unknown scene '" + scene + "' (expected far, disk, system, star, orbit, surface, tour, city, gate, gatetour, ship, portrait, settlement, lake, river, sea, outpost, outpost-night, outpost-closeup, resource, resource-ore, resource-debris, nebula, blackhole, stellarhole, activehole, capture, intergalactic or model)");
    StarHit hit;
    int planetIndex = 0;
    if (!findDemoSystem(hit, planetIndex)) throw std::runtime_error("no suitable planet found near the starting point for this seed");
    if (scene == "tour") {
        // A third of a light-year from the star, facing it; updateTour flies from there.
        const dvec3 away = normalize(dvec3(0.8, 0.25, 0.55));
        gal_ = hit.pos + away * 0.35;
        rot_ = quatLookAt(-away, dvec3(0, 1, 0));
        tourStar_ = hit;
        tourPlanet_ = planetIndex;
        tour_ = Tour::Start;
        return;
    }
    enterSystem(hit);
    if (waterScene) {
        nearPlanet_ = planetIndex;
        placeWaterScene(scene);
        gal_ = system_.starPos + sysKm_ / kLyKm;
        syncCurrentPlanetState();
        return;
    }
    if (scene == "settlement") {
        placeSettlementScene();
        return;
    }
    if (footScene) {
        if (sitePlanet_ < 0) throw std::runtime_error("the planet found has no gate");
        // The ship is parked on the plaza; the pilot stands in front of the gate.
        nearPlanet_ = sitePlanet_;
        if (opt_.planetType == "city" && opt_.timeOfDay < 0) {
            // The demo is shown in the late afternoon: the world is turned on its orbit so that the sun
            // stands 30 degrees up, off to the left of the view and a little ahead, and every tower,
            // tree and passer-by throws a long shadow across the plaza towards the camera.
            const SiteFrame g = siteFrame();
            // A model is shown in the light of late morning instead, the sun behind the camera's right shoulder.
            const bool model = scene == "model";
            const dvec3 view = normalize(model ? g.north : g.north * 0.9 + g.east * 0.35), right = normalize(cross(view, g.up));
            const double azimuth = model ? 2.35 : 1.2, elevation = model ? 0.80 : 0.52;
            const dvec3 sun = normalize(g.up * std::sin(elevation) + (view * std::cos(azimuth) + right * std::sin(azimuth)) * std::cos(elevation));
            Planet& p = system_.planets[size_t(sitePlanet_)];
            p.posKm = -sun * length(p.posKm);
            planets_->setSystem(&system_);
        }
        const SiteFrame f = siteFrame();
        parked_ = {true, frame_.cell, system_.id, sitePlanet_, fromSiteM({46.0, 1.8, -30.0}), quatLookAt(f.north + f.east * 0.4, f.up)};
        onFoot_ = true;
        footPitch_ = scene == "city" ? 0.10 : 0.06;
        if (scene == "city") {
            sysKm_ = fromSiteM({-26.0, kEyeM, -64.0});
            footHeading_ = normalize(f.north * 0.9 + f.east * 0.35);
        } else if (scene == "portrait") {
            // Four passers-by stand in a row on the plaza, turned three quarters to the sun; the pilot
            // faces them from a little over a metre.
            const dvec3 sun = normalize(-system_.planets[size_t(sitePlanet_)].posKm);
            const double toSun = std::atan2(dot(sun, f.east), dot(sun, f.north));
            portrait_ = {true, -30.0, -52.0, toSun + 0.6, opt_.portraitFirst};
            const dvec3 facing = f.east * std::sin(portrait_.heading) + f.north * std::cos(portrait_.heading);
            const dvec3 along = f.east * std::cos(portrait_.heading) - f.north * std::sin(portrait_.heading);
            // In front of the whole row, or of one of the four, whose head is a little above or below the eyes.
            const int who = opt_.portraitWho;
            const double across = who >= 0 ? (who - 1.5) * 0.62 : 0.0, far = std::max(opt_.portraitDistance, 0.25);
            sysKm_ = fromSiteM({portrait_.x, kEyeM, portrait_.z}) + (facing * far + along * across) / 1000.0;
            footHeading_ = -facing;
            footPitch_ = who >= 0 ? std::atan2((who >= 2 ? 1.57 : 1.69) - kEyeM, far) : -0.04;
        } else if (scene == "model") {
            placeModelScene();
        } else if (scene == "ship") {
            // In front of the parked ship, a little to one side.
            sysKm_ = fromSiteM({46.0 + opt_.shipViewEast, kEyeM, -30.0 + opt_.shipViewNorth});
            footHeading_ = normalize(-(f.east * opt_.shipViewEast + f.north * opt_.shipViewNorth));
            footPitch_ = 0.0;
            rampDown_ = 1.0;
        } else {
            sysKm_ = fromSiteM({scene == "gate" ? 3.5 : 26.0, kEyeM, scene == "gate" ? -27.0 : -62.0});
            footHeading_ = normalize(f.north + f.east * (scene == "gate" ? -0.12 : 0.35));
        }
        gal_ = system_.starPos + sysKm_ / kLyKm;
        if (scene == "gate" && !addressBook_.empty()) {
            // Already dialled: the gate opens as the scene starts.
            dialUi_ = true;
            for (uint8_t symbol : addressBook_[0].address.symbol) dialSymbol(symbol);
        }
        if (scene == "gatetour") { tour_ = Tour::FootStart; tourTime_ = 0; }
        syncCurrentPlanetState();
        return;
    }
    const Planet& p = system_.planets[size_t(planetIndex)];
    const dvec3 sunDir = normalize(-p.posKm);
    const dvec3 side = normalize(cross(sunDir, dvec3(0, 1, 0)));
    if (scene == "system") {
        double reach = length(system_.planets.back().posKm);
        sysKm_ = dvec3(0, 0.7, 1.1) * reach;
        rot_ = quatLookAt(-sysKm_, dvec3(0, 1, 0));
    } else if (scene == "orbit") {
        sysKm_ = p.posKm + (sunDir * 2.6 + side * 1.6 + dvec3(0, 0.9, 0)) * p.radiusKm;
        if (opt_.hasOrbitView) {
            // Round the planet's own axis: azimuth from the direction of the sun, elevation above the equator.
            const dvec3 axis = planetAxis(p);
            const dvec3 east = normalize(cross(axis, length(cross(axis, sunDir)) > 1e-6 ? sunDir : dvec3(1, 0, 0)));
            const dvec3 toSun = cross(east, axis);
            const double az = opt_.orbitViewAzimuth * kPi / 180.0, el = opt_.orbitViewElevation * kPi / 180.0;
            const dvec3 dir = (toSun * std::cos(az) + east * std::sin(az)) * std::cos(el) + axis * std::sin(el);
            sysKm_ = p.posKm + dir * (opt_.orbitViewDistance * p.radiusKm);
        }
        rot_ = quatLookAt(p.posKm - sysKm_, dvec3(0, 1, 0));
    } else {
        if (!isLandable(p.type)) throw std::runtime_error("a " + std::string(planetTypeName(p.type)) + " has no surface to stand on; use --scene orbit");
        dvec3 dir = landingDirection(planetIndex);
        rot_ = landingView(planetIndex, dir);
        if (opt_.slopeDeg > 0) {
            // For scripted checks: the nearest ground round the landing place that slopes about as asked
            // under the ship as it would stand there, dry, and even enough for it to lie along.
            const SpunTerrain ground = planets_->ground(planetIndex);
            const dvec3 from = dir, east = normalize(cross(dvec3(0, 1, 0), from)), north = cross(from, east);
            for (int i = 1; i < 60000; ++i) {
                const double r = 0.012 * std::sqrt(double(i)), a = double(i) * 2.399963229728653;
                const dvec3 d = normalize(from + (east * std::cos(a) + north * std::sin(a)) * (r / p.radiusKm));
                if (ground->waterDepth(d) > 0) continue;
                const Quat view = groundView(planetIndex, d);
                const ShipRest rest = shipRestAt(planetIndex, p.posKm + d * (p.radiusKm + ground->surfaceHeight(d)), basisFromQuat(view));
                const double lean = std::hypot(rest.pitch, rest.roll) * 180.0 / kPi;
                double reach = 0;
                for (double leg : rest.legM) reach = std::max(reach, std::fabs(leg));
                if (rest.steep || rest.depthM > 0 || std::fabs(lean - opt_.slopeDeg) > 0.75 || reach < opt_.roughM) continue;
                dir = d;
                rot_ = view;
                std::printf("slope: %.1f degrees (%.1f nose up, %.1f right down), legs %+.2f %+.2f %+.2f %+.2f m, %.0f m from the landing place\n", lean,
                            rest.pitch * 180.0 / kPi, rest.roll * 180.0 / kPi, rest.legM[0], rest.legM[1], rest.legM[2], rest.legM[3], r * 1000.0);
                break;
            }
        }
        sysKm_ = p.posKm + dir * (p.radiusKm + planets_->ground(planetIndex)->surfaceHeight(dir) + kEyeHeightKm);
    }
    gal_ = system_.starPos + sysKm_ / kLyKm;
    referenceDistanceLy(&nearPlanet_, &altitudeKm_);
    syncCurrentPlanetState();
}

}  // namespace wx
