// What a pilot has gathered and changed (game/progress.h).
#include "game/progress.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <locale>
#include <sstream>
#include <tuple>

#include "build/prefabs.h"
#include "core/paths.h"
#include "game/savegame.h"
#include "world/gameplay.h"

namespace wx {

namespace {

constexpr const char* kHeader = "wormhole-xtrem progress 1";

void writeKey(std::ostream& out, const PlanetKey& k) {
    out << ' ' << k.galaxy.x << ' ' << k.galaxy.y << ' ' << k.galaxy.z << ' ' << k.star.cell.level << ' ' << k.star.cell.x << ' '
        << k.star.cell.y << ' ' << k.star.cell.z << ' ' << k.star.index << ' ' << k.planet;
}

bool readKey(std::istream& in, PlanetKey& k) {
    return bool(in >> k.galaxy.x >> k.galaxy.y >> k.galaxy.z >> k.star.cell.level >> k.star.cell.x >> k.star.cell.y >> k.star.cell.z >>
                k.star.index >> k.planet);
}

// The rest of the line: a name, with its spaces.
std::string restOf(std::istream& in) {
    std::string s;
    std::getline(in >> std::ws, s);
    return s;
}

std::string oneLine(std::string s) {
    std::replace_if(s.begin(), s.end(), [](char c) { return c == '\n' || c == '\r' || c == '|'; }, ' ');
    return s;
}

bool earlier(const PlanetKey& a, const PlanetKey& b) {
    const auto order = [](const PlanetKey& k) {
        return std::make_tuple(k.galaxy.x, k.galaxy.y, k.galaxy.z, k.star.cell.level, k.star.cell.x, k.star.cell.y, k.star.cell.z, k.star.index, k.planet);
    };
    return order(a) < order(b);
}

}  // namespace

std::string defaultProgressPath() { return besideSavePath("progress.txt"); }

const UniverseProgress& Progress::here() const {
    static const UniverseProgress kNone;
    const auto it = universes_.find(seed_);
    return it == universes_.end() ? kNone : it->second;
}

void Progress::useFile(const std::string& path) {
    path_ = path;
    if (!path_.empty()) read();
}

void Progress::follow(uint64_t seed, const PlanetKey& hub) {
    seed_ = seed;
    UniverseProgress& u = universes_[seed];
    // The ledger learns which universe it is of, and keeps what was read of it.
    const std::vector<GateRecord> gates = u.world.gates();
    const std::vector<TakenRecord> taken = u.world.takenNow(0);
    u.world.begin(seed, hub);
    for (const GateRecord& g : gates) u.world.put(g);
    for (const TakenRecord& t : taken) u.world.put(t);
}

const DiscoveryRecord* Progress::name(const PlanetKey& world) const {
    const UniverseProgress& u = here();
    const auto it = u.names.find(world);
    return it == u.names.end() ? nullptr : &it->second;
}

bool Progress::giveName(const DiscoveryRecord& discovery) {
    if (discovery.customName.empty() || !here().names.emplace(discovery.planet, discovery).second) return false;
    touch();
    return true;
}

bool Progress::save(std::string& error, uint64_t now) {
    if (!dirty_ || path_.empty()) return true;
    std::error_code ec;
    const std::filesystem::path file = fsPath(path_);
    if (file.has_parent_path()) std::filesystem::create_directories(file.parent_path(), ec);
    // Written aside, then put in place: a game stopped half-way through leaves the old file whole.
    const std::string aside = path_ + ".new";
    {
        std::ofstream out(fsPath(aside), std::ios::trunc);
        out.imbue(std::locale::classic());
        out.precision(9);
        out << kHeader << "\n";
        for (const auto& [seed, u] : universes_) {
            out << "universe " << seed << "\n";
            out << "hold " << u.hold.fuel << ' ' << u.hold.cores << ' ' << u.hold.materials << "\n";
            if (u.credits > 0) out << "credits " << u.credits << "\n";
            if (u.upgrades.fuelEfficiency > 0 || u.upgrades.cargoCapacity > 0 || u.upgrades.scannerSpeed > 0) {
                out << "upgrades " << u.upgrades.fuelEfficiency << ' ' << u.upgrades.cargoCapacity << ' ' << u.upgrades.scannerSpeed << "\n";
            }
            if (u.activeContract && u.activeContract->valid()) {
                const Contract& c = *u.activeContract;
                out << "contract " << c.id;
                writeKey(out, c.from);
                writeKey(out, c.to);
                out << ' ' << c.distanceLy << ' ' << c.reward << ' ' << oneLine(c.fromName) << " | " << oneLine(c.toName) << " | " << oneLine(c.cargo) << "\n";
            }
            for (int ci = 0; ci < kCommodityCount; ++ci) {
                if (u.trade.cargo.units[size_t(ci)] > 0) {
                    out << "trade_cargo " << ci << ' ' << u.trade.cargo.units[size_t(ci)] << ' ' << u.trade.cargo.costBasis[size_t(ci)] << "\n";
                }
            }
            std::vector<PlanetKey> marketKeys;
            marketKeys.reserve(u.trade.markets.size());
            for (const auto& [mk, _] : u.trade.markets) marketKeys.push_back(mk);
            std::sort(marketKeys.begin(), marketKeys.end(), earlier);
            for (const PlanetKey& mk : marketKeys) {
                const MarketState& m = u.trade.markets.at(mk);
                out << "trade_market";
                writeKey(out, mk);
                out << ' ' << int(m.profile) << ' ' << m.outpostModules << ' ' << m.lastUpdateSec;
                for (int ci = 0; ci < kCommodityCount; ++ci) {
                    const MarketCommodityState& it = m.items[size_t(ci)];
                    out << ' ' << it.stock << ' ' << it.targetStock << ' ' << it.priceFactor;
                }
                out << ' ' << oneLine(m.name) << "\n";
            }
            if (u.findEarth.active) {
                const FindEarthQuest& q = u.findEarth;
                out << "quest_earth " << (q.active ? 1 : 0) << ' ' << (q.earthFound ? 1 : 0) << ' '
                    << q.startPos.x << ' ' << q.startPos.y << ' ' << q.startPos.z << ' '
                    << q.jumpsTaken << ' ' << q.gatesRelit << ' ' << q.completedAt << "\n";
                for (const EarthClue& cl : q.clues) {
                    out << "quest_clue";
                    writeKey(out, cl.source);
                    out << ' ' << cl.starPos.x << ' ' << cl.starPos.y << ' ' << cl.starPos.z
                        << ' ' << cl.distanceToSolLy << ' ' << cl.bearingDir.x << ' ' << cl.bearingDir.y << ' ' << cl.bearingDir.z
                        << ' ' << cl.coneHalfAngleDeg << ' ' << oneLine(cl.sourceName) << "\n";
                }
            }
            std::vector<GateRecord> gates = u.world.gates();
            std::sort(gates.begin(), gates.end(), [](const GateRecord& a, const GateRecord& b) { return earlier(a.gate, b.gate); });
            for (const GateRecord& g : gates) {
                out << "gate";
                writeKey(out, g.gate);
                out << ' ' << g.cores << ' ' << g.litAt << ' ' << oneLine(g.litBy) << "\n";
            }
            std::vector<TakenRecord> taken = u.world.takenNow(now);
            std::sort(taken.begin(), taken.end(), [](const TakenRecord& a, const TakenRecord& b) {
                return earlier(a.planet, b.planet) || (a.planet == b.planet && a.resource < b.resource);
            });
            for (const TakenRecord& t : taken) {
                out << "taken";
                writeKey(out, t.planet);
                out << ' ' << t.resource << ' ' << t.at << "\n";
            }
            std::vector<DiscoveryRecord> names;
            for (const auto& [key, d] : u.names) names.push_back(d);
            std::sort(names.begin(), names.end(), [](const DiscoveryRecord& a, const DiscoveryRecord& b) { return earlier(a.planet, b.planet); });
            for (const DiscoveryRecord& d : names) {
                out << "named";
                writeKey(out, d.planet);
                out << ' ' << d.discoveredAt << ' ' << oneLine(d.customName) << " | " << oneLine(d.discovererName) << "\n";
            }
            struct Noted {
                PlanetKey key;
                uint32_t id;
                NodeNote note;
            };
            std::vector<Noted> notes;
            for (const auto& [key, ofWorld] : u.notes)
                for (const auto& [id, note] : ofWorld)
                    if (!note.blank()) notes.push_back({key, id, note});
            std::sort(notes.begin(), notes.end(), [](const Noted& a, const Noted& b) { return earlier(a.key, b.key) || (a.key == b.key && a.id < b.id); });
            for (const Noted& n : notes) {
                out << "node";
                writeKey(out, n.key);
                out << ' ' << n.id << ' ' << int(n.note.seen) << ' ' << n.note.left << "\n";
            }
            for (size_t scale = 0; scale < u.locks.size(); ++scale) {
                std::vector<ScanLock> locks = u.locks[scale];
                std::sort(locks.begin(), locks.end(), [](const ScanLock& a, const ScanLock& b) {
                    return earlier(a.key, b.key) || (a.key == b.key && a.category < b.category);
                });
                for (const ScanLock& l : locks) {
                    out << "lock " << scale;
                    writeKey(out, l.key);
                    out << ' ' << int(l.category) << ' ' << l.lock << ' ' << l.estimate.x << ' ' << l.estimate.y << ' ' << l.estimate.z << ' ' << l.uncertainty << "\n";
                }
            }
            std::vector<PlanetKey> worlds;
            for (const auto& [key, base] : u.bases) worlds.push_back(key);
            std::sort(worlds.begin(), worlds.end(), earlier);
            for (const PlanetKey& key : worlds) {
                const WorldBase& base = u.bases.at(key);
                for (const ParcelRecord& p : base.parcels) {
                    out << "parcel";
                    writeKey(out, key);
                    out.precision(17);
                    out << ' ' << p.id << ' ' << p.ownerId << ' ' << p.anchorDir.x << ' ' << p.anchorDir.y << ' ' << p.anchorDir.z << ' ' << p.anchorHeightKm
                        << ' ' << p.radiusM << ' ' << p.flags << ' ' << p.createdAt << ' ' << oneLine(p.title) << " | " << oneLine(p.ownerName)
                        << " | " << build::outpostStyleSlug(build::sanitizeOutpostStyle(p.style)) << "\n";
                    out.precision(9);
                }
                for (const StructureRecord& s : base.structures) {
                    out << "built";
                    writeKey(out, key);
                    out << ' ' << s.id << ' ' << s.parcelId << ' ' << s.prefabId << ' ' << s.x << ' ' << s.y << ' ' << s.z << ' ' << s.yaw << ' ' << s.scale
                        << ' ' << unsigned(s.material) << ' ' << s.colorRgba << ' ' << s.ownerId << "\n";
                }
            }
        }
        out.flush();
        if (!out) {
            error = "cannot write " + path_;
            return false;
        }
    }
    std::filesystem::rename(fsPath(aside), file, ec);
    if (ec) {
        error = "cannot write " + path_;
        return false;
    }
    dirty_ = false;
    return true;
}

void Progress::read() {
    std::ifstream in(fsPath(path_));
    std::string line;
    if (!in || !std::getline(in, line) || line.substr(0, line.find('\r')) != kHeader) return;
    UniverseProgress* u = nullptr;
    while (std::getline(in, line)) {
        std::istringstream f(line.substr(0, line.find('\r')));
        f.imbue(std::locale::classic());
        std::string word;
        if (!(f >> word)) continue;
        if (word == "universe") {
            uint64_t seed = 0;
            u = (f >> seed) ? &universes_[seed] : nullptr;
            continue;
        }
        if (!u) continue;
        if (word == "hold") {
            Hold h;
            if (f >> h.fuel >> h.cores >> h.materials) u->hold = sane(h, maxMaterialsCapacity(ShipUpgrades{3, 3, 3}));
        } else if (word == "credits") {
            int64_t cr = 0;
            if (f >> cr && cr >= 0) u->credits = cr;
        } else if (word == "upgrades") {
            ShipUpgrades up;
            if (f >> up.fuelEfficiency >> up.cargoCapacity >> up.scannerSpeed) u->upgrades = saneUpgrades(up);
        } else if (word == "contract") {
            Contract c;
            if (!((f >> c.id) && readKey(f, c.from) && readKey(f, c.to) && (f >> c.distanceLy >> c.reward)) || c.id == 0 || c.reward < 0) continue;
            const std::string rest = restOf(f);
            const size_t b1 = rest.find(" | ");
            const size_t b2 = b1 == std::string::npos ? std::string::npos : rest.find(" | ", b1 + 3);
            if (b1 == std::string::npos || b2 == std::string::npos) continue;
            c.fromName = rest.substr(0, b1);
            c.toName = rest.substr(b1 + 3, b2 - (b1 + 3));
            c.cargo = rest.substr(b2 + 3);
            u->activeContract = c;
        } else if (word == "gate") {
            GateRecord g;
            if (readKey(f, g.gate) && f >> g.cores >> g.litAt) {
                g.litBy = restOf(f);
                u->world.put(g);
            }
        } else if (word == "taken") {
            TakenRecord t;
            if (readKey(f, t.planet) && f >> t.resource >> t.at) u->world.put(t);
        } else if (word == "named") {
            DiscoveryRecord d;
            if (!readKey(f, d.planet) || !(f >> d.discoveredAt)) continue;
            const std::string rest = restOf(f);
            const size_t bar = rest.find(" | ");
            if (bar == std::string::npos || bar == 0) continue;
            d.customName = rest.substr(0, bar);
            d.discovererName = rest.substr(bar + 3);
            u->names.emplace(d.planet, d);
        } else if (word == "node") {
            PlanetKey key;
            uint32_t id = 0;
            int seen = 0;
            NodeNote note;
            if (!readKey(f, key) || !(f >> id >> seen >> note.left) || !(note.left <= play::kDeposit)) continue;
            note.seen = seen != 0;
            if (note.left <= 0) note.left = -1;
            u->notes[key][id] = note;
        } else if (word == "lock") {
            size_t scale = 0;
            int category = 0;
            ScanLock l;
            if (!(f >> scale) || scale >= u->locks.size() || !readKey(f, l.key)) continue;
            if (!(f >> category >> l.lock >> l.estimate.x >> l.estimate.y >> l.estimate.z >> l.uncertainty)) continue;
            if (category < 0 || category > int(SignatureCategory::Anomaly) || l.lock < 1 || l.lock > 100) continue;
            l.category = SignatureCategory(category);
            u->locks[scale].push_back(l);
        } else if (word == "parcel") {
            ParcelRecord p;
            if (!readKey(f, p.planet) || !(f >> p.id >> p.ownerId >> p.anchorDir.x >> p.anchorDir.y >> p.anchorDir.z >> p.anchorHeightKm >> p.radiusM >> p.flags >> p.createdAt)) continue;
            if (!(std::fabs(length(p.anchorDir) - 1.0) < 1e-6) || !std::isfinite(p.anchorHeightKm) || !(p.radiusM > 0.0f && p.radiusM < 10000.0f)) continue;
            const std::string rest = restOf(f);
            const size_t bar = rest.find(" | ");
            p.title = rest.substr(0, bar);
            if (bar != std::string::npos) {
                const size_t bar2 = rest.find(" | ", bar + 3);
                if (bar2 == std::string::npos) {
                    p.ownerName = rest.substr(bar + 3);
                } else {
                    p.ownerName = rest.substr(bar + 3, bar2 - (bar + 3));
                    build::OutpostStyle st = build::OutpostStyle::Orbital;
                    if (build::parseOutpostStyle(rest.substr(bar2 + 3).c_str(), st)) p.style = uint8_t(st);
                }
            }
            u->bases[p.planet].parcels.push_back(p);
        } else if (word == "built") {
            PlanetKey key;
            StructureRecord s;
            unsigned material = 0;
            if (!readKey(f, key) || !(f >> s.id >> s.parcelId >> s.prefabId >> s.x >> s.y >> s.z >> s.yaw >> s.scale >> material >> s.colorRgba >> s.ownerId)) continue;
            if (s.prefabId >= kPrefabCount || material >= kBuiltMaterialCount) continue;
            if (!std::isfinite(s.x + s.y + s.z + s.yaw + s.scale)) continue;
            s.material = uint8_t(material);
            u->bases[key].structures.push_back(s);
        } else if (word == "quest_earth") {
            int active = 0, found = 0;
            FindEarthQuest q;
            if (!(f >> active >> found >> q.startPos.x >> q.startPos.y >> q.startPos.z >> q.jumpsTaken >> q.gatesRelit >> q.completedAt)) continue;
            if (!std::isfinite(q.startPos.x + q.startPos.y + q.startPos.z) || q.jumpsTaken < 0 || q.gatesRelit < 0) continue;
            q.active = active != 0;
            q.earthFound = found != 0;
            q.clues = std::move(u->findEarth.clues);
            u->findEarth = std::move(q);
        } else if (word == "quest_clue") {
            EarthClue cl;
            if (!readKey(f, cl.source)) continue;
            if (!(f >> cl.starPos.x >> cl.starPos.y >> cl.starPos.z >> cl.distanceToSolLy >> cl.bearingDir.x >> cl.bearingDir.y >> cl.bearingDir.z >> cl.coneHalfAngleDeg)) continue;
            if (!std::isfinite(cl.starPos.x + cl.starPos.y + cl.starPos.z + cl.distanceToSolLy + cl.bearingDir.x + cl.bearingDir.y + cl.bearingDir.z + cl.coneHalfAngleDeg)) continue;
            if (cl.distanceToSolLy < 0.0 || cl.coneHalfAngleDeg < 0.0) continue;
            cl.sourceName = restOf(f);
            bool dup = false;
            for (const EarthClue& ex : u->findEarth.clues)
                if (ex.source == cl.source) { dup = true; break; }
            if (!dup) u->findEarth.clues.push_back(std::move(cl));
        } else if (word == "trade_cargo") {
            int ci = -1, units = 0;
            int64_t basis = 0;
            if (!(f >> ci >> units >> basis) || ci < 0 || ci >= kCommodityCount || units <= 0 || basis < 0) continue;
            u->trade.cargo.units[size_t(ci)] = units;
            u->trade.cargo.costBasis[size_t(ci)] = basis;
        } else if (word == "trade_market") {
            MarketState m;
            int prof = 0;
            if (!readKey(f, m.key) || !(f >> prof >> m.outpostModules >> m.lastUpdateSec)) continue;
            if (prof < 0 || prof >= kMarketProfileCount || m.outpostModules < 0) continue;
            m.profile = MarketProfile(prof);
            bool ok = true;
            for (int ci = 0; ci < kCommodityCount; ++ci) {
                MarketCommodityState& it = m.items[size_t(ci)];
                if (!(f >> it.stock >> it.targetStock >> it.priceFactor) || it.stock < 0 || it.targetStock < 0 || !std::isfinite(it.priceFactor)) {
                    ok = false;
                    break;
                }
                it.priceFactor = std::clamp(it.priceFactor, kMinPriceFactor, kMaxPriceFactor);
            }
            if (!ok) continue;
            m.name = restOf(f);
            u->trade.markets[m.key] = std::move(m);
        }
    }
}

}  // namespace wx
