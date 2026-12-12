#include "planet/settlements.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "core/hash.h"

namespace wx {

namespace {

// Room a settlement keeps round itself (km between centres) from any other, and from one of its own
// size or larger: towns keep their market country, cities their province.
double room(SettlementKind kind) {
    switch (kind) {
    case SettlementKind::Hamlet: return 1.8;
    case SettlementKind::Village: return 2.6;
    case SettlementKind::Town: return 4.5;
    case SettlementKind::City: return 8.0;
    case SettlementKind::Metropolis: return 12.0;
    }
    return 2.0;
}
double peerRoom(SettlementKind a, SettlementKind b) {
    const SettlementKind small = std::min(a, b);
    if (small >= SettlementKind::City) return 70.0;
    if (small >= SettlementKind::Town) return std::max(a, b) >= SettlementKind::City ? 30.0 : 16.0;
    return 0.0;
}

// A direction at an angle `km / radius` from `centre`, towards `bearing` (radians).
dvec3 around(const dvec3& centre, double angle, double bearing) {
    const dvec3 helper = std::fabs(centre.y) < 0.9 ? dvec3(0, 1, 0) : dvec3(1, 0, 0);
    const dvec3 east = normalize(cross(helper, centre)), north = cross(centre, east);
    return normalize(centre * std::cos(angle) + (east * std::cos(bearing) + north * std::sin(bearing)) * std::sin(angle));
}

// Grid of the accepted settlements by 16 km cells, for the spacing.
struct SpacingGrid {
    double radiusKm;
    std::unordered_map<uint64_t, std::vector<uint32_t>> cells;
    static constexpr double kCellKm = 16.0;
    void cell(const dvec3& dir, int64_t out[3]) const {
        const dvec3 p = dir * (radiusKm / kCellKm);
        out[0] = int64_t(std::floor(p.x));
        out[1] = int64_t(std::floor(p.y));
        out[2] = int64_t(std::floor(p.z));
    }
    static uint64_t key(int64_t x, int64_t y, int64_t z) {
        const auto axis = [](int64_t v) { return uint64_t(v + (int64_t(1) << 20)) & ((uint64_t(1) << 21) - 1); };
        return (axis(x) << 42) | (axis(y) << 21) | axis(z);
    }
    void add(const dvec3& dir, uint32_t index) {
        int64_t c[3];
        cell(dir, c);
        cells[key(c[0], c[1], c[2])].push_back(index);
    }
    template <typename Fn>
    bool any(const dvec3& dir, Fn&& fn) const {
        int64_t c[3];
        cell(dir, c);
        for (int64_t dx = -1; dx <= 1; ++dx)
            for (int64_t dy = -1; dy <= 1; ++dy)
                for (int64_t dz = -1; dz <= 1; ++dz) {
                    const auto it = cells.find(key(c[0] + dx, c[1] + dy, c[2] + dz));
                    if (it == cells.end()) continue;
                    for (uint32_t index : it->second)
                        if (fn(index)) return true;
                }
        return false;
    }
};

}  // namespace

const char* settlementKindName(SettlementKind kind) {
    switch (kind) {
    case SettlementKind::Hamlet: return "Hamlet";
    case SettlementKind::Village: return "Village";
    case SettlementKind::Town: return "Town";
    case SettlementKind::City: return "City";
    case SettlementKind::Metropolis: return "Metropolis";
    }
    return "Settlement";
}

bool parseSettlementKind(const char* name, SettlementKind& kind) {
    static const struct { const char* name; SettlementKind kind; } kKinds[] = {
        {"hamlet", SettlementKind::Hamlet}, {"village", SettlementKind::Village}, {"town", SettlementKind::Town},
        {"city", SettlementKind::City}, {"metropolis", SettlementKind::Metropolis}};
    for (const auto& k : kKinds)
        if (std::strcmp(name, k.name) == 0) { kind = k.kind; return true; }
    return false;
}

double settlementRadiusM(SettlementKind kind, CivilizationEra era) {
    const bool old = era == CivilizationEra::Prehistoric, medieval = era == CivilizationEra::Medieval;
    const bool scifi = era == CivilizationEra::SciFi || era == CivilizationEra::None;
    switch (kind) {
    case SettlementKind::Hamlet: return old ? 45.0 : 60.0;
    case SettlementKind::Village: return old ? 110.0 : 150.0;
    case SettlementKind::Town: return old ? 200.0 : medieval ? 330.0 : scifi ? 480.0 : 440.0;
    case SettlementKind::City: return old ? 300.0 : medieval ? 620.0 : scifi ? 1100.0 : 950.0;
    case SettlementKind::Metropolis: return old ? 380.0 : medieval ? 800.0 : scifi ? 1800.0 : 1500.0;
    }
    return 100.0;
}

std::vector<Settlement> planSettlements(const Planet& planet, double radiusKm, bool sea, const Settlement* gate, const GroundHeight& height) {
    std::vector<Settlement> out;
    if (!isLandable(planet.type)) return out;
    // A gate world carries a civilization when it carries a city; any other world as classifyPlanet says.
    const CivilizationProfile civ = classifyPlanet(planet);
    const bool settled = planet.city || (civ.era != CivilizationEra::None && civ.state != SettlementState::Wild);
    if (!settled || civ.era == CivilizationEra::None) return out;

    // How many of each kind: a terran world is the most crowded.
    double share = 0.0;
    switch (planet.type) {
    case PlanetType::Terran: share = 1.0; break;
    case PlanetType::Ocean: share = 0.45; break;
    case PlanetType::Desert:
    case PlanetType::Ice: share = 0.05; break;
    default: return out;
    }
    if (civ.state == SettlementState::Ruins) share *= 0.6;
    else if (civ.state == SettlementState::Outpost) share *= 0.8;
    else if (civ.state == SettlementState::Metropolis) share *= 1.15;
    const bool harsh = planet.type == PlanetType::Desert || planet.type == PlanetType::Ice;
    Rng rng(hashCombine(planet.seed, 0x5345544Cull));
    auto count = [&](double n) { return int(std::lround(n * share * rng.range(0.8, 1.2))); };
    int wanted[5] = {count(1300), count(800), count(28), harsh ? 0 : count(5), civ.state == SettlementState::Metropolis && !harsh ? 1 + int(rng.uniform() < 0.5) : 0};
    if (harsh) wanted[2] = std::min(wanted[2], 2);

    // The centres the people gathered round: the gate city, and a few other places on dry land.
    const double radiusAround = 1.0 / radiusKm;   // radians per km
    std::vector<dvec3> centres;
    if (gate) centres.push_back(gate->dir);
    const int heartlands = 2 + rng.rangeInt(0, 3);
    for (int attempt = 0; attempt < 400 && int(centres.size()) < heartlands + (gate ? 1 : 0); ++attempt) {
        const dvec3 d = normalize(dvec3(rng.range(-1, 1), rng.range(-0.55, 0.55), rng.range(-1, 1)));
        if (sea && height(d, 9) < 0.12) continue;
        bool apart = true;
        for (const dvec3& c : centres) apart = apart && length(c - d) * radiusKm > 900.0;
        if (apart) centres.push_back(d);
    }
    if (centres.empty()) centres.push_back(normalize(dvec3(1, 0.1, 0.3)));

    SpacingGrid grid{radiusKm, {}};
    std::vector<uint32_t> large;   // towns and larger, checked against each other one by one
    auto tryPlace = [&](const dvec3& dir, SettlementKind kind) {
        if (std::fabs(dir.y) > 0.78) return false;    // off the poles (the planet's axis is its y)
        const double radiusM = settlementRadiusM(kind, CivilizationEra::SciFi);   // room for any era
        Settlement s;
        s.dir = dir;
        s.kind = kind;
        s.radiusM = float(settlementRadiusM(kind, civ.era));
        s.flatKm = (radiusM * 1.1 + 25.0) / 1000.0;
        s.blendKm = s.flatKm + 0.15 + radiusM * 0.5 / 1000.0;
        // Apart from the gate city and from the others.
        if (gate && length(dir - gate->dir) * radiusKm < gate->blendKm + s.blendKm + std::max(1.5, room(kind))) return false;
        const auto tooClose = [&](uint32_t index) {
            const Settlement& o = out[index];
            const double d = length(dir - o.dir) * radiusKm;
            return d < o.blendKm + s.blendKm + 0.6 || d < std::max(room(kind), room(o.kind));
        };
        if (grid.any(dir, tooClose)) return false;
        if (kind >= SettlementKind::Town)
            for (uint32_t index : large) {
                const Settlement& o = out[index];
                if (length(dir - o.dir) * radiusKm < std::max(peerRoom(kind, o.kind), o.blendKm + s.blendKm + 0.6)) return false;
            }
        // On dry land, flat enough: the ground of the built area must not rise or fall much, nor that
        // round it, where it is eased back to its natural relief.
        const double h0 = height(dir, 9);
        if (sea && h0 < 0.06) return false;
        double sum = h0;
        for (int k = 0; k < 4; ++k) {
            const double bearing = k * kPi / 2 + 0.4;
            const double hf = height(around(dir, s.flatKm * radiusAround, bearing), 9);
            if ((sea && hf < 0.03) || std::fabs(hf - h0) > 0.035 + 0.07 * s.flatKm) return false;
            sum += hf;
        }
        for (int k = 0; k < 4; ++k) {
            const double hb = height(around(dir, s.blendKm * radiusAround, k * kPi / 2 + 1.2), 9);
            if ((sea && hb < 0.02) || std::fabs(hb - h0) > 0.08 + 0.14 * s.blendKm) return false;
        }
        s.heightKm = 0.5 * height(dir, 14) + 0.5 * sum / 5.0;
        if (sea) s.heightKm = std::max(s.heightKm, 0.05);
        s.seed = hashCombine(planet.seed, 0x53455454ull, out.size());
        const uint32_t index = uint32_t(out.size());
        out.push_back(s);
        grid.add(dir, index);
        if (kind >= SettlementKind::Town) large.push_back(index);
        return true;
    };
    // Where a settlement of that kind is tried: most round a centre, the nearer the likelier (the
    // first centre, the gate city's, the most crowded), the rest anywhere.
    auto candidate = [&](SettlementKind kind) {
        const double u = rng.uniform();
        // Most hamlets belong to a village or a town, an hour's walk off.
        if (kind == SettlementKind::Hamlet && !out.empty() && rng.uniform() < 0.65) {
            const Settlement& parent = out[size_t(rng.uniform() * double(out.size()))];
            if (parent.kind == SettlementKind::Village || parent.kind == SettlementKind::Town)
                return around(parent.dir, (room(parent.kind) + rng.range(0.05, 1.8)) * radiusAround, rng.range(0, 2 * kPi));
        }
        if (u < 0.12 && kind <= SettlementKind::Village) return normalize(dvec3(rng.range(-1, 1), rng.range(-0.8, 0.8), rng.range(-1, 1)));
        // The country round the gate city is the most crowded: villages within a day's walk.
        if (u < 0.45 && kind <= SettlementKind::Village && gate)
            return around(centres[0], (8.0 + 82.0 * std::sqrt(rng.uniform())) * radiusAround, rng.range(0, 2 * kPi));
        const size_t c = (u < 0.55 || centres.size() == 1) ? 0 : 1 + size_t(rng.uniform() * double(centres.size() - 1));
        const double reachKm = kind >= SettlementKind::City ? 260.0 : (kind == SettlementKind::Town ? 320.0 : 420.0);
        const double km = reachKm * std::pow(rng.uniform(), 1.6) + (kind >= SettlementKind::City ? 30.0 : 0.0);
        return around(centres[c], km * radiusAround, rng.range(0, 2 * kPi));
    };
    // The largest first, so that they find room. A metropolis or a city stands at a centre that is
    // not the gate's when it can.
    for (int k = 4; k >= 0; --k) {
        const SettlementKind kind = SettlementKind(k);
        int placed = 0;
        if (kind >= SettlementKind::City)
            for (size_t c = gate ? 1 : 0; c < centres.size() && placed < wanted[k]; ++c)
                for (int attempt = 0; attempt < 40; ++attempt)
                    if (tryPlace(around(centres[c], rng.range(0, 25) * radiusAround, rng.range(0, 2 * kPi)), kind)) { ++placed; break; }
        for (int attempt = 0; placed < wanted[k] && attempt < wanted[k] * 6 + 20; ++attempt)
            if (tryPlace(candidate(kind), kind)) ++placed;
    }
    return out;
}

double fieldsRadiusM(SettlementKind kind) { return settlementRadiusM(kind, CivilizationEra::Medieval) * 3.2 + 200.0; }

double fieldsStartM(SettlementKind kind) { return builtGroundM(settlementRadiusM(kind, CivilizationEra::Medieval)); }

double roadHalfWidthM(SettlementKind kind) {
    static const double kHalf[5] = {2.0, 2.5, 3.5, 5.0, 6.0};
    return kHalf[std::min(int(kind), 4)];
}

double roadOffsetM(uint32_t seed, int exit, double t) {
    const double phase = double(groundUnit(groundHash(seed ^ (0x9E37u * uint32_t(exit + 1))))) * 2.0 * kPi;
    return kRoadWanderM * std::sin(t * (2.0 * kPi / kRoadWaveM) + phase) * smoothstep(0.0, 50.0, t);
}

double roadDistanceM(const Settlement& s, double x, double z, double reachM) {
    double best = 1e9;
    const uint32_t seed = groundSeed(s.seed);
    for (int k = 0; k < s.exitCount; ++k) {
        const double c = std::cos(double(s.exits[k])), sn = std::sin(double(s.exits[k]));
        const double t = x * c + z * sn;
        if (t < 0.0 || t > reachM) continue;
        const double side = -x * sn + z * c;
        best = std::min(best, std::fabs(side - roadOffsetM(seed, k, t)));
    }
    return best;
}

namespace {
constexpr double kParcelX = 74.0, kParcelZ = 46.0, kParcelJitter = 0.8;
void parcelPoint(uint32_t seed, int ix, int iz, uint32_t& h, double& px, double& pz) {
    h = groundHash(uint32_t(ix) ^ groundHash(uint32_t(iz) ^ groundHash(seed)));
    px = (ix + 0.5 + (double(groundUnit(h)) - 0.5) * kParcelJitter) * kParcelX;
    pz = (iz + 0.5 + (double(groundUnit(groundHash(h))) - 0.5) * kParcelJitter) * kParcelZ;
}
}  // namespace

FieldParcel fieldParcelAt(uint32_t seed, double x, double z, double builtM, double fieldsM) {
    // The parcels are the cells of a Voronoi pattern on a grid stretched along one way and turned by
    // the settlement's own angle: long fields of uneven shapes, as old farmland is.
    const double turn = double(groundUnit(groundHash(seed ^ 0x7u))) * kPi;
    const double c = std::cos(turn), sn = std::sin(turn);
    const double qx = x * c + z * sn, qz = -x * sn + z * c;
    const int gx = int(std::floor(qx / kParcelX)), gz = int(std::floor(qz / kParcelZ));
    double best = 1e30, ax = 0, az = 0;
    uint32_t id = 0;
    int bi = gx, bj = gz;
    for (int i = -1; i <= 1; ++i)
        for (int j = -1; j <= 1; ++j) {
            uint32_t h;
            double px, pz;
            parcelPoint(seed, gx + i, gz + j, h, px, pz);
            const double d = (qx - px) * (qx - px) + (qz - pz) * (qz - pz);
            if (d < best) { best = d; ax = px; az = pz; id = h; bi = gx + i; bj = gz + j; }
        }
    double edge = 1e30;
    for (int i = -1; i <= 1; ++i)
        for (int j = -1; j <= 1; ++j) {
            if (i == 0 && j == 0) continue;
            uint32_t h;
            double px, pz;
            parcelPoint(seed, bi + i, bj + j, h, px, pz);
            const double dx = px - ax, dz = pz - az, len = std::sqrt(dx * dx + dz * dz);
            if (len < 1e-6) continue;
            edge = std::min(edge, ((px + ax) * 0.5 - qx) * dx / len + ((pz + az) * 0.5 - qz) * dz / len);
        }
    FieldParcel out;
    out.id = id;
    out.edgeM = float(edge);
    out.crop = groundUnit(groundHash(id ^ 0x11u));
    // Sown when its middle lies between the houses and a ragged outer edge, fewer of them further out.
    const double centre = std::sqrt(ax * ax + az * az);
    const double out01 = (centre - builtM) / std::max(fieldsM - builtM, 1.0);
    out.sown = centre > builtM * 0.85 && centre < fieldsM * (0.72 + 0.28 * double(groundUnit(groundHash(id ^ 0x3u)))) &&
               double(groundUnit(groundHash(id ^ 0x5u))) < 1.08 - 0.55 * out01;
    return out;
}

SettlementGround settlementGroundAt(const Settlement& s, double x, double z) {
    const double r = std::hypot(x, z), fieldsM = fieldsRadiusM(s.kind), startM = fieldsStartM(s.kind);
    if (r < builtGroundM(double(s.radiusM))) return SettlementGround::Built;
    if (r > fieldsM + 80.0) return SettlementGround::Wild;
    if (roadDistanceM(s, x, z, fieldsM) < roadHalfWidthM(s.kind) + 1.5) return SettlementGround::Road;
    const FieldParcel p = fieldParcelAt(groundSeed(s.seed), x, z, startM, fieldsM);
    if (!p.sown) return SettlementGround::Wild;
    return p.edgeM < 2.5f ? SettlementGround::Hedge : SettlementGround::Field;
}

SettlementGround SettlementMap::groundAt(const dvec3& dir) const {
    if (grid_.empty()) return SettlementGround::Wild;
    const auto it = grid_.find(cellKey(dir));
    if (it == grid_.end()) return SettlementGround::Wild;
    for (uint32_t index : it->second) {
        const Settlement& s = list_[index];
        const dvec3 off = (dir - s.dir) * (radiusKm_ * 1000.0);
        if (length(off) > fieldsRadiusM(s.kind) + 100.0) continue;
        dvec3 east, north;
        settlementAxes(s.dir, east, north);
        const SettlementGround g = settlementGroundAt(s, dot(off, east), dot(off, north));
        if (g != SettlementGround::Wild) return g;
    }
    return SettlementGround::Wild;
}

SettlementMap::SettlementMap(std::vector<Settlement> list, double radiusKm) : list_(std::move(list)), radiusKm_(radiusKm) {
    // The roads out of each settlement: towards its three nearest neighbours within a few hours'
    // walk, and at least two, the second roughly across from the first.
    {
        constexpr double kNeighbourKm = 9.0;
        std::unordered_map<uint64_t, std::vector<uint32_t>> near;
        auto key = [&](const dvec3& d, int dx, int dy, int dz) {
            const dvec3 p = d * (radiusKm_ / kNeighbourKm);
            const auto axis = [](int64_t v) { return uint64_t(v + (int64_t(1) << 20)) & ((uint64_t(1) << 21) - 1); };
            return (axis(int64_t(std::floor(p.x)) + dx) << 42) | (axis(int64_t(std::floor(p.y)) + dy) << 21) | axis(int64_t(std::floor(p.z)) + dz);
        };
        for (uint32_t i = 0; i < list_.size(); ++i) near[key(list_[i].dir, 0, 0, 0)].push_back(i);
        for (uint32_t i = 0; i < list_.size(); ++i) {
            Settlement& s = list_[i];
            if (s.gate) continue;
            dvec3 east, north;
            settlementAxes(s.dir, east, north);
            std::vector<std::pair<double, double>> found;   // distance, bearing
            for (int dx = -1; dx <= 1; ++dx)
                for (int dy = -1; dy <= 1; ++dy)
                    for (int dz = -1; dz <= 1; ++dz) {
                        const auto it = near.find(key(s.dir, dx, dy, dz));
                        if (it == near.end()) continue;
                        for (uint32_t j : it->second) {
                            if (j == i) continue;
                            const dvec3 off = list_[j].dir - s.dir;
                            const double km = length(off) * radiusKm_;
                            if (km < kNeighbourKm) found.emplace_back(km, std::atan2(dot(off, north), dot(off, east)));
                        }
                    }
            std::sort(found.begin(), found.end());
            auto apart = [&](double bearing) {
                for (int k = 0; k < s.exitCount; ++k) {
                    const double d = std::remainder(bearing - double(s.exits[k]), 2.0 * kPi);
                    if (std::fabs(d) < 0.75) return false;
                }
                return true;
            };
            for (const auto& [km, bearing] : found)
                if (s.exitCount < 3 && apart(bearing)) s.exits[s.exitCount++] = float(bearing);
            const uint32_t seed = groundSeed(s.seed);
            if (s.exitCount == 0) s.exits[s.exitCount++] = float(double(groundUnit(groundHash(seed ^ 0xE1u))) * 2.0 * kPi - kPi);
            if (s.exitCount == 1) s.exits[s.exitCount++] = float(std::remainder(double(s.exits[0]) + kPi + (double(groundUnit(groundHash(seed ^ 0xE2u))) - 0.5), 2.0 * kPi));
        }
    }
    // Each settlement goes into every cell its eased ground or its fields reach.
    for (uint32_t index = 0; index < list_.size(); ++index) {
        const Settlement& s = list_[index];
        if (s.gate) continue;
        const dvec3 p = s.dir * (radiusKm_ / kCellKm);
        const double reach = std::max(s.blendKm, fieldsRadiusM(s.kind) / 1000.0 + 0.1) / kCellKm;
        for (int64_t x = int64_t(std::floor(p.x - reach)); x <= int64_t(std::floor(p.x + reach)); ++x)
            for (int64_t y = int64_t(std::floor(p.y - reach)); y <= int64_t(std::floor(p.y + reach)); ++y)
                for (int64_t z = int64_t(std::floor(p.z - reach)); z <= int64_t(std::floor(p.z + reach)); ++z) {
                    const auto axis = [](int64_t v) { return uint64_t(v + (int64_t(1) << 20)) & ((uint64_t(1) << 21) - 1); };
                    grid_[(axis(x) << 42) | (axis(y) << 21) | axis(z)].push_back(index);
                }
    }
}

int SettlementMap::nearest(const dvec3& dir, double* distanceKm) const {
    int best = -1;
    double bestChord = 1e300;
    for (size_t i = 0; i < list_.size(); ++i) {
        const double chord = length(dir - list_[i].dir);
        if (chord < bestChord) {
            bestChord = chord;
            best = int(i);
        }
    }
    if (distanceKm) *distanceKm = best >= 0 ? bestChord * radiusKm_ : 1e300;
    return best;
}

}  // namespace wx
