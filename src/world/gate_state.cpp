// Which gates are lit, and what was taken (world/gate_state.h).
#include "world/gate_state.h"

#include <algorithm>

#include "world/gameplay.h"

namespace wx {

bool gateLitAtStart(uint64_t seed, const PlanetKey& gate, const PlanetKey& hub) {
    if (hub.planet >= 0 && gate == hub) return true;
    // Every field on its own rather than PlanetKeyHash, whose size_t is not the same on every machine.
    const uint64_t h = hashCombine(seed, uint64_t(0x6A7E117), uint64_t(gate.galaxy.x), uint64_t(gate.galaxy.y), uint64_t(gate.galaxy.z),
                                   uint64_t(gate.star.cell.level), uint64_t(gate.star.cell.x), uint64_t(gate.star.cell.y),
                                   uint64_t(gate.star.cell.z), uint64_t(gate.star.index), uint64_t(gate.planet));
    return h % play::kOneGateLitIn == 0;
}

void WorldLedger::begin(uint64_t seed, const PlanetKey& hub) {
    seed_ = seed;
    hub_ = hub;
    gates_.clear();
    taken_.clear();
}

const GateRecord* WorldLedger::record(const PlanetKey& gate) const {
    const auto it = gates_.find(gate);
    return it == gates_.end() ? nullptr : &it->second;
}

bool WorldLedger::lit(const PlanetKey& gate) const {
    const GateRecord* r = record(gate);
    return (r && r->lit()) || gateLitAtStart(seed_, gate, hub_);
}

int WorldLedger::coresSet(const PlanetKey& gate) const {
    if (lit(gate)) return play::kCoresPerGate;
    const GateRecord* r = record(gate);
    return r ? std::clamp(r->cores, 0, play::kCoresPerGate - 1) : 0;
}

InstallResult WorldLedger::install(const PlanetKey& gate, const std::string& who, uint64_t now) {
    if (lit(gate)) return InstallResult::AlreadyLit;
    GateRecord& r = gates_[gate];
    r.gate = gate;
    if (++r.cores < play::kCoresPerGate) return InstallResult::Installed;
    r.litBy = who.empty() ? "Pilot" : who;
    r.litAt = now;
    return InstallResult::Lit;
}

bool WorldLedger::taken(const PlanetKey& planet, uint32_t resource, uint64_t now) const {
    const auto it = taken_.find({planet, resource});
    // A clock set back must not hide it for ever: a date in the future counts as just now.
    return it != taken_.end() && (now < it->second || now - it->second < play::kReturnSeconds);
}

bool WorldLedger::take(const PlanetKey& planet, uint32_t resource, uint64_t now) {
    if (taken(planet, resource, now)) return false;
    taken_[{planet, resource}] = now;
    return true;
}

void WorldLedger::put(const GateRecord& gate) { gates_[gate.gate] = gate; }

void WorldLedger::put(const TakenRecord& t) { taken_[{t.planet, t.resource}] = t.at; }

std::vector<GateRecord> WorldLedger::gates() const {
    std::vector<GateRecord> out;
    out.reserve(gates_.size());
    for (const auto& [key, r] : gates_) out.push_back(r);
    return out;
}

std::vector<TakenRecord> WorldLedger::takenNow(uint64_t now) const {
    std::vector<TakenRecord> out;
    for (const auto& [place, at] : taken_)
        if (taken(place.planet, place.resource, now)) out.push_back({place.planet, place.resource, at});
    return out;
}

std::string cleanWorldName(const std::string& typed) {
    std::string out;
    for (const char c : typed) {
        const bool letter = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-';
        if (!letter && c != ' ') continue;
        if (c == ' ' && (out.empty() || out.back() == ' ')) continue;
        if (int(out.size()) == play::kWorldNameMax) break;
        out += c;
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

}  // namespace wx
