// Inter-outpost trade & era-based dynamic economy: commodities, deterministic era & outpost market
// profiles, supply/demand price shifts with time-based mean reversion, cargo hold, and trade route
// discovery. Header + wx_core implementation with no graphics or networking dependency.
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "planet/civilization.h"
#include "world/contracts.h"
#include "world/types.h"

namespace wx {

enum class Commodity : uint8_t {
    RawOre = 0,
    RefinedAlloys,
    Organics,
    Electronics,
    EnergyCores,
    CulturalRelics,
    MedicalSupplies,
    LuxuryGoods,
    Count
};

inline constexpr int kCommodityCount = int(Commodity::Count);
inline constexpr int kMaxTradeQuantityPerTx = 1000;

inline bool isValidCommodityId(uint8_t id) { return id < uint8_t(Commodity::Count); }

struct CommoditySpec {
    Commodity id = Commodity::RawOre;
    const char* code = "";
    const char* name = "";
    const char* description = "";
    int64_t basePrice = 10;     // base credits per unit
    double unitVolume = 1.0;    // cargo volume (tonnes / m^3) per unit
};

const CommoditySpec& commoditySpec(Commodity c);
const std::array<CommoditySpec, kCommodityCount>& allCommodities();
bool parseCommodity(const std::string& code, Commodity& out);

enum class MarketProfile : uint8_t {
    Prehistoric = 0,
    Medieval,
    Industrial,
    SciFiMetropolis,
    PlayerOutpost,
};

inline constexpr int kMarketProfileCount = 5;

inline bool isValidMarketProfile(uint8_t id) { return id < uint8_t(kMarketProfileCount); }

const char* marketProfileName(MarketProfile profile);
MarketProfile marketProfileFor(CivilizationEra era, SettlementState state, bool isPlayerOutpost = false);

// Dynamic price multiplier bounds and mean-reversion time constant.
inline constexpr double kMinPriceFactor = 0.55;
inline constexpr double kMaxPriceFactor = 2.00;
inline constexpr double kMarketRecoveryTauSec = 1800.0;   // ~30 min exponential mean reversion
inline constexpr double kBaseTradeCargoVolume = 40.0;
inline constexpr double kCargoVolumePerUpgrade = 25.0;

// Maximum trade cargo volume for the ship's current Cargo Capacity upgrade level.
double maxTradeCargoVolume(const ShipUpgrades& u);

struct MarketCommodityState {
    int stock = 0;
    int targetStock = 0;
    double priceFactor = 1.0;   // dynamic supply/demand multiplier in [kMinPriceFactor, kMaxPriceFactor]
};

struct MarketState {
    PlanetKey key;
    std::string name;
    MarketProfile profile = MarketProfile::PlayerOutpost;
    int outpostModules = 0;
    uint64_t lastUpdateSec = 0;
    std::array<MarketCommodityState, kCommodityCount> items{};
};

// Deterministically creates a market for a planet/settlement/outpost.
MarketState generateMarket(uint64_t universeSeed, const PlanetKey& key, const std::string& name,
                           MarketProfile profile, int outpostModules = 0, uint64_t nowSec = 0);

// Updates a PlayerOutpost market's target stock & module scaling when the player expands/shrinks it,
// preserving existing dynamic supply/demand shifts.
void updateOutpostModules(MarketState& market, uint64_t universeSeed, int newModules);

// Advances a single commodity's dynamic stock & priceFactor toward equilibrium based on elapsed time.
void recoverCommodity(MarketCommodityState& item, uint64_t lastUpdateSec, uint64_t nowSec);

// Advances dynamic stock & priceFactor toward equilibrium based on elapsed time.
void recoverMarket(MarketState& market, uint64_t nowSec);

// Bounded dynamic priceFactor delta for a trade of `qty` units against `targetStock`.
double marketPriceShiftStep(int targetStock, int qty);

// Current unit prices (credits) for buying from or selling to `market`.
int64_t marketBuyPrice(const MarketState& market, uint64_t universeSeed, Commodity c);
int64_t marketSellPrice(const MarketState& market, uint64_t universeSeed, Commodity c);

// Ratio of current mid-price to the commodity's galactic basePrice (<1 cheap, >1 expensive).
double marketPriceRatio(const MarketState& market, uint64_t universeSeed, Commodity c);

struct TradeCargo {
    std::array<int, kCommodityCount> units{};
    std::array<int64_t, kCommodityCount> costBasis{};   // total credits paid for currently held units

    int totalUnits() const;
    double usedVolume() const;
    int64_t averageBuyPrice(Commodity c) const;
    void clear();
};

enum class TradeStatus : uint8_t {
    Ok = 0,
    InvalidQuantity,
    InsufficientStock,
    InsufficientFunds,
    InsufficientCargoSpace,
    InsufficientCargoOwned,
};

const char* tradeStatusMessage(TradeStatus status);

struct TradeResult {
    TradeStatus status = TradeStatus::Ok;
    int quantity = 0;
    int64_t totalCredits = 0;   // spent on buy, earned on sell
    int64_t profit = 0;         // realized net profit on sell (0 on buy)
};

TradeResult buyCommodity(MarketState& market, uint64_t universeSeed, Commodity c, int qty,
                         int64_t& credits, TradeCargo& cargo, const ShipUpgrades& upgrades,
                         uint64_t nowSec = 0);

TradeResult sellCommodity(MarketState& market, uint64_t universeSeed, Commodity c, int qty,
                          int64_t& credits, TradeCargo& cargo, uint64_t nowSec = 0);

struct TradeRoute {
    PlanetKey fromKey;
    std::string fromName;
    MarketProfile fromProfile = MarketProfile::PlayerOutpost;
    PlanetKey toKey;
    std::string toName;
    MarketProfile toProfile = MarketProfile::PlayerOutpost;
    Commodity commodity = Commodity::RawOre;
    int64_t buyPrice = 0;
    int64_t sellPrice = 0;
    int64_t profitPerUnit = 0;
    double profitPerVolume = 0.0;
    int availableStock = 0;
};

// Compares all ordered pairs of distinct known markets (including player outposts) and returns
// the top profitable routes sorted by profit per unit descending.
std::vector<TradeRoute> bestTradeRoutes(const std::vector<MarketState>& knownMarkets,
                                        uint64_t universeSeed, size_t maxResults = 5);

// Persistent per-universe trade state (player cargo hold + visited/known markets).
struct TradeState {
    TradeCargo cargo;
    std::unordered_map<PlanetKey, MarketState, PlanetKeyHash> markets;
};

}  // namespace wx
