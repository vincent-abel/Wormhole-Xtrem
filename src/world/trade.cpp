// Inter-outpost trade & era-based dynamic economy implementation (world/trade.h).
#include "world/trade.h"

#include <algorithm>
#include <cmath>

#include "core/hash.h"

namespace wx {

namespace {

constexpr std::array<CommoditySpec, kCommodityCount> kSpecs = {{
    {Commodity::RawOre, "raw_ore", "Raw Ore", "Unrefined metallic minerals and silicates", 40, 2.0},
    {Commodity::RefinedAlloys, "refined_alloys", "Refined Alloys", "Structural plating and hardened industrial beams", 95, 2.0},
    {Commodity::Organics, "organics", "Organics", "Bio-cultures, botanicals, and frontier provisions", 55, 1.5},
    {Commodity::Electronics, "electronics", "Electronics", "Micro-processors, sensors, and avionics boards", 165, 1.0},
    {Commodity::EnergyCores, "energy_cores", "Energy Cores", "High-density plasma cells and reactor capacitors", 340, 2.5},
    {Commodity::CulturalRelics, "cultural_relics", "Cultural Relics", "Ancient carvings, manuscripts, and artisan heirlooms", 260, 1.0},
    {Commodity::MedicalSupplies, "medical_supplies", "Medical Supplies", "Biomed packs, antivirals, and surgical kits", 130, 1.0},
    {Commodity::LuxuryGoods, "luxury_goods", "Luxury Goods", "Fine textiles, exotic spices, and bespoke crafts", 210, 1.5},
}};

// Base price multipliers per MarketProfile x Commodity.
// Values < 1.0 indicate local surplus (cheap); values > 1.0 indicate high local demand (expensive).
constexpr double kProfilePriceMult[kMarketProfileCount][kCommodityCount] = {
    // RawOre  Alloys  Organics  Elec   Cores  Relics  Medical  Luxury
    {  0.75,   1.65,   0.55,     1.45,  1.30,  0.60,   1.75,    0.90 },   // Prehistoric
    {  0.85,   1.60,   0.65,     1.50,  1.35,  0.60,   1.70,    0.65 },   // Medieval
    {  0.55,   0.60,   1.15,     1.65,  1.70,  1.10,   1.25,    1.20 },   // Industrial
    {  1.60,   1.10,   1.30,     0.55,  0.65,  1.75,   0.60,    1.65 },   // SciFiMetropolis
    {  1.25,   1.30,   1.00,     1.05,  1.30,  0.95,   1.10,    0.95 },   // PlayerOutpost (base before module bonus)
};

// Base equilibrium stock per MarketProfile x Commodity.
constexpr int kProfileBaseStock[kMarketProfileCount][kCommodityCount] = {
    // RawOre  Alloys  Organics  Elec  Cores  Relics  Medical  Luxury
    {  30,     6,      48,       4,    4,     22,     5,       12 },   // Prehistoric
    {  24,     8,      42,       5,    5,     26,     6,       28 },   // Medieval
    {  52,     46,     16,       8,    7,     10,     14,      12 },   // Industrial
    {  10,     24,     14,       48,   32,    6,      44,      8  },   // SciFiMetropolis
    {  12,     10,     18,       14,   8,     10,     14,      12 },   // PlayerOutpost (scales with modules)
};

constexpr double kBuySpread = 1.04;
constexpr double kSellSpread = 0.96;
constexpr double kMaxOutpostModules = 32.0;

int commodityIndex(Commodity c) {
    const int idx = int(c);
    return (idx >= 0 && idx < kCommodityCount) ? idx : 0;
}

int profileIndex(MarketProfile p) {
    const int idx = int(p);
    return (idx >= 0 && idx < kMarketProfileCount) ? idx : int(MarketProfile::PlayerOutpost);
}

// Deterministic per-(universe, market, commodity) price jitter in [0.92, 1.08].
double localPriceJitter(uint64_t universeSeed, const PlanetKey& key, int idx) {
    const uint64_t h = hashCombine(universeSeed, PlanetKeyHash{}(key), uint64_t(idx), 0x747261646550ull);
    Rng rng(h);
    return rng.range(0.92, 1.08);
}

// Deterministic per-(universe, market, commodity) stock jitter in [0.80, 1.20].
double localStockJitter(uint64_t universeSeed, const PlanetKey& key, int idx) {
    const uint64_t h = hashCombine(universeSeed, PlanetKeyHash{}(key), uint64_t(idx), 0x747261646553ull);
    Rng rng(h);
    return rng.range(0.80, 1.20);
}

double effectiveProfileMult(MarketProfile profile, int outpostModules, int idx) {
    double mult = kProfilePriceMult[profileIndex(profile)][idx];
    if (profile == MarketProfile::PlayerOutpost) {
        const double scaled = std::clamp(double(outpostModules), 0.0, kMaxOutpostModules);
        const Commodity c = Commodity(idx);
        // Growing player outposts have rising frontier demand for building materials & energy cores.
        if (c == Commodity::RawOre || c == Commodity::RefinedAlloys || c == Commodity::EnergyCores) {
            mult += scaled * 0.012;   // up to +0.384x at 32 modules
        } else if (c == Commodity::Electronics || c == Commodity::MedicalSupplies) {
            mult += scaled * 0.004;   // mild support demand
        }
    }
    return mult;
}

int computeTargetStock(uint64_t universeSeed, const PlanetKey& key, MarketProfile profile,
                       int outpostModules, int idx) {
    double base = double(kProfileBaseStock[profileIndex(profile)][idx]);
    if (profile == MarketProfile::PlayerOutpost) {
        const double scaled = std::clamp(double(outpostModules), 0.0, kMaxOutpostModules);
        base *= (1.0 + scaled * 0.06);   // larger depots carry deeper inventory
    }
    const double jitter = localStockJitter(universeSeed, key, idx);
    return std::max(2, int(std::llround(base * jitter)));
}

double midPriceDouble(const MarketState& market, uint64_t universeSeed, int idx) {
    const double base = double(kSpecs[size_t(idx)].basePrice);
    const double prof = effectiveProfileMult(market.profile, market.outpostModules, idx);
    const double jitter = localPriceJitter(universeSeed, market.key, idx);
    const double dyn = std::clamp(market.items[size_t(idx)].priceFactor, kMinPriceFactor, kMaxPriceFactor);
    return base * prof * jitter * dyn;
}

}  // namespace

double marketPriceShiftStep(int targetStock, int qty) {
    if (qty <= 0) return 0.0;
    const double depth = std::max(10.0, double(targetStock));
    return 0.35 * double(qty) / depth;
}

const CommoditySpec& commoditySpec(Commodity c) { return kSpecs[size_t(commodityIndex(c))]; }

const std::array<CommoditySpec, kCommodityCount>& allCommodities() { return kSpecs; }

bool parseCommodity(const std::string& code, Commodity& out) {
    for (const CommoditySpec& s : kSpecs) {
        if (code == s.code) {
            out = s.id;
            return true;
        }
    }
    return false;
}

const char* marketProfileName(MarketProfile profile) {
    switch (profile) {
        case MarketProfile::Prehistoric:     return "Prehistoric";
        case MarketProfile::Medieval:        return "Medieval";
        case MarketProfile::Industrial:      return "Industrial";
        case MarketProfile::SciFiMetropolis: return "Sci-Fi Metropolis";
        case MarketProfile::PlayerOutpost:   return "Player Outpost";
    }
    return "Frontier Market";
}

MarketProfile marketProfileFor(CivilizationEra era, SettlementState state, bool isPlayerOutpost) {
    if (isPlayerOutpost) return MarketProfile::PlayerOutpost;
    switch (era) {
        case CivilizationEra::Prehistoric: return MarketProfile::Prehistoric;
        case CivilizationEra::Medieval:    return MarketProfile::Medieval;
        case CivilizationEra::Industrial:  return MarketProfile::Industrial;
        case CivilizationEra::SciFi:       return MarketProfile::SciFiMetropolis;
        case CivilizationEra::None:
            return state == SettlementState::Metropolis ? MarketProfile::SciFiMetropolis : MarketProfile::PlayerOutpost;
    }
    return MarketProfile::PlayerOutpost;
}

double maxTradeCargoVolume(const ShipUpgrades& u) {
    const int lvl = std::clamp(u.cargoCapacity, 0, ShipUpgrades::kMaxLevel);
    return kBaseTradeCargoVolume + kCargoVolumePerUpgrade * double(lvl);
}

MarketState generateMarket(uint64_t universeSeed, const PlanetKey& key, const std::string& name,
                           MarketProfile profile, int outpostModules, uint64_t nowSec) {
    MarketState m;
    m.key = key;
    m.name = name;
    m.profile = profile;
    m.outpostModules = std::max(0, outpostModules);
    m.lastUpdateSec = nowSec;
    for (int i = 0; i < kCommodityCount; ++i) {
        const int target = computeTargetStock(universeSeed, key, profile, m.outpostModules, i);
        m.items[size_t(i)] = {target, target, 1.0};
    }
    return m;
}

void updateOutpostModules(MarketState& market, uint64_t universeSeed, int newModules) {
    const int clamped = std::max(0, newModules);
    if (market.profile != MarketProfile::PlayerOutpost || market.outpostModules == clamped) return;
    market.outpostModules = clamped;
    for (int i = 0; i < kCommodityCount; ++i) {
        MarketCommodityState& item = market.items[size_t(i)];
        const int oldTarget = std::max(1, item.targetStock);
        const int newTarget = computeTargetStock(universeSeed, market.key, market.profile, clamped, i);
        const double ratio = double(item.stock) / double(oldTarget);
        item.targetStock = newTarget;
        item.stock = std::clamp(int(std::llround(ratio * double(newTarget))), 0, newTarget * 3);
    }
}

void recoverCommodity(MarketCommodityState& item, uint64_t lastUpdateSec, uint64_t nowSec) {
    if (nowSec <= lastUpdateSec) return;
    const double dt = double(nowSec - lastUpdateSec);
    const double alpha = 1.0 - std::exp(-dt / kMarketRecoveryTauSec);
    item.priceFactor = std::clamp(item.priceFactor + (1.0 - item.priceFactor) * alpha,
                                  kMinPriceFactor, kMaxPriceFactor);
    if (std::fabs(item.priceFactor - 1.0) < 1e-4) item.priceFactor = 1.0;

    if (item.stock != item.targetStock) {
        const int diff = item.targetStock - item.stock;
        int step = int(std::llround(double(diff) * alpha));
        if (step == 0 && dt >= 120.0) step = diff > 0 ? 1 : -1;
        item.stock = std::clamp(item.stock + step, 0, std::max(item.targetStock * 3, 1));
    }
}

void recoverMarket(MarketState& market, uint64_t nowSec) {
    if (nowSec <= market.lastUpdateSec) {
        if (market.lastUpdateSec == 0) market.lastUpdateSec = nowSec;
        return;
    }
    for (MarketCommodityState& item : market.items) {
        recoverCommodity(item, market.lastUpdateSec, nowSec);
    }
    market.lastUpdateSec = nowSec;
}

int64_t marketBuyPrice(const MarketState& market, uint64_t universeSeed, Commodity c) {
    const double mid = midPriceDouble(market, universeSeed, commodityIndex(c));
    return std::max<int64_t>(1, int64_t(std::llround(mid * kBuySpread)));
}

int64_t marketSellPrice(const MarketState& market, uint64_t universeSeed, Commodity c) {
    const double mid = midPriceDouble(market, universeSeed, commodityIndex(c));
    const int64_t buy = std::max<int64_t>(1, int64_t(std::llround(mid * kBuySpread)));
    const int64_t sell = std::max<int64_t>(1, int64_t(std::llround(mid * kSellSpread)));
    return std::min(sell, buy);
}

double marketPriceRatio(const MarketState& market, uint64_t universeSeed, Commodity c) {
    const int idx = commodityIndex(c);
    const double base = double(kSpecs[size_t(idx)].basePrice);
    if (base <= 0.0) return 1.0;
    return midPriceDouble(market, universeSeed, idx) / base;
}

int TradeCargo::totalUnits() const {
    int sum = 0;
    for (int u : units) sum += std::max(0, u);
    return sum;
}

double TradeCargo::usedVolume() const {
    double vol = 0.0;
    for (int i = 0; i < kCommodityCount; ++i) {
        vol += double(std::max(0, units[size_t(i)])) * kSpecs[size_t(i)].unitVolume;
    }
    return vol;
}

int64_t TradeCargo::averageBuyPrice(Commodity c) const {
    const int idx = commodityIndex(c);
    if (units[size_t(idx)] <= 0) return 0;
    return costBasis[size_t(idx)] / int64_t(units[size_t(idx)]);
}

void TradeCargo::clear() {
    units.fill(0);
    costBasis.fill(0);
}

const char* tradeStatusMessage(TradeStatus status) {
    switch (status) {
        case TradeStatus::Ok:                     return "Trade complete";
        case TradeStatus::InvalidQuantity:        return "Invalid trade quantity";
        case TradeStatus::InsufficientStock:      return "Insufficient market stock";
        case TradeStatus::InsufficientFunds:      return "Insufficient credits";
        case TradeStatus::InsufficientCargoSpace: return "Cargo hold full";
        case TradeStatus::InsufficientCargoOwned: return "Not enough cargo in hold";
    }
    return "Trade unavailable";
}

TradeResult buyCommodity(MarketState& market, uint64_t universeSeed, Commodity c, int qty,
                         int64_t& credits, TradeCargo& cargo, const ShipUpgrades& upgrades,
                         uint64_t nowSec) {
    TradeResult res;
    if (qty <= 0) {
        res.status = TradeStatus::InvalidQuantity;
        return res;
    }
    if (nowSec > 0) recoverMarket(market, nowSec);

    const int idx = commodityIndex(c);
    MarketCommodityState& item = market.items[size_t(idx)];
    if (item.stock < qty) {
        res.status = TradeStatus::InsufficientStock;
        return res;
    }

    const double neededVol = kSpecs[size_t(idx)].unitVolume * double(qty);
    const double maxVol = maxTradeCargoVolume(upgrades);
    if (cargo.usedVolume() + neededVol > maxVol + 1e-6) {
        res.status = TradeStatus::InsufficientCargoSpace;
        return res;
    }

    const int64_t unitPrice = marketBuyPrice(market, universeSeed, c);
    const int64_t totalCost = unitPrice * int64_t(qty);
    if (credits < totalCost) {
        res.status = TradeStatus::InsufficientFunds;
        return res;
    }

    credits -= totalCost;
    cargo.units[size_t(idx)] += qty;
    cargo.costBasis[size_t(idx)] += totalCost;
    item.stock -= qty;
    item.priceFactor = std::clamp(item.priceFactor + marketPriceShiftStep(item.targetStock, qty),
                                  kMinPriceFactor, kMaxPriceFactor);
    if (nowSec > 0) market.lastUpdateSec = nowSec;

    res.status = TradeStatus::Ok;
    res.quantity = qty;
    res.totalCredits = totalCost;
    res.profit = 0;
    return res;
}

TradeResult sellCommodity(MarketState& market, uint64_t universeSeed, Commodity c, int qty,
                          int64_t& credits, TradeCargo& cargo, uint64_t nowSec) {
    TradeResult res;
    if (qty <= 0) {
        res.status = TradeStatus::InvalidQuantity;
        return res;
    }
    if (nowSec > 0) recoverMarket(market, nowSec);

    const int idx = commodityIndex(c);
    if (cargo.units[size_t(idx)] < qty) {
        res.status = TradeStatus::InsufficientCargoOwned;
        return res;
    }

    const int64_t unitPrice = marketSellPrice(market, universeSeed, c);
    const int64_t totalEarned = unitPrice * int64_t(qty);
    const int held = cargo.units[size_t(idx)];
    const int64_t basisRemoved = (qty == held)
                                     ? cargo.costBasis[size_t(idx)]
                                     : (cargo.costBasis[size_t(idx)] * int64_t(qty)) / int64_t(held);

    credits += totalEarned;
    cargo.units[size_t(idx)] -= qty;
    cargo.costBasis[size_t(idx)] = std::max<int64_t>(0, cargo.costBasis[size_t(idx)] - basisRemoved);

    MarketCommodityState& item = market.items[size_t(idx)];
    const int maxStock = std::max(item.targetStock * 3, 10);
    item.stock = std::min(maxStock, item.stock + qty);
    item.priceFactor = std::clamp(item.priceFactor - marketPriceShiftStep(item.targetStock, qty),
                                  kMinPriceFactor, kMaxPriceFactor);
    if (nowSec > 0) market.lastUpdateSec = nowSec;

    res.status = TradeStatus::Ok;
    res.quantity = qty;
    res.totalCredits = totalEarned;
    res.profit = totalEarned - basisRemoved;
    return res;
}

std::vector<TradeRoute> bestTradeRoutes(const std::vector<MarketState>& knownMarkets,
                                        uint64_t universeSeed, size_t maxResults) {
    std::vector<TradeRoute> routes;
    if (knownMarkets.size() < 2 || maxResults == 0) return routes;

    for (size_t i = 0; i < knownMarkets.size(); ++i) {
        const MarketState& from = knownMarkets[i];
        for (size_t j = 0; j < knownMarkets.size(); ++j) {
            if (i == j) continue;
            const MarketState& to = knownMarkets[j];
            if (from.key == to.key) continue;

            for (int c = 0; c < kCommodityCount; ++c) {
                const int stock = from.items[size_t(c)].stock;
                if (stock <= 0) continue;
                const Commodity com = Commodity(c);
                const int64_t buy = marketBuyPrice(from, universeSeed, com);
                const int64_t sell = marketSellPrice(to, universeSeed, com);
                const int64_t profit = sell - buy;
                if (profit <= 0) continue;

                TradeRoute r;
                r.fromKey = from.key;
                r.fromName = from.name;
                r.fromProfile = from.profile;
                r.toKey = to.key;
                r.toName = to.name;
                r.toProfile = to.profile;
                r.commodity = com;
                r.buyPrice = buy;
                r.sellPrice = sell;
                r.profitPerUnit = profit;
                r.profitPerVolume = double(profit) / kSpecs[size_t(c)].unitVolume;
                r.availableStock = stock;
                routes.push_back(std::move(r));
            }
        }
    }

    std::sort(routes.begin(), routes.end(), [](const TradeRoute& a, const TradeRoute& b) {
        if (a.profitPerUnit != b.profitPerUnit) return a.profitPerUnit > b.profitPerUnit;
        if (std::fabs(a.profitPerVolume - b.profitPerVolume) > 1e-6) return a.profitPerVolume > b.profitPerVolume;
        if (a.fromName != b.fromName) return a.fromName < b.fromName;
        if (a.toName != b.toName) return a.toName < b.toName;
        return int(a.commodity) < int(b.commodity);
    });

    if (routes.size() > maxResults) routes.resize(maxResults);
    return routes;
}

}  // namespace wx
