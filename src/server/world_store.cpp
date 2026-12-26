#include "server/world_store.h"

#include <sqlite3.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <utility>

#include "build/prefabs.h"
#include "galaxy/galaxy.h"
#include "galaxy/real_stars.h"
#include "galaxy/system.h"
#include "planet/civilization.h"
#include "planet/site.h"
#include "planet/terrain.h"
#include "scan/probes.h"
#include "world/address.h"
#include "world/gameplay.h"
#include "world/resources.h"

namespace wx::server {

namespace {

class Stmt {
public:
    Stmt() = default;
    ~Stmt() { reset(); }
    Stmt(const Stmt&) = delete;
    Stmt& operator=(const Stmt&) = delete;

    bool prepare(sqlite3* db, const char* sql, std::string& error) {
        reset();
        if (sqlite3_prepare_v2(db, sql, -1, &stmt_, nullptr) != SQLITE_OK) {
            error = sqlite3_errmsg(db);
            return false;
        }
        return true;
    }

    sqlite3_stmt* get() const { return stmt_; }

    void reset() {
        if (stmt_) {
            sqlite3_finalize(stmt_);
            stmt_ = nullptr;
        }
    }

private:
    sqlite3_stmt* stmt_ = nullptr;
};

int64_t toSigned64(uint64_t v) { return std::bit_cast<int64_t>(v); }
uint64_t toUnsigned64(int64_t v) { return std::bit_cast<uint64_t>(v); }

void bindText(sqlite3_stmt* s, int idx, const std::string& text) {
    sqlite3_bind_text(s, idx, text.c_str(), int(text.size()), SQLITE_TRANSIENT);
}

std::string colText(sqlite3_stmt* s, int col) {
    const unsigned char* txt = sqlite3_column_text(s, col);
    const int bytes = sqlite3_column_bytes(s, col);
    return txt ? std::string(reinterpret_cast<const char*>(txt), size_t(bytes)) : std::string();
}

void bindPlanet(sqlite3_stmt* s, int startIdx, const PlanetKey& p) {
    sqlite3_bind_int64(s, startIdx + 0, p.galaxy.x);
    sqlite3_bind_int64(s, startIdx + 1, p.galaxy.y);
    sqlite3_bind_int64(s, startIdx + 2, p.galaxy.z);
    sqlite3_bind_int(s, startIdx + 3, p.star.cell.level);
    sqlite3_bind_int(s, startIdx + 4, p.star.cell.x);
    sqlite3_bind_int(s, startIdx + 5, p.star.cell.y);
    sqlite3_bind_int(s, startIdx + 6, p.star.cell.z);
    sqlite3_bind_int64(s, startIdx + 7, int64_t(p.star.index));
    sqlite3_bind_int(s, startIdx + 8, p.planet);
}

PlanetKey colPlanet(sqlite3_stmt* s, int startCol) {
    PlanetKey p;
    p.galaxy.x = sqlite3_column_int64(s, startCol + 0);
    p.galaxy.y = sqlite3_column_int64(s, startCol + 1);
    p.galaxy.z = sqlite3_column_int64(s, startCol + 2);
    p.star.cell.level = sqlite3_column_int(s, startCol + 3);
    p.star.cell.x = sqlite3_column_int(s, startCol + 4);
    p.star.cell.y = sqlite3_column_int(s, startCol + 5);
    p.star.cell.z = sqlite3_column_int(s, startCol + 6);
    p.star.index = uint32_t(sqlite3_column_int64(s, startCol + 7));
    p.planet = sqlite3_column_int(s, startCol + 8);
    return p;
}

bool execSql(sqlite3* db, const char* sql, std::string& error) {
    char* errmsg = nullptr;
    if (sqlite3_exec(db, sql, nullptr, nullptr, &errmsg) != SQLITE_OK) {
        error = errmsg ? errmsg : sqlite3_errmsg(db);
        sqlite3_free(errmsg);
        return false;
    }
    return true;
}

double surfaceDistM(const dvec3& a, const dvec3& b, double radiusKm) {
    const double cosAngle = clampd(dot(a, b), -1.0, 1.0);
    return std::acos(cosAngle) * radiusKm * 1000.0;
}

}  // namespace

WorldStore::~WorldStore() { close(); }

bool WorldStore::open(const std::string& dbPath, uint64_t seed, std::string& error) {
    close();
    seed_ = seed;
    universe_ = std::make_unique<Universe>(seed_);
    planetCache_.clear();
    planetCacheLru_.clear();
    resourceCache_.clear();
    hub_ = findHubPlanet(seed_);
    ledger_.begin(seed_, hub_);

    // The path is UTF-8, which is what sqlite3_open takes on every system (on Windows it opens it
    // through the wide functions itself).
    if (sqlite3_open(dbPath.c_str(), &db_) != SQLITE_OK) {
        error = db_ ? sqlite3_errmsg(db_) : "sqlite3_open failed";
        close();
        return false;
    }

    if (!execSql(db_, "PRAGMA foreign_keys = ON;", error)) {
        close();
        return false;
    }
    if (dbPath != ":memory:") {
        std::string walErr;
        execSql(db_, "PRAGMA journal_mode = WAL;", walErr);
        execSql(db_, "PRAGMA synchronous = NORMAL;", walErr);
    }

    if (!initSchema(error) || !loadLedger(error)) {
        close();
        return false;
    }
    return true;
}

void WorldStore::close() {
    if (db_) {
        sqlite3_close(db_);
        db_ = nullptr;
    }
    universe_.reset();
    planetCache_.clear();
    planetCacheLru_.clear();
    resourceCache_.clear();
}

bool WorldStore::initSchema(std::string& error) {
    static constexpr const char* kSchemaSql = R"(
        CREATE TABLE IF NOT EXISTS discoveries (
            galaxy_x INTEGER NOT NULL,
            galaxy_y INTEGER NOT NULL,
            galaxy_z INTEGER NOT NULL,
            cell_level INTEGER NOT NULL,
            cell_x INTEGER NOT NULL,
            cell_y INTEGER NOT NULL,
            cell_z INTEGER NOT NULL,
            star_idx INTEGER NOT NULL,
            planet_idx INTEGER NOT NULL,
            custom_name TEXT NOT NULL,
            discoverer_name TEXT NOT NULL,
            discovered_at INTEGER NOT NULL,
            PRIMARY KEY (galaxy_x, galaxy_y, galaxy_z, cell_level, cell_x, cell_y, cell_z, star_idx, planet_idx)
        );
        CREATE TABLE IF NOT EXISTS parcels (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            galaxy_x INTEGER NOT NULL,
            galaxy_y INTEGER NOT NULL,
            galaxy_z INTEGER NOT NULL,
            cell_level INTEGER NOT NULL,
            cell_x INTEGER NOT NULL,
            cell_y INTEGER NOT NULL,
            cell_z INTEGER NOT NULL,
            star_idx INTEGER NOT NULL,
            planet_idx INTEGER NOT NULL,
            owner_id INTEGER NOT NULL,
            owner_name TEXT NOT NULL,
            title TEXT NOT NULL,
            dir_x REAL NOT NULL,
            dir_y REAL NOT NULL,
            dir_z REAL NOT NULL,
            height_km REAL NOT NULL,
            radius_m REAL NOT NULL,
            flags INTEGER NOT NULL,
            created_at INTEGER NOT NULL,
            style INTEGER NOT NULL DEFAULT 0
        );
        CREATE INDEX IF NOT EXISTS idx_parcels_planet
            ON parcels(galaxy_x, galaxy_y, galaxy_z, cell_level, cell_x, cell_y, cell_z, star_idx, planet_idx);
        CREATE TABLE IF NOT EXISTS structures (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            parcel_id INTEGER NOT NULL REFERENCES parcels(id) ON DELETE CASCADE,
            prefab_id INTEGER NOT NULL,
            x REAL NOT NULL,
            y REAL NOT NULL,
            z REAL NOT NULL,
            yaw REAL NOT NULL,
            scale REAL NOT NULL,
            material INTEGER NOT NULL,
            color_rgba INTEGER NOT NULL,
            owner_id INTEGER NOT NULL
        );
        CREATE INDEX IF NOT EXISTS idx_structures_parcel ON structures(parcel_id);
        CREATE TABLE IF NOT EXISTS beacons (
            code TEXT PRIMARY KEY,
            galaxy_x INTEGER NOT NULL,
            galaxy_y INTEGER NOT NULL,
            galaxy_z INTEGER NOT NULL,
            cell_level INTEGER NOT NULL,
            cell_x INTEGER NOT NULL,
            cell_y INTEGER NOT NULL,
            cell_z INTEGER NOT NULL,
            star_idx INTEGER NOT NULL,
            planet_idx INTEGER NOT NULL,
            title TEXT NOT NULL,
            owner_name TEXT NOT NULL,
            visits INTEGER NOT NULL DEFAULT 0
        );
        CREATE INDEX IF NOT EXISTS idx_beacons_planet
            ON beacons(galaxy_x, galaxy_y, galaxy_z, cell_level, cell_x, cell_y, cell_z, star_idx, planet_idx);
        CREATE TABLE IF NOT EXISTS gates (
            galaxy_x INTEGER NOT NULL,
            galaxy_y INTEGER NOT NULL,
            galaxy_z INTEGER NOT NULL,
            cell_level INTEGER NOT NULL,
            cell_x INTEGER NOT NULL,
            cell_y INTEGER NOT NULL,
            cell_z INTEGER NOT NULL,
            star_idx INTEGER NOT NULL,
            planet_idx INTEGER NOT NULL,
            cores INTEGER NOT NULL,
            lit_by TEXT NOT NULL,
            lit_at INTEGER NOT NULL,
            PRIMARY KEY (galaxy_x, galaxy_y, galaxy_z, cell_level, cell_x, cell_y, cell_z, star_idx, planet_idx)
        );
        CREATE TABLE IF NOT EXISTS taken (
            galaxy_x INTEGER NOT NULL,
            galaxy_y INTEGER NOT NULL,
            galaxy_z INTEGER NOT NULL,
            cell_level INTEGER NOT NULL,
            cell_x INTEGER NOT NULL,
            cell_y INTEGER NOT NULL,
            cell_z INTEGER NOT NULL,
            star_idx INTEGER NOT NULL,
            planet_idx INTEGER NOT NULL,
            resource_id INTEGER NOT NULL,
            taken_by TEXT NOT NULL,
            taken_at INTEGER NOT NULL,
            PRIMARY KEY (galaxy_x, galaxy_y, galaxy_z, cell_level, cell_x, cell_y, cell_z, star_idx, planet_idx, resource_id)
        );
        CREATE TABLE IF NOT EXISTS market_states (
            galaxy_x INTEGER NOT NULL,
            galaxy_y INTEGER NOT NULL,
            galaxy_z INTEGER NOT NULL,
            cell_level INTEGER NOT NULL,
            cell_x INTEGER NOT NULL,
            cell_y INTEGER NOT NULL,
            cell_z INTEGER NOT NULL,
            star_idx INTEGER NOT NULL,
            planet_idx INTEGER NOT NULL,
            commodity_id INTEGER NOT NULL,
            stock INTEGER NOT NULL,
            price_mult REAL NOT NULL,
            updated_at INTEGER NOT NULL,
            PRIMARY KEY (galaxy_x, galaxy_y, galaxy_z, cell_level, cell_x, cell_y, cell_z, star_idx, planet_idx, commodity_id)
        );
    )";
    if (!execSql(db_, kSchemaSql, error)) return false;

    // Backwards-compatible migration for existing DBs created before parcels.style existed.
    bool hasStyleCol = false;
    {
        Stmt info;
        if (!info.prepare(db_, "PRAGMA table_info(parcels);", error)) return false;
        while (sqlite3_step(info.get()) == SQLITE_ROW) {
            if (colText(info.get(), 1) == "style") {
                hasStyleCol = true;
                break;
            }
        }
    }
    if (!hasStyleCol) {
        if (!execSql(db_, "ALTER TABLE parcels ADD COLUMN style INTEGER NOT NULL DEFAULT 0;", error)) return false;
    }
    return true;
}

PlanetKey WorldStore::findHubPlanet(uint64_t seed) {
    Universe u(seed);
    const GalaxyDesc homeDesc = u.home();
    const Galaxy g(homeDesc.params);
    if (g.params().isMilkyWay) return kEarthPlanetKey;

    std::optional<PlanetKey> fallbackGate;
    // Scan level-1 cells near the solar neighbourhood first, then near the core.
    const int baseX[] = {398, 406, 128, 0};
    for (int bx : baseX) {
        for (int r = 0; r <= 12; ++r) {
            for (int dx = -r; dx <= r; ++dx) {
                for (int dz = -r; dz <= r; ++dz) {
                    if (std::max(std::abs(dx), std::abs(dz)) != r) continue;
                    const CellKey cell{1, bx + dx, 0, dz};
                    GateWorld gw;
                    if (!gateWorldOfCell(g, cell, gw)) continue;
                    const StarSystem sys = generateSystem(g, gw.star, gw.starData);
                    if (gw.planet >= 0 && size_t(gw.planet) < sys.planets.size()) {
                        const Planet& p = sys.planets[size_t(gw.planet)];
                        if (p.city) return PlanetKey{homeDesc.cell, gw.star, gw.planet};
                        if (!fallbackGate) fallbackGate = PlanetKey{homeDesc.cell, gw.star, gw.planet};
                    }
                }
            }
        }
    }
    if (fallbackGate) return *fallbackGate;
    return PlanetKey{homeDesc.cell, StarId{{1, 398, 0, 0}, 0}, 0};
}

bool WorldStore::systemOf(const PlanetKey& planet, StarSystem& out) {
    if (!universe_ || planet.planet < 0 || planet.star.cell.level < 0 || planet.star.cell.level >= kLevels) return false;
    const auto gal = universe_->galaxyAt(planet.galaxy);
    if (!gal) return false;
    const Galaxy g(gal->params);
    const std::vector<Star> stars = g.generateCell(planet.star.cell);
    if (planet.star.index >= stars.size()) return false;
    out = generateSystem(g, planet.star, stars[planet.star.index]);
    return size_t(planet.planet) < out.planets.size();
}

void WorldStore::setMaxPlanetCacheEntries(size_t maxEntries) {
    maxPlanetCacheEntries_ = maxEntries;
    while (planetCache_.size() > maxPlanetCacheEntries_ && !planetCacheLru_.empty()) {
        planetCache_.erase(planetCacheLru_.back());
        planetCacheLru_.pop_back();
    }
}

PlanetGeometry WorldStore::resolvePlanet(const PlanetKey& planet) {
    if (planet.planet < 0 || !universe_) return {};
    if (auto it = planetCache_.find(planet); it != planetCache_.end()) {
        planetCacheLru_.splice(planetCacheLru_.begin(), planetCacheLru_, it->second.second);
        return it->second.first;
    }

    PlanetGeometry geom;
    StarSystem sys;
    if (systemOf(planet, sys)) {
        const Planet& p = sys.planets[size_t(planet.planet)];
        const Terrain t(p);
        geom.valid = true;
        geom.landable = t.solid();
        geom.radiusKm = p.radiusKm;
        geom.hasGateSite = t.hasSite();
        geom.gateSiteDir = t.siteDir();
        geom.hasGate = p.gate;
    }
    if (maxPlanetCacheEntries_ > 0) {
        while (planetCache_.size() >= maxPlanetCacheEntries_ && !planetCacheLru_.empty()) {
            planetCache_.erase(planetCacheLru_.back());
            planetCacheLru_.pop_back();
        }
        planetCacheLru_.push_front(planet);
        planetCache_.emplace(planet, std::make_pair(geom, planetCacheLru_.begin()));
    }
    return geom;
}

bool WorldStore::findDiscovery(const PlanetKey& planet, std::optional<DiscoveryRecord>& out, std::string& error) {
    out.reset();
    Stmt st;
    if (!st.prepare(db_,
                    "SELECT custom_name, discoverer_name, discovered_at FROM discoveries "
                    "WHERE galaxy_x=? AND galaxy_y=? AND galaxy_z=? AND cell_level=? "
                    "AND cell_x=? AND cell_y=? AND cell_z=? AND star_idx=? AND planet_idx=?;",
                    error)) {
        return false;
    }
    bindPlanet(st.get(), 1, planet);
    const int rc = sqlite3_step(st.get());
    if (rc == SQLITE_ROW) {
        out = DiscoveryRecord{planet, colText(st.get(), 0), colText(st.get(), 1), toUnsigned64(sqlite3_column_int64(st.get(), 2))};
    } else if (rc != SQLITE_DONE) {
        error = sqlite3_errmsg(db_);
        return false;
    }
    return true;
}

bool WorldStore::loadPlanetSnapshot(const PlanetKey& planet, net::PlanetSnapshotMsg& out, std::string& error) {
    out = net::PlanetSnapshotMsg{};
    out.planet = planet;
    if (!db_) {
        error = "database not open";
        return false;
    }

    {
        std::optional<DiscoveryRecord> discovery;
        if (!findDiscovery(planet, discovery, error)) return false;
        out.hasDiscovery = discovery.has_value();
        if (discovery) out.discovery = *discovery;
    }

    {
        Stmt st;
        if (!st.prepare(db_,
                        "SELECT id, owner_id, owner_name, title, dir_x, dir_y, dir_z, height_km, radius_m, flags, created_at, style "
                        "FROM parcels "
                        "WHERE galaxy_x=? AND galaxy_y=? AND galaxy_z=? AND cell_level=? "
                        "AND cell_x=? AND cell_y=? AND cell_z=? AND star_idx=? AND planet_idx=? "
                        "ORDER BY id ASC;",
                        error)) {
            return false;
        }
        bindPlanet(st.get(), 1, planet);
        int rc = SQLITE_OK;
        while ((rc = sqlite3_step(st.get())) == SQLITE_ROW) {
            ParcelRecord pr;
            pr.id = toUnsigned64(sqlite3_column_int64(st.get(), 0));
            pr.planet = planet;
            pr.ownerId = toUnsigned64(sqlite3_column_int64(st.get(), 1));
            pr.ownerName = colText(st.get(), 2);
            pr.title = colText(st.get(), 3);
            pr.anchorDir = {sqlite3_column_double(st.get(), 4), sqlite3_column_double(st.get(), 5), sqlite3_column_double(st.get(), 6)};
            pr.anchorHeightKm = sqlite3_column_double(st.get(), 7);
            pr.radiusM = float(sqlite3_column_double(st.get(), 8));
            pr.flags = uint32_t(sqlite3_column_int64(st.get(), 9));
            pr.createdAt = toUnsigned64(sqlite3_column_int64(st.get(), 10));
            const int rawStyle = sqlite3_column_int(st.get(), 11);
            pr.style = (rawStyle >= 0 && size_t(rawStyle) < build::kOutpostStyleCount) ? uint8_t(rawStyle) : 0;
            out.parcels.push_back(std::move(pr));
        }
        if (rc != SQLITE_DONE) {
            error = sqlite3_errmsg(db_);
            return false;
        }
    }

    {
        Stmt st;
        if (!st.prepare(db_,
                        "SELECT s.id, s.parcel_id, s.prefab_id, s.x, s.y, s.z, s.yaw, s.scale, s.material, s.color_rgba, s.owner_id "
                        "FROM structures s JOIN parcels p ON s.parcel_id = p.id "
                        "WHERE p.galaxy_x=? AND p.galaxy_y=? AND p.galaxy_z=? AND p.cell_level=? "
                        "AND p.cell_x=? AND p.cell_y=? AND p.cell_z=? AND p.star_idx=? AND p.planet_idx=? "
                        "ORDER BY s.id ASC;",
                        error)) {
            return false;
        }
        bindPlanet(st.get(), 1, planet);
        int rc = SQLITE_OK;
        while ((rc = sqlite3_step(st.get())) == SQLITE_ROW) {
            StructureRecord sr;
            sr.id = toUnsigned64(sqlite3_column_int64(st.get(), 0));
            sr.parcelId = toUnsigned64(sqlite3_column_int64(st.get(), 1));
            sr.prefabId = uint16_t(sqlite3_column_int(st.get(), 2));
            sr.x = float(sqlite3_column_double(st.get(), 3));
            sr.y = float(sqlite3_column_double(st.get(), 4));
            sr.z = float(sqlite3_column_double(st.get(), 5));
            sr.yaw = float(sqlite3_column_double(st.get(), 6));
            sr.scale = float(sqlite3_column_double(st.get(), 7));
            sr.material = uint8_t(sqlite3_column_int(st.get(), 8));
            sr.colorRgba = uint32_t(sqlite3_column_int64(st.get(), 9));
            sr.ownerId = toUnsigned64(sqlite3_column_int64(st.get(), 10));
            out.structures.push_back(sr);
        }
        if (rc != SQLITE_DONE) {
            error = sqlite3_errmsg(db_);
            return false;
        }
    }

    return true;
}

ActionError WorldStore::claimPlanet(const PlanetKey& planet, const std::string& typed, const std::string& discovererName,
                                    uint64_t nowMs, DiscoveryRecord& outRecord, std::string& outMsg) {
    if (!db_) {
        outMsg = "database unavailable";
        return ActionError::InternalError;
    }
    const std::string customName = cleanWorldName(typed);
    if (customName.empty()) {
        outMsg = "a name is made of letters, digits, spaces and hyphens";
        return ActionError::InvalidArgument;
    }
    if (isSolPlanet(planet)) {
        outMsg = "the planets of Sol have their names already";
        return ActionError::ProtectedZone;
    }
    const PlanetGeometry geom = resolvePlanet(planet);
    if (!geom.valid) {
        outMsg = "unknown planet";
        return ActionError::NotFound;
    }

    std::string sqlErr;
    std::optional<DiscoveryRecord> first;
    if (!findDiscovery(planet, first, sqlErr)) {
        outMsg = sqlErr;
        return ActionError::InternalError;
    }
    if (first) {
        outRecord = *first;
        outMsg = first->discovererName + " named it first: " + first->customName;
        return ActionError::AlreadyExists;
    }

    Stmt ins;
    if (!ins.prepare(db_,
                     "INSERT INTO discoveries "
                     "(galaxy_x, galaxy_y, galaxy_z, cell_level, cell_x, cell_y, cell_z, star_idx, planet_idx, "
                     "custom_name, discoverer_name, discovered_at) VALUES (?,?,?,?,?,?,?,?,?,?,?,?);",
                     sqlErr)) {
        outMsg = sqlErr;
        return ActionError::InternalError;
    }
    bindPlanet(ins.get(), 1, planet);
    bindText(ins.get(), 10, customName);
    bindText(ins.get(), 11, discovererName.substr(0, kMaxPlayerNameLen));
    sqlite3_bind_int64(ins.get(), 12, toSigned64(nowMs));
    if (sqlite3_step(ins.get()) != SQLITE_DONE) {
        outMsg = sqlite3_errmsg(db_);
        return ActionError::InternalError;
    }

    outRecord = {planet, customName, discovererName.substr(0, kMaxPlayerNameLen), nowMs};
    outMsg = "World named " + customName;
    return ActionError::Ok;
}

ActionError WorldStore::claimParcel(const PlanetKey& planet, uint64_t ownerId, const std::string& ownerName, const std::string& title,
                                    const dvec3& anchorDir, double anchorHeightKm, float radiusM, uint32_t flags, uint64_t nowMs,
                                    ParcelRecord& outRecord, std::string& outMsg, uint8_t style) {
    if (!db_) {
        outMsg = "database unavailable";
        return ActionError::InternalError;
    }
    if (!build::isValidOutpostStyle(style)) {
        outMsg = "invalid outpost style";
        return ActionError::InvalidArgument;
    }
    if (title.empty() || title.size() > kMaxTitleLen) {
        outMsg = "invalid parcel title";
        return ActionError::InvalidArgument;
    }
    if (!std::isfinite(anchorHeightKm) || !std::isfinite(radiusM) || radiusM < kMinParcelRadiusM || radiusM > kMaxParcelRadiusM) {
        outMsg = "invalid parcel radius or height";
        return ActionError::InvalidArgument;
    }
    if (!std::isfinite(anchorDir.x) || !std::isfinite(anchorDir.y) || !std::isfinite(anchorDir.z) || length(anchorDir) < 1e-9) {
        outMsg = "invalid anchor direction";
        return ActionError::InvalidArgument;
    }

    const PlanetGeometry geom = resolvePlanet(planet);
    if (!geom.valid) {
        outMsg = "unknown planet";
        return ActionError::NotFound;
    }
    if (!geom.landable) {
        outMsg = "planet has no solid surface";
        return ActionError::InvalidArgument;
    }

    const dvec3 dir = normalize(anchorDir);
    if (geom.hasGateSite) {
        const double distM = surfaceDistM(dir, geom.gateSiteDir, geom.radiusKm);
        const double minSafeM = kPlazaRadiusM + kGateProtectedMarginM + double(radiusM);
        if (distM < minSafeM) {
            outMsg = "too close to gate plaza";
            return ActionError::ProtectedZone;
        }
    }

    std::string sqlErr;
    {
        Stmt q;
        if (!q.prepare(db_,
                       "SELECT dir_x, dir_y, dir_z, radius_m FROM parcels "
                       "WHERE galaxy_x=? AND galaxy_y=? AND galaxy_z=? AND cell_level=? "
                       "AND cell_x=? AND cell_y=? AND cell_z=? AND star_idx=? AND planet_idx=?;",
                       sqlErr)) {
            outMsg = sqlErr;
            return ActionError::InternalError;
        }
        bindPlanet(q.get(), 1, planet);
        int rc = SQLITE_OK;
        while ((rc = sqlite3_step(q.get())) == SQLITE_ROW) {
            const dvec3 otherDir = normalize({sqlite3_column_double(q.get(), 0), sqlite3_column_double(q.get(), 1),
                                              sqlite3_column_double(q.get(), 2)});
            const double otherR = sqlite3_column_double(q.get(), 3);
            const double distM = surfaceDistM(dir, otherDir, geom.radiusKm);
            if (distM < otherR + double(radiusM)) {
                outMsg = "overlaps an existing parcel";
                return ActionError::Overlap;
            }
        }
        if (rc != SQLITE_DONE) {
            outMsg = sqlite3_errmsg(db_);
            return ActionError::InternalError;
        }
    }

    {
        Stmt ins;
        if (!ins.prepare(db_,
                         "INSERT INTO parcels "
                         "(galaxy_x, galaxy_y, galaxy_z, cell_level, cell_x, cell_y, cell_z, star_idx, planet_idx, "
                         "owner_id, owner_name, title, dir_x, dir_y, dir_z, height_km, radius_m, flags, created_at, style) "
                         "VALUES (?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?);",
                         sqlErr)) {
            outMsg = sqlErr;
            return ActionError::InternalError;
        }
        bindPlanet(ins.get(), 1, planet);
        sqlite3_bind_int64(ins.get(), 10, toSigned64(ownerId));
        bindText(ins.get(), 11, ownerName.substr(0, kMaxPlayerNameLen));
        bindText(ins.get(), 12, title);
        sqlite3_bind_double(ins.get(), 13, dir.x);
        sqlite3_bind_double(ins.get(), 14, dir.y);
        sqlite3_bind_double(ins.get(), 15, dir.z);
        sqlite3_bind_double(ins.get(), 16, anchorHeightKm);
        sqlite3_bind_double(ins.get(), 17, double(radiusM));
        sqlite3_bind_int64(ins.get(), 18, int64_t(flags));
        sqlite3_bind_int64(ins.get(), 19, toSigned64(nowMs));
        sqlite3_bind_int(ins.get(), 20, int(style));
        if (sqlite3_step(ins.get()) != SQLITE_DONE) {
            outMsg = sqlite3_errmsg(db_);
            return ActionError::InternalError;
        }
    }

    const ParcelId parcelId = uint64_t(sqlite3_last_insert_rowid(db_));
    if (flags & kParcelPublicVisit) {
        Stmt b;
        if (b.prepare(db_,
                      "INSERT OR REPLACE INTO beacons "
                      "(code, galaxy_x, galaxy_y, galaxy_z, cell_level, cell_x, cell_y, cell_z, star_idx, planet_idx, "
                      "title, owner_name, visits) VALUES (?,?,?,?,?,?,?,?,?,?,?,?,0);",
                      sqlErr)) {
            const std::string code = "P-" + std::to_string(parcelId);
            bindText(b.get(), 1, code);
            bindPlanet(b.get(), 2, planet);
            bindText(b.get(), 11, title);
            bindText(b.get(), 12, ownerName.substr(0, kMaxPlayerNameLen));
            sqlite3_step(b.get());
        }
    }

    outRecord = {parcelId, planet, ownerId, ownerName.substr(0, kMaxPlayerNameLen), title, dir, anchorHeightKm, radiusM, flags, nowMs, style};
    outMsg = "parcel claimed";
    return ActionError::Ok;
}

ActionError WorldStore::setParcelStyle(const PlanetKey& planet, uint64_t requesterId, ParcelId parcelId, uint8_t style,
                                       std::string& outMsg) {
    if (!db_) {
        outMsg = "database unavailable";
        return ActionError::InternalError;
    }
    if (!build::isValidOutpostStyle(style)) {
        outMsg = "invalid outpost style";
        return ActionError::InvalidArgument;
    }

    std::string sqlErr;
    uint64_t parcelOwner = 0;
    {
        Stmt q;
        if (!q.prepare(db_,
                       "SELECT owner_id, galaxy_x, galaxy_y, galaxy_z, cell_level, cell_x, cell_y, cell_z, star_idx, planet_idx "
                       "FROM parcels WHERE id=?;",
                       sqlErr)) {
            outMsg = sqlErr;
            return ActionError::InternalError;
        }
        sqlite3_bind_int64(q.get(), 1, toSigned64(parcelId));
        const int rc = sqlite3_step(q.get());
        if (rc == SQLITE_DONE) {
            outMsg = "parcel not found";
            return ActionError::NotFound;
        }
        if (rc != SQLITE_ROW) {
            outMsg = sqlite3_errmsg(db_);
            return ActionError::InternalError;
        }
        parcelOwner = toUnsigned64(sqlite3_column_int64(q.get(), 0));
        PlanetKey parcelPlanet;
        parcelPlanet.galaxy = {sqlite3_column_int64(q.get(), 1), sqlite3_column_int64(q.get(), 2), sqlite3_column_int64(q.get(), 3)};
        parcelPlanet.star.cell = {sqlite3_column_int(q.get(), 4), sqlite3_column_int(q.get(), 5), sqlite3_column_int(q.get(), 6),
                                  sqlite3_column_int(q.get(), 7)};
        parcelPlanet.star.index = uint32_t(sqlite3_column_int64(q.get(), 8));
        parcelPlanet.planet = sqlite3_column_int(q.get(), 9);
        if (parcelPlanet != planet) {
            outMsg = "parcel is on a different planet";
            return ActionError::InvalidArgument;
        }
    }

    if (parcelOwner != requesterId) {
        outMsg = "only the parcel owner can change its style";
        return ActionError::PermissionDenied;
    }

    Stmt upd;
    if (!upd.prepare(db_, "UPDATE parcels SET style=? WHERE id=?;", sqlErr)) {
        outMsg = sqlErr;
        return ActionError::InternalError;
    }
    sqlite3_bind_int(upd.get(), 1, int(style));
    sqlite3_bind_int64(upd.get(), 2, toSigned64(parcelId));
    if (sqlite3_step(upd.get()) != SQLITE_DONE) {
        outMsg = sqlite3_errmsg(db_);
        return ActionError::InternalError;
    }
    outMsg.clear();
    return ActionError::Ok;
}

ActionError WorldStore::placeStructure(const PlanetKey& planet, uint64_t requesterId, const StructureRecord& req,
                                       StructureRecord& outRecord, std::string& outMsg) {
    if (!db_) {
        outMsg = "database unavailable";
        return ActionError::InternalError;
    }
    if (req.prefabId >= kPrefabCount || req.material >= kBuiltMaterialCount || !std::isfinite(req.x) || !std::isfinite(req.y) ||
        !std::isfinite(req.z) || !std::isfinite(req.yaw) || !std::isfinite(req.scale) || req.scale < 0.25f || req.scale > 4.0f) {
        outMsg = "invalid structure parameters";
        return ActionError::InvalidArgument;
    }

    std::string sqlErr;
    uint64_t parcelOwner = 0;
    float radiusM = 0.0f;
    uint32_t flags = 0;
    {
        Stmt p;
        if (!p.prepare(db_,
                       "SELECT owner_id, radius_m, flags, "
                       "galaxy_x, galaxy_y, galaxy_z, cell_level, cell_x, cell_y, cell_z, star_idx, planet_idx "
                       "FROM parcels WHERE id=?;",
                       sqlErr)) {
            outMsg = sqlErr;
            return ActionError::InternalError;
        }
        sqlite3_bind_int64(p.get(), 1, toSigned64(req.parcelId));
        const int rc = sqlite3_step(p.get());
        if (rc == SQLITE_DONE) {
            outMsg = "parcel not found";
            return ActionError::NotFound;
        }
        if (rc != SQLITE_ROW) {
            outMsg = sqlite3_errmsg(db_);
            return ActionError::InternalError;
        }
        const PlanetKey foundPlanet = colPlanet(p.get(), 3);
        if (foundPlanet != planet) {
            outMsg = "parcel belongs to another planet";
            return ActionError::NotFound;
        }
        parcelOwner = toUnsigned64(sqlite3_column_int64(p.get(), 0));
        radiusM = float(sqlite3_column_double(p.get(), 1));
        flags = uint32_t(sqlite3_column_int64(p.get(), 2));
    }

    if (parcelOwner != requesterId && !(flags & kParcelCommunityBuild)) {
        outMsg = "parcel owned by another player";
        return ActionError::PermissionDenied;
    }

    if (std::hypot(double(req.x), double(req.z)) > double(radiusM) || req.y < -16.0f || req.y > 512.0f) {
        outMsg = "structure outside parcel bounds";
        return ActionError::OutOfBounds;
    }

    int count = 0;
    {
        Stmt c;
        if (!c.prepare(db_, "SELECT COUNT(*) FROM structures WHERE parcel_id=?;", sqlErr)) {
            outMsg = sqlErr;
            return ActionError::InternalError;
        }
        sqlite3_bind_int64(c.get(), 1, toSigned64(req.parcelId));
        if (sqlite3_step(c.get()) == SQLITE_ROW) count = sqlite3_column_int(c.get(), 0);
    }
    if (count >= kMaxStructuresPerParcel) {
        outMsg = "parcel structure quota exceeded";
        return ActionError::QuotaExceeded;
    }

    {
        Stmt ins;
        if (!ins.prepare(db_,
                         "INSERT INTO structures (parcel_id, prefab_id, x, y, z, yaw, scale, material, color_rgba, owner_id) "
                         "VALUES (?,?,?,?,?,?,?,?,?,?);",
                         sqlErr)) {
            outMsg = sqlErr;
            return ActionError::InternalError;
        }
        sqlite3_bind_int64(ins.get(), 1, toSigned64(req.parcelId));
        sqlite3_bind_int(ins.get(), 2, req.prefabId);
        sqlite3_bind_double(ins.get(), 3, double(req.x));
        sqlite3_bind_double(ins.get(), 4, double(req.y));
        sqlite3_bind_double(ins.get(), 5, double(req.z));
        sqlite3_bind_double(ins.get(), 6, double(req.yaw));
        sqlite3_bind_double(ins.get(), 7, double(req.scale));
        sqlite3_bind_int(ins.get(), 8, req.material);
        sqlite3_bind_int64(ins.get(), 9, int64_t(req.colorRgba));
        sqlite3_bind_int64(ins.get(), 10, toSigned64(requesterId));
        if (sqlite3_step(ins.get()) != SQLITE_DONE) {
            outMsg = sqlite3_errmsg(db_);
            return ActionError::InternalError;
        }
    }

    outRecord = req;
    outRecord.id = uint64_t(sqlite3_last_insert_rowid(db_));
    outRecord.ownerId = requesterId;
    outMsg = "structure placed";
    return ActionError::Ok;
}

ActionError WorldStore::removeStructure(const PlanetKey& planet, uint64_t requesterId, StructureId structureId,
                                        ParcelId& outParcelId, std::string& outMsg) {
    if (!db_) {
        outMsg = "database unavailable";
        return ActionError::InternalError;
    }

    std::string sqlErr;
    uint64_t structOwner = 0;
    uint64_t parcelOwner = 0;
    {
        Stmt q;
        if (!q.prepare(db_,
                       "SELECT s.parcel_id, s.owner_id, p.owner_id, "
                       "p.galaxy_x, p.galaxy_y, p.galaxy_z, p.cell_level, p.cell_x, p.cell_y, p.cell_z, p.star_idx, p.planet_idx "
                       "FROM structures s JOIN parcels p ON s.parcel_id = p.id WHERE s.id=?;",
                       sqlErr)) {
            outMsg = sqlErr;
            return ActionError::InternalError;
        }
        sqlite3_bind_int64(q.get(), 1, toSigned64(structureId));
        const int rc = sqlite3_step(q.get());
        if (rc == SQLITE_DONE) {
            outMsg = "structure not found";
            return ActionError::NotFound;
        }
        if (rc != SQLITE_ROW) {
            outMsg = sqlite3_errmsg(db_);
            return ActionError::InternalError;
        }
        const PlanetKey foundPlanet = colPlanet(q.get(), 3);
        if (foundPlanet != planet) {
            outMsg = "structure belongs to another planet";
            return ActionError::NotFound;
        }
        outParcelId = toUnsigned64(sqlite3_column_int64(q.get(), 0));
        structOwner = toUnsigned64(sqlite3_column_int64(q.get(), 1));
        parcelOwner = toUnsigned64(sqlite3_column_int64(q.get(), 2));
    }

    if (requesterId != structOwner && requesterId != parcelOwner) {
        outMsg = "permission denied";
        return ActionError::PermissionDenied;
    }

    Stmt del;
    if (!del.prepare(db_, "DELETE FROM structures WHERE id=?;", sqlErr)) {
        outMsg = sqlErr;
        return ActionError::InternalError;
    }
    sqlite3_bind_int64(del.get(), 1, toSigned64(structureId));
    if (sqlite3_step(del.get()) != SQLITE_DONE) {
        outMsg = sqlite3_errmsg(db_);
        return ActionError::InternalError;
    }

    outMsg = "structure removed";
    return ActionError::Ok;
}

ActionError WorldStore::publishScan(const PlanetKey& planet, const PlanetKey& hub, const std::string& discovererName, BeaconRecord& outRecord,
                                    std::string& outMsg) {
    if (!db_ || !universe_) {
        outMsg = "database unavailable";
        return ActionError::InternalError;
    }
    // The world, and the signature it gives.
    Signature sig;
    bool found = false;
    StarSystem sys;
    if (systemOf(planet, sys)) {
        const Planet& p = sys.planets[size_t(planet.planet)];
        found = planetSignature(p, planet, classifyPlanet(p, planet == hub), sig);
    }
    if (!found) {
        outMsg = "no signature there";
        return ActionError::NotFound;
    }
    std::string code;
    if (!encodePlanetCode(planet, GalaxyCell{0, 0, 0}, code)) {
        outMsg = "no code for that world";
        return ActionError::InvalidArgument;
    }
    std::string sqlErr;
    Stmt b;
    if (!b.prepare(db_,
                   "INSERT OR IGNORE INTO beacons "
                   "(code, galaxy_x, galaxy_y, galaxy_z, cell_level, cell_x, cell_y, cell_z, star_idx, planet_idx, "
                   "title, owner_name, visits) VALUES (?,?,?,?,?,?,?,?,?,?,?,?,0);",
                   sqlErr)) {
        outMsg = sqlErr;
        return ActionError::InternalError;
    }
    const std::string title = (std::string(signatureKindName(sig.kind)) + ", " + sig.place).substr(0, kMaxTitleLen);
    bindText(b.get(), 1, "S-" + code);
    bindPlanet(b.get(), 2, planet);
    bindText(b.get(), 11, title);
    bindText(b.get(), 12, discovererName.substr(0, kMaxPlayerNameLen));
    if (sqlite3_step(b.get()) != SQLITE_DONE) {
        outMsg = sqlite3_errmsg(db_);
        return ActionError::InternalError;
    }
    if (sqlite3_changes(db_) == 0) {
        outMsg = "already in the directory";
        return ActionError::AlreadyExists;
    }
    outRecord = BeaconRecord{};
    outRecord.code = "S-" + code;
    outRecord.planet = planet;
    outRecord.title = title;
    outRecord.ownerName = discovererName.substr(0, kMaxPlayerNameLen);
    outMsg = "Discovery published to the directory: " + title;
    return ActionError::Ok;
}

std::vector<BeaconRecord> WorldStore::listBeacons(uint32_t maxEntries) {
    std::vector<BeaconRecord> out;
    if (!db_ || maxEntries == 0) return out;
    std::string sqlErr;
    Stmt q;
    if (!q.prepare(db_,
                   "SELECT code, galaxy_x, galaxy_y, galaxy_z, cell_level, cell_x, cell_y, cell_z, star_idx, planet_idx, "
                   "title, owner_name, visits, custom_name, discoverer_name FROM beacons LEFT JOIN discoveries "
                   "USING (galaxy_x, galaxy_y, galaxy_z, cell_level, cell_x, cell_y, cell_z, star_idx, planet_idx) "
                   "ORDER BY visits DESC, code ASC LIMIT ?;",
                   sqlErr)) {
        return out;
    }
    sqlite3_bind_int(q.get(), 1, int(std::min<uint32_t>(maxEntries, 512)));
    while (sqlite3_step(q.get()) == SQLITE_ROW) {
        BeaconRecord b;
        b.code = colText(q.get(), 0);
        b.planet = colPlanet(q.get(), 1);
        b.title = colText(q.get(), 10);
        b.ownerName = colText(q.get(), 11);
        b.visits = uint32_t(sqlite3_column_int64(q.get(), 12));
        b.worldName = colText(q.get(), 13);
        b.discoveredBy = colText(q.get(), 14);
        // A world without a name yet: whoever published its scan found it.
        if (b.discoveredBy.empty() && b.code.rfind("S-", 0) == 0) b.discoveredBy = b.ownerName;
        out.push_back(std::move(b));
    }
    return out;
}

void WorldStore::incrementBeaconVisit(const PlanetKey& planet) {
    if (!db_) return;
    std::string sqlErr;
    Stmt u;
    if (!u.prepare(db_,
                   "UPDATE beacons SET visits = visits + 1 "
                   "WHERE galaxy_x=? AND galaxy_y=? AND galaxy_z=? AND cell_level=? "
                   "AND cell_x=? AND cell_y=? AND cell_z=? AND star_idx=? AND planet_idx=?;",
                   sqlErr)) {
        return;
    }
    bindPlanet(u.get(), 1, planet);
    sqlite3_step(u.get());
}

// ---- What travellers have changed --------------------------------------------------------------

bool WorldStore::loadLedger(std::string& error) {
    Stmt g;
    if (!g.prepare(db_,
                   "SELECT galaxy_x, galaxy_y, galaxy_z, cell_level, cell_x, cell_y, cell_z, star_idx, planet_idx, "
                   "cores, lit_by, lit_at FROM gates;",
                   error)) {
        return false;
    }
    int rc = SQLITE_OK;
    while ((rc = sqlite3_step(g.get())) == SQLITE_ROW)
        ledger_.put(GateRecord{colPlanet(g.get(), 0), sqlite3_column_int(g.get(), 9), colText(g.get(), 10),
                               toUnsigned64(sqlite3_column_int64(g.get(), 11))});
    if (rc != SQLITE_DONE) {
        error = sqlite3_errmsg(db_);
        return false;
    }
    Stmt t;
    if (!t.prepare(db_,
                   "SELECT galaxy_x, galaxy_y, galaxy_z, cell_level, cell_x, cell_y, cell_z, star_idx, planet_idx, "
                   "resource_id, taken_at FROM taken;",
                   error)) {
        return false;
    }
    while ((rc = sqlite3_step(t.get())) == SQLITE_ROW)
        ledger_.put(TakenRecord{colPlanet(t.get(), 0), uint32_t(sqlite3_column_int64(t.get(), 9)),
                                toUnsigned64(sqlite3_column_int64(t.get(), 10))});
    if (rc != SQLITE_DONE) {
        error = sqlite3_errmsg(db_);
        return false;
    }
    return true;
}

ActionError WorldStore::installCore(const PlanetKey& gate, const std::string& who, uint64_t now, GateRecord& outRecord, std::string& outMsg) {
    if (!db_) {
        outMsg = "database unavailable";
        return ActionError::InternalError;
    }
    if (!resolvePlanet(gate).hasGate) {
        outMsg = "no gate on that world";
        return ActionError::NotFound;
    }
    const GateRecord* known = ledger_.record(gate);
    const GateRecord before = known ? *known : GateRecord{gate, 0, {}, 0};
    if (ledger_.install(gate, who.substr(0, kMaxPlayerNameLen), now) == InstallResult::AlreadyLit) {
        outMsg = "this gate is lit already";
        return ActionError::AlreadyExists;
    }
    const GateRecord after = *ledger_.record(gate);
    Stmt ins;
    bool kept = ins.prepare(db_,
                            "INSERT OR REPLACE INTO gates "
                            "(galaxy_x, galaxy_y, galaxy_z, cell_level, cell_x, cell_y, cell_z, star_idx, planet_idx, "
                            "cores, lit_by, lit_at) VALUES (?,?,?,?,?,?,?,?,?,?,?,?);",
                            outMsg);
    if (kept) {
        bindPlanet(ins.get(), 1, gate);
        sqlite3_bind_int(ins.get(), 10, after.cores);
        bindText(ins.get(), 11, after.litBy);
        sqlite3_bind_int64(ins.get(), 12, toSigned64(after.litAt));
        kept = sqlite3_step(ins.get()) == SQLITE_DONE;
        if (!kept) outMsg = sqlite3_errmsg(db_);
    }
    if (!kept) {
        ledger_.put(before);     // what is not on disk did not happen
        return ActionError::InternalError;
    }
    outRecord = after;
    outMsg = after.lit() ? "The gate is lit"
                         : "Core installed, " + std::to_string(after.cores) + " of " + std::to_string(play::kCoresPerGate);
    return ActionError::Ok;
}

bool WorldStore::resourceExists(const PlanetKey& planet, uint32_t resource) {
    const PlanetKey key{planet.galaxy, planet.star, -1};
    auto it = resourceCache_.find(key);
    if (it == resourceCache_.end()) {
        StarSystem sys;
        if (!systemOf(planet, sys)) return false;
        bool lit = false;
        for (const Planet& p : sys.planets)
            if (p.gate) lit = gateLitAtStart(seed_, {planet.galaxy, planet.star, p.index}, hub_);
        std::vector<std::pair<int, uint32_t>> ids;
        for (const ResourceNode& n : systemResources(sys, planet.galaxy, hub_, lit)) ids.emplace_back(n.planet, n.id);
        if (resourceCache_.size() >= 1024) resourceCache_.clear();
        it = resourceCache_.emplace(key, std::move(ids)).first;
    }
    return std::find(it->second.begin(), it->second.end(), std::pair<int, uint32_t>(planet.planet, resource)) != it->second.end();
}

ActionError WorldStore::takeResource(const PlanetKey& planet, uint32_t resource, const std::string& who, uint64_t now, TakenRecord& outRecord,
                                     std::string& outMsg) {
    if (!db_) {
        outMsg = "database unavailable";
        return ActionError::InternalError;
    }
    if (!resourceExists(planet, resource)) {
        outMsg = "nothing of the kind lies there";
        return ActionError::NotFound;
    }
    if (!ledger_.take(planet, resource, now)) {
        outMsg = "someone has taken it already";
        return ActionError::AlreadyExists;
    }
    Stmt ins;
    bool kept = ins.prepare(db_,
                            "INSERT OR REPLACE INTO taken "
                            "(galaxy_x, galaxy_y, galaxy_z, cell_level, cell_x, cell_y, cell_z, star_idx, planet_idx, "
                            "resource_id, taken_by, taken_at) VALUES (?,?,?,?,?,?,?,?,?,?,?,?);",
                            outMsg);
    if (kept) {
        bindPlanet(ins.get(), 1, planet);
        sqlite3_bind_int64(ins.get(), 10, int64_t(resource));
        bindText(ins.get(), 11, who.substr(0, kMaxPlayerNameLen));
        sqlite3_bind_int64(ins.get(), 12, toSigned64(now));
        kept = sqlite3_step(ins.get()) == SQLITE_DONE;
        if (!kept) outMsg = sqlite3_errmsg(db_);
    }
    if (!kept) {
        ledger_.put(TakenRecord{planet, resource, 0});     // long ago: it lies there again
        return ActionError::InternalError;
    }
    outRecord = {planet, resource, now};
    outMsg.clear();
    return ActionError::Ok;
}

void WorldStore::purgeTaken(uint64_t now) {
    if (!db_ || now < play::kReturnSeconds) return;
    std::string sqlErr;
    Stmt del;
    if (!del.prepare(db_, "DELETE FROM taken WHERE taken_at <= ?;", sqlErr)) return;
    sqlite3_bind_int64(del.get(), 1, toSigned64(now - play::kReturnSeconds));
    if (sqlite3_step(del.get()) != SQLITE_DONE) return;
    const std::vector<GateRecord> gates = ledger_.gates();
    const std::vector<TakenRecord> taken = ledger_.takenNow(now);
    ledger_.begin(seed_, hub_);
    for (const GateRecord& g : gates) ledger_.put(g);
    for (const TakenRecord& t : taken) ledger_.put(t);
}

std::vector<DiscovererRecord> WorldStore::leaderboard(uint32_t maxEntries) {
    std::vector<DiscovererRecord> out;
    if (!db_ || maxEntries == 0) return out;
    std::string sqlErr;
    Stmt q;
    if (!q.prepare(db_,
                   "SELECT who, SUM(world), SUM(gate) FROM ("
                   "SELECT discoverer_name AS who, 1 AS world, 0 AS gate FROM discoveries "
                   "UNION ALL SELECT lit_by, 0, 1 FROM gates WHERE lit_by <> '') "
                   "GROUP BY who ORDER BY SUM(world) + SUM(gate) DESC, SUM(gate) DESC, who ASC LIMIT ?;",
                   sqlErr)) {
        return out;
    }
    sqlite3_bind_int(q.get(), 1, int(std::min<uint32_t>(maxEntries, 512)));
    while (sqlite3_step(q.get()) == SQLITE_ROW)
        out.push_back({colText(q.get(), 0), uint32_t(sqlite3_column_int64(q.get(), 1)), uint32_t(sqlite3_column_int64(q.get(), 2))});
    return out;
}

bool WorldStore::resolvePlanetMarket(const PlanetKey& planet, MarketProfile& outProfile, int& outModules,
                                     std::string& outName, std::string& error) {
    if (!db_ || !universe_) {
        error = "database unavailable";
        return false;
    }
    StarSystem sys;
    if (!systemOf(planet, sys)) {
        error = "Planet not found";
        return false;
    }
    const Planet& p = sys.planets[size_t(planet.planet)];
    const CivilizationProfile civ = classifyPlanet(p, planet == hub_);
    const bool hasLiving = civ.state == SettlementState::Outpost || civ.state == SettlementState::Metropolis;

    std::optional<DiscoveryRecord> disc;
    std::string discErr;
    const bool gotDisc = findDiscovery(planet, disc, discErr);
    const std::string planetName = (gotDisc && disc && !disc->customName.empty()) ? disc->customName : p.name;

    if (hasLiving) {
        outProfile = marketProfileFor(civ.era, civ.state, false);
        outModules = 0;
        outName = planetName.substr(0, kMaxTitleLen);
        return true;
    }

    int parcelCount = 0;
    std::string firstParcelTitle;
    {
        Stmt st;
        if (!st.prepare(db_,
                        "SELECT title FROM parcels "
                        "WHERE galaxy_x=? AND galaxy_y=? AND galaxy_z=? AND cell_level=? "
                        "AND cell_x=? AND cell_y=? AND cell_z=? AND star_idx=? AND planet_idx=? "
                        "ORDER BY id ASC;",
                        error)) {
            return false;
        }
        bindPlanet(st.get(), 1, planet);
        int rc = SQLITE_OK;
        while ((rc = sqlite3_step(st.get())) == SQLITE_ROW) {
            ++parcelCount;
            if (firstParcelTitle.empty()) firstParcelTitle = colText(st.get(), 0);
        }
        if (rc != SQLITE_DONE) {
            error = sqlite3_errmsg(db_);
            return false;
        }
    }

    if (parcelCount <= 0) {
        error = "No trade market on this planet";
        return false;
    }

    int structureCount = 0;
    {
        Stmt st;
        if (!st.prepare(db_,
                        "SELECT COUNT(*) FROM structures s JOIN parcels p ON s.parcel_id = p.id "
                        "WHERE p.galaxy_x=? AND p.galaxy_y=? AND p.galaxy_z=? AND p.cell_level=? "
                        "AND p.cell_x=? AND p.cell_y=? AND p.cell_z=? AND p.star_idx=? AND p.planet_idx=?;",
                        error)) {
            return false;
        }
        bindPlanet(st.get(), 1, planet);
        if (sqlite3_step(st.get()) == SQLITE_ROW) {
            structureCount = std::max(0, sqlite3_column_int(st.get(), 0));
        }
    }

    outProfile = MarketProfile::PlayerOutpost;
    outModules = structureCount;
    outName = (!firstParcelTitle.empty() ? firstParcelTitle : (planetName + " Outpost")).substr(0, kMaxTitleLen);
    return true;
}

ActionError WorldStore::loadMarketState(const PlanetKey& planet, uint64_t nowSec, MarketState& out,
                                        std::string& outMsg) {
    if (!db_) {
        outMsg = "database unavailable";
        return ActionError::InternalError;
    }
    MarketProfile profile = MarketProfile::PlayerOutpost;
    int modules = 0;
    std::string name;
    if (!resolvePlanetMarket(planet, profile, modules, name, outMsg)) {
        return ActionError::NotFound;
    }

    out = generateMarket(seed_, planet, name, profile, modules, nowSec);

    Stmt st;
    if (!st.prepare(db_,
                    "SELECT commodity_id, stock, price_mult, updated_at FROM market_states "
                    "WHERE galaxy_x=? AND galaxy_y=? AND galaxy_z=? AND cell_level=? "
                    "AND cell_x=? AND cell_y=? AND cell_z=? AND star_idx=? AND planet_idx=?;",
                    outMsg)) {
        return ActionError::InternalError;
    }
    bindPlanet(st.get(), 1, planet);
    int rc = SQLITE_OK;
    while ((rc = sqlite3_step(st.get())) == SQLITE_ROW) {
        const int cid = sqlite3_column_int(st.get(), 0);
        if (cid < 0 || cid >= kCommodityCount) continue;
        MarketCommodityState& item = out.items[size_t(cid)];
        const int maxStock = std::max(item.targetStock * 3, 10);
        const int savedStock = sqlite3_column_int(st.get(), 1);
        const double savedMult = sqlite3_column_double(st.get(), 2);
        const uint64_t updatedAt = toUnsigned64(sqlite3_column_int64(st.get(), 3));

        item.stock = std::clamp(savedStock, 0, maxStock);
        item.priceFactor = std::isfinite(savedMult) ? std::clamp(savedMult, kMinPriceFactor, kMaxPriceFactor) : 1.0;
        recoverCommodity(item, updatedAt, nowSec);
    }
    if (rc != SQLITE_DONE) {
        outMsg = sqlite3_errmsg(db_);
        return ActionError::InternalError;
    }
    out.lastUpdateSec = nowSec;
    outMsg.clear();
    return ActionError::Ok;
}

ActionError WorldStore::loadMarketSnapshot(const PlanetKey& planet, uint64_t nowSec, net::MarketSnapshotMsg& out,
                                           std::string& outMsg) {
    out = net::MarketSnapshotMsg{};
    MarketState market;
    const ActionError err = loadMarketState(planet, nowSec, market, outMsg);
    if (err != ActionError::Ok) return err;

    out.planet = planet;
    out.profile = uint8_t(market.profile);
    out.outpostModules = market.outpostModules;
    out.marketName = market.name;
    out.updatedAt = nowSec;
    out.items.reserve(size_t(kCommodityCount));
    for (int i = 0; i < kCommodityCount; ++i) {
        const MarketCommodityState& item = market.items[size_t(i)];
        out.items.push_back({uint8_t(i), item.stock, item.targetStock, item.priceFactor});
    }
    return ActionError::Ok;
}

ActionError WorldStore::executeMarketTrade(const PlanetKey& planet, uint8_t commodityId, int32_t quantity, bool isBuy,
                                           const std::string& traderName, uint64_t nowSec,
                                           net::MarketUpdateMsg& outUpdate, int64_t& outUnitPrice,
                                           std::string& outMsg) {
    outUpdate = net::MarketUpdateMsg{};
    outUnitPrice = 0;
    if (!db_) {
        outMsg = "database unavailable";
        return ActionError::InternalError;
    }
    if (!isValidCommodityId(commodityId)) {
        outMsg = "Invalid commodity";
        return ActionError::InvalidArgument;
    }
    if (quantity <= 0 || quantity > kMaxTradeQuantityPerTx) {
        outMsg = "Invalid trade quantity";
        return ActionError::InvalidArgument;
    }

    MarketState market;
    const ActionError loadErr = loadMarketState(planet, nowSec, market, outMsg);
    if (loadErr != ActionError::Ok) return loadErr;

    const Commodity com = Commodity(commodityId);
    MarketCommodityState& item = market.items[size_t(commodityId)];
    if (isBuy) {
        if (quantity > item.stock) {
            outMsg = "Insufficient market stock";
            return ActionError::OutOfBounds;
        }
        outUnitPrice = marketBuyPrice(market, seed_, com);
        item.stock -= quantity;
        item.priceFactor = std::clamp(item.priceFactor + marketPriceShiftStep(item.targetStock, quantity),
                                      kMinPriceFactor, kMaxPriceFactor);
    } else {
        outUnitPrice = marketSellPrice(market, seed_, com);
        const int maxStock = std::max(item.targetStock * 3, 10);
        item.stock = std::min(maxStock, item.stock + quantity);
        item.priceFactor = std::clamp(item.priceFactor - marketPriceShiftStep(item.targetStock, quantity),
                                      kMinPriceFactor, kMaxPriceFactor);
    }

    Stmt ins;
    if (!ins.prepare(db_,
                     "INSERT OR REPLACE INTO market_states "
                     "(galaxy_x, galaxy_y, galaxy_z, cell_level, cell_x, cell_y, cell_z, star_idx, planet_idx, "
                     "commodity_id, stock, price_mult, updated_at) VALUES (?,?,?,?,?,?,?,?,?,?,?,?,?);",
                     outMsg)) {
        return ActionError::InternalError;
    }
    bindPlanet(ins.get(), 1, planet);
    sqlite3_bind_int(ins.get(), 10, int(commodityId));
    sqlite3_bind_int(ins.get(), 11, item.stock);
    sqlite3_bind_double(ins.get(), 12, item.priceFactor);
    sqlite3_bind_int64(ins.get(), 13, toSigned64(nowSec));
    if (sqlite3_step(ins.get()) != SQLITE_DONE) {
        outMsg = sqlite3_errmsg(db_);
        return ActionError::InternalError;
    }

    outUpdate.planet = planet;
    outUpdate.commodityId = commodityId;
    outUpdate.stock = item.stock;
    outUpdate.targetStock = item.targetStock;
    outUpdate.priceFactor = item.priceFactor;
    outUpdate.updatedAt = nowSec;
    outUpdate.traderName = traderName.substr(0, kMaxPlayerNameLen);
    outMsg = isBuy ? "Purchase completed" : "Sale completed";
    return ActionError::Ok;
}

}  // namespace wx::server
