// The jumps seen from the game: where a target is, the galaxy a jump goes to, and the hyperdrive's
// requests (game/hyperdrive.h).
#include "game/game.h"

namespace wx {

// ---- The galaxy a jump goes to -----------------------------------------------------------------

// Starts generating a galaxy on worker threads.
void Game::beginLoad(const GalaxyDesc& desc) {
    if (loading_ && loading_->desc.cell == desc.cell) return;
    abandonLoad();
    loading_ = Loading{desc, std::async(std::launch::async, [params = desc.params] {
                           return buildGalaxyData(std::make_shared<const Galaxy>(params));
                       })};
}

// Forgets the galaxy being generated; its worker ends on its own.
void Game::abandonLoad() {
    if (loading_) abandoned_.push_back(std::move(loading_->future));
    loading_.reset();
}

bool Game::loadReady() const {
    return loading_ && loading_->future.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
}

// Makes the loaded galaxy the current one: the ship's position, attitude and jump vector are
// re-expressed in its frame, so nothing moves on screen.
void Game::switchGalaxy() {
    std::shared_ptr<const GalaxyData> data = loading_->future.get();
    const GalaxyDesc desc = loading_->desc;
    loading_.reset();
    if (inSystem_) leaveSystem();
    gal_ = Universe::convertPoint(frame_, desc, gal_);
    rot_ = Universe::convertOrientation(frame_, desc, rot_);
    hyperdrive_.changeFrame(frame_, desc);
    frame_ = desc;
    galaxy_ = data->galaxy;
    stars_ = std::make_unique<Starfield>(data, *jobs_);
    target_.reset();
    hoverStar_.reset();
    hoverGalaxy_.reset();
    hoverNebula_.reset();
    nearestStar_.reset();
}

// ---- Where a jump goes -------------------------------------------------------------------------

// The centre of the current system's city, in system km, when it is known.
std::optional<dvec3> Game::citySiteKm() const {
    if (!inSystem_ || sitePlanet_ < 0 || !citySiteKnown(sitePlanet_)) return std::nullopt;
    const Terrain* terrain = planets_->terrain(sitePlanet_);
    if (!terrain || !terrain->hasSite()) return std::nullopt;
    return siteFrame().originKm;
}

// Vector from the ship to the centre of a target, in light-years.
dvec3 Game::targetOffsetLy(const Target& t) const {
    switch (t.kind) {
        case Target::Kind::Planet: return (system_.planets[size_t(t.planetIndex)].posKm - sysKm_) / kLyKm;
        case Target::Kind::Galaxy: return galaxyCenter(t.galaxy) - gal_;
        case Target::Kind::Nebula: return stars_->nebulae()[t.nebula].pos - gal_;
        case Target::Kind::Wormhole: return inSystem_ && system_.wormhole ? (wormholePosKm() - sysKm_) / kLyKm : dvec3{};
        case Target::Kind::Star: break;
    }
    return inSystem_ && system_.id == t.star.id ? -sysKm_ / kLyKm : t.star.pos - gal_;
}

// A jump ends short of its target, where the target is in view: a planet fills a good part of it, a
// star shows its whole system round it.
JumpAim Game::jumpAim(const Target& t) const {
    JumpAim aim;
    aim.label = t.name;
    // A gate world whose city is known: the jump ends high above it, a little to its south, and the
    // ship comes out looking at it.
    if (t.kind == Target::Kind::Planet && t.planetIndex == sitePlanet_ && citySiteKm()) {
        const Planet& p = system_.planets[size_t(sitePlanet_)];
        const SiteFrame f = siteFrame();
        aim.toLy = (p.posKm + normalize(f.up * 1.35 - f.north * 0.45) * (p.radiusKm * 1.5) - sysKm_) / kLyKm;
        aim.closeLy = p.radiusKm * 0.2 / kLyKm;
        aim.facingCity = sitePlanet_;
        return aim;
    }
    aim.toLy = targetOffsetLy(t);
    switch (t.kind) {
        case Target::Kind::Planet: aim.stopLy = system_.planets[size_t(t.planetIndex)].radiusKm * 3.0 / kLyKm; break;
        case Target::Kind::Galaxy:
            aim.stopLy = t.galaxy.params.radius * 1.3;
            aim.galaxy = t.galaxy;
            break;
        case Target::Kind::Nebula: aim.stopLy = stars_->nebulae()[t.nebula].radius * 2.2; break;
        case Target::Kind::Wormhole:
            aim.stopLy = (system_.wormhole ? system_.wormhole->radiusKm * 4.0 : 10000.0) / kLyKm;
            break;
        case Target::Kind::Star: {
            // Arrive just outside the outermost planet, so the whole system is in view.
            StarSystem sys = generateSystem(*galaxy_, t.star.id, t.star.star);
            const double starKm = sys.star.radius * kSolarRadiusKm;
            double arriveKm = std::max(2.0 * kAuKm, starKm * 30.0);
            if (!sys.planets.empty()) arriveKm = std::max(arriveKm, 1.25 * sys.planets.back().orbitAu * kAuKm);
            // From among its planets, a jump to the star goes close: three radii, where its disc takes two
            // thirds of the height of the view (at ten it took a fifth, and the star looked small).
            // From further out the jump still ends at the edge of the system, for the view of the whole.
            if (sys.star.cls != StarClass::BlackHole && inSystem_ && system_.id == t.star.id && length(sysKm_) < 3.0 * arriveKm) arriveKm = starKm * 3.0;
            if (sys.star.cls == StarClass::BlackHole) {
                // A black hole is too large to be approached on normal engines: light itself takes
                // minutes to cross what is left. The first jump ends where its disc fills the view, safely
                // outside its pull and its tides; each further jump halves the distance, down to a
                // quarter outside the danger zone.
                const BlackHoleModel model = holeModel(t.star.id, sys.star.mass);
                arriveKm = starKm * model.arrivalRs;
                if (inSystem_ && system_.id == t.star.id) arriveKm = std::max(starKm * model.closestRs, std::min(arriveKm, 0.5 * length(sysKm_)));
            }
            aim.stopLy = arriveKm / kLyKm;
            break;
        }
    }
    return aim;
}

// ---- Asking for a jump -------------------------------------------------------------------------

DriveSituation Game::driveSituation(bool steering) const {
    DriveSituation at;
    at.rot = rot_;
    at.falling = hole_.falling();
    at.steering = steering;
    if (rulesHold()) at.fuel = hold().fuel;
    return at;
}

// Arms a jump to the target, or straight ahead by the free-jump distance when there is none.
void Game::startJump() {
    if (hyperdrive_.phase() != Drive::Normal) return;
    const JumpPlan plan = planJump();
    if (!plan.possible) {
        notify(target_ && target_->kind == Target::Kind::Galaxy ? "Cannot jump: other galaxies are out of the tank's reach"
                                                                : fmt("Cannot jump: it takes %.1f units of fuel, the tank holds %.1f", plan.fuel, hold().fuel));
        return;
    }
    if (plan.coil) target_ = plan.to;      // perhaps not what was asked: the nearest star
    auto priced = [&](JumpAim aim) {
        aim.fuel = plan.fuel;
        if (plan.coil) aim.chargeSeconds = play::kCoilChargeSeconds;
        return aim;
    };
    if (!target_) {
        const double ly = hyperdrive_.freeJumpLy();
        JumpAim ahead;
        ahead.toLy = basisFromQuat(rot_).fwd * ly;
        ahead.label = formatDistanceKm(ly * kLyKm) + " ahead";
        hyperdrive_.jump(driveSituation(false), priced(ahead));
        return;
    }
    const JumpAim aim = priced(jumpAim(*target_));
    const bool going = hyperdrive_.jump(driveSituation(false), aim) == JumpVerdict::Accepted;
    if (going && plan.coil) notify(fmt("Emergency coil: %.0f seconds to charge, hands off the controls", play::kCoilChargeSeconds));
    if (going && aim.facingCity >= 0) {
        // The planet turns during the jump: the way out is above where the city will be then.
        const Planet& p = system_.planets[size_t(aim.facingCity)];
        const Quat then = planetSpin(p, clock_.ahead(hyperdrive_.chargeSeconds() + hyperdrive_.duration(), sharedClock()));
        const SiteFrame f = siteFrame(then);
        hyperdrive_.aimAgain((p.posKm + normalize(f.up * 1.35 - f.north * 0.45) * (p.radiusKm * 1.5) - sysKm_) / kLyKm);
    }
}

// A jump by a set vector (--jump), or a wormhole's.
void Game::startJumpBy(const dvec3& vectorLy, const std::string& label, bool forced, const std::optional<GalaxyDesc>& galaxy) {
    if (forced) {
        hyperdrive_.wormhole(vectorLy, label, galaxy);
        return;
    }
    JumpAim aim;
    aim.toLy = vectorLy;
    aim.label = label;
    aim.galaxy = galaxy;
    hyperdrive_.jump(driveSituation(false), aim);
}

// ---- What the hyperdrive asks of the game ------------------------------------------------------

void Game::DriveLink::loadGalaxy(const GalaxyDesc& desc) { game_.beginLoad(desc); }

void Game::DriveLink::forgetGalaxy() { game_.abandonLoad(); }

bool Game::DriveLink::enterGalaxy() {
    if (!game_.loadReady()) return false;
    game_.switchGalaxy();
    return true;
}

void Game::DriveLink::move(const dvec3& ly) { game_.moveBy(ly); }

void Game::DriveLink::burn(double fuel) {
    if (!game_.rulesHold()) return;
    game_.hold().fuel = std::max(0.0, game_.hold().fuel - fuel);
    game_.keepProgress();
}

void Game::DriveLink::turn(const Quat& rot) { game_.rot_ = rot; }

// A jump to a gate world comes out looking at its city.
void Game::DriveLink::arrived(int facingCity) {
    if (game_.findEarth().active && !game_.findEarth().earthFound && game_.rulesHold()) {
        ++game_.findEarth().jumpsTaken;
        game_.progress_.touch();
    }
    if (facingCity < 0 || facingCity != game_.sitePlanet_) return;
    if (const std::optional<dvec3> city = game_.citySiteKm()) {
        game_.rot_ = game_.lastRot_ = quatLookAt(normalize(*city - game_.sysKm_), game_.siteFrame().up);
        game_.notify("Above the city  -  fly down to the cyan marker");
    }
}

void Game::DriveLink::sound(Sound sound) { game_.synth_->trigger(sound); }

}  // namespace wx
