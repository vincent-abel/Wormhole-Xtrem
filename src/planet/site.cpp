#include "planet/site.h"

#include <algorithm>
#include <cmath>

#include "core/hash.h"

namespace wx {

namespace {

// A cell's coordinates are packed into 36 bits (12 per axis, offset to be positive), then scrambled
// by steps that can each be undone, so neighbouring cells get unrelated addresses.
constexpr uint64_t kMask = (uint64_t(1) << 36) - 1;
constexpr uint64_t kMulA = 0x9E3779B97ull, kMulB = 0x2545F4915ull;   // both odd
constexpr int kAxisBits = 12, kAxisOffset = 1 << (kAxisBits - 1);
constexpr double kBlock = 64.0;       // metres between street centres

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
    double h = r < 6.0 ? kGatePlatformM : r < 7.5 ? 0.8 : r < 9.0 ? 0.4 : 0.0;
    // The ramp: 3.2 m wide, from the ground 12.6 m south of the gate to the top step.
    if (std::fabs(x) < 1.6 && z < -5.9 && z > -12.6) h = std::max(h, kGatePlatformM * (z + 12.6) / (12.6 - 5.9));
    return h;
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

Site generateSite(const Planet& planet) {
    Site site;
    site.city = planet.city;
    site.seed = planet.seed;
    if (!planet.city) return site;
    Rng rng(hashCombine(planet.seed, 0x43495459ull));
    const int reach = int(kCityRadiusM / kBlock) + 1;
    // The outline of the city wobbles: a few lobes around the average radius.
    const double lobeA = rng.range(0, 2 * kPi), lobeB = rng.range(0, 2 * kPi);
    site.lobeA = float(lobeA);
    site.lobeB = float(lobeB);
    for (int gx = -reach; gx <= reach; ++gx)
        for (int gz = -reach; gz <= reach; ++gz) {
            Rng lot(hashCombine(planet.seed, uint64_t(uint32_t(gx)), uint64_t(uint32_t(gz)), 0x4C4F54ull));
            const double cx = gx * kBlock, cz = gz * kBlock;
            const double r = std::hypot(cx, cz), angle = std::atan2(cz, cx);
            const double edge = kCityRadiusM * (0.78 + 0.14 * std::sin(3 * angle + lobeA) + 0.08 * std::sin(5 * angle + lobeB));
            if (r < kPlazaRadiusM + 30.0 || r > edge) continue;
            // The avenue from the gate to the south stays open, and one lot in eight is a square.
            if (std::fabs(cx) < 40.0 && cz < 0 && cz > -420.0) continue;
            if (lot.uniform() < 0.12) continue;
            const double central = std::exp(-r / 330.0);
            Building b;
            b.halfW = float(lot.range(13.0, 24.0));
            b.halfD = float(lot.range(13.0, 24.0));
            b.x = float(cx + lot.range(-4.0, 4.0));
            b.z = float(cz + lot.range(-4.0, 4.0));
            const double u = lot.uniform();
            b.height = float(9.0 + 22.0 * u + 190.0 * central * u * u);
            b.style = uint8_t(lot.rangeInt(0, 3));
            b.seed = lot.next32();
            site.buildings.push_back(b);
        }
    site.population = int(site.buildings.size()) * 420;

    // People walk the streets, which run between the lots, and cross the plaza.
    const int walkers = 420;
    for (int i = 0; i < walkers; ++i) {
        Walker w;
        w.seed = rng.next32();
        w.speed = float(rng.range(1.0, 1.7));
        w.phase = float(rng.range(0.0, 1000.0));
        if (i < 40) {
            double a0 = rng.range(0, 2 * kPi), a1 = a0 + rng.range(1.5, 4.5);
            double r0 = rng.range(14.0, kPlazaRadiusM), r1 = rng.range(14.0, kPlazaRadiusM);
            w.ax = float(r0 * std::cos(a0)); w.az = float(r0 * std::sin(a0));
            w.bx = float(r1 * std::cos(a1)); w.bz = float(r1 * std::sin(a1));
        } else {
            const double street = (rng.rangeInt(-9, 9) + 0.5) * kBlock + rng.range(-3.0, 3.0);
            const double from = rng.range(-560.0, 420.0), length = rng.range(60.0, 220.0);
            if (rng.uniform() < 0.5) { w.ax = float(street); w.az = float(from); w.bx = float(street); w.bz = float(from + length); }
            else { w.ax = float(from); w.az = float(street); w.bx = float(from + length); w.bz = float(street); }
        }
        site.walkers.push_back(w);
    }
    return site;
}

void walkerPosition(const Walker& w, double time, float& x, float& z, float& heading) {
    const double length = std::hypot(double(w.bx - w.ax), double(w.bz - w.az));
    const double travelled = std::fmod(double(w.phase) * 10.0 + time * double(w.speed), 2.0 * length);
    const bool back = travelled > length;
    const double t = (back ? 2.0 * length - travelled : travelled) / std::max(length, 1e-6);
    x = float(w.ax + (w.bx - w.ax) * t);
    z = float(w.az + (w.bz - w.az) * t);
    heading = float(std::atan2(double(w.bx - w.ax), double(w.bz - w.az)) + (back ? kPi : 0.0));
}

}  // namespace wx
