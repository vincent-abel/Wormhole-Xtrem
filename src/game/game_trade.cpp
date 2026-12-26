// In-game commodities trade market UI, player outpost depot detection, and buy/sell loop.
#include "game/game.h"

#include <algorithm>
#include <cmath>

namespace wx {

bool Game::atPlayerOutpost(int* moduleCount, std::string* outpostName) const {
    if (!rulesHold() || !inSystem_ || nearPlanet_ < 0 || (!landed_ && !onFoot_)) return false;
    if (nearPlanet_ >= int(system_.planets.size())) return false;
    const dvec3 relKm = sysKm_ - system_.planets[size_t(nearPlanet_)].posKm;
    const ActiveParcel* nearest = nullptr;
    double bestDist = 1e18;
    for (const ActiveParcel& p : builder_.parcels()) {
        const dvec3 localM = build::worldKmToParcel(p.frame, relKm);
        const double distM = std::hypot(localM.x, localM.z);
        const double reachM = double(p.record.radiusM) + 150.0;
        if (distM <= reachM && distM < bestDist) {
            bestDist = distM;
            nearest = &p;
        }
    }
    if (!nearest) return false;
    if (moduleCount) *moduleCount = int(nearest->structures.size());
    if (outpostName) {
        if (!nearest->record.title.empty()) *outpostName = nearest->record.title;
        else *outpostName = system_.planets[size_t(nearPlanet_)].name + " Outpost";
    }
    return true;
}

bool Game::atTradeMarket() const { return atLivingSettlement() || atPlayerOutpost(); }

MarketState* Game::currentMarket() {
    if (!rulesHold() || !inSystem_ || nearPlanet_ < 0 || nearPlanet_ >= int(system_.planets.size())) return nullptr;
    const bool living = atLivingSettlement();
    int modules = 0;
    std::string outpostName;
    const bool outpost = !living && atPlayerOutpost(&modules, &outpostName);
    if (!living && !outpost) return nullptr;

    const PlanetKey key{frame_.cell, system_.id, nearPlanet_};
    const uint64_t now = unixNow();
    auto& markets = trade().markets;
    auto it = markets.find(key);
    if (it == markets.end()) {
        std::string name;
        MarketProfile profile = MarketProfile::PlayerOutpost;
        if (living) {
            const CivilizationProfile civ = planetCivilization(sitePlanet_);
            profile = marketProfileFor(civ.era, civ.state, false);
            const DiscoveryRecord* disc = worldName(key);
            name = (disc && !disc->customName.empty()) ? disc->customName : system_.planets[size_t(nearPlanet_)].name;
        } else {
            profile = MarketProfile::PlayerOutpost;
            name = outpostName;
        }
        auto [inserted, _] = markets.emplace(
            key, generateMarket(universe_.seed(), key, name, profile, outpost ? modules : 0, now));
        keepProgress();
        return &inserted->second;
    }

    MarketState& m = it->second;
    recoverMarket(m, now);
    if (outpost && m.profile == MarketProfile::PlayerOutpost) {
        updateOutpostModules(m, universe_.seed(), modules);
        if (!outpostName.empty()) m.name = outpostName;
    }
    return &m;
}

void Game::requestOnlineMarket() {
    if (!net_.online() || !inSystem_ || nearPlanet_ < 0 || nearPlanet_ >= int(system_.planets.size())) return;
    net_.queryMarket({frame_.cell, system_.id, nearPlanet_});
}

void Game::applyOnlineMarketSnapshot(const net::MarketSnapshotMsg& snap) {
    if (!isValidMarketProfile(snap.profile)) return;
    const MarketProfile prof = MarketProfile(snap.profile);
    auto& markets = trade().markets;
    auto it = markets.find(snap.planet);
    if (it == markets.end()) {
        MarketState m = generateMarket(universe_.seed(), snap.planet, snap.marketName, prof, snap.outpostModules,
                                       snap.updatedAt);
        it = markets.emplace(snap.planet, std::move(m)).first;
    }
    MarketState& m = it->second;
    m.profile = prof;
    m.outpostModules = std::max(0, snap.outpostModules);
    if (!snap.marketName.empty()) m.name = snap.marketName;
    m.lastUpdateSec = snap.updatedAt;
    for (const net::MarketItemWire& wi : snap.items) {
        if (!isValidCommodityId(wi.commodityId)) continue;
        MarketCommodityState& dst = m.items[size_t(wi.commodityId)];
        dst.stock = std::max(0, wi.stock);
        dst.targetStock = std::max(1, wi.targetStock);
        dst.priceFactor = std::clamp(wi.priceFactor, kMinPriceFactor, kMaxPriceFactor);
    }
}

void Game::applyOnlineMarketUpdate(const net::MarketUpdateMsg& upd) {
    if (!isValidCommodityId(upd.commodityId)) return;
    auto& markets = trade().markets;
    auto it = markets.find(upd.planet);
    if (it == markets.end()) {
        if (inSystem_ && nearPlanet_ >= 0 &&
            PlanetKey{frame_.cell, system_.id, nearPlanet_} == upd.planet) {
            currentMarket();
            it = markets.find(upd.planet);
        }
    }
    if (it == markets.end()) return;
    MarketState& m = it->second;
    MarketCommodityState& dst = m.items[size_t(upd.commodityId)];
    dst.stock = std::max(0, upd.stock);
    if (upd.targetStock > 0) dst.targetStock = upd.targetStock;
    dst.priceFactor = std::clamp(upd.priceFactor, kMinPriceFactor, kMaxPriceFactor);
    if (upd.updatedAt >= m.lastUpdateSec) m.lastUpdateSec = upd.updatedAt;
}

void Game::onOnlineTradeAnswered(const PlanetKey&, Commodity c, int qty, bool isBuy,
                                 bool accepted, int64_t unitPrice, const std::string& why) {
    if (!accepted) {
        notify("Trade failed: " + (why.empty() ? std::string("rejected by server") : why));
        return;
    }
    const int idx = std::clamp(int(c), 0, kCommodityCount - 1);
    TradeCargo& cargo = trade().cargo;
    if (isBuy) {
        const int64_t totalCost = std::max<int64_t>(0, unitPrice) * int64_t(qty);
        progress_.here().credits = std::max<int64_t>(0, progress_.here().credits - totalCost);
        cargo.units[size_t(idx)] += qty;
        cargo.costBasis[size_t(idx)] += totalCost;
        keepProgress();
        synth_->trigger(Sound::Click);
        notify(fmt("Bought %dx %s (-%lld cr)", qty, commoditySpec(c).name,
                   static_cast<long long>(totalCost)));
    } else {
        const int held = cargo.units[size_t(idx)];
        const int soldQty = std::min(qty, held);
        if (soldQty <= 0) return;
        const int64_t totalEarned = std::max<int64_t>(0, unitPrice) * int64_t(soldQty);
        const int64_t basisRemoved = (soldQty == held)
                                         ? cargo.costBasis[size_t(idx)]
                                         : (cargo.costBasis[size_t(idx)] * int64_t(soldQty)) / int64_t(held);
        progress_.here().credits += totalEarned;
        cargo.units[size_t(idx)] -= soldQty;
        cargo.costBasis[size_t(idx)] = std::max<int64_t>(0, cargo.costBasis[size_t(idx)] - basisRemoved);
        const int64_t profit = totalEarned - basisRemoved;
        keepProgress();
        synth_->trigger(Sound::Ping);
        if (profit >= 0) {
            notify(fmt("Sold %dx %s (+%lld cr, profit +%lld)", soldQty, commoditySpec(c).name,
                       static_cast<long long>(totalEarned), static_cast<long long>(profit)));
        } else {
            notify(fmt("Sold %dx %s (+%lld cr, loss %lld)", soldQty, commoditySpec(c).name,
                       static_cast<long long>(totalEarned), static_cast<long long>(profit)));
        }
    }
}

void Game::tradeBuy(int qty) {
    MarketState* m = currentMarket();
    if (!m) {
        notify("Land at a living settlement or player outpost to trade");
        return;
    }
    const Commodity c = Commodity(std::clamp(tradeSelected_, 0, kCommodityCount - 1));
    if (net_.online()) {
        if (qty <= 0) {
            notify(tradeStatusMessage(TradeStatus::InvalidQuantity));
            return;
        }
        const int idx = int(c);
        if (m->items[size_t(idx)].stock < qty) {
            notify(tradeStatusMessage(TradeStatus::InsufficientStock));
            return;
        }
        const double neededVol = commoditySpec(c).unitVolume * double(qty);
        if (trade().cargo.usedVolume() + neededVol > maxTradeCargoVolume(upgrades()) + 1e-6) {
            notify(tradeStatusMessage(TradeStatus::InsufficientCargoSpace));
            return;
        }
        const int64_t estCost = marketBuyPrice(*m, universe_.seed(), c) * int64_t(qty);
        if (progress_.here().credits < estCost) {
            notify(tradeStatusMessage(TradeStatus::InsufficientFunds));
            return;
        }
        net_.marketTrade(m->key, c, qty, true);
        return;
    }
    const TradeResult res = buyCommodity(*m, universe_.seed(), c, qty, progress_.here().credits,
                                         trade().cargo, upgrades(), unixNow());
    if (res.status != TradeStatus::Ok) {
        notify(tradeStatusMessage(res.status));
        return;
    }
    keepProgress();
    synth_->trigger(Sound::Click);
    notify(fmt("Bought %dx %s (-%lld cr)", res.quantity, commoditySpec(c).name,
               static_cast<long long>(res.totalCredits)));
}

void Game::tradeSell(int qty) {
    MarketState* m = currentMarket();
    if (!m) {
        notify("Land at a living settlement or player outpost to trade");
        return;
    }
    const Commodity c = Commodity(std::clamp(tradeSelected_, 0, kCommodityCount - 1));
    if (net_.online()) {
        if (qty <= 0) {
            notify(tradeStatusMessage(TradeStatus::InvalidQuantity));
            return;
        }
        if (trade().cargo.units[size_t(c)] < qty) {
            notify(tradeStatusMessage(TradeStatus::InsufficientCargoOwned));
            return;
        }
        net_.marketTrade(m->key, c, qty, false);
        return;
    }
    const TradeResult res = sellCommodity(*m, universe_.seed(), c, qty, progress_.here().credits,
                                          trade().cargo, unixNow());
    if (res.status != TradeStatus::Ok) {
        notify(tradeStatusMessage(res.status));
        return;
    }
    keepProgress();
    synth_->trigger(Sound::Ping);
    if (res.profit >= 0) {
        notify(fmt("Sold %dx %s (+%lld cr, profit +%lld)", res.quantity, commoditySpec(c).name,
                   static_cast<long long>(res.totalCredits), static_cast<long long>(res.profit)));
    } else {
        notify(fmt("Sold %dx %s (+%lld cr, loss %lld)", res.quantity, commoditySpec(c).name,
                   static_cast<long long>(res.totalCredits), static_cast<long long>(res.profit)));
    }
}

bool Game::tradeUiKey(int key) {
    if (key == GLFW_KEY_TAB) {
        tradeTab_ = false;
        return true;
    }
    if (key >= GLFW_KEY_1 && key <= GLFW_KEY_8) {
        tradeSelected_ = key - GLFW_KEY_1;
        return true;
    }
    if (key == GLFW_KEY_UP || key == GLFW_KEY_W) {
        tradeSelected_ = (tradeSelected_ + kCommodityCount - 1) % kCommodityCount;
        return true;
    }
    if (key == GLFW_KEY_DOWN || key == GLFW_KEY_S) {
        tradeSelected_ = (tradeSelected_ + 1) % kCommodityCount;
        return true;
    }
    if (key == GLFW_KEY_B || key == GLFW_KEY_RIGHT) {
        tradeBuy(1);
        return true;
    }
    if (key == GLFW_KEY_N) {
        tradeBuy(5);
        return true;
    }
    if (key == GLFW_KEY_V || key == GLFW_KEY_LEFT) {
        tradeSell(1);
        return true;
    }
    if (key == GLFW_KEY_X) {
        tradeSell(5);
        return true;
    }
    return false;
}

void Game::drawTradeUi() {
    TextRenderer& t = *text_;
    ui::Canvas& ui = *ui_;
    using ui::Tone;
    using ui::Type;

    const float W = float(fbW_), H = float(fbH_), cx = std::round(W / 2.0f);
    const float lh = ui.lineHeight(), lhSmall = ui.lineHeight(Type::Small);
    const bool online = net_.online();
    const float w = std::min(W - ui.px(40), ui.px(760));
    const float h = ui.px(online ? 560 : 520);
    const ui::Rect inside = ui.window(
        {std::round(cx - w / 2), std::round(std::max(ui.px(50), (H - h) / 2)), w, h},
        online ? "Galactic Commodities Market   [ONLINE SHARED MARKET]" : "Galactic Commodities Market",
        "Tab: Contracts   " + keyName(settings_.key[int(Action::Contracts)]) + " or Esc closes");

    MarketState* market = currentMarket();
    const TradeCargo& cargo = trade().cargo;
    const double maxVol = maxTradeCargoVolume(upgrades());
    const double usedVol = cargo.usedVolume();

    float y = inside.y;
    const float step = lh + ui.px(6);

    // Header row: credits & active market info
    ui.text(inside.x, y, fmt("Credits: %lld cr", static_cast<long long>(credits())), Type::Body, ui.tone(Tone::Accent));
    if (market) {
        std::string info = market->name + " (" + marketProfileName(market->profile);
        if (market->profile == MarketProfile::PlayerOutpost) {
            info += fmt(", %d mod", market->outpostModules);
        }
        info += ")";
        ui.text(inside.x + inside.w, y, info, Type::Small, ui.tone(Tone::Text), ui::Align::Right);
    } else {
        ui.text(inside.x + inside.w, y, "Not docked at a market", Type::Small, ui.tone(Tone::Warn), ui::Align::Right);
    }
    y += lh + ui.px(6);

    // Cargo capacity bar
    const double fill = maxVol > 0.0 ? std::clamp(usedVol / maxVol, 0.0, 1.0) : 0.0;
    ui.text(inside.x, y, fmt("Trade Cargo: %.1f / %.0f vol (%d units)", usedVol, maxVol, cargo.totalUnits()),
            Type::Small, ui.tone(Tone::Dim));
    ui.progress({inside.x + ui.px(250), y + ui.px(5), inside.w - ui.px(250), ui.px(6)},
                float(fill), fill > 0.9 ? Tone::Warn : Tone::Accent);
    y += lhSmall + ui.px(10);

    t.rect(inside.x, y, inside.w, 1, ui.tone(Tone::Accent, 0.2f));
    y += ui.px(8);

    // Column headers
    const float colStock = inside.x + inside.w * 0.38f;
    const float colBuy = inside.x + inside.w * 0.54f;
    const float colSell = inside.x + inside.w * 0.69f;
    const float colHeld = inside.x + inside.w;

    ui.text(inside.x, y, "Commodity", Type::Small, ui.tone(Tone::Dim));
    ui.text(colStock, y, "Stock", Type::Small, ui.tone(Tone::Dim), ui::Align::Right);
    ui.text(colBuy, y, "Buy", Type::Small, ui.tone(Tone::Dim), ui::Align::Right);
    ui.text(colSell, y, "Sell", Type::Small, ui.tone(Tone::Dim), ui::Align::Right);
    ui.text(colHeld, y, "Held / Est. Profit", Type::Small, ui.tone(Tone::Dim), ui::Align::Right);
    y += lhSmall + ui.px(6);

    const uint64_t seed = universe_.seed();
    for (int i = 0; i < kCommodityCount; ++i) {
        const Commodity c = Commodity(i);
        const CommoditySpec& spec = commoditySpec(c);
        const bool sel = (i == tradeSelected_);
        if (sel) {
            t.rect(inside.x - ui.px(6), y - ui.px(2), inside.w + ui.px(12), lh + ui.px(4),
                   ui.tone(Tone::Accent, 0.14f));
        }

        const int held = cargo.units[size_t(i)];
        const std::string label = fmt("[%d] %s (%.1fv)", i + 1, spec.name, spec.unitVolume);
        ui.text(inside.x, y, label, Type::Body, ui.tone(sel ? Tone::Accent : Tone::Text));

        if (market) {
            const int stock = market->items[size_t(i)].stock;
            const int64_t buyP = marketBuyPrice(*market, seed, c);
            const int64_t sellP = marketSellPrice(*market, seed, c);
            const double ratio = marketPriceRatio(*market, seed, c);
            const Tone buyTone = ratio <= 0.80 ? Tone::Accent : (ratio >= 1.25 ? Tone::Warn : Tone::Text);

            ui.text(colStock, y, fmt("%d", stock), Type::Body, ui.tone(stock > 0 ? Tone::Text : Tone::Dim), ui::Align::Right);
            ui.text(colBuy, y, fmt("%lld", static_cast<long long>(buyP)), Type::Body, ui.tone(buyTone), ui::Align::Right);
            ui.text(colSell, y, fmt("%lld", static_cast<long long>(sellP)), Type::Body, ui.tone(Tone::Text), ui::Align::Right);

            if (held > 0) {
                const int64_t avg = cargo.averageBuyPrice(c);
                const int64_t delta = sellP - avg;
                const Tone pTone = delta > 0 ? Tone::Accent : (delta < 0 ? Tone::Warn : Tone::Dim);
                ui.text(colHeld, y, fmt("%d (%+lld/u)", held, static_cast<long long>(delta)),
                        Type::Body, ui.tone(pTone), ui::Align::Right);
            } else {
                const char* tag = ratio <= 0.80 ? "LOW" : (ratio >= 1.25 ? "HIGH" : "-");
                ui.text(colHeld, y, fmt("0  %s", tag), Type::Small, ui.tone(Tone::Dim), ui::Align::Right);
            }
        } else {
            ui.text(colStock, y, "-", Type::Body, ui.tone(Tone::Dim), ui::Align::Right);
            ui.text(colBuy, y, fmt("%lld", static_cast<long long>(spec.basePrice)), Type::Body, ui.tone(Tone::Dim), ui::Align::Right);
            ui.text(colSell, y, "-", Type::Body, ui.tone(Tone::Dim), ui::Align::Right);
            if (held > 0) {
                ui.text(colHeld, y, fmt("%d (avg %lld)", held, static_cast<long long>(cargo.averageBuyPrice(c))),
                        Type::Body, ui.tone(Tone::Text), ui::Align::Right);
            } else {
                ui.text(colHeld, y, "0", Type::Small, ui.tone(Tone::Dim), ui::Align::Right);
            }
        }
        y += step;
    }

    y += ui.px(6);
    t.rect(inside.x, y, inside.w, 1, ui.tone(Tone::Accent, 0.2f));
    y += ui.px(8);

    // Best known trade routes section
    std::vector<MarketState> known;
    known.reserve(trade().markets.size());
    for (const auto& [_, m] : trade().markets) known.push_back(m);
    const std::vector<TradeRoute> routes = bestTradeRoutes(known, seed, 3);

    ui.text(inside.x, y, fmt("Best Known Trade Routes (%zu markets visited):", known.size()),
            Type::Label, ui.tone(Tone::Dim));
    y += lhSmall + ui.px(6);
    if (routes.empty()) {
        ui.text(inside.x, y, "Visit at least two settlements or outposts to discover profitable trade routes.",
                Type::Small, ui.tone(Tone::Dim));
        y += lhSmall + ui.px(6);
    } else {
        for (const TradeRoute& r : routes) {
            const std::string routeStr = fmt("%s: %s -> %s", commoditySpec(r.commodity).name,
                                             r.fromName.c_str(), r.toName.c_str());
            ui.text(inside.x, y, routeStr, Type::Small, ui.tone(Tone::Text));
            ui.text(inside.x + inside.w, y, fmt("+%lld cr/u (%lld -> %lld)",
                                                static_cast<long long>(r.profitPerUnit),
                                                static_cast<long long>(r.buyPrice),
                                                static_cast<long long>(r.sellPrice)),
                    Type::Small, ui.tone(Tone::Accent), ui::Align::Right);
            y += lhSmall + ui.px(4);
        }
    }

    // Active multiplayer trade hubs & player outposts when connected
    if (online) {
        std::vector<std::string> hubs;
        for (const BeaconRecord& b : net_.directory()) {
            const bool isHub = (b.code == "HUB");
            const bool isOutpost = (b.code.rfind("P-", 0) == 0);
            if (!isHub && !isOutpost) continue;
            std::string label = !b.title.empty() ? b.title : (!b.worldName.empty() ? b.worldName : b.code);
            if (isOutpost && !b.ownerName.empty()) label += " (" + b.ownerName + ")";
            if (b.onlineCount > 0) label += fmt(" [%u]", unsigned(b.onlineCount));
            hubs.push_back(std::move(label));
            if (hubs.size() >= 3) break;
        }
        y += ui.px(4);
        if (!hubs.empty()) {
            std::string line = "Active Online Trade Hubs: ";
            for (size_t i = 0; i < hubs.size(); ++i) {
                if (i > 0) line += "  |  ";
                line += hubs[i];
            }
            ui.text(inside.x, y, line, Type::Small, ui.tone(Tone::Accent));
        } else {
            ui.text(inside.x, y, "Active Online Trade Hubs: press " + keyName(settings_.key[int(Action::Directory)]) +
                                     " to refresh galactic directory",
                    Type::Small, ui.tone(Tone::Dim));
        }
    }

    // Footer controls hint
    const float footerY = inside.y + inside.h - lhSmall;
    ui.hints(inside.x, footerY, "[1-8/Up/Down] Select   [B] Buy 1x  [N] Buy 5x   [V] Sell 1x  [X] Sell 5x   [Tab] Contracts");
}

float Game::drawTradeBadge(float x, float y) {
    if (!rulesHold()) return y;
    const bool docked = atTradeMarket();
    const int units = trade().cargo.totalUnits();
    if (!docked && units <= 0) return y;

    ui::Canvas& ui = *ui_;
    using ui::Tone;
    using ui::Type;
    const float pad = ui.px(14), lh = ui.lineHeight(Type::Label);
    const ui::Rect box{x, y, ui.px(250), 2 * ui.px(8) + lh};
    ui.panel(box, 0.55f);
    const float at = box.y + ui.px(8);
    if (docked) {
        const std::string k = keyName(settings_.key[int(Action::Contracts)]);
        ui.text(box.x + pad, at, "MARKET DOCKED", Type::Label, ui.tone(Tone::Accent));
        ui.text(box.x + box.w - pad, at, k + ": trade", Type::Label, ui.tone(Tone::Text), ui::Align::Right);
    } else {
        ui.text(box.x + pad, at, "TRADE CARGO", Type::Label, ui.tone(Tone::Dim));
        ui.text(box.x + box.w - pad, at, fmt("%d u (%.0f/%.0f)", units, trade().cargo.usedVolume(),
                                             maxTradeCargoVolume(upgrades())),
                Type::Label, ui.tone(Tone::Text), ui::Align::Right);
    }
    return box.y + box.h;
}

}  // namespace wx
