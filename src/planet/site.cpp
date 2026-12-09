#include "planet/site.h"

#include <algorithm>
#include <cmath>
#include <vector>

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
    }
    return things;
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

    // The lot of each building, to keep people out of the walls.
    std::vector<int> lotOf(size_t(2 * reach + 3) * size_t(2 * reach + 3), -1);
    auto lotIndex = [&](double x, double z) {
        const int gx = int(std::lround(x / kBlock)) + reach + 1, gz = int(std::lround(z / kBlock)) + reach + 1;
        if (gx < 0 || gz < 0 || gx >= 2 * reach + 3 || gz >= 2 * reach + 3) return size_t(0);
        return size_t(gx) * size_t(2 * reach + 3) + size_t(gz);
    };
    for (size_t i = 0; i < site.buildings.size(); ++i) lotOf[lotIndex(std::lround(site.buildings[i].x / kBlock) * kBlock, std::lround(site.buildings[i].z / kBlock) * kBlock)] = int(i);
    // Is that point free to stand on? Not in a building, on the steps of the gate or at the console.
    const std::vector<PlazaThing> things = plazaThings();
    auto open = [&](double x, double z, double margin) {
        if (std::hypot(x, z) < 10.5 + margin || std::hypot(x, z + kConsoleDistanceM) < 1.6 + margin) return false;
        if (std::fabs(x) < 3.6 + margin && z < 0 && z > -kConsoleDistanceM - 1.5) return false;      // the way from the console up to the gate
        for (const PlazaThing& thing : things)
            if (std::hypot(x - thing.x, z - thing.z) < thing.radius + margin) return false;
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

    // People walk the pavements of the streets, which run between the lots, and cross the plaza. One
    // plaza walker in three stops on the way to look at the gate.
    const int walkers = 420;
    for (int i = 0; i < walkers; ++i) {
        Walker w;
        w.seed = rng.next32();
        w.speed = float(rng.range(0.95, 1.45));
        w.phase = float(rng.range(0.0, 1000.0));
        bool placed = false;
        for (int attempt = 0; attempt < 24 && !placed; ++attempt) {
            if (i < 48) {
                double a0 = rng.range(0, 2 * kPi), a1 = a0 + rng.range(0.6, 2.4);
                double r0 = rng.range(16.0, kPlazaRadiusM), r1 = rng.range(16.0, kPlazaRadiusM);
                w.ax = float(r0 * std::cos(a0)); w.az = float(r0 * std::sin(a0));
                w.bx = float(r1 * std::cos(a1)); w.bz = float(r1 * std::sin(a1));
            } else {
                // On one of the two pavements of a street, 8 m from its axis.
                const double street = (rng.rangeInt(-9, 9) + 0.5) * kBlock + (rng.uniform() < 0.5 ? -8.2 : 8.2);
                const double from = rng.range(-560.0, 420.0), length = rng.range(60.0, 220.0);
                if (rng.uniform() < 0.5) { w.ax = float(street); w.az = float(from); w.bx = float(street); w.bz = float(from + length); }
                else { w.ax = float(from); w.az = float(street); w.bx = float(from + length); w.bz = float(street); }
            }
            placed = std::hypot(double(w.bx - w.ax), double(w.bz - w.az)) > 12.0 && clearPath(w);
        }
        if (!placed) continue;
        if (i < 48 && i % 3 == 0) {
            const double length = std::hypot(double(w.bx - w.ax), double(w.bz - w.az));
            w.pauseAt = float(rng.range(0.25, 0.75) * length);
            w.pauseSeconds = float(rng.range(5.0, 14.0));
        }
        site.walkers.push_back(w);
    }
    // People who stand: groups of two or three who talk, on the plaza and at street corners, and
    // people who came to look at the gate.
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
    for (int group = 0; group < 44; ++group) {
        double cx, cz;
        if (group < 14) {
            const double a = rng.range(0, 2 * kPi), r = rng.range(18.0, kPlazaRadiusM - 6.0);
            cx = r * std::cos(a);
            cz = r * std::sin(a);
        } else {
            // On a pavement, a few metres from a crossing.
            const double sx = (rng.rangeInt(-8, 8) + 0.5) * kBlock, sz = (rng.rangeInt(-8, 8) + 0.5) * kBlock;
            const double along = rng.range(10.0, 22.0) * (rng.uniform() < 0.5 ? -1.0 : 1.0), across = (rng.uniform() < 0.5 ? -9.2 : 9.2);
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
    for (int i = 0; i < 22; ++i) {
        // In front of the gate or behind it, never in the walk from the console to the steps.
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
