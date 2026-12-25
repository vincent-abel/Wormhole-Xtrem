#include "planet/site.h"

#include <algorithm>
#include <cmath>
#include <unordered_map>
#include <vector>

#include "core/hash.h"
#include "planet/alien_parts.h"
#include "planet/village_layout.h"

namespace wx {

namespace {

// A cell's coordinates are packed into 36 bits (12 per axis, offset to be positive), then scrambled
// by steps that can each be undone, so neighbouring cells get unrelated addresses.
constexpr uint64_t kMask = (uint64_t(1) << 36) - 1;
constexpr uint64_t kMulA = 0x9E3779B97ull, kMulB = 0x2545F4915ull;   // both odd
constexpr int kAxisBits = 12, kAxisOffset = 1 << (kAxisBits - 1);

uint64_t inverseOdd(uint64_t a) {
    uint64_t x = a;                    // Newton's iteration doubles the number of correct low bits
    for (int i = 0; i < 6; ++i) x *= 2 - a * x;
    return x & kMask;
}

uint64_t scramble(uint64_t v) {
    v = (v * kMulA) & kMask;
    v ^= v >> 18;
    v = (v * kMulB) & kMask;
    v ^= v >> 18;
    return v;
}
uint64_t unscramble(uint64_t v) {
    v ^= v >> 18;
    v = (v * inverseOdd(kMulB)) & kMask;
    v ^= v >> 18;
    v = (v * inverseOdd(kMulA)) & kMask;
    return v;
}

}  // namespace

char gateSymbolChar(int symbol) { return symbol < 10 ? char('0' + symbol) : char('A' + symbol - 10); }

int gateSymbolFromChar(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'Z') return c - 'A' + 10;
    if (c >= 'a' && c <= 'z') return c - 'a' + 10;
    return -1;
}

std::string gateAddressText(const GateAddress& a) {
    std::string s;
    for (uint8_t symbol : a.symbol) s += gateSymbolChar(symbol);
    return s;
}

std::string gateCodeFormatted(const GateAddress& a) {
    const std::string raw = gateAddressText(a);
    if (raw.size() != 7) return raw;
    return raw.substr(0, 3) + "-" + raw.substr(3, 3) + "-" + raw.substr(6, 1);
}

bool encodeGateAddress(const CellKey& cell, GateAddress& out) {
    if (cell.level != 1) return false;
    const int coords[3] = {cell.x + kAxisOffset, cell.y + kAxisOffset, cell.z + kAxisOffset};
    uint64_t v = 0;
    for (int c : coords) {
        if (c < 0 || c >= (1 << kAxisBits)) return false;
        v = (v << kAxisBits) | uint64_t(c);
    }
    v = scramble(v);
    for (int i = kGateLength - 1; i >= 0; --i) {
        out.symbol[size_t(i)] = uint8_t(v % kGateSymbols);
        v /= kGateSymbols;
    }
    return true;
}

bool decodeGateAddress(const GateAddress& a, CellKey& out) {
    uint64_t v = 0;
    for (uint8_t symbol : a.symbol) {
        if (symbol >= kGateSymbols) return false;
        v = v * kGateSymbols + symbol;
    }
    if (v > kMask) return false;
    v = unscramble(v);
    out.level = 1;
    out.z = int(v & ((1 << kAxisBits) - 1)) - kAxisOffset;
    out.y = int((v >> kAxisBits) & ((1 << kAxisBits) - 1)) - kAxisOffset;
    out.x = int((v >> (2 * kAxisBits)) & ((1 << kAxisBits) - 1)) - kAxisOffset;
    return true;
}

double gatePlatformHeightM(double x, double z) {
    const double r = std::hypot(x, z);
    return r < 6.0 ? kGatePlatformM : r < 7.5 ? 0.8 : r < 9.0 ? 0.4 : 0.0;
}

double gateBandTurnFor(int symbol, int lock) {
    const double turn = gateLockTurn(lock) - gateSignTurn(symbol);
    return turn - std::floor(turn);
}

double gateBandTravel(double from, int symbol, int lock) {
    double forward = gateBandTurnFor(symbol, lock) - from;
    forward -= std::floor(forward);                       // 0..1 clockwise
    const double back = forward - 1.0;                    // -1..0 the other way
    if (lock % 2 == 0) return forward <= 0.6 ? forward : back;
    return back >= -0.6 ? back : forward;
}

std::vector<GlyphStroke> gateGlyph(int symbol) {
    // Three to five strokes between distinct points of the grid, drawn from the symbol's own seed.
    Rng rng(hashCombine(0x474C5950ull, uint64_t(symbol)));
    std::vector<GlyphStroke> strokes;
    const int count = 3 + symbol % 3;
    int at = rng.rangeInt(0, 8);
    while (int(strokes.size()) < count) {
        int to = rng.rangeInt(0, 8);
        if (to == at) continue;
        bool known = false;
        for (const GlyphStroke& s : strokes) known = known || (s.from == at && s.to == to) || (s.from == to && s.to == at);
        if (known) continue;
        strokes.push_back({uint8_t(at), uint8_t(to)});
        // Most strokes continue from the end of the last one, so the glyph reads as one sign.
        at = rng.uniform() < 0.7 ? to : rng.rangeInt(0, 8);
    }
    return strokes;
}

bool gateWorldOfCell(const Galaxy& galaxy, const CellKey& cell, GateWorld& out) {
    if (cell.level != 1) return false;
    const std::vector<Star> stars = galaxy.generateCell(cell);
    if (stars.empty()) return false;
    const StarId id{cell, 0};
    const StarSystem sys = generateSystem(galaxy, id, stars[0]);
    for (const Planet& p : sys.planets) {
        if (!p.gate) continue;
        out = {id, stars[0], p.index};
        return true;
    }
    return false;
}

std::vector<PlazaThing> plazaThings() {
    std::vector<PlazaThing> things;
    things.push_back({PlazaThingKind::Fountain, -52.0f, -28.0f, 5.0f});
    things.push_back({PlazaThingKind::Fountain, 50.0f, 34.0f, 5.0f});
    // Round the plaza, leaving the avenue open to the south: trees, and flag poles further out.
    for (double side : {-1.0, 1.0}) {
        for (double degrees : {40.0, 70.0, 100.0, 130.0, 160.0}) {
            const double a = (-90.0 + side * degrees) * kPi / 180.0;
            things.push_back({PlazaThingKind::Tree, float(76.0 * std::cos(a)), float(76.0 * std::sin(a)), 1.1f});
        }
        for (double degrees : {25.0, 55.0, 85.0, 115.0, 145.0, 175.0}) {
            const double a = (-90.0 + side * degrees) * kPi / 180.0;
            things.push_back({PlazaThingKind::FlagPole, float(90.0 * std::cos(a)), float(90.0 * std::sin(a)), 0.5f});
        }
        // Two rows of trees along the avenue.
        for (int k = 0; k < 17; ++k) things.push_back({PlazaThingKind::Tree, float(side * 27.0), float(-112.0 - 18.0 * k), 1.1f});
        // The walk to the gate: a long water channel in a granite kerb on each side, in line with the
        // canals of the avenue, raised planters with a bench facing the walk, and lamp posts.
        const float s = float(side);
        things.push_back({PlazaThingKind::Channel, s * 18.0f, -62.0f, 0.0f, 2.9f, 31.0f, 0.0f, 0.55f});
        for (float z : {-38.0f, -58.0f, -78.0f}) {
            things.push_back({PlazaThingKind::Planter, s * 10.6f, z, 0.0f, 1.2f, 3.0f, 0.0f, 0.8f});
            things.push_back({PlazaThingKind::Bench, s * 8.5f, z, 0.0f, 0.38f, 2.2f, 0.0f, 0.48f});
        }
        for (float z : {-30.0f, -46.0f, -62.0f, -78.0f, -94.0f}) things.push_back({PlazaThingKind::Lamp, s * 13.6f, z, 0.22f});
    }
    // Planters and benches round the rest of the plaza, along the paths that circle it.
    for (double degrees : {0.0, 20.0, 55.0, 90.0, 125.0, 160.0, 180.0}) {
        const double a = degrees * kPi / 180.0, c = std::cos(a), s = std::sin(a);
        things.push_back({PlazaThingKind::Planter, float(58.0 * c), float(58.0 * s), 0.0f, 1.2f, 3.2f, float(a), 0.8f});
        things.push_back({PlazaThingKind::Bench, float(55.9 * c), float(55.9 * s), 0.0f, 0.38f, 2.2f, float(a), 0.48f});
        const double b = a + 4.6 / 58.0;
        things.push_back({PlazaThingKind::Lamp, float(58.0 * std::cos(b)), float(58.0 * std::sin(b)), 0.22f});
    }
    return things;
}

bool hasFormalPlaza(const Site& site) {
    return site.city && site.gate && site.state != SettlementState::Ruins && site.era != CivilizationEra::Prehistoric;
}

double plazaThingDistance(const PlazaThing& thing, double x, double z) {
    const double dx = x - thing.x, dz = z - thing.z;
    if (thing.halfW <= 0) return std::max(0.0, std::hypot(dx, dz) - thing.radius);
    const double c = std::cos(double(thing.yaw)), s = std::sin(double(thing.yaw));
    const double u = dx * c + dz * s, v = -dx * s + dz * c;
    return std::hypot(std::max(std::fabs(u) - thing.halfW, 0.0), std::max(std::fabs(v) - thing.halfD, 0.0));
}

double cityRadiusM(CivilizationEra era, SettlementState state) {
    const bool ruins = state == SettlementState::Ruins, metro = state == SettlementState::Metropolis;
    switch (era) {
    case CivilizationEra::Prehistoric: return ruins ? 380.0 : (metro ? 700.0 : 420.0);
    case CivilizationEra::Medieval: return ruins ? 620.0 : (metro ? 1300.0 : 650.0);
    case CivilizationEra::Industrial: return ruins ? 1000.0 : (metro ? 2400.0 : 900.0);
    case CivilizationEra::SciFi:
    case CivilizationEra::None: break;
    }
    return ruins ? 1400.0 : (metro ? kCityRadiusM : 1000.0);
}

namespace {
uint64_t citySeed(uint64_t seed) { return hashCombine(seed, 0x43495459ull); }
void cityLobes(Rng& rng, double& lobeA, double& lobeB) {
    lobeA = rng.range(0, 2 * kPi);
    lobeB = rng.range(0, 2 * kPi);
}
}  // namespace

void cityLobes(uint64_t seed, double& lobeA, double& lobeB) {
    Rng rng(citySeed(seed));
    cityLobes(rng, lobeA, lobeB);
}

double organicEdgeM(const Site& site, double angle) {
    const double a = double(site.lobeA), b = double(site.lobeB);
    return double(site.organicRadius) * (1.0 + 0.16 * std::sin(2 * angle + b) + 0.11 * std::sin(3 * angle + a) + 0.07 * std::sin(7 * angle + a * 1.7));
}

Site generateSite(const Planet& planet, const CivilizationProfile* civ, const SiteShape* shape) {
    Site site;
    const uint64_t seed = shape ? shape->seed : planet.seed;
    site.seed = seed;
    site.gate = !shape;
    if (shape) site.kind = shape->kind;
    if (civ) {
        site.era = civ->era;
        site.state = civ->state;
        site.people = civ->people;
        site.city = (civ->state != SettlementState::Wild && civ->era != CivilizationEra::None);
    } else {
        site.city = planet.city;
        site.era = planet.city ? CivilizationEra::SciFi : CivilizationEra::None;
        site.state = planet.city ? SettlementState::Metropolis : SettlementState::Wild;
    }
    if (!site.city) {
        site.cityRadius = 0.0f;
        return site;
    }

    const bool ruins = (site.state == SettlementState::Ruins);
    // A settlement other than the gate city has the towers of a metropolis only if it is a city.
    const bool metro = (site.state == SettlementState::Metropolis) && (!shape || shape->kind >= SettlementKind::City);
    const bool formal = hasFormalPlaza(site);
    // Hamlets and villages: houses about half the size, on lanes half as far apart; towns in between.
    const bool small = shape && shape->kind <= SettlementKind::Village, town = shape && shape->kind == SettlementKind::Town;
    const double kBlock = small ? 30.0 : town ? 44.0 : 64.0, shrink = small ? 0.5 : town ? 0.68 : 1.0;
    const double lower = small ? 0.62 : town ? 0.8 : (shape ? 0.9 : 1.0);
    site.block = float(kBlock);

    const double radiusM = shape ? double(shape->radiusM) : cityRadiusM(site.era, site.state);
    site.cityRadius = float(radiusM);

    Rng rng(citySeed(seed));
    const int reach = int(radiusM / kBlock) + 1;
    // The outline of the city wobbles: a few lobes around the average radius.
    double lobeA, lobeB;
    cityLobes(rng, lobeA, lobeB);
    site.lobeA = float(lobeA);
    site.lobeB = float(lobeB);

    const double minR = !site.gate ? 0.0 : (site.era == CivilizationEra::Prehistoric) ? 38.0 : (kPlazaRadiusM + 30.0);
    const double avenueHalfW = (site.era == CivilizationEra::Prehistoric) ? 18.0 : 40.0;
    const double avenueLen = std::min(420.0, radiusM * 0.45);
    const double ruinKeep = 0.46;
    // Hamlets and villages grow along their lanes; a town too in its old core, laid out in blocks
    // round it (below); a city keeps to its grid.
    const bool organic = shape && shape->kind <= SettlementKind::Town;
    if (organic) layOutVillage(site, *shape, metro);

    for (int gx = -reach; gx <= reach; ++gx)
        for (int gz = -reach; gz <= reach; ++gz) {
            Rng lot(hashCombine(seed, uint64_t(uint32_t(gx)), uint64_t(uint32_t(gz)), 0x4C4F54ull));
            const double cx = gx * kBlock, cz = gz * kBlock;
            const double r = std::hypot(cx, cz), angle = std::atan2(cz, cx);
            const double edge = radiusM * (0.78 + 0.14 * std::sin(3 * angle + lobeA) + 0.08 * std::sin(5 * angle + lobeB));
            if (r < minR || r > edge) continue;
            if (organic && (small || r < organicEdgeM(site, angle) + kBlock * 0.15)) continue;
            // The outskirts thin out towards the edge (drawn apart from the lot's own numbers).
            const double outskirts = (r / edge - 0.55) / 0.45;
            if (outskirts > 0 && double(hashCombine(seed, uint64_t(uint32_t(gx)), uint64_t(uint32_t(gz)), 0x4F5554ull) % 1000) < (town ? 220.0 : 550.0) * outskirts) continue;
            // Keep south avenue/trail open and occasional open market/clearing squares.
            if (site.gate && std::fabs(cx) < avenueHalfW && cz < 0 && cz > -avenueLen) continue;
            // A village leaves gardens and yards between its houses.
            if (small && hashCombine(seed, uint64_t(uint32_t(gx)), uint64_t(uint32_t(gz)), 0x47415244ull) % 100 < 30) continue;
            if (site.era == CivilizationEra::Prehistoric) {
                if (lot.uniform() > (ruins ? 0.36 : 0.80)) continue;
            } else {
                if (lot.uniform() < 0.12) continue;
                if (ruins && lot.uniform() > ruinKeep) continue;
            }

            const double central = std::exp(-r / std::max(160.0, radiusM * 0.30));
            const double u = lot.uniform();
            Building b{};
            b.style = uint8_t(lot.rangeInt(0, 3));
            b.seed = lot.next32();

            switch (site.era) {
            case CivilizationEra::Prehistoric: {
                b.halfW = float(lot.range(7.5, 13.5));
                b.halfD = float(lot.range(7.5, 13.5));
                b.x = float(cx + lot.range(-12.0, 12.0));
                b.z = float(cz + lot.range(-12.0, 12.0));
                double h = 5.2 + 5.6 * u + (central > 0.40 ? 3.5 * u : 0.0);
                if (b.style == 2) h = 4.0 + 6.5 * u;  // megalith stones / cairn
                if (ruins) h *= lot.range(0.45, 0.75);
                b.height = float(h);
                break;
            }
            case CivilizationEra::Medieval: {
                const bool focal = (b.style >= 2) && central > 0.35 && lot.uniform() < (metro ? 0.55 : 0.35);
                if (focal) {
                    b.halfW = float(lot.range(13.0, 21.0));
                    b.halfD = float(lot.range(13.0, 21.0));
                    b.height = float(28.0 + 38.0 * u * (metro ? 1.15 : 0.85));
                } else {
                    b.halfW = float(lot.range(9.0, 16.5));
                    b.halfD = float(lot.range(9.0, 16.5));
                    b.height = float(7.5 + 11.5 * u + 8.0 * central);
                }
                if (ruins) b.height *= float(lot.range(0.38, 0.68));
                b.x = float(cx + lot.range(-6.0, 6.0));
                b.z = float(cz + lot.range(-6.0, 6.0));
                break;
            }
            case CivilizationEra::Industrial: {
                const bool landmark = (b.style == 2 || b.style == 3) && central > 0.35;
                b.halfW = float(lot.range(12.0, 22.0));
                b.halfD = float(lot.range(12.0, 22.0));
                b.x = float(cx + lot.range(-4.0, 4.0));
                b.z = float(cz + lot.range(-4.0, 4.0));
                double h = 12.0 + 22.0 * u + (landmark ? 36.0 * central * u : 16.0 * central);
                if (metro && landmark) h *= 1.25;
                if (ruins) h *= lot.range(0.40, 0.72);
                b.height = float(h);
                break;
            }
            case CivilizationEra::SciFi:
            case CivilizationEra::None: {
                b.halfW = float(lot.range(13.0, 24.0));
                b.halfD = float(lot.range(13.0, 24.0));
                b.x = float(cx + lot.range(-4.0, 4.0));
                b.z = float(cz + lot.range(-4.0, 4.0));
                const double spireScale = metro ? 190.0 : 52.0;
                double h = 9.0 + 22.0 * u + spireScale * central * u * u;
                if (ruins) h *= lot.range(0.35, 0.65);
                b.height = float(h);
                break;
            }
            }
            if (shape) {
                // Smaller houses, nearer the middle of their lot, and lower.
                b.x = float(cx + (double(b.x) - cx) * shrink);
                b.z = float(cz + (double(b.z) - cz) * shrink);
                b.halfW = float(b.halfW * shrink);
                b.halfD = float(b.halfD * shrink);
                b.height = float(b.height * lower);
            }
            if (organic) {
                // The blocks of a town's newer quarters keep off its lanes and its old core.
                bool free = true;
                for (const Lane& lane : site.lanes)
                    for (int iu = -1; iu <= 1 && free; ++iu)
                        for (int iv = -1; iv <= 1 && free; ++iv) free = laneDistance(lane, b.x + iu * b.halfW, b.z + iv * b.halfD) > 0.8;
                for (size_t i = 0; i < site.buildings.size() && free; ++i) {
                    const Building& o = site.buildings[i];
                    free = std::hypot(double(o.x - b.x), double(o.z - b.z)) > std::hypot(double(o.halfW), double(o.halfD)) + std::hypot(double(b.halfW), double(b.halfD)) + 1.0;
                }
                if (!free) continue;
            }
            site.buildings.push_back(b);
        }
    // Another people raises its buildings to its own measure, round a landmark of its own.
    if (alienPeople(site.people)) shapeAlienSite(site);

    int popPerBuilding = 420;
    if (ruins) popPerBuilding = 0;
    else if (site.era == CivilizationEra::Prehistoric) popPerBuilding = 16;
    else if (site.era == CivilizationEra::Medieval) popPerBuilding = 75;
    else if (site.era == CivilizationEra::Industrial) popPerBuilding = 240;
    else if (!metro) popPerBuilding = 180;
    site.population = int(site.buildings.size()) * popPerBuilding;

    if (ruins || (shape && !shape->people)) return site;

    // The lot of each building, to keep people out of the walls.
    std::vector<int> lotOf(size_t(2 * reach + 3) * size_t(2 * reach + 3), -1);
    auto lotIndex = [&](double x, double z) {
        const int gx = int(std::lround(x / kBlock)) + reach + 1, gz = int(std::lround(z / kBlock)) + reach + 1;
        if (gx < 0 || gz < 0 || gx >= 2 * reach + 3 || gz >= 2 * reach + 3) return size_t(0);
        return size_t(gx) * size_t(2 * reach + 3) + size_t(gz);
    };
    for (size_t i = 0; i < site.buildings.size(); ++i) lotOf[lotIndex(std::lround(site.buildings[i].x / kBlock) * kBlock, std::lround(site.buildings[i].z / kBlock) * kBlock)] = int(i);
    // The houses along lanes stand anywhere and turned: found by cells of 16 m instead.
    constexpr double kCellM = 16.0;
    std::unordered_map<uint64_t, std::vector<int>> cells;
    auto cellKey = [](int64_t cx, int64_t cz) { return (uint64_t(uint32_t(int32_t(cx))) << 32) | uint64_t(uint32_t(int32_t(cz))); };
    if (organic)
        for (size_t i = 0; i < site.buildings.size(); ++i) {
            const Building& b = site.buildings[i];
            const double reachM = std::hypot(double(b.halfW), double(b.halfD)) + 2.0;
            for (int64_t cx = int64_t(std::floor((b.x - reachM) / kCellM)); cx <= int64_t(std::floor((b.x + reachM) / kCellM)); ++cx)
                for (int64_t cz = int64_t(std::floor((b.z - reachM) / kCellM)); cz <= int64_t(std::floor((b.z + reachM) / kCellM)); ++cz) cells[cellKey(cx, cz)].push_back(int(i));
        }
    // Is that point free to stand on? Not in a building, on the steps of the gate or at the console.
    const std::vector<PlazaThing> things = plazaThings();
    auto open = [&](double x, double z, double margin) {
        if (site.gate) {
            if (std::hypot(x, z) < 10.5 + margin || std::hypot(x, z + kConsoleDistanceM) < 1.6 + margin) return false;
            if (std::fabs(x) < 3.6 + margin && z < 0 && z > -kConsoleDistanceM - 1.5) return false;      // the way from the console up to the gate
        }
        if (formal) {
            for (const PlazaThing& thing : things)
                if (plazaThingDistance(thing, x, z) < margin) return false;
        }
        if (organic) {
            const auto it = cells.find(cellKey(int64_t(std::floor(x / kCellM)), int64_t(std::floor(z / kCellM))));
            if (it != cells.end())
                for (int index : it->second)
                    if (site.buildings[size_t(index)].contains(x, z, margin)) return false;
            return true;
        }
        for (int dx = -1; dx <= 1; ++dx)
            for (int dz = -1; dz <= 1; ++dz) {
                const int index = lotOf[lotIndex(x + dx * kBlock, z + dz * kBlock)];
                if (index < 0) continue;
                const Building& b = site.buildings[size_t(index)];
                if (std::fabs(x - b.x) < b.halfW + margin && std::fabs(z - b.z) < b.halfD + margin) return false;
            }
        return true;
    };
    auto clearPath = [&](const Walker& w) {
        const double length = std::hypot(double(w.bx - w.ax), double(w.bz - w.az));
        const double dx = (w.bx - w.ax) / length, dz = (w.bz - w.az) / length;
        for (double s = -kWalkerLaneM; s <= length + kWalkerLaneM; s += 1.5)
            for (double side : {-kWalkerLaneM, kWalkerLaneM})
                if (!open(w.ax + dx * s + dz * side, w.az + dz * s - dx * side, 0.7)) return false;
        return true;
    };

    const int streetSpan = std::max(2, reach - 2);
    const double alongMax = std::max(120.0, radiusM * 0.55);
    // Fewer people in a settlement than round a gate, and a smaller middle where they gather.
    static const int kWalkersByKind[5] = {5, 14, 40, 90, 160};
    const int walkers = shape ? (kWalkersByKind[int(shape->kind)] * (site.era == CivilizationEra::Prehistoric ? 3 : 5) + 4) / 5
                      : (site.era == CivilizationEra::Prehistoric) ? 80
                      : (site.era == CivilizationEra::Medieval)    ? (metro ? 240 : 140)
                      : (site.era == CivilizationEra::Industrial)  ? (metro ? 320 : 180)
                                                                   : (metro ? 420 : 210);
    const int middleWalkers = site.gate ? 48 : walkers / 3;
    const double middleM = site.gate ? kPlazaRadiusM : std::min(60.0, radiusM * 0.5), nearestM = site.gate ? 16.0 : 4.0;
    const double street = kBlock / 64.0;   // streets and pavements are narrower where the blocks are smaller
    for (int i = 0; i < walkers; ++i) {
        Walker w;
        w.seed = rng.next32();
        w.speed = float(rng.range(0.95, 1.45));
        w.phase = float(rng.range(0.0, 1000.0));
        bool placed = false;
        for (int attempt = 0; attempt < 24 && !placed; ++attempt) {
            if (i < middleWalkers || site.era == CivilizationEra::Prehistoric) {
                double a0 = rng.range(0, 2 * kPi), a1 = a0 + rng.range(0.6, 2.4);
                double r0 = rng.range(nearestM, std::min(middleM, radiusM * 0.32));
                double r1 = rng.range(nearestM, std::min(middleM, radiusM * 0.32));
                w.ax = float(r0 * std::cos(a0)); w.az = float(r0 * std::sin(a0));
                w.bx = float(r1 * std::cos(a1)); w.bz = float(r1 * std::sin(a1));
            } else if (organic && (small || rng.uniform() < 0.6)) {
                if (!laneStretch(site, rng, w.ax, w.az, w.bx, w.bz)) continue;
            } else {
                const double lane = (rng.rangeInt(-streetSpan, streetSpan) + 0.5) * kBlock + (rng.uniform() < 0.5 ? -8.2 : 8.2) * street;
                const double from = rng.range(-alongMax, alongMax * 0.75), length = rng.range(60.0, 200.0) * street;
                if (rng.uniform() < 0.5) { w.ax = float(lane); w.az = float(from); w.bx = float(lane); w.bz = float(from + length); }
                else { w.ax = float(from); w.az = float(lane); w.bx = float(from + length); w.bz = float(lane); }
            }
            placed = std::hypot(double(w.bx - w.ax), double(w.bz - w.az)) > 12.0 && clearPath(w);
        }
        if (!placed) continue;
        if (i < middleWalkers && i % 3 == 0) {
            const double length = std::hypot(double(w.bx - w.ax), double(w.bz - w.az));
            w.pauseAt = float(rng.range(0.25, 0.75) * length);
            w.pauseSeconds = float(rng.range(5.0, 14.0));
        }
        site.walkers.push_back(w);
    }
    auto stand = [&](double x, double z, double facing, WalkerKind kind) {
        Walker w;
        w.seed = rng.next32();
        w.speed = 0;
        w.phase = float(rng.range(0.0, 1000.0));
        w.ax = w.bx = float(x);
        w.az = w.bz = float(z);
        w.facing = float(facing);
        w.kind = kind;
        site.walkers.push_back(w);
    };
    const int groups = !site.gate ? std::max(1, walkers / 4) : (site.era == CivilizationEra::Prehistoric) ? 16 : 44;
    const int middleGroups = site.gate ? 14 : (groups + 2) / 3;
    for (int group = 0; group < groups; ++group) {
        double cx, cz;
        if (group < middleGroups || site.era == CivilizationEra::Prehistoric) {
            const double a = rng.range(0, 2 * kPi), r = site.gate ? rng.range(18.0, kPlazaRadiusM - 6.0) : rng.range(6.0, std::max(12.0, middleM - 6.0));
            cx = r * std::cos(a);
            cz = r * std::sin(a);
        } else if (organic && (small || rng.uniform() < 0.6)) {
            float ax, az, bx, bz;
            if (!laneStretch(site, rng, ax, az, bx, bz)) continue;
            const double f = rng.uniform();
            cx = ax + (bx - ax) * f;
            cz = az + (bz - az) * f;
        } else {
            const double sx = (rng.rangeInt(-streetSpan, streetSpan) + 0.5) * kBlock;
            const double sz = (rng.rangeInt(-streetSpan, streetSpan) + 0.5) * kBlock;
            const double along = rng.range(10.0, 22.0) * street * (rng.uniform() < 0.5 ? -1.0 : 1.0), across = (rng.uniform() < 0.5 ? -9.2 : 9.2) * street;
            const bool alongX = rng.uniform() < 0.5;
            cx = sx + (alongX ? along : across);
            cz = sz + (alongX ? across : along);
        }
        const int count = rng.uniform() < 0.55 ? 2 : 3;
        const double turn = rng.range(0, 2 * kPi), spread = count == 2 ? 0.48 : 0.62;
        bool free = open(cx, cz, 1.4);
        for (int k = 0; k < count && free; ++k) {
            const double a = turn + 2 * kPi * k / count + rng.range(-0.25, 0.25);
            const double x = cx + spread * std::sin(a), z = cz + spread * std::cos(a);
            stand(x, z, a + kPi + rng.range(-0.2, 0.2), WalkerKind::Talks);
        }
    }
    // Those who watch the gate.
    const int watchers = !site.gate ? 0 : (site.era == CivilizationEra::Prehistoric) ? 10 : 22;
    for (int i = 0; i < watchers; ++i) {
        const double a = rng.range(-1.1, 1.1) + (rng.uniform() < 0.8 ? -kPi / 2 : kPi / 2), r = rng.range(13.0, 46.0);
        const double x = r * std::cos(a), z = r * std::sin(a);
        if (std::fabs(x) < 2.6 || !open(x, z, 0.8)) continue;
        stand(x, z, std::atan2(-x, -z) + rng.range(-0.15, 0.15), WalkerKind::Watches);
    }
    return site;
}

WalkerState walkerState(const Walker& w, double time) {
    WalkerState state;
    if (w.kind != WalkerKind::Walks) {
        state.x = w.ax;
        state.z = w.az;
        state.heading = w.facing;
        state.moving = 0;
        return state;
    }
    const double length = std::max(std::hypot(double(w.bx - w.ax), double(w.bz - w.az)), 1e-6);
    const double lane = kWalkerLaneM, loop = 2.0 * length + 2.0 * kPi * lane, v = std::max(double(w.speed), 0.1);
    // Distance along the loop. A walker that stops slows down over `ramp` seconds, waits, and sets off again.
    const double ramp = 0.9;
    const bool pauses = w.pauseAt >= 0 && w.pauseSeconds > 0;
    const double period = loop / v + (pauses ? ramp + double(w.pauseSeconds) : 0.0);
    const double t = double(w.phase) * 10.0 / v + time;
    const double laps = std::floor(t / period), tau = t - laps * period;
    double s = v * tau;
    state.moving = 1;
    if (pauses) {
        const double at = clampd(double(w.pauseAt) + lane, v * ramp, loop - v * ramp);
        const double slowing = at / v - ramp / 2, waiting = slowing + ramp, leaving = waiting + double(w.pauseSeconds), going = leaving + ramp;
        if (tau >= going) { s = at + v * ramp / 2 + v * (tau - going); }
        else if (tau >= leaving) { const double u = tau - leaving; s = at + v * u * u / (2 * ramp); state.moving = float(u / ramp); }
        else if (tau >= waiting) { s = at; state.moving = 0; }
        else if (tau >= slowing) { const double u = tau - slowing; s = at - v * ramp / 2 + v * u - v * u * u / (2 * ramp); state.moving = float(1.0 - u / ramp); }
    }
    state.walked = laps * loop + s;
    // The loop: out on the right of the segment, half a turn round its end, back on the other side.
    const double dx = (w.bx - w.ax) / length, dz = (w.bz - w.az) / length;   // along
    const double rx = dz, rz = -dx;                                           // to the right
    double px, pz, hx, hz;
    if (s < length) {
        px = w.ax + dx * s + rx * lane; pz = w.az + dz * s + rz * lane; hx = dx; hz = dz;
    } else if (s < length + kPi * lane) {
        const double a = (s - length) / lane;
        px = w.bx + (rx * std::cos(a) + dx * std::sin(a)) * lane; pz = w.bz + (rz * std::cos(a) + dz * std::sin(a)) * lane;
        hx = dx * std::cos(a) - rx * std::sin(a); hz = dz * std::cos(a) - rz * std::sin(a);
        state.curve = float(-1.0 / lane);
    } else if (s < 2 * length + kPi * lane) {
        const double u = s - length - kPi * lane;
        px = w.bx - rx * lane - dx * u; pz = w.bz - rz * lane - dz * u; hx = -dx; hz = -dz;
    } else {
        const double a = (s - 2 * length - kPi * lane) / lane;
        px = w.ax - (rx * std::cos(a) + dx * std::sin(a)) * lane; pz = w.az - (rz * std::cos(a) + dz * std::sin(a)) * lane;
        hx = -dx * std::cos(a) + rx * std::sin(a); hz = -dz * std::cos(a) + rz * std::sin(a);
        state.curve = float(-1.0 / lane);
    }
    state.x = float(px);
    state.z = float(pz);
    state.heading = float(std::atan2(hx, hz));
    return state;
}

void walkerPosition(const Walker& w, double time, float& x, float& z, float& heading) {
    const WalkerState state = walkerState(w, time);
    x = state.x;
    z = state.z;
    heading = state.heading;
}

}  // namespace wx
