// The loop seen from the game: which rules hold, which ledger says what is lit and taken, and what
// the pilot has gathered (game/progress.h).
#include "game/game.h"

namespace wx {

uint64_t Game::unixNow() const {
    return uint64_t(std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count());
}

// A scripted view shows a place, it does not play: every gate is lit and nothing costs anything.
// --play-rules holds a scene to the rules as well.
bool Game::rulesHold() const { return tour_ == Tour::Off && (opt_.playRules || (opt_.scene.empty() && !opt_.hasJump && !opt_.hasJumpGalaxy)); }

// The universe being played, the pilot's own ledger of it, and the server's when there is one.
void Game::followProgress() {
    const PlanetKey hub = universe_.home().params.isMilkyWay ? kEarthPlanetKey : PlanetKey{};
    progress_.follow(universe_.seed(), hub);
    naming_.clear();
}

WorldLedger& Game::ledger() { return net_.online() ? serverLedger_ : progress_.here().world; }
const WorldLedger& Game::ledger() const { return net_.online() ? serverLedger_ : progress_.here().world; }

bool Game::gateLit(const PlanetKey& gate) const { return !rulesHold() || ledger().lit(gate); }

// Written now and then, and as the game ends; what must not be lost says so at once.
void Game::saveProgress(bool now) {
    if (!now && time_ - progressSavedAt_ < 5.0) return;
    progressSavedAt_ = time_;
    std::string error;
    if (!progress_.save(error, unixNow())) notify("Progress not saved: " + error);
}

void Game::keepProgress() {
    progress_.touch();
    saveProgress(true);
}

// ---- Fuel --------------------------------------------------------------------------------------

Game::JumpPlan Game::planJump() const {
    JumpPlan plan;
    plan.to = target_;
    if (!rulesHold()) return plan;
    const double ly = target_ ? length(targetOffsetLy(*target_)) : hyperdrive_.freeJumpLy();
    const bool inside = target_ && inSystem_ && (target_->kind == Target::Kind::Planet ||
                                                 (target_->kind == Target::Kind::Star && target_->star.id == system_.id));
    const bool galaxy = target_ && target_->kind == Target::Kind::Galaxy;
    plan.fuel = jumpFuel(ly, inside) * fuelEfficiencyMultiplier(upgrades());
    if (plan.fuel <= hold().fuel) return plan;
    // Too far. As long as some star is within reach of the tank the pilot chooses another way; when
    // none is, the emergency coil takes the ship where it was going if that is near, or to the
    // nearest star, so that nobody is ever stranded.
    StarHit nearest;
    const bool found = stars_->nearest(gal_, nearest, inSystem_ ? &system_.id : nullptr);
    if ((found && jumpFuel(nearest.distance, false) <= hold().fuel) || (!found && galaxy)) {
        plan.possible = false;
        return plan;
    }
    plan.coil = true;
    plan.fuel = 0;
    // (The star of this system is no way out: the ship is already at it.)
    const bool near = (inside && target_->kind == Target::Kind::Planet) || (target_ && target_->kind == Target::Kind::Star && !inside && ly <= play::kCoilLy);
    if (near || !found) return plan;
    Target to;
    to.kind = Target::Kind::Star;
    to.star = nearest;
    to.name = galaxy_->starName(nearest.id);
    plan.to = to;
    return plan;
}

std::string Game::planText(const JumpPlan& plan) const {
    if (!rulesHold()) return {};
    if (plan.coil) return "emergency coil";
    if (target_ && target_->kind == Target::Kind::Galaxy) return "out of reach";
    return fmt("fuel %.1f", plan.fuel);
}

// What fills the tank where the ship is: a living city it stands in, the ice it stands on, or the
// gas of a giant it skims slowly. The ship goes on drinking while its pilot walks about.
Game::Refuel Game::refuelSource() const {
    if (!rulesHold() || !inSystem_ || hole_.falling() || hyperdrive_.phase() == Drive::Hyper) return Refuel::None;
    const bool parked = onFoot_ && shipIsHere() && shipArriving_ <= 0;
    if (onFoot_ && !parked) return Refuel::None;
    const int world = parked ? parked_.planet : nearPlanet_;
    if (world < 0 || world >= int(system_.planets.size())) return Refuel::None;
    const Planet& p = system_.planets[size_t(world)];
    const dvec3 shipKm = parked ? parked_.posKm : sysKm_;
    if (parked || landed_) {
        if (world == sitePlanet_ && length(toSiteM(shipKm)) < play::kCityFuelRangeM) {
            const SettlementState state = planetCivilization(world).state;
            if (state == SettlementState::Outpost || state == SettlementState::Metropolis) return Refuel::City;
        }
        return p.type == PlanetType::Ice ? Refuel::Ice : Refuel::None;
    }
    const bool giant = !isLandable(p.type), slow = speedKmS_ < play::kGiantSlowRadiiPerS * p.radiusKm;
    return giant && slow && length(shipKm - p.posKm) < play::kGiantRadii * p.radiusKm ? Refuel::Scoop : Refuel::None;
}

void Game::updateFuel(double dt) {
    refuel_ = Refuel::None;
    if (hold().fuel >= play::kTank || !rulesHold()) return;
    refuel_ = refuelSource();
    const double before = hold().fuel;
    switch (refuel_) {
        case Refuel::None: return;
        case Refuel::City: hold().fuel = play::kTank; break;
        case Refuel::Scoop: hold().fuel += play::kGiantFuelPerS * dt; break;
        case Refuel::Ice: hold().fuel += play::kIceFuelPerS * dt; break;
    }
    hold().fuel = std::min(hold().fuel, play::kTank);
    if (hold().fuel == before) return;
    progress_.touch();
    if (hold().fuel >= play::kTank) {
        saveProgress(true);
        notify(refuel_ == Refuel::City ? "The people of the city filled the tank" : "The tank is full");
    }
}

// What the ship holds: three gauges, always in sight while the rules hold.
float Game::drawHold(float x, float y) {
    if (!rulesHold()) return y;
    ui::Canvas& ui = *ui_;
    using ui::Tone;
    using ui::Type;
    const Hold& h = hold();
    struct Row {
        const char* name;
        std::string value;
        double level;
        Tone tone;
    };
    const double maxMat = maxMaterialsCapacity(upgrades());
    const Row rows[] = {
        {"FUEL", fmt("%.0f / %.0f", std::floor(h.fuel + 1e-6), play::kTank), h.fuel / play::kTank, h.fuel < 10.0 ? Tone::Danger : h.fuel < 25.0 ? Tone::Warn : Tone::Accent},
        {"ENERGY CORES", fmt("%d / %d", h.cores, play::kCoresHeld), double(h.cores) / play::kCoresHeld, Tone::Accent},
        {"MATERIALS", fmt("%.0f / %.0f", std::floor(h.materials + 1e-6), maxMat), h.materials / maxMat, Tone::Accent},
    };
    const float pad = ui.px(14), lh = ui.lineHeight(Type::Label), step = lh + ui.px(11);
    const bool hasContract = activeContract().has_value();
    const float extraH = lh + ui.px(8) + (hasContract ? lh + ui.px(6) : 0.0f);
    const ui::Rect box{x, y, ui.px(250), 2 * ui.px(9) + 3 * step - ui.px(4) + extraH};
    ui.panel(box, 0.55f);
    float at = box.y + ui.px(9);
    for (const Row& row : rows) {
        ui.text(box.x + pad, at, row.name, Type::Label, ui.tone(Tone::Dim));
        ui.text(box.x + box.w - pad, at, row.value, Type::Label, ui.tone(row.tone == Tone::Accent ? Tone::Text : row.tone), ui::Align::Right);
        ui.progress({box.x + pad, at + lh + ui.px(2), box.w - 2 * pad, ui.px(3)}, float(row.level), row.tone);
        at += step;
    }
    ui.text(box.x + pad, at + ui.px(2), "CREDITS", Type::Label, ui.tone(Tone::Dim));
    ui.text(box.x + box.w - pad, at + ui.px(2), fmt("%lld cr", static_cast<long long>(credits())), Type::Label, ui.tone(Tone::Accent), ui::Align::Right);
    if (hasContract) {
        const Contract& c = *activeContract();
        at += lh + ui.px(6);
        ui.text(box.x + pad, at, fmt("CONTRACT: %s", c.toName.c_str()), Type::Label, ui.tone(Tone::Text));
        ui.text(box.x + box.w - pad, at, fmt("+%lld", static_cast<long long>(c.reward)), Type::Label, ui.tone(Tone::Accent), ui::Align::Right);
    }
    return box.y + box.h;
}

void Game::recordEarthClue(const PlanetKey& source, const dvec3& starPos, const std::string& sourceName,
                           double precisionScale) {
    FindEarthQuest& q = findEarth();
    if (!recordClue(q, universe_.seed(), source, starPos, sourceName, precisionScale)) return;
    keepProgress();
    const EarthTriangulation tri = triangulateEarth(q, gal_);
    const std::string bonus = precisionScale < 0.99 ? " [pinpoint bonus]" : std::string();
    if (tri.valid) {
        notify(fmt("Earth clue #%zu recorded (%s)%s  -  %s", q.clues.size(), sourceName.c_str(), bonus.c_str(), tri.sectorHint.c_str()));
    } else {
        notify(fmt("Earth clue #%zu recorded (%s)%s  -  %zu / %zu for triangulation",
                   q.clues.size(), sourceName.c_str(), bonus.c_str(), q.clues.size(), kTriangulationMinClues));
    }
}

void Game::checkFindEarthCompletion() {
    FindEarthQuest& q = findEarth();
    if (!q.active || q.earthFound) return;
    if (!checkEarthFound(q, frame_.cell, inSystem_ ? system_.id : StarId{}, nearPlanet_, inSystem_, gal_, unixNow())) return;
    progress_.here().credits += kFindEarthCreditBonus;
    keepProgress();
    questCompleteBannerTime_ = time_;
    if (synth_) synth_->trigger(Sound::GateOpen);
    notify(fmt("EARTH FOUND! Welcome home (+%lld credits)", static_cast<long long>(kFindEarthCreditBonus)));
}

}  // namespace wx
