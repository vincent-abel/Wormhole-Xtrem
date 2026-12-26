// Unit tests for inter-outpost trade & era-based dynamic economy (world/trade.h, game/progress.h).
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

#include "game/progress.h"
#include "test_dirs.h"
#include "world/trade.h"

using namespace wx;

static int failures = 0;
#define CHECK(cond)                                                     \
    do {                                                                \
        if (!(cond)) {                                                  \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            ++failures;                                                 \
        }                                                               \
    } while (0)

namespace {

PlanetKey makeKey(int x, int y, int z, uint32_t idx, int32_t planet) {
    return PlanetKey{GalaxyCell{0, 0, 0}, StarId{CellKey{1, x, y, z}, idx}, planet};
}

void testCommodityCatalog() {
    const auto& all = allCommodities();
    CHECK(int(all.size()) == kCommodityCount);
    CHECK(kCommodityCount == 8);
    for (int i = 0; i < kCommodityCount; ++i) {
        const Commodity c = Commodity(i);
        const CommoditySpec& s = commoditySpec(c);
        CHECK(s.id == c);
        CHECK(s.basePrice > 0);
        CHECK(s.unitVolume > 0.0);
        CHECK(s.name && s.name[0] != '\0');
        CHECK(s.description && s.description[0] != '\0');
        Commodity parsed = Commodity::RawOre;
        CHECK(parseCommodity(s.code, parsed) && parsed == c);
    }
    Commodity dummy = Commodity::RawOre;
    CHECK(!parseCommodity("nonexistent_item", dummy));
}

void testEraPriceDifferentials() {
    constexpr uint64_t seed = 42;
    const PlanetKey kPre = makeKey(1, 0, 0, 1, 2);
    const PlanetKey kMed = makeKey(2, 0, 0, 2, 1);
    const PlanetKey kInd = makeKey(3, 0, 0, 3, 0);
    const PlanetKey kSci = makeKey(4, 0, 0, 4, 2);

    const MarketState mPre = generateMarket(seed, kPre, "Gondwana", MarketProfile::Prehistoric, 0, 1000);
    const MarketState mPre2 = generateMarket(seed, kPre, "Gondwana", MarketProfile::Prehistoric, 0, 1000);
    // Determinism check
    for (int i = 0; i < kCommodityCount; ++i) {
        CHECK(mPre.items[size_t(i)].stock == mPre2.items[size_t(i)].stock);
        CHECK(mPre.items[size_t(i)].targetStock == mPre2.items[size_t(i)].targetStock);
        CHECK(marketBuyPrice(mPre, seed, Commodity(i)) == marketBuyPrice(mPre2, seed, Commodity(i)));
    }

    const MarketState mMed = generateMarket(seed, kMed, "Avalon", MarketProfile::Medieval, 0, 1000);
    const MarketState mInd = generateMarket(seed, kInd, "Vulcan", MarketProfile::Industrial, 0, 1000);
    const MarketState mSci = generateMarket(seed, kSci, "Neo Terra", MarketProfile::SciFiMetropolis, 0, 1000);

    // Buy >= Sell invariant (no same-market infinite money loop)
    for (const MarketState* m : {&mPre, &mMed, &mInd, &mSci}) {
        for (int i = 0; i < kCommodityCount; ++i) {
            const int64_t buy = marketBuyPrice(*m, seed, Commodity(i));
            const int64_t sell = marketSellPrice(*m, seed, Commodity(i));
            CHECK(buy >= sell && sell >= 1);
            CHECK(m->items[size_t(i)].stock > 0);
        }
    }

    // Era-specific relative price expectations
    // Prehistoric: cheap Organics & CulturalRelics, expensive RefinedAlloys & MedicalSupplies
    CHECK(marketPriceRatio(mPre, seed, Commodity::Organics) < 0.75);
    CHECK(marketPriceRatio(mPre, seed, Commodity::CulturalRelics) < 0.80);
    CHECK(marketPriceRatio(mPre, seed, Commodity::RefinedAlloys) > 1.35);
    CHECK(marketPriceRatio(mPre, seed, Commodity::MedicalSupplies) > 1.40);

    // Medieval: cheap Organics, LuxuryGoods & CulturalRelics; expensive RefinedAlloys & MedicalSupplies
    CHECK(marketPriceRatio(mMed, seed, Commodity::LuxuryGoods) < 0.85);
    CHECK(marketPriceRatio(mMed, seed, Commodity::CulturalRelics) < 0.80);
    CHECK(marketPriceRatio(mMed, seed, Commodity::MedicalSupplies) > 1.40);

    // Industrial: cheap RawOre & RefinedAlloys; expensive Electronics & EnergyCores
    CHECK(marketPriceRatio(mInd, seed, Commodity::RawOre) < 0.75);
    CHECK(marketPriceRatio(mInd, seed, Commodity::RefinedAlloys) < 0.80);
    CHECK(marketPriceRatio(mInd, seed, Commodity::Electronics) > 1.35);
    CHECK(marketPriceRatio(mInd, seed, Commodity::EnergyCores) > 1.40);

    // SciFiMetropolis: cheap Electronics, MedicalSupplies & EnergyCores; expensive RawOre, Relics, Luxury
    CHECK(marketPriceRatio(mSci, seed, Commodity::Electronics) < 0.75);
    CHECK(marketPriceRatio(mSci, seed, Commodity::MedicalSupplies) < 0.80);
    CHECK(marketPriceRatio(mSci, seed, Commodity::EnergyCores) < 0.85);
    CHECK(marketPriceRatio(mSci, seed, Commodity::RawOre) > 1.30);
    CHECK(marketPriceRatio(mSci, seed, Commodity::CulturalRelics) > 1.40);
    CHECK(marketPriceRatio(mSci, seed, Commodity::LuxuryGoods) > 1.35);

    // Cross-era arbitrage check: buy Relics at Prehistoric, sell at SciFiMetropolis is profitable
    CHECK(marketSellPrice(mSci, seed, Commodity::CulturalRelics) >
          marketBuyPrice(mPre, seed, Commodity::CulturalRelics));
    // Buy Electronics at SciFiMetropolis, sell at Industrial is profitable
    CHECK(marketSellPrice(mInd, seed, Commodity::Electronics) >
          marketBuyPrice(mSci, seed, Commodity::Electronics));

    // Profile mapping helper
    CHECK(marketProfileFor(CivilizationEra::Prehistoric, SettlementState::Outpost) == MarketProfile::Prehistoric);
    CHECK(marketProfileFor(CivilizationEra::Medieval, SettlementState::Outpost) == MarketProfile::Medieval);
    CHECK(marketProfileFor(CivilizationEra::Industrial, SettlementState::Metropolis) == MarketProfile::Industrial);
    CHECK(marketProfileFor(CivilizationEra::SciFi, SettlementState::Metropolis) == MarketProfile::SciFiMetropolis);
    CHECK(marketProfileFor(CivilizationEra::SciFi, SettlementState::Metropolis, true) == MarketProfile::PlayerOutpost);
}

void testBuySellInvariantsAndRejections() {
    constexpr uint64_t seed = 99;
    MarketState mPre = generateMarket(seed, makeKey(5, 1, 0, 1, 1), "Dawn", MarketProfile::Prehistoric, 0, 1000);
    MarketState mSci = generateMarket(seed, makeKey(6, 1, 0, 2, 2), "Aether Prime", MarketProfile::SciFiMetropolis, 0, 1000);

    ShipUpgrades up;
    TradeCargo cargo;
    int64_t credits = 5000;

    // Invalid quantity rejected
    CHECK(buyCommodity(mPre, seed, Commodity::CulturalRelics, 0, credits, cargo, up, 1000).status == TradeStatus::InvalidQuantity);
    CHECK(buyCommodity(mPre, seed, Commodity::CulturalRelics, -3, credits, cargo, up, 1000).status == TradeStatus::InvalidQuantity);
    CHECK(sellCommodity(mPre, seed, Commodity::CulturalRelics, 0, credits, cargo, 1000).status == TradeStatus::InvalidQuantity);
    CHECK(credits == 5000 && cargo.totalUnits() == 0);

    // Insufficient stock rejected
    const int stockBefore = mPre.items[size_t(Commodity::CulturalRelics)].stock;
    CHECK(buyCommodity(mPre, seed, Commodity::CulturalRelics, stockBefore + 10, credits, cargo, up, 1000).status ==
          TradeStatus::InsufficientStock);
    CHECK(credits == 5000 && mPre.items[size_t(Commodity::CulturalRelics)].stock == stockBefore);

    // Insufficient funds rejected
    int64_t poorCredits = 10;
    CHECK(buyCommodity(mPre, seed, Commodity::CulturalRelics, 1, poorCredits, cargo, up, 1000).status ==
          TradeStatus::InsufficientFunds);
    CHECK(poorCredits == 10 && cargo.totalUnits() == 0);

    // Insufficient cargo space rejected (RawOre is 2.0 vol; base cap is 40.0 -> max 20 units)
    mPre.items[size_t(Commodity::RawOre)].stock = 50;
    CHECK(buyCommodity(mPre, seed, Commodity::RawOre, 25, credits, cargo, up, 1000).status ==
          TradeStatus::InsufficientCargoSpace);
    CHECK(credits == 5000 && cargo.totalUnits() == 0);

    // Cargo upgrade expands capacity
    up.cargoCapacity = 2;   // 40 + 50 = 90 vol -> fits 25 * 2.0 = 50 vol
    CHECK(maxTradeCargoVolume(up) == kBaseTradeCargoVolume + 2.0 * kCargoVolumePerUpgrade);
    const TradeResult buyOre = buyCommodity(mPre, seed, Commodity::RawOre, 25, credits, cargo, up, 1000);
    CHECK(buyOre.status == TradeStatus::Ok && buyOre.quantity == 25);
    CHECK(cargo.units[size_t(Commodity::RawOre)] == 25);
    CHECK(std::fabs(cargo.usedVolume() - 50.0) < 1e-6);

    // Selling more than owned rejected
    CHECK(sellCommodity(mSci, seed, Commodity::RawOre, 30, credits, cargo, 1000).status ==
          TradeStatus::InsufficientCargoOwned);
    CHECK(cargo.units[size_t(Commodity::RawOre)] == 25);

    // Profitable cross-era buy & sell
    const int64_t relicUnitBuy = marketBuyPrice(mPre, seed, Commodity::CulturalRelics);
    const int64_t creditsBefore = credits;
    const TradeResult bRes = buyCommodity(mPre, seed, Commodity::CulturalRelics, 5, credits, cargo, up, 1000);
    CHECK(bRes.status == TradeStatus::Ok);
    CHECK(bRes.totalCredits == relicUnitBuy * 5);
    CHECK(credits == creditsBefore - bRes.totalCredits);
    CHECK(cargo.units[size_t(Commodity::CulturalRelics)] == 5);
    CHECK(cargo.averageBuyPrice(Commodity::CulturalRelics) == relicUnitBuy);

    const int64_t relicUnitSell = marketSellPrice(mSci, seed, Commodity::CulturalRelics);
    const TradeResult sRes = sellCommodity(mSci, seed, Commodity::CulturalRelics, 5, credits, cargo, 1000);
    CHECK(sRes.status == TradeStatus::Ok);
    CHECK(sRes.totalCredits == relicUnitSell * 5);
    CHECK(sRes.profit == (relicUnitSell - relicUnitBuy) * 5);
    CHECK(sRes.profit > 0);
    CHECK(cargo.units[size_t(Commodity::CulturalRelics)] == 0);
    CHECK(cargo.costBasis[size_t(Commodity::CulturalRelics)] == 0);
}

void testDynamicPriceShiftAndRecovery() {
    constexpr uint64_t seed = 777;
    MarketState m = generateMarket(seed, makeKey(10, 2, 0, 1, 0), "Forge IV", MarketProfile::Industrial, 0, 10000);
    ShipUpgrades up;
    up.cargoCapacity = 3;
    TradeCargo cargo;
    int64_t credits = 100000;

    const int initialStock = m.items[size_t(Commodity::RawOre)].stock;
    const int64_t initialBuy = marketBuyPrice(m, seed, Commodity::RawOre);

    // Buying depletes stock and nudges priceFactor UP
    const TradeResult b1 = buyCommodity(m, seed, Commodity::RawOre, 10, credits, cargo, up, 10000);
    CHECK(b1.status == TradeStatus::Ok);
    CHECK(m.items[size_t(Commodity::RawOre)].stock == initialStock - 10);
    CHECK(m.items[size_t(Commodity::RawOre)].priceFactor > 1.0);
    CHECK(m.items[size_t(Commodity::RawOre)].priceFactor <= kMaxPriceFactor);
    CHECK(marketBuyPrice(m, seed, Commodity::RawOre) > initialBuy);

    const double peakedFactor = m.items[size_t(Commodity::RawOre)].priceFactor;
    const int depletedStock = m.items[size_t(Commodity::RawOre)].stock;

    // Time-based mean reversion pulls priceFactor back toward 1.0 and stock back toward targetStock
    recoverMarket(m, 10000 + 1800);
    CHECK(m.items[size_t(Commodity::RawOre)].priceFactor < peakedFactor);
    CHECK(m.items[size_t(Commodity::RawOre)].priceFactor >= 1.0);
    CHECK(m.items[size_t(Commodity::RawOre)].stock > depletedStock);

    // Long recovery returns to equilibrium
    recoverMarket(m, 10000 + 36000);
    CHECK(std::fabs(m.items[size_t(Commodity::RawOre)].priceFactor - 1.0) < 1e-3);
    CHECK(m.items[size_t(Commodity::RawOre)].stock == m.items[size_t(Commodity::RawOre)].targetStock);

    // Selling replenishes stock and nudges priceFactor DOWN (bounded by kMinPriceFactor)
    const int64_t preSellPrice = marketSellPrice(m, seed, Commodity::RawOre);
    const TradeResult s1 = sellCommodity(m, seed, Commodity::RawOre, 10, credits, cargo, 46000);
    CHECK(s1.status == TradeStatus::Ok);
    CHECK(m.items[size_t(Commodity::RawOre)].priceFactor < 1.0);
    CHECK(m.items[size_t(Commodity::RawOre)].priceFactor >= kMinPriceFactor);
    CHECK(marketSellPrice(m, seed, Commodity::RawOre) < preSellPrice);
}

void testOutpostDepotScaling() {
    constexpr uint64_t seed = 1234;
    const PlanetKey key = makeKey(20, -3, 1, 2, 1);

    MarketState small = generateMarket(seed, key, "Frontier Alpha", MarketProfile::PlayerOutpost, 1, 500);
    MarketState large = generateMarket(seed, key, "Frontier Alpha", MarketProfile::PlayerOutpost, 20, 500);

    // Larger outpost has higher demand prices for building materials & energy cores and deeper stock
    CHECK(marketSellPrice(large, seed, Commodity::RawOre) > marketSellPrice(small, seed, Commodity::RawOre));
    CHECK(marketSellPrice(large, seed, Commodity::RefinedAlloys) > marketSellPrice(small, seed, Commodity::RefinedAlloys));
    CHECK(marketSellPrice(large, seed, Commodity::EnergyCores) > marketSellPrice(small, seed, Commodity::EnergyCores));
    CHECK(large.items[size_t(Commodity::RefinedAlloys)].targetStock >
          small.items[size_t(Commodity::RefinedAlloys)].targetStock);

    // Expanding an existing outpost updates targetStock & prices while preserving dynamic priceFactor
    small.items[size_t(Commodity::RawOre)].priceFactor = 1.25;
    updateOutpostModules(small, seed, 20);
    CHECK(small.outpostModules == 20);
    CHECK(small.items[size_t(Commodity::RefinedAlloys)].targetStock ==
          large.items[size_t(Commodity::RefinedAlloys)].targetStock);
    CHECK(std::fabs(small.items[size_t(Commodity::RawOre)].priceFactor - 1.25) < 1e-9);
}

void testBestTradeRoutes() {
    constexpr uint64_t seed = 42;
    const MarketState mPre = generateMarket(seed, makeKey(1, 0, 0, 1, 0), "Gondwana", MarketProfile::Prehistoric, 0, 100);
    const MarketState mInd = generateMarket(seed, makeKey(2, 0, 0, 2, 1), "Vulcan", MarketProfile::Industrial, 0, 100);
    const MarketState mSci = generateMarket(seed, makeKey(3, 0, 0, 3, 2), "Neo Terra", MarketProfile::SciFiMetropolis, 0, 100);
    const MarketState mOut = generateMarket(seed, makeKey(4, 0, 0, 4, 0), "Camp Horizon", MarketProfile::PlayerOutpost, 18, 100);

    // Single market yields no routes
    CHECK(bestTradeRoutes({mPre}, seed, 5).empty());

    // Multi-market route discovery
    const std::vector<TradeRoute> routes = bestTradeRoutes({mPre, mInd, mSci, mOut}, seed, 5);
    CHECK(routes.size() == 5);
    for (size_t i = 0; i < routes.size(); ++i) {
        CHECK(routes[i].profitPerUnit > 0);
        CHECK(routes[i].sellPrice - routes[i].buyPrice == routes[i].profitPerUnit);
        CHECK(routes[i].availableStock > 0);
        CHECK(!(routes[i].fromKey == routes[i].toKey));
        if (i > 0) {
            CHECK(routes[i - 1].profitPerUnit >= routes[i].profitPerUnit);
        }
    }

    // Player outpost appears as profitable destination when paired with Industrial/SciFi
    const std::vector<TradeRoute> outpostRoutes = bestTradeRoutes({mInd, mSci, mOut}, seed, 10);
    bool foundToOutpost = false;
    for (const TradeRoute& r : outpostRoutes) {
        if (r.toKey == mOut.key && r.profitPerUnit > 0) {
            foundToOutpost = true;
            break;
        }
    }
    CHECK(foundToOutpost);

    // Zero stock at origin excludes that commodity from routes
    MarketState depleted = mPre;
    for (auto& it : depleted.items) it.stock = 0;
    const std::vector<TradeRoute> noOriginStock = bestTradeRoutes({depleted, mSci}, seed, 5);
    for (const TradeRoute& r : noOriginStock) {
        CHECK(!(r.fromKey == depleted.key));
    }
}

void testProgressPersistenceRoundTrip() {
    const std::string dir = (testDirectory("trade") / "save").string();
    std::filesystem::remove_all(dir);
    const std::string path = dir + "/progress.txt";

    constexpr uint64_t seed = 42;
    const PlanetKey hub = makeKey(0, 0, 0, 0, 2);
    const PlanetKey outpostKey = makeKey(7, -2, 3, 1, 1);

    MarketState m = generateMarket(seed, outpostKey, "Aurora Frontier Base", MarketProfile::PlayerOutpost, 12, 2000);
    m.items[size_t(Commodity::EnergyCores)].stock = 4;
    m.items[size_t(Commodity::EnergyCores)].priceFactor = 1.37;

    {
        Progress p;
        p.useFile(path);
        p.follow(seed, hub);
        p.here().credits = 8450;
        p.here().upgrades.cargoCapacity = 2;
        p.here().trade.cargo.units[size_t(Commodity::Organics)] = 9;
        p.here().trade.cargo.costBasis[size_t(Commodity::Organics)] = 315;
        p.here().trade.cargo.units[size_t(Commodity::CulturalRelics)] = 3;
        p.here().trade.cargo.costBasis[size_t(Commodity::CulturalRelics)] = 540;
        p.here().trade.markets[outpostKey] = m;
        p.touch();
        std::string err;
        CHECK(p.save(err, 2500));
    }

    {
        Progress p;
        p.useFile(path);
        p.follow(seed, hub);
        CHECK(p.here().credits == 8450);
        CHECK(p.here().upgrades.cargoCapacity == 2);
        CHECK(p.here().trade.cargo.units[size_t(Commodity::Organics)] == 9);
        CHECK(p.here().trade.cargo.costBasis[size_t(Commodity::Organics)] == 315);
        CHECK(p.here().trade.cargo.units[size_t(Commodity::CulturalRelics)] == 3);
        CHECK(p.here().trade.cargo.costBasis[size_t(Commodity::CulturalRelics)] == 540);
        CHECK(p.here().trade.cargo.totalUnits() == 12);

        const auto it = p.here().trade.markets.find(outpostKey);
        CHECK(it != p.here().trade.markets.end());
        if (it != p.here().trade.markets.end()) {
            const MarketState& loaded = it->second;
            CHECK(loaded.name == "Aurora Frontier Base");
            CHECK(loaded.profile == MarketProfile::PlayerOutpost);
            CHECK(loaded.outpostModules == 12);
            CHECK(loaded.lastUpdateSec == 2000);
            CHECK(loaded.items[size_t(Commodity::EnergyCores)].stock == 4);
            CHECK(std::fabs(loaded.items[size_t(Commodity::EnergyCores)].priceFactor - 1.37) < 1e-6);
            CHECK(loaded.items[size_t(Commodity::RawOre)].targetStock == m.items[size_t(Commodity::RawOre)].targetStock);
        }
    }

    std::filesystem::remove_all(dir);
}

void testSharedMarketHelpersAndBounds() {
    for (uint8_t i = 0; i < uint8_t(kCommodityCount); ++i) {
        CHECK(isValidCommodityId(i));
    }
    CHECK(!isValidCommodityId(uint8_t(kCommodityCount)));
    CHECK(!isValidCommodityId(255));

    for (uint8_t i = 0; i < uint8_t(kMarketProfileCount); ++i) {
        CHECK(isValidMarketProfile(i));
    }
    CHECK(!isValidMarketProfile(uint8_t(kMarketProfileCount)));
    CHECK(!isValidMarketProfile(255));

    CHECK(kMaxTradeQuantityPerTx >= 100);
    CHECK(marketPriceShiftStep(20, 0) == 0.0);
    CHECK(marketPriceShiftStep(20, -5) == 0.0);
    CHECK(marketPriceShiftStep(20, 5) > 0.0);
    CHECK(marketPriceShiftStep(10, 5) > marketPriceShiftStep(40, 5));

    // Single-commodity recovery pulls both depleted stock and elevated priceFactor back to equilibrium
    MarketCommodityState item{5, 30, 1.80};
    recoverCommodity(item, 1000, 1000);   // zero dt -> no change
    CHECK(item.stock == 5 && std::fabs(item.priceFactor - 1.80) < 1e-9);

    recoverCommodity(item, 1000, 1000 + 1800);
    CHECK(item.stock > 5 && item.stock < 30);
    CHECK(item.priceFactor < 1.80 && item.priceFactor > 1.0);

    recoverCommodity(item, 2800, 2800 + 36000);
    CHECK(item.stock == 30);
    CHECK(std::fabs(item.priceFactor - 1.0) < 1e-3);
}

}  // namespace

int main() {
    testCommodityCatalog();
    testEraPriceDifferentials();
    testBuySellInvariantsAndRejections();
    testDynamicPriceShiftAndRecovery();
    testOutpostDepotScaling();
    testBestTradeRoutes();
    testProgressPersistenceRoundTrip();
    testSharedMarketHelpersAndBounds();
    if (failures > 0) {
        std::printf("test_trade: %d failure(s)\n", failures);
        return 1;
    }
    std::printf("test_trade: all checks passed\n");
    return 0;
}
