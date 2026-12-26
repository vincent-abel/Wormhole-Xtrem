#include "planet/terrain.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <mutex>
#include <numeric>
#include <utility>

#include "core/hash.h"
#include "planet/site.h"

namespace wx {

namespace {

double sq(double x) { return x * x; }
double fade(double t) { return t * t * t * (t * (t * 6 - 15) + 10); }
// The slopes at the corners of the noise's lattice: the twelve edges of a cube, four of them twice. Read
// from a table rather than picked by tests on the hash, which a processor cannot foresee.
constexpr double kGrads[16][3] = {{1, 1, 0}, {-1, 1, 0}, {1, -1, 0}, {-1, -1, 0}, {1, 0, 1}, {-1, 0, 1}, {1, 0, -1}, {-1, 0, -1},
                                  {0, 1, 1}, {0, -1, 1}, {0, 1, -1}, {0, -1, -1}, {1, 1, 0}, {0, -1, 1}, {-1, 1, 0}, {0, -1, -1}};
double grad(int h, double x, double y, double z) {
    const double* g = kGrads[h & 15];
    return g[0] * x + g[1] * y + g[2] * z;
}
// The whole number below x, without the call std::floor is on processors of the base instruction set.
int64_t floorOf(double x) {
    const int64_t i = int64_t(x);
    return i - int64_t(x < double(i));
}
void mixRgb(float out[3], const float a[3], const float b[3], double t) {
    float f = float(saturate(t));
    for (int i = 0; i < 3; ++i) out[i] = a[i] + (b[i] - a[i]) * f;
}

// Smooth maximum of a and b, rounded over about k.
double smoothMax(double a, double b, double k) { return 0.5 * (a + b + std::sqrt(sq(a - b) + k * k)); }

double unitFrom(uint64_t& k) {
    k = mix64(k + 0x9E3779B97F4A7C15ull);
    return double(k >> 11) * (1.0 / 9007199254740992.0);
}

// The volcanoes: one at most to a cell that wide, with that chance, of at most that radius in cells.
constexpr double kConeCellKm = 340.0, kConeChance = 0.65, kConeRadius = 0.13;
constexpr int kConeFlows = 6;
// The directions round a volcano's axis that the bearings of its flows are counted from.
struct ConeFrame {
    dvec3 axis, east, north;
    explicit ConeFrame(const dvec3& centre) : axis(normalize(centre)), east(normalize(cross(axis, dvec3(0.31, 0.95, 0.07)))), north(cross(axis, east)) {}
};

// Features scattered one at most to a cell of a grid (craters, volcanoes), and those of the 27 cells
// round a point. Neighbouring points mostly share them, so each thread keeps the last of each kind.
struct CellFeature {
    dvec3 centre;             // in cells
    double r = 0;             // radius, in cells
    double a = 0, b = 0;
    uint64_t k = 0;
};
struct FeatureCells {
    bool known = false;
    uint64_t salt = 0, seed = 0;
    double radius = 0;
    int64_t x = 0, y = 0, z = 0;
    int count = 0;
    std::array<CellFeature, 27> list;
};
// `make` draws the feature of a cell (its random key, its corner) and says whether it has one.
template <typename Make>
const FeatureCells& featureCells(const dvec3& q, uint64_t salt, uint64_t seed, double radius, Make&& make) {
    thread_local std::array<FeatureCells, 32> kept;      // the salts in use differ by their last five bits
    FeatureCells& c = kept[size_t(salt % 32)];
    const int64_t x = int64_t(std::floor(q.x)), y = int64_t(std::floor(q.y)), z = int64_t(std::floor(q.z));
    if (c.known && c.salt == salt && c.seed == seed && c.radius == radius && c.x == x && c.y == y && c.z == z) return c;
    c.known = true;
    c.salt = salt;
    c.seed = seed;
    c.radius = radius;
    c.x = x;
    c.y = y;
    c.z = z;
    c.count = 0;
    for (int dz = -1; dz <= 1; ++dz)
        for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx) {
                const uint64_t k = hashCombine(seed, salt, uint64_t(x + dx), uint64_t(y + dy), uint64_t(z + dz));
                CellFeature& f = c.list[size_t(c.count)];
                if (make(k, dvec3(double(x + dx), double(y + dy), double(z + dz)), f)) ++c.count;
            }
    return c;
}

// The volcanoes of the cells round a point.
const FeatureCells& coneCells(const dvec3& q, double cellKm, double chance, uint64_t salt, uint64_t seed, double radius) {
    return featureCells(q, salt, seed, radius, [&](uint64_t k, const dvec3& cell, CellFeature& f) {
        if (unitFrom(k) > chance) return false;
        // The cone stands on the ground below a point of the cell, if that is near enough to stay
        // within reach of the cells round every point it covers.
        f.centre = cell;
        f.centre.z += unitFrom(k);       // in this order, whatever the compiler
        f.centre.y += unitFrom(k);
        f.centre.x += unitFrom(k);
        const double ground = radius / cellKm, off = length(f.centre) - ground;
        if (std::fabs(off) > 0.5) return false;
        f.centre = f.centre * (ground / (ground + off));
        const double wide = unitFrom(k);
        f.r = kConeRadius * (0.4 + 0.6 * wide);
        f.a = (0.55 + 0.45 * unitFrom(k)) * (0.6 + 0.4 * wide);      // how tall
        f.k = k;
        return true;
    });
}

}  // namespace

// The rivers, in km: how far from its middle a river shapes the land, half the width of the largest and what
// a lake adds to it, the level ground on its banks, the slopes that rise from there to the natural relief,
// and how far beyond the low ground is raised so that the water does not stand above it.
namespace {
constexpr double kRiverHalfKm = 0.17, kLakeHalfKm = 1.5, kBankKm = 0.6, kValleySlopeKm = 3.8, kRaiseKm = 4.0;
constexpr double kValleyReachKm = kRiverHalfKm + 0.6 + kLakeHalfKm + kBankKm + kValleySlopeKm + kRaiseKm;
// The noise of the rivers grows by about this over the radius away from one: what turns its value into a
// distance. (The true distance is from half to twice that, so that rivers and lakes vary in width.)
constexpr double kRiverPerKm = 44.0;
constexpr double kNoWater = -100.0;       // km: the level of the water where there is none
}  // namespace

struct Terrain::SettlementPlan {
    std::once_flag once;
    SettlementMap map;
};

struct Terrain::RiverPlan {
    std::once_flag once;
    RiverMap map;
};

struct Terrain::VistaPlan {
    std::once_flag once;
    Vista vista;
};

// A flow of lava down a volcano: its bearing at the top, how far down it runs (0 to 1) and half its width.
// Each is drawn after the one before from the volcano's key.
struct Terrain::ConeFlow {
    double start, reach, halfKm;
};
Terrain::ConeFlow Terrain::coneFlow(uint64_t& k) {
    ConeFlow f;
    f.start = unitFrom(k) * 2.0 * kPi;
    f.reach = 0.35 + 0.5 * unitFrom(k);
    f.halfKm = 0.15 + 0.35 * unitFrom(k);
    return f;
}

// The land of each kind of world, a little different on each planet: some are rugged, some flat.
Terrain::Shape Terrain::landShape(PlanetType type, uint64_t seed) {
    Shape s;
    auto vary = [&](double lo, double hi) { return lo + (hi - lo) * unitFrom(seed); };
    switch (type) {
        case PlanetType::Terran:
            s.mountainKm = vary(1.8, 2.8); s.mountainShare = vary(0.25, 0.6);
            s.plainKm = 0.15; s.hillKm = vary(0.7, 1.2);
            s.plateauKm = vary(0.3, 0.55); s.plateauSteps = 2.5; s.plateauShare = vary(0.1, 0.35);
            s.riverShare = vary(0.4, 0.65);
            break;
        case PlanetType::Ocean:
            s.mountainKm = vary(1.6, 2.6); s.mountainShare = vary(0.2, 0.45);
            s.plainKm = 0.08; s.hillKm = 0.6;
            s.riverShare = 0.5;
            break;
        case PlanetType::Desert:
            s.mountainKm = vary(1.3, 2.2); s.mountainShare = vary(0.15, 0.4);
            s.plainKm = 0.08; s.hillKm = 0.5;
            s.plateauKm = vary(0.25, 0.4); s.plateauSteps = 0.8; s.plateauShare = vary(0.4, 0.65);
            s.canyonKm = vary(0.7, 1.2); s.canyonShare = vary(0.35, 0.6); s.canyonFloor = true;
            s.duneKm = 0.09;
            break;
        case PlanetType::Ice:
            s.mountainKm = vary(1.2, 2.0); s.mountainShare = vary(0.25, 0.5);
            s.plainKm = 0.06; s.hillKm = 0.35;
            s.glacierKm = 0.5;
            break;
        case PlanetType::Barren:
            s.mountainKm = vary(1.0, 1.8); s.mountainShare = vary(0.1, 0.3);
            s.plainKm = 0.1; s.hillKm = 0.5;
            s.craterShare = vary(0.4, 0.7); s.scarpKm = vary(0.3, 0.6);
            s.volcanoKm = vary(1.5, 3.0);
            break;
        case PlanetType::Lava:
            s.mountainKm = vary(1.0, 1.6); s.mountainShare = vary(0.15, 0.3);
            s.plainKm = 0.06; s.hillKm = 0.4;
            s.scarpKm = 0.25; s.volcanoKm = vary(4.5, 7.0);
            s.riverShare = vary(0.4, 0.6);        // of lava
            break;
        default:
            break;
    }
    return s;
}

Terrain::Terrain(const Planet& planet)
    : radius_(planet.radiusKm), type_(planet.type), tempK_(planet.tempK), settlements_(std::make_shared<SettlementPlan>()), rivers_(std::make_shared<RiverPlan>()), vista_(std::make_shared<VistaPlan>()), planet_(planet) {
    Rng rng(hashCombine(planet.seed, 0x7E44A1ull));
    std::array<uint8_t, 256> p;
    std::iota(p.begin(), p.end(), uint8_t(0));
    for (int i = 255; i > 0; --i) std::swap(p[size_t(i)], p[size_t(rng.rangeInt(0, i))]);
    for (int i = 0; i < 512; ++i) perm_[size_t(i)] = p[size_t(i & 255)];
    offset_ = {rng.range(-50, 50), rng.range(-50, 50), rng.range(-50, 50)};
    for (float& t : tint_) t = float(rng.range(0.85, 1.15));
    // A milder shade on living worlds, whose greens it would otherwise turn yellow or teal.
    if (planet.type == PlanetType::Terran || planet.type == PlanetType::Ocean)
        for (float& t : tint_) t = 1.0f + (t - 1.0f) * 0.4f;
    wind_ = normalize(dvec3(rng.range(-1, 1), rng.range(-0.3, 0.3), rng.range(-1, 1)));
    seed_ = planet.seed;

    sea_ = type_ == PlanetType::Terran || type_ == PlanetType::Ocean || type_ == PlanetType::Lava;
    seaBias_ = 0.0;
    switch (type_) {
        case PlanetType::Terran: seaBias_ = rng.range(-0.12, 0.08); break;
        case PlanetType::Ocean: seaBias_ = rng.range(-0.55, -0.35); break;
        case PlanetType::Lava: seaBias_ = rng.range(0.1, 0.3); break;
        default: break;
    }
    shape_ = landShape(type_, hashCombine(planet.seed, 0x5EA1F0ull));
    // Stop subdividing when a chunk edge is about 64 m (~1 m between vertices at kChunkQuads = 64).
    maxLevel_ = solid() ? std::clamp(int(std::ceil(std::log2(2.0 * radius_ / 0.064))), 4, kMaxOctaves - 5) : 6;

    if (planet.gate && solid()) {
        // The site: somewhere away from the poles, on dry land where there is a sea.
        dvec3 chosen(1, 0, 0);
        double height = 0;
        // Working out the rivers would take too long here: the place is judged by where they may run, and stands
        // outside of their valleys, where the ground is the same without them.
        const double share = std::exchange(shape_.riverShare, 0.0);
        const auto riverNear = [&](const dvec3& d, double km) {
            shape_.riverShare = share;
            const RiverGround g = riverGround(d);
            shape_.riverShare = 0;
            return g.flows && std::fabs(riverDistance(d * 1.7 + offset_ + warpAt(d * 1.7 + offset_) * 0.08, km + 2.0)) < km + kLakeHalfKm * g.lake;
        };
        for (int attempt = 0; attempt < 200; ++attempt) {
            chosen = normalize(dvec3(rng.range(-1, 1), rng.range(-0.6, 0.6), rng.range(-1, 1)));
            height = naturalHeight(chosen, 14);
            bool dry = !sea_ || !riverNear(chosen, kValleyReachKm);
            const double reachKm = planet.city ? 6.5 : 0.7;
            for (int k = 0; k < 24 && dry && sea_; ++k) {
                const double a = k * kPi / 4.0, km = reachKm * (k / 8 + 1) / 3.0;
                const dvec3 east = normalize(cross(dvec3(0, 1, 0), chosen)), north = cross(chosen, east);
                dry = !riverNear(normalize(chosen + (east * std::cos(a) + north * std::sin(a)) * (km / radius_)), 1.1);
            }
            if (!sea_ || (height > 0.15 && dry)) break;
        }
        shape_.riverShare = share;
        siteDir_ = chosen;
        siteHeight_ = sea_ ? std::max(height, 0.15) : height;
        // Room for the largest city (site.h), whatever its era.
        siteFlatKm_ = planet.city ? 3.9 : 0.15;
        siteBlendKm_ = planet.city ? 6.5 : 0.7;
        site_ = true;
    }
}

std::vector<Ford> Terrain::findFords(const BridgeFinder& finder) const {
    // Along the rivers of the country round the gate city, the nearest and the narrowest first.
    constexpr double kWithinKm = 900.0, kApartKm = 14.0;
    constexpr size_t kFords = 48;
    struct Spot {
        double km;
        size_t point;
    };
    std::vector<Spot> spots;
    const std::vector<RiverPoint>& points = rivers().points();
    for (const River& r : rivers().rivers())
        for (size_t k = 2; k + 2 < r.count; k += 3) {
            const RiverPoint& p = points[r.first + k];
            const double km = length(p.dir - siteDir_) * radius_;
            if (km < kWithinKm && km > siteBlendKm_ + 4.0 && p.halfKm > 0.03f && p.lake < 0.02f && p.valley > 0.99f) spots.push_back({km + 2500.0 * double(p.halfKm), r.first + k});
        }
    std::sort(spots.begin(), spots.end(), [](const Spot& a, const Spot& b) { return a.km != b.km ? a.km < b.km : a.point < b.point; });
    std::vector<Ford> out;
    std::vector<dvec3> taken;
    size_t tried = 0;
    for (const Spot& s : spots) {
        if (out.size() >= kFords || tried > 12 * kFords) break;
        const dvec3 at = points[s.point].dir;
        bool apart = true;
        for (const dvec3& other : taken) apart = apart && length(other - at) * radius_ > kApartKm;
        if (!apart) continue;
        ++tried;
        const dvec3 along = normalize(points[s.point + 1].dir - points[s.point - 1].dir), over = cross(along, at);
        Bridge bridge;
        if (!finder(normalize(at - over * (2.0 / radius_)), normalize(at + over * (2.0 / radius_)), 1.2, roadHalfWidthM(SettlementKind::Village) + 0.9, bridge)) continue;
        taken.push_back(at);
        Ford ford;
        const dvec3 way = normalize(bridge.b - bridge.a), aside = cross(way, normalize(bridge.a));
        for (double km : {0.95, 1.15, 1.4, 1.75})
            for (double off : {0.0, 0.3, -0.3, 0.65, -0.65}) {
                ford.banks[0].push_back(normalize(bridge.a - way * (km / radius_) + aside * (off / radius_)));
                ford.banks[1].push_back(normalize(bridge.b + way * (km / radius_) + aside * (off / radius_)));
            }
        out.push_back(std::move(ford));
    }
    return out;
}

const SettlementMap& Terrain::settlements() const {
    std::call_once(settlements_->once, [this] {
        std::vector<Settlement> list;
        Settlement gate;
        gate.dir = siteDir_;
        gate.heightKm = siteHeight_;
        gate.flatKm = siteFlatKm_;
        gate.blendKm = siteBlendKm_;
        gate.kind = SettlementKind::Metropolis;
        gate.gate = true;
        gate.seed = planet_.seed;
        if (site_ && planet_.city) {
            const CivilizationProfile civ = classifyPlanet(planet_);
            gate.radiusM = float(cityRadiusM(civ.era, civ.state));
            list.push_back(gate);
        }
        // The ground by a river or a lake counts as under the sea: nobody builds there. The planner is
        // given the ground nearly as it is, even where it asks for fewer octaves: judged by its broad
        // forms alone, a place can turn out to lie hundreds of metres above or below its own level.
        const GroundHeight height = [this](const dvec3& dir, int octaves) {
            if (nearWater(dir, 0.6)) return -1.0;
            return naturalHeight(dir, std::max(octaves, 14));
        };
        // The ground the roads follow: that of a copy of this terrain without its settlements, which the
        // plan can keep as long as it needs.
        auto land = std::make_shared<Terrain>(*this);
        land->settlements_.reset();
        BridgeFinder finder;
        if (shape_.riverShare > 0 && sea_ && type_ != PlanetType::Lava) {
            const RiverAt river = [land](const dvec3& dir) {
                const Regions r = land->regionsAt(dir);
                if (r.river < 0.99 || r.wet < 0.9) return RiverSpot{};
                return RiverSpot{true, r.riverKm, r.riverHalf, kLakeHalfKm * r.lake, r.riverLevel};
            };
            const GroundAndWater ground = [land](const dvec3& dir, double& waterKm) {
                Regions r = land->regionsAt(dir);
                const int octaves = kMaxOctaves;
                double h;
                land->naturalHeights(dir, r, &octaves, 1, &h);
                waterKm = land->drained(dir, r.water);
                return h;
            };
            finder = [river, ground, radius = radius_](const dvec3& from, const dvec3& to, double asideKm, double halfWidthM, Bridge& out) {
                return findBridge(from, to, radius, asideKm, river, ground, halfWidthM, out);
            };
        }
        const std::vector<Ford> fords = finder && site_ && planet_.city ? findFords(finder) : std::vector<Ford>{};
        std::vector<Settlement> planned = planSettlements(planet_, radius_, sea_, site_ ? &gate : nullptr, height, fords);
        // Those whose fields a river would still cross are left out.
        for (const Settlement& s : planned) {
            const double reachKm = std::max(s.blendKm, fieldsRadiusM(s.kind) / 1000.0 + 0.06);
            dvec3 east, north;
            settlementAxes(s.dir, east, north);
            bool dry = true;
            for (double km = 0.25; dry && shape_.riverShare > 0 && km < reachKm + 0.25; km += 0.25) {
                const double at = std::min(km, reachKm);
                const int n = int(std::ceil(2.0 * kPi * at / 0.3));
                for (int k = 0; dry && k < n; ++k) {
                    const double a = 2.0 * kPi * k / n;
                    dry = !nearWater(normalize(s.dir + (east * std::cos(a) + north * std::sin(a)) * (at / radius_)), 0.15);
                }
            }
            if (dry) list.push_back(s);
        }
        const GroundHeight bare = [land](const dvec3& dir, int octaves) {
            Regions r = land->regionsAt(dir);
            double h;
            land->naturalHeights(dir, r, &octaves, 1, &h);
            // A lake or a river counts as the sea does: ground below zero, where no road goes.
            if (r.water > 0 && h < land->drained(dir, r.water)) return -0.005;
            const double km = land->site_ ? length(dir - land->siteDir_) * land->radius_ : 1e300;
            return km < land->siteBlendKm_ ? lerp(land->siteHeight_, h, smoothstep(land->siteFlatKm_, land->siteBlendKm_, km)) : h;
        };
        WaterNear water;
        if (shape_.riverShare > 0)
            water = [land](const dvec3& dir) {
                const Regions r = land->regionsAt(dir);
                if (r.river < 0.9) return WaterSide{};
                return WaterSide{std::max(std::fabs(r.riverKm) - r.riverHalf - kLakeHalfKm * r.lake, 0.0), r.riverKm < 0 ? -1 : 1};
            };
        settlements_->map = SettlementMap(std::move(list), radius_, bare, sea_, water, finder);
    });
    return settlements_->map;
}

dvec3 Terrain::siteEast() const { return normalize(cross(dvec3(0, 1, 0), siteDir_)); }
dvec3 Terrain::siteNorth() const { return cross(siteDir_, siteEast()); }

double Terrain::noise(const dvec3& p) const {
    const int64_t fx = floorOf(p.x), fy = floorOf(p.y), fz = floorOf(p.z);
    int X = int(fx & 255), Y = int(fy & 255), Z = int(fz & 255);
    double x = p.x - double(fx), y = p.y - double(fy), z = p.z - double(fz);
    double u = fade(x), v = fade(y), w = fade(z);
    int A = perm_[size_t(X)] + Y, AA = perm_[size_t(A)] + Z, AB = perm_[size_t(A + 1)] + Z;
    int B = perm_[size_t(X + 1)] + Y, BA = perm_[size_t(B)] + Z, BB = perm_[size_t(B + 1)] + Z;
    double x1 = lerp(grad(perm_[size_t(AA)], x, y, z), grad(perm_[size_t(BA)], x - 1, y, z), u);
    double x2 = lerp(grad(perm_[size_t(AB)], x, y - 1, z), grad(perm_[size_t(BB)], x - 1, y - 1, z), u);
    double x3 = lerp(grad(perm_[size_t(AA + 1)], x, y, z - 1), grad(perm_[size_t(BA + 1)], x - 1, y, z - 1), u);
    double x4 = lerp(grad(perm_[size_t(AB + 1)], x, y - 1, z - 1), grad(perm_[size_t(BB + 1)], x - 1, y - 1, z - 1), u);
    return lerp(lerp(x1, x2, v), lerp(x3, x4, v), w);
}

double Terrain::noise(const dvec3& p, dvec3& slope) const {
    const int64_t fx = floorOf(p.x), fy = floorOf(p.y), fz = floorOf(p.z);
    const int X = int(fx & 255), Y = int(fy & 255), Z = int(fz & 255);
    const double x = p.x - double(fx), y = p.y - double(fy), z = p.z - double(fz);
    const double u = fade(x), v = fade(y), w = fade(z);
    const auto steep = [](double t) { return 30.0 * t * t * (t * (t - 2.0) + 1.0); };
    const double weightX[2] = {1.0 - u, u}, weightY[2] = {1.0 - v, v}, weightZ[2] = {1.0 - w, w};
    const double growX = steep(x), growY = steep(y), growZ = steep(z);
    double value = 0;
    slope = {};
    for (int i = 0; i < 2; ++i) {
        const int A = perm_[size_t(X + i)] + Y;
        for (int j = 0; j < 2; ++j) {
            const int B = perm_[size_t(A + j)] + Z;
            for (int k = 0; k < 2; ++k) {
                const double* g = kGrads[perm_[size_t(B + k)] & 15];
                const double n = g[0] * (x - i) + g[1] * (y - j) + g[2] * (z - k);
                const double xy = weightX[i] * weightY[j], weight = xy * weightZ[k];
                value += weight * n;
                slope.x += weight * g[0] + (i ? growX : -growX) * weightY[j] * weightZ[k] * n;
                slope.y += weight * g[1] + (j ? growY : -growY) * weightX[i] * weightZ[k] * n;
                slope.z += weight * g[2] + (k ? growZ : -growZ) * xy * n;
            }
        }
    }
    return value;
}

void Terrain::fbm(dvec3 p, int octaves, double gain, double* sums) const {
    double amp = 1;
    sums[0] = 0;
    for (int i = 0; i < octaves; ++i) {
        sums[i + 1] = sums[i] + amp * noise(p);
        p = p * 2.0 + dvec3(17.3, 9.1, 5.7);
        amp *= gain;
    }
}

double Terrain::fbm(dvec3 p, int octaves, double gain) const {
    double sums[kMaxOctaves + 1];
    fbm(p, octaves, gain, sums);
    return sums[octaves];
}

void Terrain::ridged(dvec3 p, int octaves, double gain, double* sums) const {
    // Sharp crests where the noise crosses zero; each octave is weighted by the ones before it, so that
    // the detail gathers on the crests and the valleys between them stay smooth, as erosion leaves them.
    double amp = 1, weight = 1;
    sums[0] = 0;
    for (int i = 0; i < octaves; ++i) {
        double n = std::max(1.0 - std::fabs(noise(p)) * 1.3, 0.0);
        n *= n * weight;
        if (i > 0) weight = smoothstep(0.0, 1.0, n * 1.5);
        sums[i + 1] = sums[i] + amp * n;
        p = p * 2.0 + dvec3(3.1, 27.7, 11.9);
        amp *= gain;
    }
}

double Terrain::flatten(const dvec3& dir, double h) const {
    h = settlements().flatten(dir, h);
    if (!site_) return h;
    // Level ground around the gate, easing back into the natural relief.
    const double distanceKm = length(dir - siteDir_) * radius_;
    if (distanceKm >= siteBlendKm_) return h;
    return lerp(siteHeight_, h, smoothstep(siteFlatKm_, siteBlendKm_, distanceKm));
}

double Terrain::rawHeight(const dvec3& dir, int octaves) const { return flatten(dir, naturalHeight(dir, octaves)); }

void Terrain::rawHeights(const dvec3& dir, const int* octaves, int count, double* out) const {
    naturalHeights(dir, octaves, count, out);
    for (int i = 0; i < count; ++i) out[i] = flatten(dir, out[i]);
}

double Terrain::naturalHeight(const dvec3& dir, int octaves) const {
    double h;
    naturalHeights(dir, &octaves, 1, &h);
    return h;
}

Terrain::Regions Terrain::regionsAt(const dvec3& dir) const {
    Regions r;
    const Shape& s = shape_;
    const dvec3 p = dir * 1.7 + offset_;
    // A warp, so that the borders of the regions wind instead of following the lattice of the noise;
    // the relief itself is drawn with a gentler one, which would otherwise stretch it out of shape.
    const dvec3 warp = warpAt(p);
    r.q = p + warp * 0.08;
    const dvec3 q = p + warp * 0.3;
    double belt = 0;
    if (s.mountainKm > 0) {
        // The ranges run along the lines where a coarse noise crosses zero: long winding belts, broken
        // into chains by a second noise.
        belt = 1.0 - std::fabs(noise(q * 1.3 + dvec3(11, 3, 7))) * 7.0;
        const double chain = noise(q * 3.1 + dvec3(1, 17, 5)) * 2.0 + s.mountainShare - 0.3;
        belt += chain;
        r.mountains = smoothstep(0.35, 0.95, belt);
    }
    // Hills on their own, and the foothills round the ranges.
    r.hills = std::max(smoothstep(-0.15, 0.2, noise(q * 2.3 + dvec3(6, 1, 12))), smoothstep(-0.3, 0.35, belt) * 0.8);
    if (s.plateauShare > 0)
        r.plateau = smoothstep(0.0, 0.12, noise(q * 1.7 + dvec3(14, 5, 3)) + s.plateauShare - 0.35) * smoothstep(0.3, 0.0, belt);
    if (s.canyonShare > 0) r.canyon = smoothstep(0.0, 0.15, noise(q * 2.0 + dvec3(2, 9, 16)) + s.canyonShare - 0.35) * smoothstep(0.4, 0.0, belt);
    r.moisture = std::clamp(noise(q * 1.2 + dvec3(19, 4, 8)) * 2.6, -1.0, 1.0);
    r.special = smoothstep(-0.05, 0.12, noise(q * 1.5 + dvec3(7, 21, 2)));
    RiverPoint river;
    double awayKm = 0;
    if (s.riverShare > 0 && rivers().any(dir)) {
        r.riverKm = riverDistance(r.q, kValleyReachKm);
        if (std::fabs(r.riverKm) < kValleyReachKm && rivers().at(dir, river, &awayKm)) {
            r.river = double(river.valley);
            // The noise gives from half to twice the distance: much further than that, the line it tells of is another one.
            r.wet = smoothstep(2.0, 1.0, awayKm - 2.2 * std::fabs(r.riverKm));
            r.riverHalf = double(river.halfKm) * r.wet;
            r.riverLevel = double(river.levelKm);
            // Where it widens into a lake: here and there along its way, and at its end.
            r.lake = std::max(smoothstep(0.08, 0.28, noise(r.q * 80.0 + dvec3(6, 2, 13))) * smoothstep(0.02, 0.07, r.riverHalf), double(river.lake) * r.wet);
        }
    }
    return r;
}

double Terrain::riverDistance(const dvec3& q, double beyondKm) const {
    // Most points are far from a river, which its first octaves already tell.
    const double beyond = beyondKm * kRiverPerKm / radius_;
    dvec3 v = q * 8.0 + dvec3(3, 8, 1);
    double sum = 0, amp = 1, left = 0.42 + 0.1764 + 0.0741 + 0.0311 + 0.0131;     // what the octaves to come can add
    for (int i = 0; i < 6; ++i) {
        sum += amp * noise(v);
        if (std::fabs(sum) > left + beyond) return 1e9;
        v = v * 2.0 + dvec3(17.3, 9.1, 5.7);
        amp *= 0.42;
        left -= amp;
    }
    return sum * radius_ / kRiverPerKm;
}

double Terrain::riverDistance(const dvec3& q, dvec3& slope) const {
    dvec3 v = q * 8.0 + dvec3(3, 8, 1), grows;
    double sum = 0, amp = 1, size = 8.0;
    slope = {};
    for (int i = 0; i < 6; ++i) {
        sum += amp * noise(v, grows);
        slope += grows * (amp * size);
        v = v * 2.0 + dvec3(17.3, 9.1, 5.7);
        amp *= 0.42;
        size *= 2.0;
    }
    slope = slope * (radius_ / kRiverPerKm);
    return sum * radius_ / kRiverPerKm;
}

bool Terrain::riverLeft(const dvec3& q) const {
    dvec3 v = q * 8.0 + dvec3(3, 8, 1);
    double sum = 0, amp = 1, left = 0.42 + 0.1764 + 0.0741 + 0.0311 + 0.0131;
    for (int i = 0; i < 6 && std::fabs(sum) <= left; ++i) {
        sum += amp * noise(v);
        v = v * 2.0 + dvec3(17.3, 9.1, 5.7);
        amp *= 0.42;
        if (i > 0) left -= amp / 0.42;
    }
    return sum < 0;
}

dvec3 Terrain::warpAt(const dvec3& p) const {
    return {noise(p * 1.9 + dvec3(4.1, 0.7, 9.3)), noise(p * 1.9 + dvec3(8.2, 3.3, 1.9)), noise(p * 1.9 + dvec3(2.6, 7.4, 5.1))};
}

RiverGround Terrain::riverGround(const dvec3& dir) const {
    RiverGround g;
    if (shape_.riverShare <= 0) return g;
    const dvec3 p = dir * 1.7 + offset_;
    const dvec3 warp = warpAt(p);
    const dvec3 near = p + warp * 0.08, far = p + warp * 0.3;
    g.flows = noise(far * 2.0 + dvec3(2, 9, 16)) + shape_.riverShare - 0.35 > 0.04;
    const double land = (fbm(near, 6, 0.5) * 0.6 + seaBias_) * 5.0;
    g.sea = sea_ && land < 0;
    g.levelKm = 0.8 * std::max(land, 0.0);
    if (!g.flows || g.sea) return g;
    // None through a volcano.
    if (shape_.volcanoKm > 0 && shape_.volcanoKm * cones(dir * radius_, kConeCellKm, kConeChance, 31) > 0.12) g.flows = false;
    g.lake = smoothstep(0.08, 0.28, noise(near * 80.0 + dvec3(6, 2, 13)));
    return g;
}

const RiverMap& Terrain::rivers() const {
    std::call_once(rivers_->once, [this] {
        if (solid() && shape_.riverShare > 0)
            rivers_->map = RiverMap(
                radius_,
                [this](const dvec3& d) {
                    const dvec3 p = d * 1.7 + offset_;
                    return riverLeft(p + warpAt(p) * 0.08);
                },
                [this](const dvec3& d, dvec3& slope) {
                    // The warp hardly changes over a few km.
                    const dvec3 p = d * 1.7 + offset_;
                    const double here = riverDistance(p + warpAt(p) * 0.08, slope);
                    slope = (slope - d * dot(slope, d)) * (1.7 / radius_);
                    return here;
                },
                [this](const dvec3& d) { return riverGround(d); });
    });
    return rivers_->map;
}

void Terrain::naturalHeights(const dvec3& dir, const int* octaves, int count, double* out) const {
    if (!solid()) {
        for (int i = 0; i < count; ++i) out[i] = 0.0;
        return;
    }
    Regions r = regionsAt(dir);
    naturalHeights(dir, r, octaves, count, out);
}

void Terrain::naturalHeights(const dvec3& dir, Regions& r, const int* octaves, int count, double* out) const {
    r.water = sea_ ? 0.0 : kNoWater;
    if (!solid()) {
        for (int i = 0; i < count; ++i) out[i] = 0.0;
        return;
    }
    int most = 1;
    for (int i = 0; i < count; ++i) most = std::max(most, std::clamp(octaves[i], 1, kMaxOctaves));
    const Shape& s = shape_;
    const dvec3& q = r.q;
    const dvec3 pos = dir * radius_;
    // Each part of the relief starts at its own size: one of base frequency f (2^k times that of the
    // continents) takes its first octave with the k + 1-th of the continents, so that a chunk gets the
    // same sizes of every part.
    double continents[7], fine[kMaxOctaves + 1], ridges[17], steps[7], valleys[7];
    fbm(q, std::min(most, 6), 0.5, continents);
    if (most > 6) {
        // Keep macro hill octaves (0..7, >= ~230 m) identical, then roll off high-frequency gain
        // (< 200 m) so near-camera beaches, sandbanks, and coastal ridges stay smoothly sculpted
        // rather than aliasing into spiky sawtooth pyramids.
        dvec3 fp = q * 64.0;
        double amp = 1.0;
        fine[0] = 0.0;
        const int fineOcts = most - 6;
        for (int k = 0; k < fineOcts; ++k) {
            fine[k + 1] = fine[k] + amp * noise(fp);
            fp = fp * 2.0 + dvec3(17.3, 9.1, 5.7);
            amp *= (k < 7 ? 0.62 : 0.42);
        }
    }
    // Features of a given size in km, shown once the mesh has a few vertices across them.
    const double coarsest = 5.0 + std::log2(radius_ / 4.0);
    auto weight = [&](int o, double km) { return saturate(double(o) - coarsest + std::log2(km)); };
    // Volcanoes.
    const double volcano = s.volcanoKm > 0 ? s.volcanoKm * cones(pos, kConeCellKm, kConeChance, 31) : 0.0;
    // The valley of a river: its course is the same for every number of octaves, its walls are as fine as each
    // shows them, and a river narrower than the mesh can hold is drawn wider, up to a point, so that it does
    // not break up. Each chunk also has the heights its parent was drawn with, and goes from those to its own
    // as it comes nearer: so the river narrows evenly, with no jump from one mesh to the next.
    double across = 0, course = 0, shown = 0, open = 0, lakeKm = 0, crests[4] = {}, crags[3] = {}, ledges = 0;
    constexpr double kCrestKm[4] = {7.0, 2.3, 0.8, 0.27}, kCragKm[3] = {1.5, 0.55, 0.2};
    bool rocky = false;
    const auto rockOf = [&] {
        // The rock between them: crags that break the spurs, and ledges that cross them all.
        double before = 1.0;
        for (int k = 0; k < 3; ++k)
            if (weight(most, kCragKm[k]) > 0) {
                const double n = 1.0 - std::min(std::sqrt(sq(noise(pos / kCragKm[k] - offset_) * 1.8) + 0.05), 1.0);
                crags[k] = (n * n - 0.4) * before;
                before = 0.35 + 0.65 * n;
            }
        if (weight(most, 1.5) > 0) ledges = noise(pos / 3.1 + offset_ * 0.5);
    };
    // Near its spring the stream is small, and runs in a gully rather than on the floor of a valley.
    const double grown = smoothstep(0.004, 0.06, r.riverHalf), bankKm = kBankKm * lerp(0.08, 1.0, grown), slopeKm = kValleySlopeKm * lerp(0.4, 1.0, grown);
    const auto drawnHalf = [&](int o) {
        return std::max(r.riverHalf, std::min(0.3 * radius_ / std::exp2(double(o)), 0.6) * smoothstep(0.0, 0.05, r.riverHalf));
    };
    if (r.river > 0) {
        const double riverLand = (continents[std::min(most, 6)] * 0.6 + seaBias_) * 5.0;
        const double clear = r.river * smoothstep(0.7, 0.3, volcano);      // none through a volcano
        shown = clear * smoothstep(-0.05, 0.0, riverLand);
        open = smoothstep(0.97, 0.995, clear) * smoothstep(0.5, 0.9, r.wet);      // the bed, closed above the spring and past the last lake
    }
    if (shown > 0) {
        across = std::fabs(r.riverKm);
        course = r.riverLevel;
        lakeKm = kLakeHalfKm * r.lake;
        const double bank = r.riverHalf + lakeKm + bankKm;
        if (across > bank - 0.6 && across < bank + slopeKm + 2.4) {
            // Spurs of the heights run down into the valley, with gullies between them. Their crests are a
            // little rounded: the mesh would cut a sharp one into teeth.
            for (int k = 0; k < 4; ++k)
                if (weight(most, kCrestKm[k]) > 0) crests[k] = 0.6 - std::min(std::sqrt(sq(noise(pos / kCrestKm[k] + offset_) * 2.6) + 0.02), 1.2);
        }
        // The water sinks into the ground away from its bed, the widest it is drawn with, and above the spring.
        int least = most;
        for (int i = 0; i < count; ++i) least = std::min(least, std::clamp(octaves[i], 1, kMaxOctaves));
        const double off = across - drawnHalf(least) - lakeKm;
        if (off < 1.5) {
            const double sunk = 3.0 * std::max(0.97 - shown, 0.0) + 6.0 * std::max(0.5 - r.wet, 0.0) + 4.0 * (1.0 - shown) * smoothstep(0.0, 0.4, off) + 0.3 * smoothstep(0.3, 1.5, off);
            r.water = std::max(r.water, course - sunk);
        }
    }
    // On the floor of a valley, the water's or the land's, nothing of the relief around is left.
    int fewest = most;
    for (int i = 0; i < count; ++i) fewest = std::min(fewest, std::clamp(octaves[i], 1, kMaxOctaves));
    const bool onFloor = shown >= 1 && across <= r.riverHalf + lakeKm + bankKm && weight(fewest, 16.0) >= 1;
    const double mountains = onFloor ? 0.0 : r.mountains, plateau = onFloor ? 0.0 : r.plateau, canyon = onFloor ? 0.0 : r.canyon;
    // The ranges: ridged noise, whose finer octaves are weighted by the coarser ones, so that the
    // valleys stay smooth and the crests break into peaks; their own warp bends the crests.
    const int ridgeOctaves = std::min(most - 6, 16);
    if (mountains > 0 && ridgeOctaves > 0) {
        dvec3 m = q * 48.0 + dvec3(5, 13, 2);
        m += dvec3(noise(m * 0.5), noise(m * 0.5 + dvec3(7.7, 1.3, 4.4)), noise(m * 0.5 + dvec3(3.1, 9.9, 6.2))) * 0.5;
        ridged(m, ridgeOctaves, 0.6, ridges);
    }
    const int stepOctaves = std::min(most - 4, 6);
    if (plateau > 0 && stepOctaves > 0) fbm(q * 16.0 + dvec3(9, 2, 14), stepOctaves, 0.42, steps);
    // The mesas of a desert stand on tables hundreds of kilometres wide, whose outlines are seen from orbit;
    // the small ones between them only show from nearer.
    const bool mesas = plateau > 0 && stepOctaves > 0 && s.canyonFloor;
    const double tables = mesas ? 3.4 * noise(q * 3.6 + dvec3(8, 12, 3)) + 0.6 : 0.0;
    const double buttes = mesas && weight(most, 14.0) > 0 ? 2.0 * noise(q * 70.0 + dvec3(6, 15, 11)) : 0.0;
    const int valleyOctaves = std::min(most - 3, 6);
    if (canyon > 0 && valleyOctaves > 0) fbm(q * 8.0 + dvec3(3, 8, 1), valleyOctaves, 0.42, valleys);
    // The long cliffs of the old plains.
    const double scarp = s.scarpKm > 0 ? s.scarpKm * smoothstep(-0.012, 0.012, noise(q * 6.0 + dvec3(4, 4, 9))) : 0.0;
    // The fields of great craters: the same for every number of octaves, but for the smaller ones.
    double bigCraters = 0, smallCraters = 0;
    if (s.craterShare > 0 && r.special > 0) {
        bigCraters = 0.1 * craters(pos, 160.0, s.craterShare, 21);
        if (weight(most, 30.0) > 0) smallCraters = 0.2 * craters(pos, 32.0, s.craterShare + 0.2, 22);
    }
    // The edges of the plateaus and mesas wind in spurs and bays, as rivers and rockfalls leave them.
    const bool walls = plateau > 0 || (s.canyonFloor && canyon > 0);
    const double spurs = walls && weight(most, 4.0) > 0 ? noise(pos / 4.0 + offset_) : 0.0;
    const double bays = plateau > 0 && weight(most, 1.2) > 0 ? noise(pos / 1.2 - offset_) : 0.0;
    r.valley = r.scree = 0;
    for (int i = 0; i < count; ++i) {
        const int o = std::clamp(octaves[i], 1, kMaxOctaves);
        const double base = (continents[std::min(o, 6)] * 0.6 + seaBias_) * 5.0;
        double h = base;
        // The ranges stand on the land; under a sea only their tops break through, as islands.
        const double land = sea_ ? smoothstep(-1.5, 0.3, base) : 1.0;
        const double m = mountains * land;
        if (m > 0 && o > 6) {
            double range = s.mountainKm * m * (0.35 * m + 0.6 * ridges[std::min(o - 6, ridgeOctaves)] * (0.3 + 0.7 * m));
            // On an ice world the glaciers fill the valleys between the crests.
            if (s.glacierKm > 0) range = lerp(range, smoothMax(range, s.mountainKm * m * (0.5 * m + 0.6) - s.glacierKm, 0.15), r.special);
            h += range;
        }
        if (o > 6) {
            // The tops of the mesas are level, the hills worn off them.
            const double level = s.canyonFloor ? 1.0 - 0.85 * plateau : 1.0;
            const double rough = (s.plainKm + s.hillKm * r.hills * (1.0 - mountains)) * level + 0.04 * s.mountainKm * mountains;
            double fVal = fine[o - 6];
            if (sea_ && type_ != PlanetType::Lava && o > 14) {
                // Wave action smoothly grades sandy coastal beaches near sea level.
                const double coast = (1.0 - smoothstep(0.0, 0.09, std::fabs(base))) * (1.0 - mountains);
                fVal = lerp(fVal, fine[8], 0.68 * coast);
            }
            h += fVal * rough * (s.glacierKm > 0 ? 1.0 - 0.6 * r.special : 1.0);
        }
        // Plateaus and mesas: steps of the noise with flat tops and steep risers.
        if (plateau > 0 && o > 4) {
            const double x = steps[std::min(o - 4, stepOctaves)] * s.plateauSteps + tables + weight(o, 14.0) * buttes + 0.4 + 0.05 * weight(o, 4.0) * spurs + 0.02 * weight(o, 1.2) * bays;
            const double floorX = std::floor(x), f = x - floorX;
            // A cliff over a foot of scree: as steep as the mesh can hold, on a desert the walls of
            // mesas, elsewhere gentler escarpments.
            const double spacingKm = 2.0 * radius_ / std::exp2(double(o));
            const double w = std::clamp(0.03 * spacingKm, s.canyonFloor ? 0.005 : 0.03, 0.12);
            const double t = floorX + 0.75 * smoothstep(1.0 - w, 1.0, f) + 0.25 * smoothstep(1.0 - std::min(6.0 * w, 0.5), 1.0 - 0.5 * w, f);
            h += s.plateauKm * plateau * land * std::max(t, 0.0);
            if (i == 0) {
                r.terrace = plateau * std::max(t, 0.0);
                r.foot = x > 0 ? plateau * smoothstep(0.62, 0.97, f) : 0.0;
                r.rim = x > 1 ? plateau * smoothstep(0.16, 0.02, f) : 0.0;
            }
        }
        // Canyons.
        if (canyon > 0 && o > 3) {
            // Three cliffs with a ledge between, as steep as the mesh can hold, down to a flat floor.
            const double v = std::fabs(valleys[std::min(o - 3, valleyOctaves)]);
            const double u = 3.0 * (1.0 - saturate((v + 0.004 * weight(o, 4.0) * spurs - 0.02) / 0.04)), ledge = std::floor(u);
            const double w = std::clamp(0.4 * 2.0 * radius_ / std::exp2(double(o)), 0.1, 1.0);
            h -= s.canyonKm * canyon * std::min((ledge + 0.15 * (u - ledge) + 0.85 * smoothstep(1.0 - w, 1.0, u - ledge)) / 3.0, 1.0);
        }
        h += volcano + scarp * (1.0 - mountains);
        if (s.craterShare > 0 && r.special > 0) h += (bigCraters + weight(o, 30.0) * smallCraters) * r.special;
        // Plains of cooled lava, flat and low, round the seas of a lava world.
        if (type_ == PlanetType::Lava) h = lerp(h, 0.08 + 0.15 * (h - 0.08), r.special * smoothstep(-0.2, 0.3, base) * 0.85);
        if (shown > 0) {
            const double there = shown * weight(o, 16.0), half = drawnHalf(o) + lakeKm;
            const double bank = half + bankKm, top = bank + slopeKm;
            double wall = across;
            if (across > bank) {
                double spur = 0;
                constexpr double kSpur[4] = {2.0, 0.55, 0.18, 0.05};
                for (int k = 0; k < 4; ++k) spur += kSpur[k] * crests[k] * weight(o, kCrestKm[k]);
                wall = std::max(bank, across + spur * smoothstep(bank, bank + 2.0, across));
            }
            const double valley = there * (1.0 - smoothstep(bank, top, wall)), raise = there * (1.0 - smoothstep(top, top + kRaiseKm, across));
            // No ground near it lower than the water, then a level floor through hills and ranges alike, and
            // the bed of the river or of the lake. The shores follow a little of the relief, which gives the
            // lakes their bays and islands; a river keeps its banks.
            h = lerp(h, smoothMax(h, course + 0.012 + 0.02 * std::max(across - half, 0.0), 0.03), raise);
            if (valley > 0) {
                const double relief = o > 6 ? fine[o - 6] : 0.0, off = across - half;
                double ground = course + relief * (0.022 * r.lake + 0.03 * smoothstep(0.0, 1.0, off));
                if (off < 0) ground -= lerp(std::min(0.008, 0.12 * half), 0.06, r.lake) * (1.0 - sq(across / half));
                else ground = std::max(ground + 0.004 * std::min(off / 0.05, 1.0) + 0.02 * off, course + lerp(-0.05, 0.004, smoothstep(0.1, 0.28, off)));
                if (open < 1) ground = lerp(std::max(ground, course + 0.004), ground, open);
                const double rise = h - ground;
                h = lerp(h, ground, valley);
                // How much of a wall it is: not on the floor, nor on the heights, nor where they are low.
                const double steep = 4.0 * valley * (1.0 - valley) * smoothstep(0.15, 0.7, rise);
                if (steep > 0) {
                    if (!rocky) {
                        rocky = true;
                        rockOf();
                    }
                    constexpr double kCrag[3] = {0.36, 0.17, 0.07};
                    const double tall = std::clamp(rise, 0.4, 2.0);
                    for (int k = 0; k < 3; ++k) h += steep * tall * kCrag[k] * crags[k] * weight(o, kCragKm[k]);
                    // Beds of hard rock stand out as cliffs, with a ledge on top of each and scree below it.
                    const double bed = 0.30, x = (h - course) / bed + 3.0 * ledges + 0.4 * crags[1], floorX = std::floor(x), f = x - floorX;
                    const double step = floorX + 0.1 * smoothstep(0.0, 0.4, f) + 0.9 * smoothstep(0.35, 1.0, f);
                    h += steep * weight(o, 0.25) * (0.45 + 0.55 * smoothstep(-0.3, 0.2, ledges - 0.5 * crests[1])) * (step - x) * bed;
                    if (i == 0) r.scree = saturate(1.6 * steep) * smoothstep(0.45, 0.8, valley) * smoothstep(0.1, -0.25, crags[0] + crags[1]);
                }
            }
            if (i == 0) r.valley = valley;
        }
        out[i] = h;
    }
    groundRelief(dir, r, octaves, count, out);
}

// Bowls with a raised rim, one at most in each cell of a grid `cellKm` across, of every size up
// to about a third of the cell.
double Terrain::craters(const dvec3& posKm, double cellKm, double chance, uint64_t salt) const {
    const dvec3 q = posKm / cellKm;
    const FeatureCells& cells = featureCells(q, salt, seed_, radius_, [&](uint64_t k, const dvec3& cell, CellFeature& f) {
        if (unitFrom(k) > chance) return false;
        f.centre = cell;
        f.centre.z += unitFrom(k);       // in this order, whatever the compiler
        f.centre.y += unitFrom(k);
        f.centre.x += unitFrom(k);
        f.r = unitFrom(k);
        f.r = 0.12 + 0.36 * f.r * unitFrom(k);
        const double fresh = 0.4 + 0.6 * unitFrom(k);
        f.a = 0.18 * f.r * cellKm * fresh;
        f.b = 0.05 * f.r * cellKm * fresh;
        return true;
    });
    double h = 0;
    for (int i = 0; i < cells.count; ++i) {
        const CellFeature& f = cells.list[size_t(i)];
        const double x = length(q - f.centre) / f.r;
        if (x > 2.2) continue;
        h += x < 1.0 ? f.a * (x * x - 1.0) + f.b * x * x * x * x : f.b * std::exp(-sq((x - 1.0) / 0.45));
    }
    return h;
}

std::vector<Terrain::Volcano> Terrain::volcanoes(const dvec3& dir) const {
    std::vector<Volcano> out;
    if (!solid() || shape_.volcanoKm <= 0) return out;
    const FeatureCells cells = coneCells(dir * (radius_ / kConeCellKm), kConeCellKm, kConeChance, 31, seed_, radius_);
    for (int i = 0; i < cells.count; ++i) {
        const CellFeature& f = cells.list[size_t(i)];
        Volcano v;
        v.dir = normalize(f.centre);
        v.craterKm = 0.04 * f.r * kConeCellKm;
        v.floorKm = rawHeight(v.dir, 14);
        v.key = f.k;
        if (!sea_ || v.floorKm > 0.3) out.push_back(v);
    }
    return out;
}

double Terrain::flowBearing(uint64_t key, const ConeFlow& flow, int index, double x) const {
    return flow.start + 0.6 * noise(dvec3(x * 7.0, 3.7 * index, double(key & 255) + 0.5));
}

double Terrain::cones(const dvec3& posKm, double cellKm, double chance, uint64_t salt, double* lava) const {
    const dvec3 q = posKm / cellKm;
    const FeatureCells& cells = coneCells(q, cellKm, chance, salt, seed_, radius_);
    double h = 0;
    for (int i = 0; i < cells.count; ++i) {
        const CellFeature& f = cells.list[size_t(i)];
        const dvec3 d = q - f.centre;
        const double x = length(d) / f.r;
        if (x >= 1.0) continue;
        // A steep cone on a broad foot, cut by gullies that run down from its summit; in that a crater with
        // a flat floor, and the rim round it.
        double cone = 0.5 * std::pow(1.0 - x, 2.6) + 0.5 * std::exp(-sq(x / 0.15)) + 0.12 * std::exp(-x / 0.05);
        if (x > 0.05 && x < 0.5) {
            const dvec3 out = d / (x * f.r);
            cone -= 0.1 * smoothstep(0.05, 0.11, x) * smoothstep(0.5, 0.16, x) * sq(1.0 - std::min(std::sqrt(sq(2.2 * noise(out * 5.0 + f.centre + dvec3(x * 4.0, 0, 0))) + 0.02), 1.0));
        }
        h += f.a * (cone - 0.16 * smoothstep(0.062, 0.035, x) + 0.02 * std::exp(-sq((x - 0.066) / 0.012)));
        if (!lava) continue;
        // Molten rock in the crater, and a few flows that run down the flanks, winding and cooling.
        const ConeFrame frame(f.centre);
        const double bearing = std::atan2(dot(d, frame.north), dot(d, frame.east));
        double molten = smoothstep(0.045, 0.036, x);
        uint64_t k = f.k;
        for (int i = 0; i < kConeFlows; ++i) {
            const ConeFlow flow = coneFlow(k);
            if (x > flow.reach) continue;
            double turn = bearing - flowBearing(f.k, flow, i, x);
            turn -= 2.0 * kPi * std::round(turn / (2.0 * kPi));
            molten = std::max(molten, smoothstep(2.0 * flow.halfKm, 0.5 * flow.halfKm, std::fabs(turn) * x * f.r * cellKm) * (1.0 - 0.6 * x / flow.reach));
        }
        *lava = std::max(*lava, molten);
    }
    return h;
}

void Terrain::groundRelief(const dvec3& dir, const Regions& r, const int* octaves, int count, double* out) const {
    int most = 0;
    for (int i = 0; i < count; ++i) most = std::max(most, octaves[i]);
    if (!solid() || most < 10) return;
    const dvec3 pos = dir * radius_;
    const double level = 1.0 - 0.95 * r.valley;      // little of it on the floor of a valley, or it would dam the river
    // A feature `km` across shows once the mesh has a few vertices along it. Each is worked out once,
    // if the largest number of octaves shows it, and added to every height with its own weight.
    const double coarsest = 5.0 + std::log2(radius_ / 4.0);
    auto weight = [&](int o, double km) { return saturate(double(o) - coarsest + std::log2(km)); };
    auto term = [&](double km, auto&& feature) {
        if (weight(most, km) <= 0) return;
        const double h = feature();
        for (int i = 0; i < count; ++i) out[i] += weight(octaves[i], km) * level * h;
    };
    auto ridge = [&](double n) { return sq(1.0 - std::fabs(n)); };
    switch (type_) {
        case PlanetType::Desert: {
            // Seas of great dunes, and fields of smaller ones across the wind between flats of hard ground.
            const double field = std::max(smoothstep(-0.25, 0.35, noise(pos / 4.0 + offset_)) * (1.0 - r.plateau), r.special);
            if (r.special > 0 && r.mountains < 1)
                term(1.6, [&] {
                    dvec3 q = pos / 1.6 + offset_ * 0.5;
                    q += dvec3(noise(q * 0.2), noise(q * 0.21 + dvec3(3, 7, 1)), noise(q * 0.19 + dvec3(5, 2, 8))) * 1.2;
                    q += wind_ * (dot(q, wind_) * 1.4);
                    return shape_.duneKm * r.special * (1.0 - r.mountains) * ridge(noise(q));
                });
            term(0.35, [&] {
                dvec3 q = pos / 0.35 + offset_;
                q += dvec3(noise(q * 0.31), noise(q * 0.29 + dvec3(7, 1, 3)), noise(q * 0.33 + dvec3(2, 9, 5))) * 0.8;
                q += wind_ * (dot(q, wind_) * 1.6);
                return field * 0.024 * ridge(noise(q));
            });
            term(0.07, [&] {
                dvec3 q = pos / 0.07 + offset_ * 3.0;
                q += wind_ * (dot(q, wind_) * 1.2);
                return (0.3 + 0.7 * field) * 0.0035 * ridge(noise(q));
            });
            // Badlands: gullies cut into the hills.
            if (r.hills > 0 && field < 1) term(0.5, [&] { return -0.03 * r.hills * (1.0 - field) * ridge(noise(pos / 0.5 + offset_ * 1.5)); });
            term(1.6, [&] { return 0.03 * noise(pos / 1.6 + offset_ * 2.0); });
            break;
        }
        case PlanetType::Barren:
            term(2.0, [&] { return 0.12 * noise(pos / 2.0 + offset_) + 1.5 * craters(pos, 2.4, 0.45, 1); });
            term(0.5, [&] { return 1.5 * (craters(pos, 0.6, 0.85, 2) + craters(pos, 0.35, 0.7, 7)); });
            term(0.12, [&] { return 1.3 * (craters(pos, 0.14, 0.85, 3) + craters(pos, 0.08, 0.7, 8)); });
            term(0.03, [&] { return craters(pos, 0.035, 0.5, 4) + 0.0012 * noise(pos / 0.03); });
            break;
        case PlanetType::Ice:
            // Pressure ridges, broken blocks, drifts, and the crevasses of the glaciers.
            term(0.6, [&] { return 0.06 * sq(ridge(noise(pos / 0.6 + offset_))); });
            term(0.15, [&] { return 0.01 * ridge(noise(pos / 0.15 + offset_ * 2.0)); });
            term(1.5, [&] { return craters(pos, 1.8, 0.25, 5); });
            if (r.special > 0)
                term(0.25, [&] {
                    dvec3 q = pos / 0.25 + offset_ * 4.0;
                    q += wind_ * (dot(q, wind_) * 3.0);
                    return -0.012 * r.special * smoothstep(0.06, 0.0, std::fabs(noise(q)));
                });
            term(0.03, [&] {
                dvec3 q = pos / 0.03;
                q += wind_ * (dot(q, wind_) * 2.0);
                return 0.0008 * noise(q);
            });
            break;
        case PlanetType::Lava:
            // Tongues of cooled flows, and small vents.
            term(0.25, [&] { return 0.009 * ridge(noise(pos / 0.25 + offset_)); });
            term(0.4, [&] { return craters(pos, 0.5, 0.3, 6) * 0.7; });
            term(0.05, [&] { return 0.0015 * noise(pos / 0.05); });
            break;
        default: {
            // Rolling hills, and rock that breaks through on their tops, more of it in the mountains.
            term(1.4, [&] { return (0.03 + 0.03 * r.hills) * noise(pos / 1.4 + offset_); });
            term(0.4, [&] { return (0.01 + 0.012 * r.hills) * noise(pos / 0.4 + offset_ * 2.0); });
            term(0.25, [&] {
                const double rocky = smoothstep(0.1, 0.5, noise(pos / 2.0)) + r.mountains;
                return rocky > 0 ? 0.0035 * sq(ridge(noise(pos / 0.25 + offset_ * 3.0))) * rocky : 0.0;
            });
            break;
        }
    }
}

double Terrain::surfaceHeight(const dvec3& dir, int octaves) const {
    double water;
    const double h = rawHeight(dir, octaves, water);
    return std::max(h, water);
}

double Terrain::waterDepth(const dvec3& dir) const {
    if ((type_ != PlanetType::Terran && type_ != PlanetType::Ocean) || std::fabs(dir.y) > double(layers().seaIceLatitude)) return 0.0;
    double water;
    const double h = rawHeight(dir, kMaxOctaves, water);
    return std::max(water - h, 0.0);
}

double Terrain::rawHeight(const dvec3& dir, int octaves, double& waterKm) const {
    waterKm = kNoWater;
    if (!solid()) return 0.0;
    if (site_ && length(dir - siteDir_) * radius_ <= siteFlatKm_) {
        // Level and dry, whatever the relief and the rivers would be there.
        waterKm = drained(dir, sea_ ? 0.0 : kNoWater);
        return siteHeight_;
    }
    Regions r = regionsAt(dir);
    double h;
    naturalHeights(dir, r, &octaves, 1, &h);
    waterKm = drained(dir, r.water);
    return flatten(dir, h);
}

double Terrain::drained(const dvec3& dir, double water) const {
    if (!site_ || water <= 0) return water;
    const double distanceKm = length(dir - siteDir_) * radius_;
    return distanceKm >= siteBlendKm_ ? water : std::max(0.0, water - 5.0 * (1.0 - smoothstep(siteFlatKm_, siteBlendKm_, distanceKm)));
}

bool Terrain::nearWater(const dvec3& dir, double withinKm) const {
    if (shape_.riverShare <= 0) return false;
    const Regions r = regionsAt(dir);
    return r.river > 0 && r.wet > 0 && std::fabs(r.riverKm) < r.riverHalf + kLakeHalfKm * r.lake + withinKm;
}

bool Terrain::waterAt(const dvec3& dir, double& halfKm, double& middleKm, double& levelKm) const {
    if (shape_.riverShare <= 0) return false;
    const Regions r = regionsAt(dir);
    if (r.river <= 0 || r.wet <= 0) return false;
    halfKm = r.riverHalf + kLakeHalfKm * r.lake;
    middleKm = r.riverKm;
    levelKm = r.riverLevel;
    return true;
}

void Terrain::color(const dvec3& dir, double rawH, double slope, float rgb[3]) const {
    Cover cover;
    color(dir, rawH, slope, rgb, cover);
}

Terrain::Cover Terrain::cover(const dvec3& dir, double rawH) const {
    Cover cover;
    float rgb[3];
    color(dir, rawH, 0.0, rgb, cover);
    return cover;
}

Terrain::Cover Terrain::cover(const dvec3& dir, int octaves, double& rawH, double& waterKm) const {
    Cover cover;
    rawH = 0.0;
    waterKm = kNoWater;
    if (!solid()) return cover;
    Regions r = regionsAt(dir);
    naturalHeights(dir, r, &octaves, 1, &rawH);
    rawH = flatten(dir, rawH);
    waterKm = drained(dir, r.water);
    float rgb[3];
    colorAt(dir, r, rawH, 0.0, rgb, cover);
    return cover;
}

void Terrain::color(const dvec3& dir, double rawH, double slope, float rgb[3], Cover& cover) const {
    colorAt(dir, solid() ? regionsAt(dir) : Regions{}, rawH, slope, rgb, cover);
}

void Terrain::colorAt(const dvec3& dir, const Regions& r, double rawH, double slope, float rgb[3], Cover& cover) const {
    cover = {};
    const double latitude = std::fabs(dir.y);
    const double patch = noise(dir * 9.0 + offset_) * 0.5 + 0.5;
    const double fine = noise(dir * 300.0 + offset_) * 0.5 + 0.5;
    const double h = sea_ ? std::max(rawH, 0.0) : rawH;
    if (!solid()) {
        // The terrain is given in the planet's own frame, whose y axis is its pole.
        const double north = dir.y;
        double swirl = fbm(dir * 3.0 + offset_, 4, 0.5) * 0.12;
        double band = std::sin((north + swirl) * 22.0 + offset_.x) * 0.5 + 0.5;
        double band2 = std::sin((north + swirl * 0.5) * 61.0 + offset_.y) * 0.5 + 0.5;
        const float gasA[3] = {0.56f, 0.38f, 0.22f}, gasB[3] = {0.26f, 0.15f, 0.09f}, gasC[3] = {0.78f, 0.70f, 0.54f};
        const float iceA[3] = {0.26f, 0.50f, 0.72f}, iceB[3] = {0.14f, 0.30f, 0.58f}, iceC[3] = {0.52f, 0.76f, 0.86f};
        const bool gas = type_ == PlanetType::GasGiant;
        float tmp[3];
        mixRgb(tmp, gas ? gasA : iceA, gas ? gasB : iceB, band);
        mixRgb(rgb, tmp, gas ? gasC : iceC, band2 * (gas ? 0.45 : 0.25));
        return;
    }
    // How high the ground stands in its range, from the foothills to the peaks.
    const double heights = r.mountains * smoothstep(1.2, 3.4, h);
    switch (type_) {
        case PlanetType::Terran:
        case PlanetType::Ocean: {
            // Muted greens, olive and browns, as grass, woods and earth look from afar.
            const float lush[3] = {0.125f, 0.165f, 0.075f}, meadow[3] = {0.16f, 0.20f, 0.09f}, olive[3] = {0.21f, 0.21f, 0.11f};
            const float forest[3] = {0.08f, 0.115f, 0.05f}, conifer[3] = {0.055f, 0.09f, 0.055f}, earth[3] = {0.26f, 0.22f, 0.16f};
            const float savanna[3] = {0.22f, 0.24f, 0.13f}, scrub[3] = {0.24f, 0.22f, 0.15f}, sand[3] = {0.50f, 0.45f, 0.35f};
            const float tundra[3] = {0.28f, 0.29f, 0.24f}, alpine[3] = {0.25f, 0.26f, 0.21f}, steppe[3] = {0.25f, 0.26f, 0.16f};
            // Warm near the equator and low, cold towards the poles and high up; the tropics are dry.
            const double warmth = 1.0 - latitude * sq(latitude) * 1.15 - h * 0.12 + (patch - 0.5) * 0.15;
            const double forestPatch = noise(dir * 60.0 + offset_) + 0.5;
            const double wet = r.moisture * 0.8 + 0.12 - smoothstep(0.65, 0.95, warmth) * 0.4 + (patch - 0.5) * 0.4;
            // The valleys among the ranges hold the water: greener, wooded.
            const double valley = std::max(r.mountains * (1.0 - smoothstep(0.6, 2.2, h)), r.valley);
            // Woods up the lower slopes of the ranges, then alpine grass and scree, then the rock.
            const double alpineShare = r.mountains * smoothstep(2.2, 3.6, h);
            const double woods = smoothstep(-0.1, 0.5, wet + (forestPatch - 0.5) * 0.9 + valley * 0.4) * smoothstep(0.15, 0.35, warmth) * (1.0 - alpineShare);
            // Dry grass and scrub where it rains little; true deserts of sand only in the driest and warmest.
            const double dryness = smoothstep(-0.2, -0.65, wet);
            const double desert = smoothstep(-0.75, -1.05, wet) * smoothstep(0.6, 0.9, warmth);
            const double cold = smoothstep(0.3, 0.0, warmth);
            float tmp[3];
            mixRgb(tmp, meadow, lush, patch * 1.4 - 0.2);
            mixRgb(rgb, tmp, olive, smoothstep(0.35, 0.75, forestPatch * 0.6 + fine * 0.6) * (1.0 - valley));
            mixRgb(tmp, rgb, earth, smoothstep(0.78, 0.95, fine) * 0.5);
            mixRgb(rgb, tmp, forest, woods);
            // Conifers where it is cool: high up the ranges and towards the poles.
            mixRgb(tmp, rgb, conifer, woods * smoothstep(0.55, 0.3, warmth - r.mountains * 0.2));
            mixRgb(rgb, tmp, steppe, r.plateau * 0.6);
            mixRgb(tmp, rgb, savanna, dryness);
            mixRgb(rgb, tmp, scrub, dryness * r.hills * 0.7 + r.canyon * dryness * 0.3);
            mixRgb(tmp, rgb, sand, desert);
            mixRgb(rgb, tmp, tundra, cold);
            mixRgb(tmp, rgb, alpine, alpineShare);
            for (int i = 0; i < 3; ++i) rgb[i] = tmp[i];
            cover.forest = float(woods * (1.0 - cold) * (1.0 - desert));
            cover.dry = float(saturate(desert * 0.9 + dryness * 0.25 * (r.hills + r.canyon)));
            // Scree at the foot of the walls of the valleys, in fans below their gullies.
            const float stones[3] = {0.33f, 0.31f, 0.28f};
            mixRgb(rgb, rgb, stones, 0.75 * r.scree);
            cover.bare = float(std::max(r.mountains * smoothstep(2.6, 3.6, h), 0.7 * r.scree));
            break;
        }
        case PlanetType::Desert: {
            const float sand[3] = {0.80f, 0.60f, 0.36f}, red[3] = {0.60f, 0.30f, 0.18f}, pale[3] = {0.86f, 0.72f, 0.50f};
            const float varnish[3] = {0.36f, 0.24f, 0.17f}, ochre[3] = {0.72f, 0.46f, 0.24f};
            float tmp[3];
            mixRgb(tmp, sand, red, patch * 1.2 + h * 0.06);
            // Layers of rock in the walls of the mesas, canyons and mountains.
            const double strata = std::sin(h * 70.0 + noise(dir * 40.0 + offset_) * 2.0) * 0.5 + 0.5;
            const double walls = std::max(r.plateau, std::max(r.canyon, r.mountains)) * smoothstep(0.15, 0.45, slope);
            mixRgb(rgb, tmp, strata > 0.5 ? ochre : varnish, walls * 0.7 * std::fabs(strata - 0.5) * 2.0);
            mixRgb(tmp, rgb, varnish, heights * 0.6 + r.plateau * (1.0 - r.special) * 0.25);
            mixRgb(rgb, tmp, pale, r.special * (1.0 - r.mountains));
            // The tops of the mesas are darker and redder than the sands below, step after step, which
            // draws their outlines from as far as orbit.
            const float cap[3] = {0.43f, 0.22f, 0.13f};
            mixRgb(tmp, rgb, cap, 0.62 * smoothstep(0.1, 0.8, r.terrace) + 0.25 * smoothstep(1.2, 2.5, r.terrace));
            // Dark rubble along the foot of their cliffs, and pale rock on the rim.
            const float rubble[3] = {0.25f, 0.145f, 0.10f};
            mixRgb(rgb, tmp, ochre, 0.2 * r.rim);
            mixRgb(tmp, rgb, rubble, 0.75 * r.foot);
            for (int i = 0; i < 3; ++i) rgb[i] = tmp[i];
            cover.dry = float((1.0 - r.special) * smoothstep(0.3, 0.8, patch + r.hills * 0.3 + r.plateau * 0.4));
            cover.bare = float(saturate(heights + walls * 0.6));
            break;
        }
        case PlanetType::Ice: {
            const float ice[3] = {0.82f, 0.90f, 0.96f}, blue[3] = {0.52f, 0.70f, 0.88f}, glacier[3] = {0.66f, 0.80f, 0.92f};
            const float moraine[3] = {0.48f, 0.48f, 0.50f};
            float tmp[3];
            mixRgb(tmp, ice, blue, patch * 0.9 - h * 0.05);
            mixRgb(rgb, tmp, glacier, r.special * 0.7);
            const double stony = smoothstep(0.2, 0.7, r.hills * (1.0 - r.special) + (patch - 0.5));
            mixRgb(tmp, rgb, moraine, stony * 0.6);
            for (int i = 0; i < 3; ++i) rgb[i] = tmp[i];
            cover.dry = float(stony * 0.8);
            cover.bare = float(heights * smoothstep(0.2, 0.5, slope));
            break;
        }
        case PlanetType::Lava: {
            const float basalt[3] = {0.10f, 0.09f, 0.09f}, ash[3] = {0.24f, 0.20f, 0.18f}, rust[3] = {0.30f, 0.16f, 0.10f};
            float tmp[3];
            mixRgb(tmp, basalt, ash, patch + slope * 0.5 + heights * 0.4);
            mixRgb(rgb, tmp, rust, r.hills * (1.0 - r.special) * 0.5 * patch);
            cover.bare = float(heights);
            // The share of molten rock, which glows (the renderer lights it).
            double lava = 0;
            cones(dir * radius_, kConeCellKm, kConeChance, 31, &lava);
            cover.dry = float(lava);
            break;
        }
        case PlanetType::Barren:
        default: {
            const float light[3] = {0.52f, 0.50f, 0.47f}, dark[3] = {0.27f, 0.26f, 0.25f}, dust[3] = {0.45f, 0.40f, 0.34f};
            float tmp[3];
            // Dark, smooth lowlands; bright cratered highlands.
            mixRgb(tmp, dark, light, patch * 0.8 + h * 0.06 + fine * 0.2 + r.special * 0.25 + r.hills * 0.15 - 0.1);
            mixRgb(rgb, tmp, dust, smoothstep(0.2, 0.5, slope) * 0.5);
            cover.dry = float(smoothstep(0.4, 0.8, patch + r.special * 0.3));
            cover.bare = float(heights);
            break;
        }
    }
    for (int i = 0; i < 3; ++i) rgb[i] = std::clamp(rgb[i] * tint_[i] * float(0.9 + 0.2 * fine), 0.0f, 1.0f);
}

Terrain::SurfaceLayers Terrain::layers() const {
    SurfaceLayers l;
    auto set = [](float out[3], float r, float g, float b) { out[0] = r; out[1] = g; out[2] = b; };
    for (int i = 0; i < 3; ++i) l.tint[i] = tint_[i];
    if (solid()) {
        // The finest octaves of naturalHeight(): lattice cells of radius / 109 km, as high there as the
        // swell of the plains and some of that of the hills, each octave 0.62 as high for half the size
        // (0.62 = 2^-0.69).
        const double cellKm = radius_ / (1.7 * 64.0);
        l.detailKm = float((shape_.plainKm + 0.4 * shape_.hillKm) / std::pow(cellKm, 0.69));
    }
    switch (type_) {
        case PlanetType::Terran:
        case PlanetType::Ocean:
            l.sea = true;
            // Turquoise over the sand of the shallows, blue of the deep water over it.
            set(l.shallow, 0.09f, 0.40f, 0.38f);
            set(l.deep, 0.015f, 0.06f, 0.18f);
            l.seaIceLatitude = 0.93f;
            l.shoreKm = 0.06f;
            set(l.shore, 0.76f, 0.70f, 0.50f);
            l.shoreIsMaterial = true;
            l.rockSlope[0] = 0.25f; l.rockSlope[1] = 0.55f;
            l.rockHeightKm[0] = 2.6f; l.rockHeightKm[1] = 3.6f;
            l.rockColored = true;
            set(l.rock, 0.40f, 0.37f, 0.34f);
            l.strata = 0.28f;
            l.snowLineKm = 4.0f; l.snowLineLatitude = 4.4f; l.snowWidthKm = 0.15f;
            // Snow on the ground, a little blue and grey: whiter clouds float above it.
            set(l.snow, 0.80f, 0.84f, 0.90f);
            break;
        case PlanetType::Desert:
            l.rockSlope[0] = 0.30f; l.rockSlope[1] = 0.60f;
            l.rockColored = true;
            set(l.rock, 0.42f, 0.30f, 0.24f);
            if (tempK_ < 260) l.polarSnowLatitude = 0.9f;
            set(l.snow, 0.90f, 0.90f, 0.92f);
            l.flatsNoise[0] = 0.55f; l.flatsNoise[1] = 0.75f;     // stony flats among the dunes
            l.strata = 0.35f;
            break;
        case PlanetType::Ice:
            l.rockSlope[0] = 0.45f; l.rockSlope[1] = 0.75f;
            l.rockColored = true;
            set(l.rock, 0.36f, 0.38f, 0.42f);
            break;
        case PlanetType::Lava:
            l.sea = true;
            set(l.shallow, 1.0f, 0.55f, 0.08f);       // hot
            set(l.deep, 0.75f, 0.14f, 0.02f);         // crust
            l.mottledSea = true;
            l.shoreKm = 0.15f;
            set(l.shore, 0.55f, 0.12f, 0.03f);        // rock still glowing just above the lava
            l.rockSlope[0] = 0.35f; l.rockSlope[1] = 0.65f; l.rockSlopeShare = 0.6f;
            break;
        default:
            break;
    }
    return l;
}

Terrain::Vista Terrain::vista() const {
    std::call_once(vista_->once, [this] { vista_->vista = findVista(); });
    return vista_->vista;
}

// What one sees from a place, bearing by bearing: the angle of the skyline above the horizon, how much
// its summit is worth, and whether water (or lava) is in sight.
struct Terrain::Panorama {
    static constexpr int kMost = 24;
    int bearings = 0;
    double worth[kMost] = {}, sky[kMost] = {}, wet[kMost] = {};
    double seaKm = 1e9;         // to the nearest sea in sight
};

// Looks round from a place in `bearings` directions, at the given distances from near to far.
Terrain::Panorama Terrain::lookRound(const dvec3& dir, double h, int bearings, const double* km, int count) const {
    const dvec3 east = normalize(cross(dvec3(0, 1, 0), dir)), north = cross(dir, east);
    // On a desert a mesa will do for a summit.
    // On an ocean world a headland or an island will, and it may be near.
    const bool mesas = type_ == PlanetType::Desert, molten = type_ == PlanetType::Lava, isles = type_ == PlanetType::Ocean;
    const double least = isles ? 0.02 : mesas ? 0.1 : 0.25, full = isles ? 0.3 : mesas ? 0.4 : 1.2, near = isles ? 0.4 : 1.0, far = mesas || isles ? 2.0 : 5.0;
    const double eye = h + 0.01;
    const int octaves = 14;
    Panorama p;
    p.bearings = bearings;
    for (int k = 0; k < bearings; ++k) {
        const double a = 2.0 * kPi * k / bearings;
        const dvec3 along = east * std::cos(a) + north * std::sin(a);
        double hidden = -1;     // the largest angle above the horizon so far along the bearing
        for (int i = 0; i < count; ++i) {
            const dvec3 d = normalize(dir + along * (km[i] / radius_));
            Regions r = regionsAt(d);
            double ground;
            naturalHeights(d, r, &octaves, 1, &ground);
            const bool under = ground < r.water;
            const double top = std::max(ground, r.water);
            // The ground falls away with the curve of the planet.
            const double angle = std::atan2(top - eye - km[i] * km[i] / (2.0 * radius_), km[i]);
            if (angle < hidden) continue;
            hidden = angle;
            // On an ocean world it is the sea one comes for.
            if (under && km[i] < 12.0 && (!isles || r.water < 0.002)) {
                // The open sea rather than a pool of it.
                p.wet[k] = std::max(p.wet[k], isles && km[i] < 2.0 ? 0.3 : 1.0);
                p.seaKm = std::min(p.seaKm, km[i]);
            }
            if (molten && !under && km[i] < 12.0 && p.wet[k] < 1.0) {
                double lava = 0;
                cones(d * radius_, kConeCellKm, kConeChance, 31, &lava);
                p.wet[k] = std::max(p.wet[k], smoothstep(0.2, 0.6, lava));
            }
            // A summit some way off is worth more than the slope one stands under.
            if (km[i] > near) p.worth[k] = std::max(p.worth[k], angle * (0.35 + 0.65 * smoothstep(near, far, km[i])) * smoothstep(least, full, top - h));
        }
        p.sky[k] = std::max(hidden, 0.0);
    }
    return p;
}

Terrain::Vista Terrain::findVista() const {
    Vista best;
    if (!solid()) return best;
    const bool living = type_ == PlanetType::Terran || type_ == PlanetType::Ocean, molten = type_ == PlanetType::Lava;
    const SurfaceLayers look = layers();
    const int octaves = 15;
    auto axes = [](const dvec3& dir, dvec3& east, dvec3& north) {
        east = normalize(cross(dvec3(0, 1, 0), dir));
        north = cross(dir, east);
    };
    auto towards = [&](const dvec3& dir, double bearing, double km) {
        dvec3 east, north;
        axes(dir, east, north);
        return normalize(dir + (east * std::cos(bearing) + north * std::sin(bearing)) * (km / radius_));
    };
    // Candidates spread over the planet away from the poles, first judged by their regions alone:
    // inside a range or at its foot, among mesas on a desert.
    Rng rng(hashCombine(seed_, 0x7157Aull));
    struct Candidate {
        dvec3 dir;
        double score;
    };
    std::vector<Candidate> candidates, rivers;
    // (More of them where there is little land.)
    for (int i = 0; i < (type_ == PlanetType::Ocean ? 24000 : 6000); ++i) {
        const dvec3 dir = normalize(dvec3(rng.range(-1, 1), rng.range(-1, 1), rng.range(-1, 1)));
        if (std::fabs(dir.y) > 0.65) continue;
        const Regions r = regionsAt(dir);
        double score = 1.0 - std::fabs(r.mountains - 0.8) * 1.4 + 0.2 * r.hills;
        if (type_ == PlanetType::Desert) score = 1.5 * r.plateau + 0.4 * r.canyon - 0.5 * r.special;
        if (living) score += 0.3 * saturate(r.moisture + 0.4);
        if (molten) score -= 0.6 * r.special;
        candidates.push_back({dir, score});
        // Near a river in the mountains, whose valley opens the view.
        if (r.river > 0.7 && r.mountains > 0.5) rivers.push_back({dir, score + 0.6 * r.lake});
    }
    const auto better = [](const Candidate& a, const Candidate& b) { return a.score > b.score; };
    std::stable_sort(candidates.begin(), candidates.end(), better);
    std::stable_sort(rivers.begin(), rivers.end(), better);
    std::vector<Candidate> special;
    // On the shores of those rivers, and of their lakes, at several places up and down the valley.
    for (size_t i = 0; i < rivers.size() && i < 36; ++i)
        for (const double along : {0.0, 7.0, -7.0, 14.0, -14.0}) {
            dvec3 dir = rivers[i].dir;
            for (int step = 0; step < 4; ++step) {
                const Regions r = regionsAt(dir);
                if (r.river <= 0) break;
                dvec3 east, north;
                axes(dir, east, north);
                const double e = regionsAt(normalize(dir + east * (0.5 / radius_))).riverKm, n = regionsAt(normalize(dir + north * (0.5 / radius_))).riverKm;
                const dvec3 slope = (east * (e - r.riverKm) + north * (n - r.riverKm)) * 2.0;
                const double steep = length(slope);
                if (steep < 0.2 || steep > 10.0) break;
                const double side = r.riverKm < 0 ? -1.0 : 1.0, shore = side * (r.riverHalf + kLakeHalfKm * r.lake + 0.22);
                dvec3 move = slope * ((shore - r.riverKm) / (steep * steep));
                if (step == 0) move += cross(dir, slope) * (along / steep);
                dir = normalize(dir + move / radius_);
            }
            special.push_back({dir, rivers[i].score + 1.0});
        }
    if (type_ == PlanetType::Ocean) {
        // On the coasts, found between land and sea by halving the way: a few of each piece of land met, those
        // with high ground at their back or beside them first.
        const int coarse = 11;
        for (const Candidate& c : candidates) {
            const double h = naturalHeight(c.dir, coarse);
            if (h < 0.02 || h > 2.5) continue;
            double around[8][3];
            static constexpr double kOut[] = {2.0, 6.0, 14.0};
            double relief = h;
            for (int k = 0; k < 8; ++k)
                for (int n = 0; n < 3; ++n) {
                    around[k][n] = naturalHeight(towards(c.dir, k * kPi / 4.0, kOut[n]), coarse);
                    if (n < 2) relief = std::max(relief, around[k][n]);
                }
            int found = 0;
            for (int n = 0; n < 3 && found < 3; ++n)
                for (int k = 0; k < 8 && found < 3; ++k) {
                    if (around[k][n] > -0.01 || (n > 0 && around[k][n - 1] <= -0.01)) continue;
                    double dry = 0, wet = kOut[n];
                    for (int step = 0; step < 10; ++step) {
                        const double middle = 0.5 * (dry + wet);
                        (naturalHeight(towards(c.dir, k * kPi / 4.0, middle), octaves) > 0.0 ? dry : wet) = middle;
                    }
                    ++found;
                    for (const double back : {0.06, 0.2})
                        if (dry > back) special.push_back({towards(c.dir, k * kPi / 4.0, dry - back), 1.0 + std::min(relief, 1.5) - 0.04 * kOut[n]});
                }
        }
        // And where the rivers reach the sea, between the walls of their valleys: the highest land by the water.
        const std::vector<RiverPoint>& points = this->rivers().points();
        for (const River& river : this->rivers().rivers()) {
            if (!river.toSea) continue;
            uint32_t mouth = river.first + river.count - 1;
            while (mouth > river.first && points[mouth - 1].levelKm < 0.002f) --mouth;
            double km = 0;
            for (uint32_t i = mouth; i > river.first && km < 12.0; --i) {
                const dvec3 &from = points[i].dir, &to = points[i - 1].dir;
                const double stretchKm = length(to - from) * radius_;
                for (double at = 0.0; at < stretchKm && km + at < 12.0; at += 1.5) {
                    const dvec3 middle = normalize(from + (to - from) * (at / stretchKm)), aside = normalize(cross(middle, to - from));
                    if (std::fabs(middle.y) > 0.65) continue;
                    for (const double side : {-0.9, -0.4, 0.4, 0.9}) special.push_back({normalize(middle + aside * (side / radius_)), 2.0 + regionsAt(middle).mountains - 0.05 * (km + at)});
                }
                km += stretchKm;
            }
        }
    }
    if (shape_.volcanoKm > 0) {
        // On the flanks of the volcanoes, beside the flows of those that have some.
        std::vector<uint64_t> seen;
        for (size_t i = 0; i < candidates.size() && seen.size() < 24; ++i) {
            const FeatureCells cells = coneCells(candidates[i].dir * (radius_ / kConeCellKm), kConeCellKm, kConeChance, 31, seed_, radius_);
            for (int c = 0; c < cells.count; ++c) {
                const CellFeature& f = cells.list[size_t(c)];
                if (std::find(seen.begin(), seen.end(), f.k) != seen.end()) continue;
                seen.push_back(f.k);
                const ConeFrame frame(f.centre);
                if (std::fabs(frame.axis.y) > 0.65) continue;
                uint64_t k = f.k;
                for (int n = 0; n < kConeFlows; ++n) {
                    const ConeFlow flow = coneFlow(k);
                    for (const double km : {8.0, 11.0, 15.0}) {
                        const double x = km / (f.r * kConeCellKm);
                        if (x > 0.85 * flow.reach) continue;
                        const double bearing = flowBearing(f.k, flow, n, x), aside = molten ? 2.0 * flow.halfKm + 0.3 : 0.0;
                        const dvec3 out = frame.east * std::cos(bearing) + frame.north * std::sin(bearing);
                        for (const double side : {-1.0, 1.0})
                            special.push_back({normalize(frame.axis + (out * km + cross(frame.axis, out) * (side * aside)) / radius_), molten ? 2.5 + f.a : 1.5 + f.a});
                    }
                }
            }
        }
    }
    // These first, then the best of the others: so many are looked at closely, and more only if none of
    // them will do, as on a world that is nearly all sea.
    std::stable_sort(special.begin(), special.end(), better);
    const size_t most = type_ == PlanetType::Ocean ? 1100 : 360;
    if (special.size() > most) special.resize(most);
    const size_t close = special.size() + (special.size() > 120 ? 120 : 300);
    special.insert(special.end(), candidates.begin(), candidates.end());
    candidates.swap(special);

    // Steepness of the ground at a point, over `km` round it.
    auto steepness = [&](const dvec3& dir, double h, double km, int detail) {
        double steep = 0;
        for (int k = 0; k < 4; ++k) steep = std::max(steep, std::fabs(naturalHeight(towards(dir, k * kPi * 0.5, km), detail) - h) / km);
        return steep;
    };
    // The worth of a view towards the best bearing: the angle the summits rise above the horizon, the
    // highest and those beside it, and water in front of them or to a side.
    auto judge = [&](const Panorama& p, const dvec3& dir, dvec3& toward) {
        dvec3 east, north;
        axes(dir, east, north);
        double most = -1;
        const int wide = std::max(p.bearings / 8, 1);
        for (int k = 0; k < p.bearings; ++k) {
            double top = 0, mean = 0, wet = 0, low = 1, high = 0;
            for (int j = -wide; j <= wide; ++j) {
                const int at = (k + j + p.bearings) % p.bearings;
                top = std::max(top, p.worth[at] * (1.0 - 0.15 * std::abs(j) / wide));
                mean += p.worth[at] / (2 * wide + 1);
                wet += p.wet[at] / (2 * wide + 1);
                low = std::min(low, p.sky[at]);
                high = std::max(high, p.sky[at]);
            }
            const double a = 2.0 * kPi * k / p.bearings;
            // Seen better with the sun to one side: towards the pole, in the morning light.
            const double light = 1.0 + 0.1 * dot(east * std::cos(a) + north * std::sin(a), dvec3(0, dir.y >= 0 ? 1 : -1, 0));
            const double water = type_ == PlanetType::Ocean ? 6.0 * std::min(wet, 0.6) + 4.0 * smoothstep(0.0, 0.2, wet) : 2.0 * std::min(wet, 0.6) + (molten ? 2.5 * smoothstep(0.0, 0.2, wet) : 0.0);
            const double value = (std::min(top, 0.32) * (type_ == PlanetType::Ocean ? 26.0 : 12.0) + std::min(mean, 0.2) * 4.0) * light + water +
                                 // Peaks with sky between them rather than a wall.
                                 std::min(high - low, 0.25) * 7.0 - (type_ == PlanetType::Ocean ? 5.0 * smoothstep(0.2, 0.9, p.seaKm) : 0.0) - std::max(low - 0.2, 0.0) * 12.0 - std::max(high - 0.42, 0.0) * 15.0;
            if (value > most) { most = value; toward = east * std::cos(a) + north * std::sin(a); }
        }
        return most;
    };
    struct Place {
        dvec3 dir, toward;
        double h, ground, score;
    };
    std::vector<Place> places;
    double highest = -1e9;
    static constexpr double kFew[] = {0.4, 1.5, 3.5, 6.0, 10.0, 17.0}, kCoast[] = {0.12, 0.3, 0.7, 1.3, 2.2, 3.5, 5.5, 8.0, 12.0};
    const bool coast = type_ == PlanetType::Ocean;
    static constexpr double kMany[] = {0.12, 0.25, 0.5, 0.9, 1.5, 2.4, 3.5, 5.0, 7.0, 9.5, 13.0, 18.0, 26.0};
    for (size_t c = 0; c < candidates.size() && (c < close || places.empty()); ++c) {
        const dvec3& dir = candidates[c].dir;
        Regions r = regionsAt(dir);
        double h;
        naturalHeights(dir, r, &octaves, 1, &h);
        if (places.empty() && h > highest) {
            highest = h;
            best.dir = dir;
            best.toward = normalize(cross(dvec3(0, 1, 0), dir));
        }
        if (std::fabs(dir.y) > 0.68 || h < r.water + 0.004) continue;
        // The wild, not a village or its fields.
        if (settlements().flatten(dir, h) != h || settlements().groundAt(dir) != SettlementGround::Wild) continue;
        const double steep = steepness(dir, h, 0.2, octaves);
        if (steep > 0.22) continue;
        float rgb[3];
        Cover cover;
        colorAt(dir, r, h, steep, rgb, cover);
        double ground = -steep * 4.0 - 1.5 * cover.bare - 0.8 * cover.dry;
        if (living) {
            // Among woods and meadows, below the snow and the trees' line (WildCover).
            ground += 0.5 * (1.0 - std::fabs(cover.forest - 0.45) * 2.0);
            const double snowLine = look.snowLineKm - sq(dir.y) * look.snowLineLatitude;
            if (h > snowLine - 0.6) ground -= 3.0;
            ground -= 2.0 * smoothstep(1.9, 2.5, h);
        }
        Place p{dir, dir, h, ground, 0};
        p.score = ground + judge(lookRound(dir, h, coast ? 16 : 12, coast ? kCoast : kFew, int(coast ? std::size(kCoast) : std::size(kFew))), dir, p.toward);
        places.push_back(p);
    }
    // The best of them once more, with a sharper eye.
    std::stable_sort(places.begin(), places.end(), [](const Place& a, const Place& b) { return a.score > b.score; });
    if (places.size() > 32) places.resize(32);
    for (Place& p : places) p.score = p.ground + judge(lookRound(p.dir, p.h, Panorama::kMost, kMany, int(std::size(kMany))), p.dir, p.toward);
    std::stable_sort(places.begin(), places.end(), [](const Place& a, const Place& b) { return a.score > b.score; });
    // Nothing but sea met: climb from its highest floor, which leads to an islet if there is one.
    if (sea_ && places.empty()) {
        for (double km = 64.0; km > 0.1 && highest < 0.2;) {
            dvec3 up = best.dir;
            for (int k = 0; k < 12; ++k) {
                const dvec3 d = towards(best.dir, k * kPi / 6.0, km);
                const double h = naturalHeight(d, octaves);
                if (h > highest) { highest = h; up = d; }
            }
            if (up.x == best.dir.x && up.y == best.dir.y && up.z == best.dir.z) km *= 0.5;
            best.dir = up;
        }
    }
    if (places.empty()) places.push_back({best.dir, best.toward, 0, 0, 0});

    // The share of the view towards the heights in which water, or lava, shows past the ground as it is at
    // its finest, whose least hump would hide it from a ship standing low.
    auto waterSeen = [&](const dvec3& dir, double h, const dvec3& toward) {
        const dvec3 side = cross(toward, dir);
        double seen = 0;
        for (const double turn : {-0.6, -0.3, 0.0, 0.3, 0.6}) {
            const dvec3 along = toward * std::cos(turn) + side * std::sin(turn);
            double hidden = -1;
            for (double km = 0.02; km < 9.0; km *= 1.35) {
                const dvec3 d = normalize(dir + along * (km / radius_));
                double ground, water;
                const Cover cover = this->cover(d, 18, ground, water);
                const double angle = std::atan2(std::max(ground, water) - h - 0.005 - km * km / (2.0 * radius_), km);
                if (angle < hidden) continue;
                hidden = angle;
                const bool sea = water < 0.002;
                if ((ground < water && (type_ != PlanetType::Ocean || sea)) || (molten && cover.dry > 0.5f)) { seen += 0.2; break; }
            }
        }
        return seen;
    };
    // The most level ground near the place found, for the ship to stand on; not so far as to lose a shore.
    // On a world with water the first of the best places that shows some is taken.
    const double stepKm = sea_ ? 0.06 : 0.25;
    double bestWorth = -1e9;
    for (size_t i = 0; i < places.size() && i < (coast ? 12u : sea_ ? 6u : 1u); ++i) {
        const Place& p = places[i];
        dvec3 east, north;
        axes(p.dir, east, north);
        for (int b = -2; b <= 2; ++b)
            for (int a = -2; a <= 2; ++a) {
                const dvec3 d = normalize(p.dir + (east * a + north * b) * (stepKm / radius_));
                double water;
                const double h = rawHeight(d, 18, water);
                if (h < water + 0.002) continue;
                const dvec3 toward = normalize(p.toward - d * dot(p.toward, d));
                double worth = -(coast ? 3.0 : 1.0) * std::max(steepness(d, h, 0.03, 18), coast ? steepness(d, h, 0.012, 18) : 0.0) - 0.02 * (std::abs(a) + std::abs(b));
                if (sea_ && worth > (coast ? -0.8 : -0.25)) {
                    const double seen = waterSeen(d, h, toward);
                    worth += (coast ? 0.6 : 0.15) * seen + (seen > 0.1 ? 1.0 : 0.0);
                }
                worth -= coast ? 0.3 * (places[0].score - p.score) : 0.05 * double(i);
                if (worth > bestWorth) { bestWorth = worth; best.dir = d; best.toward = toward; }
            }
        if (bestWorth > (coast ? 1.2 : 0.5)) break;
    }
    best.toward = normalize(best.toward - best.dir * dot(best.toward, best.dir));
    return best;
}

dvec3 cubeDirection(int face, double u, double v) {
    switch (face) {
        case 0: return normalize({1, v, -u});
        case 1: return normalize({-1, v, u});
        case 2: return normalize({u, 1, -v});
        case 3: return normalize({u, -1, v});
        case 4: return normalize({u, v, 1});
        default: return normalize({-u, v, -1});
    }
}

ChunkMesh buildChunk(const Terrain& terrain, int face, int level, int ci, int cj) {
    const int g = kChunkGrid;
    const int octaves = std::min(level + 5, kMaxOctaves);
    const double cells = double(1 << level);
    const double radius = terrain.radiusKm();

    // Sample one extra row on every side: it gives the normals of the border vertices.
    std::vector<dvec3> pos(size_t(g * g)), dirs(size_t(g * g));
    std::vector<double> raw(size_t(g * g)), smooth(size_t(g * g)), parent(size_t(g * g)), water(size_t(g * g));
    // The regions of each vertex, worked out once for its heights and its colour.
    std::vector<Terrain::Regions> regions(size_t(g * g));
    const int counts[3] = {octaves, octaves - 2, octaves - 3};
    for (int b = 0; b < g; ++b) {
        for (int a = 0; a < g; ++a) {
            double u = -1.0 + 2.0 * (ci + double(a - 1) / kChunkQuads) / cells;
            double v = -1.0 + 2.0 * (cj + double(b - 1) / kChunkQuads) / cells;
            dvec3 d = cubeDirection(face, u, v);
            double heights[3];
            size_t i = size_t(b * g + a);
            if (terrain.solid()) regions[i] = terrain.regionsAt(d);
            terrain.naturalHeights(d, regions[i], counts, 3, heights);
            for (double& h : heights) h = terrain.flatten(d, h);
            const double h = heights[0];
            dirs[i] = d;
            raw[i] = h;
            water[i] = terrain.drained(d, regions[i].water);
            smooth[i] = heights[1];
            parent[i] = heights[2];
            pos[i] = d * (radius + std::max(h, water[i]));
        }
    }

    ChunkMesh mesh;
    const int mid = 1 + kChunkQuads / 2;
    mesh.center = pos[size_t(mid * g + mid)];
    mesh.vertices.resize(size_t(g * g));
    const double chunkSize = 2.0 * radius / cells;
    const double skirt = chunkSize * 0.12;
    double bound = 0;

    // Steepness of the ground of a height field at a vertex, 0 flat to 1 vertical.
    auto slopeOf = [&](const std::vector<double>& field, size_t i) {
        auto at = [&](size_t k) { return dirs[k] * (radius + field[k]); };
        const dvec3 n = normalize(cross(at(i + 1) - at(i - 1), at(i + size_t(g)) - at(i - size_t(g))));
        return 1.0 - saturate(std::fabs(dot(n, dirs[i])));
    };
    auto unorm8 = [](double v) { return uint8_t(saturate(v) * 255.0 + 0.5); };
    auto snorm10 = [](double v) { return uint32_t(int(std::lround(std::clamp(v, -1.0, 1.0) * 511.0)) & 0x3FF); };

    // Compute continuous land normals from the unclamped terrain surface so coastal beaches and
    // shorelines transition smoothly across the waterline without low-poly clamping creases.
    auto rawPos = [&](size_t k) { return dirs[k] * (radius + raw[k]); };
    for (int b = 1; b < g - 1; ++b) {
        for (int a = 1; a < g - 1; ++a) {
            size_t i = size_t(b * g + a);
            dvec3 n = cross(rawPos(i + 1) - rawPos(i - 1), rawPos(i + size_t(g)) - rawPos(i - size_t(g)));
            n = normalize(n);
            if (dot(n, dirs[i]) < 0) n = -n;
            const double slope = slopeOf(smooth, i);
            float rgb[3];
            Terrain::Cover cover;
            terrain.colorAt(dirs[i], regions[i], raw[i], slope, rgb, cover);
            dvec3 rel = pos[i] - mesh.center;
            bound = std::max(bound, length(rel));
            ChunkVertex& v = mesh.vertices[i];
            v.px = float(rel.x); v.py = float(rel.y); v.pz = float(rel.z);
            v.normal = snorm10(n.x) | snorm10(n.y) << 10 | snorm10(n.z) << 20;
            v.r = unorm8(rgb[0]); v.g = unorm8(rgb[1]); v.b = unorm8(rgb[2]);
            v.slope = unorm8(slope);
            v.parentSlope = unorm8(slopeOf(parent, i));
            v.dry = unorm8(cover.dry);
            v.bare = unorm8(cover.bare);
            v.cliff = unorm8(std::max(regions[i].foot, regions[i].rim));
            v.height = float(smooth[i]);
            v.parentHeight = float(parent[i]);
            v.water = float(water[i]);
        }
    }
    // Skirt ring: copies of the border vertices pushed towards the planet centre, hiding the cracks
    // between chunks of different levels.
    for (int b = 0; b < g; ++b) {
        for (int a = 0; a < g; ++a) {
            if (a > 0 && a < g - 1 && b > 0 && b < g - 1) continue;
            int ia = std::clamp(a, 1, g - 2), ib = std::clamp(b, 1, g - 2);
            size_t src = size_t(ib * g + ia);
            dvec3 lowered = pos[src] - dirs[src] * skirt - mesh.center;
            ChunkVertex v = mesh.vertices[src];
            v.px = float(lowered.x); v.py = float(lowered.y); v.pz = float(lowered.z);
            mesh.vertices[size_t(b * g + a)] = v;
        }
    }
    mesh.radius = bound + skirt;
    return mesh;
}

std::vector<uint32_t> chunkIndices() {
    std::vector<uint32_t> idx;
    const int g = kChunkGrid;
    idx.reserve(size_t((g - 1) * (g - 1) * 6));
    for (int b = 0; b < g - 1; ++b) {
        for (int a = 0; a < g - 1; ++a) {
            uint32_t i0 = uint32_t(b * g + a), i1 = i0 + 1, i2 = i0 + uint32_t(g), i3 = i2 + 1;
            idx.insert(idx.end(), {i0, i1, i2, i1, i3, i2});
        }
    }
    return idx;
}

}  // namespace wx
