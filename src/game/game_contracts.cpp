// Courier contracts, credits economy, and settlement market UI.
#include "game/game.h"

namespace wx {

bool Game::atLivingSettlement() const {
    if (!rulesHold() || !inSystem_ || nearPlanet_ < 0 || (!landed_ && !onFoot_) || nearPlanet_ != sitePlanet_) return false;
    if (length(toSiteM(sysKm_)) >= play::kCityFuelRangeM) return false;
    const SettlementState state = planetCivilization(sitePlanet_).state;
    return state == SettlementState::Outpost || state == SettlementState::Metropolis;
}

void Game::refreshContracts() {
    if (!atLivingSettlement()) return;
    const PlanetKey here{frame_.cell, system_.id, sitePlanet_};
    if (contractsOrigin_ == here && !availableContracts_.empty()) return;
    contractsOrigin_ = here;
    availableContracts_ = generateSettlementContracts(*galaxy_, frame_.cell, system_, sitePlanet_, hubPlanetKey(), 3);
}

void Game::checkContractDelivery() {
    if (!rulesHold() || !activeContract() || !atLivingSettlement()) return;
    const PlanetKey here{frame_.cell, system_.id, sitePlanet_};
    if (!(activeContract()->to == here)) return;
    const int64_t reward = activeContract()->reward;
    const std::string cargo = activeContract()->cargo;
    progress_.here().credits += reward;
    progress_.here().activeContract.reset();
    keepProgress();
    synth_->trigger(Sound::GateOpen);
    notify(fmt("Delivered %s (+%lld credits)", cargo.c_str(), static_cast<long long>(reward)));
}

void Game::toggleContractUi() {
    contractUi_ = !contractUi_;
    if (contractUi_) {
        if (atLivingSettlement()) refreshContracts();
        if (atTradeMarket()) {
            currentMarket();
            requestOnlineMarket();
        }
        if (atPlayerOutpost() && !atLivingSettlement()) tradeTab_ = true;
        if (mouseLook_) setMouseLook(false);
    }
}

void Game::acceptContract(int index) {
    if (!atLivingSettlement()) {
        notify("Land at a living city to accept contracts");
        return;
    }
    refreshContracts();
    if (index < 0 || index >= int(availableContracts_.size())) return;
    if (activeContract()) {
        notify("Deliver your active contract first");
        return;
    }
    progress_.here().activeContract = availableContracts_[size_t(index)];
    keepProgress();
    synth_->trigger(Sound::Click);
    notify(fmt("Accepted: %s to %s (+%lld cr)", activeContract()->cargo.c_str(), activeContract()->toName.c_str(),
               static_cast<long long>(activeContract()->reward)));
}

void Game::buyMaterials() {
    if (!atLivingSettlement()) {
        notify("Land at a living city to buy supplies");
        return;
    }
    const double cap = maxMaterialsCapacity(upgrades());
    if (hold().materials >= cap - 1e-6) {
        notify("Materials hold is full");
        return;
    }
    if (credits() < kMaterialsPackCost) {
        notify(fmt("Need %lld credits", static_cast<long long>(kMaterialsPackCost)));
        return;
    }
    progress_.here().credits -= kMaterialsPackCost;
    hold().materials = std::min(cap, hold().materials + kMaterialsPackAmount);
    keepProgress();
    synth_->trigger(Sound::Click);
    notify(fmt("Bought %.0f materials (-%lld cr)", kMaterialsPackAmount, static_cast<long long>(kMaterialsPackCost)));
}

void Game::buyCore() {
    if (!atLivingSettlement()) {
        notify("Land at a living city to buy an energy core");
        return;
    }
    if (hold().cores >= play::kCoresHeld) {
        notify("Energy core hold is full");
        return;
    }
    if (credits() < kEnergyCoreCost) {
        notify(fmt("Need %lld credits", static_cast<long long>(kEnergyCoreCost)));
        return;
    }
    progress_.here().credits -= kEnergyCoreCost;
    hold().cores = std::min(play::kCoresHeld, hold().cores + 1);
    keepProgress();
    synth_->trigger(Sound::Click);
    notify(fmt("Bought 1 energy core (-%lld cr)", static_cast<long long>(kEnergyCoreCost)));
}

void Game::buyUpgrade(int which) {
    if (!atLivingSettlement()) {
        notify("Land at a living city to install upgrades");
        return;
    }
    ShipUpgrades& up = progress_.here().upgrades;
    int* lvl = which == 0 ? &up.fuelEfficiency : (which == 1 ? &up.cargoCapacity : &up.scannerSpeed);
    const int64_t base = which == 0 ? kFuelUpgradeBaseCost : (which == 1 ? kCargoUpgradeBaseCost : kScannerUpgradeBaseCost);
    const char* name = which == 0 ? "Fuel efficiency" : (which == 1 ? "Cargo capacity" : "Scanner speed");
    const int64_t cost = upgradeCost(*lvl, base);
    if (cost < 0) {
        notify(std::string(name) + " is already at max level");
        return;
    }
    if (credits() < cost) {
        notify(fmt("Need %lld credits for %s", static_cast<long long>(cost), name));
        return;
    }
    progress_.here().credits -= cost;
    ++(*lvl);
    keepProgress();
    synth_->trigger(Sound::Ping);
    notify(fmt("%s upgraded to Lv %d (-%lld cr)", name, *lvl, static_cast<long long>(cost)));
}

void Game::targetActiveContract() {
    if (!activeContract()) return;
    const StarId sid = activeContract()->to.star;
    const std::vector<Star> stars = galaxy_->generateCell(sid.cell);
    if (sid.index >= stars.size()) return;
    Target t;
    t.kind = Target::Kind::Star;
    t.star.id = sid;
    t.star.star = stars[sid.index];
    t.star.pos = Galaxy::starPosition(sid.cell, t.star.star);
    t.star.distance = length(t.star.pos - gal_);
    t.name = galaxy_->starName(sid);
    target_ = t;
    synth_->trigger(Sound::Click);
    notify("Targeted contract destination: " + t.name);
}

bool Game::contractUiKey(int key) {
    if (!contractUi_) return false;
    if (key == GLFW_KEY_ESCAPE || key == settings_.key[int(Action::Contracts)]) {
        contractUi_ = false;
        return true;
    }
    if (tradeTab_) return tradeUiKey(key);
    if (key == GLFW_KEY_TAB) {
        tradeTab_ = true;
        if (atTradeMarket()) {
            currentMarket();
            requestOnlineMarket();
        }
        return true;
    }
    if (key >= GLFW_KEY_1 && key <= GLFW_KEY_3) {
        acceptContract(key - GLFW_KEY_1);
        return true;
    }
    if (key == GLFW_KEY_4) {
        buyMaterials();
        return true;
    }
    if (key == GLFW_KEY_5) {
        buyCore();
        return true;
    }
    if (key >= GLFW_KEY_6 && key <= GLFW_KEY_8) {
        buyUpgrade(key - GLFW_KEY_6);
        return true;
    }
    if (key == GLFW_KEY_T && activeContract()) {
        targetActiveContract();
        return true;
    }
    return false;
}

void Game::drawContractUi() {
    if (!contractUi_) return;
    if (tradeTab_) {
        drawTradeUi();
        return;
    }
    TextRenderer& t = *text_;
    ui::Canvas& ui = *ui_;
    using ui::Tone;
    using ui::Type;
    const float W = float(fbW_), H = float(fbH_), cx = std::round(W / 2.0f);
    const float lh = ui.lineHeight(), lhSmall = ui.lineHeight(Type::Small);
    const float w = std::min(W - ui.px(40), ui.px(680));
    const float h = ui.px(470);
    const ui::Rect inside = ui.window(
        {std::round(cx - w / 2), std::round(std::max(ui.px(60), (H - h) / 2)), w, h},
        "Courier Contracts & Settlement Market",
        "Tab: Trade Market   " + keyName(settings_.key[int(Action::Contracts)]) + " or Esc closes");

    float y = inside.y;
    const float step = lh + ui.px(8);
    const ShipUpgrades& up = upgrades();
    ui.text(inside.x, y, fmt("Credits: %lld cr", static_cast<long long>(credits())), Type::Body, ui.tone(Tone::Accent));
    ui.text(inside.x + inside.w, y,
            fmt("Upgrades  Fuel Lv%d  Cargo Lv%d  Scan Lv%d", up.fuelEfficiency, up.cargoCapacity, up.scannerSpeed),
            Type::Small, ui.tone(Tone::Dim), ui::Align::Right);
    y += step + ui.px(4);

    // Active contract section
    t.rect(inside.x, y, inside.w, 1, ui.tone(Tone::Accent, 0.2f));
    y += ui.px(8);
    if (activeContract()) {
        const Contract& c = *activeContract();
        ui.text(inside.x, y, fmt("Active Contract: %s -> %s", c.cargo.c_str(), c.toName.c_str()), Type::Body, ui.tone(Tone::Text));
        ui.text(inside.x + inside.w, y, fmt("+%lld cr", static_cast<long long>(c.reward)), Type::Body, ui.tone(Tone::Accent), ui::Align::Right);
        y += lh + ui.px(4);
        ui.hints(inside.x, y, fmt("From %s (%.1f ly)  -  T: target destination star", c.fromName.c_str(), c.distanceLy));
        y += lhSmall + ui.px(10);
    } else {
        ui.text(inside.x, y, "Active Contract: None", Type::Body, ui.tone(Tone::Dim));
        y += step + ui.px(4);
    }

    // Available contracts & market
    t.rect(inside.x, y, inside.w, 1, ui.tone(Tone::Accent, 0.2f));
    y += ui.px(10);
    const bool atCity = atLivingSettlement();
    if (!atCity) {
        ui.text(inside.x, y, "Land at a living city (Outpost or Metropolis) to accept contracts or trade.", Type::Body, ui.tone(Tone::Warn));
        return;
    }

    ui.text(inside.x, y, "Available Courier Contracts:", Type::Label, ui.tone(Tone::Dim));
    y += lh + ui.px(4);
    if (availableContracts_.empty()) {
        ui.text(inside.x, y, "No courier routes available from this settlement.", Type::Body, ui.tone(Tone::Dim));
        y += step;
    } else {
        for (size_t i = 0; i < availableContracts_.size(); ++i) {
            const Contract& c = availableContracts_[i];
            ui.text(inside.x, y, fmt("[%zu] %s  ->  %s (%.1f ly)", i + 1, c.cargo.c_str(), c.toName.c_str(), c.distanceLy),
                    Type::Body, ui.tone(Tone::Text));
            ui.text(inside.x + inside.w, y, fmt("+%lld cr", static_cast<long long>(c.reward)),
                    Type::Body, ui.tone(Tone::Accent), ui::Align::Right);
            y += step;
        }
    }

    y += ui.px(8);
    t.rect(inside.x, y, inside.w, 1, ui.tone(Tone::Accent, 0.2f));
    y += ui.px(10);
    ui.text(inside.x, y, "Settlement Market & Ship Upgrades:", Type::Label, ui.tone(Tone::Dim));
    y += lh + ui.px(4);

    auto marketRow = [&](int keyNum, const std::string& label, int64_t cost) {
        ui.text(inside.x, y, fmt("[%d] %s", keyNum, label.c_str()), Type::Body, ui.tone(Tone::Text));
        const std::string price = cost < 0 ? "MAX" : fmt("%lld cr", static_cast<long long>(cost));
        const Tone tone = (cost < 0 || credits() < cost) ? Tone::Dim : Tone::Accent;
        ui.text(inside.x + inside.w, y, price, Type::Body, ui.tone(tone), ui::Align::Right);
        y += step;
    };
    marketRow(4, fmt("Buy %.0f Materials", kMaterialsPackAmount), kMaterialsPackCost);
    marketRow(5, "Buy 1 Energy Core", kEnergyCoreCost);
    marketRow(6, fmt("Fuel Efficiency Lv %d (-15%% jump fuel/lv)", up.fuelEfficiency + 1),
              upgradeCost(up.fuelEfficiency, kFuelUpgradeBaseCost));
    marketRow(7, fmt("Cargo Capacity Lv %d (+50 max materials/lv)", up.cargoCapacity + 1),
              upgradeCost(up.cargoCapacity, kCargoUpgradeBaseCost));
    marketRow(8, fmt("Scanner Speed Lv %d (-15%% scan time/lv)", up.scannerSpeed + 1),
              upgradeCost(up.scannerSpeed, kScannerUpgradeBaseCost));
}

}  // namespace wx
