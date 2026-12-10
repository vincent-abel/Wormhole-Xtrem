#include "galaxy/real_stars.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <mutex>
#include <unordered_map>

#include "core/hash.h"
#include "galaxy/bright_catalog.h"
#include "galaxy/spin.h"

namespace wx {

namespace {

enum class RealSystemKind : uint8_t { Procedural = 0, Sol, Proxima, TauCeti, Trappist1 };

struct CuratedStar {
    const char* name;
    double lDeg, bDeg, distLy;
    StarClass cls;
    double temp, lum, mass, radius;
    const char* spectral;
    const char* description;
    int level;
    RealSystemKind systemKind;
};

constexpr CuratedStar kCuratedStars[] = {
    {"Sol", 0.0, 0.0, 0.0, StarClass::G, 5778.0, 1.0, 1.0, 1.0, "G2 V", "Yellow dwarf", 1, RealSystemKind::Sol},
    {"Proxima Centauri", 313.92, -1.92, 4.2465, StarClass::M, 3042.0, 0.0017, 0.122, 0.154, "M5.5 V", "Red dwarf", 0, RealSystemKind::Proxima},
    {"Alpha Centauri A", 315.73, -0.68, 4.344, StarClass::G, 5790.0, 1.519, 1.079, 1.217, "G2 V", "Yellow dwarf", 1, RealSystemKind::Procedural},
    {"Alpha Centauri B", 315.74, -0.68, 4.345, StarClass::K, 5260.0, 0.500, 0.909, 0.859, "K1 V", "Orange dwarf", 1, RealSystemKind::Procedural},
    {"Barnard's Star", 31.01, 14.06, 5.963, StarClass::M, 3134.0, 0.0035, 0.144, 0.196, "M4 V", "Red dwarf", 0, RealSystemKind::Procedural},
    {"Wolf 359", 244.06, 56.11, 7.856, StarClass::M, 2800.0, 0.0011, 0.090, 0.16, "M6 V", "Red dwarf", 0, RealSystemKind::Procedural},
    {"Lalande 21185", 185.08, 65.43, 8.304, StarClass::M, 3828.0, 0.025, 0.39, 0.39, "M2 V", "Red dwarf", 0, RealSystemKind::Procedural},
    {"Sirius A", 227.22, -8.88, 8.60, StarClass::A, 9940.0, 25.4, 2.063, 1.711, "A1 V", "White main-sequence star", 2, RealSystemKind::Procedural},
    {"Sirius B", 227.23, -8.88, 8.61, StarClass::WhiteDwarf, 25200.0, 0.056, 1.018, 0.0084, "DA2", "White dwarf", 0, RealSystemKind::Procedural},
    {"Epsilon Eridani", 195.84, -48.05, 10.50, StarClass::K, 5084.0, 0.34, 0.82, 0.735, "K2 V", "Orange dwarf", 1, RealSystemKind::Procedural},
    {"Ross 128", 270.12, 59.56, 11.01, StarClass::M, 3192.0, 0.0036, 0.168, 0.197, "M4 V", "Red dwarf", 0, RealSystemKind::Procedural},
    {"61 Cygni A", 82.32, -5.82, 11.40, StarClass::K, 4526.0, 0.153, 0.70, 0.665, "K5 V", "Orange dwarf", 0, RealSystemKind::Procedural},
    {"61 Cygni B", 82.33, -5.82, 11.41, StarClass::K, 4077.0, 0.085, 0.63, 0.595, "K7 V", "Orange dwarf", 0, RealSystemKind::Procedural},
    {"Procyon A", 213.70, 13.02, 11.46, StarClass::F, 6530.0, 6.93, 1.499, 2.048, "F5 IV", "Yellow-white subgiant", 2, RealSystemKind::Procedural},
    {"Epsilon Indi", 336.19, -48.04, 11.87, StarClass::K, 4649.0, 0.22, 0.76, 0.732, "K5 V", "Orange dwarf", 0, RealSystemKind::Procedural},
    {"Tau Ceti", 173.10, -73.44, 11.91, StarClass::G, 5344.0, 0.488, 0.783, 0.793, "G8 V", "Yellow dwarf", 1, RealSystemKind::TauCeti},
    {"Teegarden's Star", 156.92, -37.45, 12.50, StarClass::M, 2904.0, 0.0007, 0.089, 0.107, "M7 V", "Red dwarf", 0, RealSystemKind::Procedural},
    {"Altair", 47.74, -8.91, 16.73, StarClass::A, 7550.0, 10.6, 1.86, 1.79, "A7 V", "White main-sequence star", 2, RealSystemKind::Procedural},
    {"Vega", 67.44, 19.24, 25.04, StarClass::A, 9602.0, 40.12, 2.135, 2.362, "A0 V", "White main-sequence star", 3, RealSystemKind::Procedural},
    {"Fomalhaut", 20.49, -64.91, 25.13, StarClass::A, 8590.0, 16.6, 1.92, 1.84, "A3 V", "White main-sequence star", 2, RealSystemKind::Procedural},
    {"Pollux", 192.23, 23.41, 33.78, StarClass::KGiant, 4666.0, 32.7, 1.91, 9.06, "K0 III", "Orange giant", 2, RealSystemKind::Procedural},
    {"Arcturus", 15.05, 69.11, 36.70, StarClass::KGiant, 4286.0, 170.0, 1.08, 25.4, "K1.5 III", "Orange giant", 3, RealSystemKind::Procedural},
    {"TRAPPIST-1", 69.71, -56.64, 40.66, StarClass::M, 2566.0, 0.00055, 0.0898, 0.1192, "M8 V", "Ultra-cool red dwarf", 0, RealSystemKind::Trappist1},
    {"Capella", 162.59, 4.57, 42.90, StarClass::KGiant, 4970.0, 78.7, 2.57, 11.98, "G8 III", "Yellow giant", 3, RealSystemKind::Procedural},
    {"Aldebaran", 180.97, -20.25, 65.30, StarClass::KGiant, 3910.0, 439.0, 1.16, 44.1, "K5 III", "Orange giant", 3, RealSystemKind::Procedural},
    {"Regulus", 226.43, 48.94, 79.30, StarClass::B, 12460.0, 288.0, 3.80, 4.35, "B8 IV", "Blue-white star", 3, RealSystemKind::Procedural},
    {"Spica", 316.11, 50.84, 250.0, StarClass::B, 25300.0, 20512.0, 11.43, 7.47, "B1 III", "Blue giant", 3, RealSystemKind::Procedural},
    {"Polaris", 123.28, 26.46, 433.0, StarClass::F, 6015.0, 1260.0, 5.40, 37.5, "F7 Ib", "Yellow supergiant", 3, RealSystemKind::Procedural},
    {"Antares", 351.95, 15.06, 550.0, StarClass::RedSupergiant, 3660.0, 75900.0, 12.0, 680.0, "M1.5 Iab", "Red supergiant", 3, RealSystemKind::Procedural},
    {"Betelgeuse", 199.79, -8.96, 548.0, StarClass::RedSupergiant, 3600.0, 126000.0, 16.5, 764.0, "M1 Ia", "Red supergiant", 3, RealSystemKind::Procedural},
    {"Rigel", 209.24, -25.25, 863.0, StarClass::BlueSupergiant, 12100.0, 120000.0, 21.0, 78.9, "B8 Ia", "Blue supergiant", 3, RealSystemKind::Procedural},
    {"Deneb", 84.28, 2.00, 2615.0, StarClass::BlueSupergiant, 8525.0, 196000.0, 19.0, 203.0, "A2 Ia", "White supergiant", 3, RealSystemKind::Procedural},
};

struct RealRecord {
    bool isCurated = false;
    uint32_t sourceIdx = 0;  // index into kCuratedStars or kBrightCatalog
    CellKey cell;
    Star star;
};

struct CatalogIndex {
    std::vector<RealRecord> records;
    std::unordered_map<CellKey, std::vector<uint32_t>, CellKeyHash> byCell;
};

const char* classSpectral(StarClass c, double temp) {
    switch (c) {
        case StarClass::O: return "O5 V";
        case StarClass::B: return temp > 18000 ? "B2 V" : "B7 V";
        case StarClass::A: return temp > 8800 ? "A1 V" : "A6 V";
        case StarClass::F: return "F4 V";
        case StarClass::G: return "G2 V";
        case StarClass::K: return "K2 V";
        case StarClass::M: return "M2 V";
        case StarClass::KGiant: return "K1 III";
        case StarClass::MGiant: return "M2 III";
        case StarClass::RedSupergiant: return "M1 Iab";
        case StarClass::BlueSupergiant: return "B5 Ia";
        case StarClass::WhiteDwarf: return "DA2";
        case StarClass::BlackHole: return "BH";
    }
    return "G2 V";
}

const char* classDescription(StarClass c) {
    switch (c) {
        case StarClass::O: return "Blue main-sequence star";
        case StarClass::B: return "Blue-white main-sequence star";
        case StarClass::A: return "White main-sequence star";
        case StarClass::F: return "Yellow-white dwarf";
        case StarClass::G: return "Yellow dwarf";
        case StarClass::K: return "Orange dwarf";
        case StarClass::M: return "Red dwarf";
        case StarClass::KGiant: return "Orange giant";
        case StarClass::MGiant: return "Red giant";
        case StarClass::RedSupergiant: return "Red supergiant";
        case StarClass::BlueSupergiant: return "Blue supergiant";
        case StarClass::WhiteDwarf: return "White dwarf";
        case StarClass::BlackHole: return "Stellar black hole";
    }
    return "Star";
}

Star makeCellStar(const CellKey& cell, const dvec3& worldPos, float lum, float temp, uint32_t seed, StarClass cls) {
    const double s = kCellSize[cell.level];
    const float maxLocal = std::nextafter(float(s), 0.0f);
    const dvec3 origin = Galaxy::cellOrigin(cell);
    Star st;
    st.x = std::clamp(float(worldPos.x - origin.x), 0.0f, maxLocal);
    st.y = std::clamp(float(worldPos.y - origin.y), 0.0f, maxLocal);
    st.z = std::clamp(float(worldPos.z - origin.z), 0.0f, maxLocal);
    st.lum = lum;
    st.temp = temp;
    st.seed = seed;
    st.cls = cls;
    return st;
}

const CatalogIndex& catalogIndex() {
    static CatalogIndex idx;
    static std::once_flag once;
    std::call_once(once, [] {
        std::vector<dvec3> curatedPositions;
        curatedPositions.reserve(std::size(kCuratedStars));

        for (uint32_t i = 0; i < uint32_t(std::size(kCuratedStars)); ++i) {
            const CuratedStar& cs = kCuratedStars[i];
            const dvec3 pos = galacticFromSol(cs.lDeg, cs.bDeg, cs.distLy);
            curatedPositions.push_back(pos);
            const CellKey cell = Galaxy::cellAt(cs.level, pos);
            const uint32_t seed = uint32_t(hashCombine(0x5245414Cull, uint64_t(i + 1)));
            RealRecord rec;
            rec.isCurated = true;
            rec.sourceIdx = i;
            rec.cell = cell;
            rec.star = makeCellStar(cell, pos, float(cs.lum), float(cs.temp), seed, cs.cls);
            const uint32_t recIdx = uint32_t(idx.records.size());
            idx.records.push_back(rec);
            idx.byCell[cell].push_back(recIdx);
        }

        for (uint32_t i = 0; i < uint32_t(kBrightCatalogCount); ++i) {
            const BrightStarEntry& be = kBrightCatalog[i];
            const dvec3 pos{double(be.gx), double(be.gy), double(be.gz)};
            bool nearHero = false;
            for (const dvec3& hp : curatedPositions) {
                if (length(pos - hp) < 0.5) {
                    nearHero = true;
                    break;
                }
            }
            if (nearHero) continue;

            const int level = std::clamp(int(be.level), 0, kLevels - 1);
            const CellKey cell = Galaxy::cellAt(level, pos);
            // Keep central black hole slot ({3,0,0,0}) untouched.
            if (cell == CellKey{kLevels - 1, 0, 0, 0}) continue;

            const uint32_t seed = uint32_t(hashCombine(0x42534335ull, uint64_t(be.hr)));
            const StarClass cls = StarClass(std::min<uint8_t>(be.cls, uint8_t(StarClass::WhiteDwarf)));
            RealRecord rec;
            rec.isCurated = false;
            rec.sourceIdx = i;
            rec.cell = cell;
            rec.star = makeCellStar(cell, pos, std::max(0.0005f, be.lum), std::max(1500.0f, be.temp), seed, cls);
            const uint32_t recIdx = uint32_t(idx.records.size());
            idx.records.push_back(rec);
            idx.byCell[cell].push_back(recIdx);
        }
    });
    return idx;
}

const RealRecord* lookupRealRecord(const StarId& id) {
    const CatalogIndex& idx = catalogIndex();
    const auto it = idx.byCell.find(id.cell);
    if (it == idx.byCell.end() || id.index >= it->second.size()) return nullptr;
    return &idx.records[it->second[id.index]];
}

Planet makeHandPlanet(uint64_t starSeed, int index, const std::string& name, PlanetType type, double orbitAu, double radiusKm,
                      double massEarth, double tempK, double periodDays, double dayHours, int moons, bool atmosphere,
                      double starLum, double starMass) {
    Planet p;
    p.index = index;
    p.type = type;
    p.name = name;
    p.seed = hashCombine(starSeed, uint64_t(index + 1), 0x5245414Cull);
    p.orbitAu = orbitAu;
    p.radiusKm = radiusKm;
    p.massEarth = massEarth;
    const double rEarth = radiusKm / 6371.0;
    p.gravity = massEarth / (rEarth * rEarth);
    p.tempK = tempK > 0.0 ? tempK : 278.0 * std::pow(starLum, 0.25) / std::sqrt(orbitAu);
    p.periodDays = periodDays > 0.0 ? periodDays : 365.25 * std::sqrt(orbitAu * orbitAu * orbitAu / starMass);
    p.dayHours = dayHours;
    p.moons = moons;
    p.atmosphere = atmosphere;
    Rng rng(p.seed);
    const double phase = rng.range(0.0, 2.0 * kPi);
    const double inc = rng.range(-0.03, 0.03);
    const double a = orbitAu * kAuKm;
    p.posKm = {a * std::cos(phase), a * std::sin(inc) * std::sin(phase), a * std::sin(phase)};
    assignSpin(p);
    return p;
}

// Tilts a planet of the Solar System by its real obliquity (degrees), leaning `azimuthFromSun` radians
// round the vertical away from the direction of the sun, and gives it its rings.
void setRealAxisAndRings(Planet& p, double obliquityDeg, double azimuthFromSun, const PlanetRings& rings) {
    p.axis = tiltedAxis(obliquityDeg * kPi / 180.0, std::atan2(-p.posKm.z, -p.posKm.x) + azimuthFromSun);
    p.rings = rings;
}

void applyGateSelectionRule(const StarId& id, std::vector<Planet>& planets) {
    if (id.cell.level != 1 || id.index != 0) return;
    for (const Planet& p : planets) {
        if (p.gate) return;
    }
    Planet* best = nullptr;
    int bestScore = 0;
    for (Planet& p : planets) {
        if (!isLandable(p.type)) continue;
        const bool harsh = p.type == PlanetType::Lava || p.type == PlanetType::Barren;
        const int score = p.type == PlanetType::Terran ? 5 : p.type == PlanetType::Ocean ? 4 : (p.atmosphere && !harsh) ? 3 : p.atmosphere ? 2 : 1;
        if (score > bestScore) {
            bestScore = score;
            best = &p;
        }
    }
    if (best) {
        best->gate = true;
        best->city = best->atmosphere && best->type != PlanetType::Lava && best->type != PlanetType::Barren;
        capObliquity(*best, kGateWorldMaxTiltRad);
    }
}

}  // namespace

dvec3 galacticFromSol(double lDeg, double bDeg, double distLy) {
    const double l = lDeg * (kPi / 180.0);
    const double b = bDeg * (kPi / 180.0);
    return kSolGalacticPos + dvec3{-distLy * std::cos(b) * std::cos(l), distLy * std::sin(b), distLy * std::cos(b) * std::sin(l)};
}

std::optional<dvec3> realStarPosition(const std::string& name) {
    for (const CuratedStar& c : kCuratedStars)
        if (name == c.name) return galacticFromSol(c.lDeg, c.bDeg, c.distLy);
    return std::nullopt;
}

std::vector<Star> realStarsInCell(const CellKey& cell) {
    const CatalogIndex& idx = catalogIndex();
    std::vector<Star> out;
    const auto it = idx.byCell.find(cell);
    if (it == idx.byCell.end()) return out;
    out.reserve(it->second.size());
    for (uint32_t recIdx : it->second) out.push_back(idx.records[recIdx].star);
    return out;
}

bool realStarName(const StarId& id, std::string& outName) {
    const RealRecord* rec = lookupRealRecord(id);
    if (!rec) return false;
    if (rec->isCurated) {
        outName = kCuratedStars[rec->sourceIdx].name;
    } else {
        outName = "HR " + std::to_string(kBrightCatalog[rec->sourceIdx].hr);
    }
    return true;
}

bool describeRealStar(const StarId& id, StarInfo& outInfo) {
    const RealRecord* rec = lookupRealRecord(id);
    if (!rec) return false;

    if (rec->isCurated) {
        const CuratedStar& cs = kCuratedStars[rec->sourceIdx];
        outInfo.cls = cs.cls;
        outInfo.temp = double(rec->star.temp);
        outInfo.lum = double(rec->star.lum);
        outInfo.mass = cs.mass;
        outInfo.radius = cs.radius;
        outInfo.spectral = cs.spectral;
        outInfo.description = cs.description;
        return true;
    }

    const BrightStarEntry& be = kBrightCatalog[rec->sourceIdx];
    outInfo.cls = rec->star.cls;
    outInfo.temp = double(rec->star.temp);
    outInfo.lum = double(rec->star.lum);
    outInfo.radius = std::max(0.01, std::sqrt(outInfo.lum) * std::pow(5772.0 / outInfo.temp, 2.0));
    outInfo.mass = clampd(std::pow(outInfo.lum, 0.25), 0.15, 30.0);
    outInfo.spectral = classSpectral(outInfo.cls, outInfo.temp);
    outInfo.description = classDescription(outInfo.cls);
    (void)be;
    return true;
}

bool buildRealSystem(const Galaxy& galaxy, const StarId& id, const Star& star, StarSystem& outSys) {
    const RealRecord* rec = lookupRealRecord(id);
    if (!rec || !rec->isCurated) return false;
    const CuratedStar& cs = kCuratedStars[rec->sourceIdx];
    if (cs.systemKind == RealSystemKind::Procedural) return false;

    outSys.id = id;
    outSys.name = cs.name;
    outSys.star = galaxy.describe(id, star);
    outSys.starPos = Galaxy::starPosition(id.cell, star);
    outSys.planets.clear();

    const uint64_t seed = star.seed;
    const double lum = outSys.star.lum;
    const double mass = outSys.star.mass;

    switch (cs.systemKind) {
        case RealSystemKind::Sol: {
            outSys.planets.push_back(makeHandPlanet(seed, 0, "Mercury", PlanetType::Barren, 0.387, 2440.0, 0.055, 440.0, 88.0, 1407.6, 0, false, lum, mass));
            outSys.planets.push_back(makeHandPlanet(seed, 1, "Venus", PlanetType::Desert, 0.723, 6052.0, 0.815, 737.0, 224.7, 5832.5, 0, true, lum, mass));
            Planet earth = makeHandPlanet(seed, 2, "Earth", PlanetType::Terran, 1.000, 6371.0, 1.000, 288.0, 365.25, 24.0, 1, true, lum, mass);
            earth.gate = true;
            earth.city = true;
            outSys.planets.push_back(earth);
            outSys.planets.push_back(makeHandPlanet(seed, 3, "Mars", PlanetType::Desert, 1.524, 3390.0, 0.107, 210.0, 687.0, 24.6, 2, true, lum, mass));
            // The giants with their real tilts and rings. The direction each axis leans to is chosen
            // against the sun, so that every one of them shows its rings opened.
            Planet jupiter = makeHandPlanet(seed, 4, "Jupiter", PlanetType::GasGiant, 5.204, 69911.0, 317.8, 165.0, 4332.6, 9.9, 95, true, lum, mass);
            setRealAxisAndRings(jupiter, 3.13, 0.5, {RingStyle::Jupiter, 1.40, 1.806, 0.012, 0.95, {0.62f, 0.52f, 0.44f}, 0});
            outSys.planets.push_back(jupiter);
            Planet saturn = makeHandPlanet(seed, 5, "Saturn", PlanetType::GasGiant, 9.582, 58232.0, 95.16, 134.0, 10759.2, 10.7, 146, true, lum, mass);
            setRealAxisAndRings(saturn, 26.73, 0.0, {RingStyle::Saturn, 1.239, 2.269, 1.0, 0.15, {0.80f, 0.72f, 0.60f}, 0});
            outSys.planets.push_back(saturn);
            Planet uranus = makeHandPlanet(seed, 6, "Uranus", PlanetType::IceGiant, 19.201, 25362.0, 14.54, 76.0, 30688.5, 17.2, 28, true, lum, mass);
            setRealAxisAndRings(uranus, 97.77, 0.9, {RingStyle::Uranus, 1.60, 2.03, 1.0, 0.3, {0.27f, 0.27f, 0.28f}, 0});
            outSys.planets.push_back(uranus);
            Planet neptune = makeHandPlanet(seed, 7, "Neptune", PlanetType::IceGiant, 30.047, 24622.0, 17.15, 72.0, 60195.0, 16.1, 16, true, lum, mass);
            setRealAxisAndRings(neptune, 28.32, 2.2, {RingStyle::Neptune, 1.66, 2.58, 0.03, 0.8, {0.38f, 0.34f, 0.32f}, 0});
            outSys.planets.push_back(neptune);
            break;
        }
        case RealSystemKind::Proxima: {
            outSys.planets.push_back(makeHandPlanet(seed, 0, "Proxima d", PlanetType::Barren, 0.0289, 5150.0, 0.26, 360.0, 5.12, 122.9, 0, false, lum, mass));
            outSys.planets.push_back(makeHandPlanet(seed, 1, "Proxima b", PlanetType::Terran, 0.0486, 6800.0, 1.07, 234.0, 11.19, 268.5, 0, true, lum, mass));
            break;
        }
        case RealSystemKind::TauCeti: {
            outSys.planets.push_back(makeHandPlanet(seed, 0, "Tau Ceti g", PlanetType::Barren, 0.133, 6200.0, 1.75, 620.0, 20.0, 480.0, 0, false, lum, mass));
            outSys.planets.push_back(makeHandPlanet(seed, 1, "Tau Ceti h", PlanetType::Desert, 0.243, 6500.0, 1.83, 460.0, 49.4, 1185.0, 0, true, lum, mass));
            outSys.planets.push_back(makeHandPlanet(seed, 2, "Tau Ceti e", PlanetType::Terran, 0.538, 8400.0, 3.93, 300.0, 162.9, 24.0, 1, true, lum, mass));
            outSys.planets.push_back(makeHandPlanet(seed, 3, "Tau Ceti f", PlanetType::Ice, 1.334, 8300.0, 3.93, 190.0, 636.1, 20.0, 2, true, lum, mass));
            break;
        }
        case RealSystemKind::Trappist1: {
            outSys.planets.push_back(makeHandPlanet(seed, 0, "TRAPPIST-1 b", PlanetType::Lava, 0.0115, 7110.0, 1.374, 400.0, 1.51, 36.2, 0, true, lum, mass));
            outSys.planets.push_back(makeHandPlanet(seed, 1, "TRAPPIST-1 c", PlanetType::Desert, 0.0158, 6980.0, 1.308, 342.0, 2.42, 58.1, 0, true, lum, mass));
            outSys.planets.push_back(makeHandPlanet(seed, 2, "TRAPPIST-1 d", PlanetType::Desert, 0.0223, 5020.0, 0.388, 288.0, 4.05, 97.2, 0, true, lum, mass));
            outSys.planets.push_back(makeHandPlanet(seed, 3, "TRAPPIST-1 e", PlanetType::Terran, 0.0293, 5860.0, 0.692, 251.0, 6.10, 146.4, 0, true, lum, mass));
            outSys.planets.push_back(makeHandPlanet(seed, 4, "TRAPPIST-1 f", PlanetType::Ocean, 0.0385, 6660.0, 1.039, 219.0, 9.21, 221.0, 0, true, lum, mass));
            outSys.planets.push_back(makeHandPlanet(seed, 5, "TRAPPIST-1 g", PlanetType::Ice, 0.0468, 7190.0, 1.321, 199.0, 12.35, 296.4, 0, true, lum, mass));
            outSys.planets.push_back(makeHandPlanet(seed, 6, "TRAPPIST-1 h", PlanetType::Ice, 0.0619, 4810.0, 0.326, 173.0, 18.77, 450.5, 0, false, lum, mass));
            break;
        }
        case RealSystemKind::Procedural:
            return false;
    }

    if (cs.systemKind == RealSystemKind::Sol) {
        // The rocky planets of the Sun lean as the real ones do, in degrees (Venus turns backwards);
        // the giants were given theirs with their rings.
        static const double kTiltDeg[] = {0.03, 177.36, 23.44, 25.19};
        for (size_t i = 0; i < outSys.planets.size() && i < std::size(kTiltDeg); ++i) setObliquity(outSys.planets[i], kTiltDeg[i] * kPi / 180.0);
    }
    applyGateSelectionRule(id, outSys.planets);
    return true;
}

}  // namespace wx
