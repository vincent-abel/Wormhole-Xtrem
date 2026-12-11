// Picking up cores and mining deposits (game/gathering.h).
#include "game/gathering.h"

#include <algorithm>
#include <cmath>

#include "core/format.h"
#include "world/gameplay.h"
#include "world/gate_state.h"

namespace wx {

namespace {

constexpr double kSeeM = 400.0;            // nearer than this a node is seen
constexpr double kClusterM = 400.0;        // nodes of a kind this near to each other are one cluster
constexpr double kEachM = 700.0;           // nearer than this to a cluster, each of its nodes is marked
constexpr double kMarkRadii = 40.0;        // no markers further than this from the planet's centre, in radii
constexpr double kHorizonSlackKm = 0.05;   // of the relief: the planet hides what lies this far under the straight line
constexpr double kSolidShare = 0.85;        // of the radius of a node: its edge is stones a walker steps over
constexpr double kSolidHeights = 1.6;       // how tall a node is, in radii, with some room
constexpr double kNothing = 1e-6;          // units

// How far what lies on the ground is from feet on the same ground. A step up or down does not count.
double distanceM(const dvec3& feetKm, const GroundNode& n) {
    const dvec3 d = (feetKm - n.atKm()) * 1000.0;
    const double up = dot(d, n.spot.dir);
    return std::hypot(length(d - n.spot.dir * up), std::max(0.0, std::fabs(up) - 1.5));
}

// Whether the planet stands between two points given from its centre.
bool hidden(const dvec3& eye, const dvec3& at) {
    const dvec3 way = at - eye;
    const double along = clampd(-dot(eye, way) / std::max(dot(way, way), 1e-18), 0.0, 1.0);
    return length(eye + way * along) < std::min(length(eye), length(at)) - kHorizonSlackKm;
}

}  // namespace

double nodeSizeM(const ResourceNode& n) {
    switch (n.kind) {
        case ResourceKind::Core: return 0.45;
        case ResourceKind::Deposit: return 0.6 + 0.4 * double(n.look % 1000u) / 999.0;    // 1.2 to 2 m across
        case ResourceKind::Debris: return 1.2;
    }
    return 0.5;
}

void Gathering::update(double dt, const GatherSituation& at) {
    follow(at);
    look(at);
    mine(dt, at);
}

// The nodes of the system the ship is in, worked out once on entering it.
void Gathering::follow(const GatherSituation& at) {
    if (!at.rules || !at.system) {
        following_ = false;
        nodes_.clear();
        left_.clear();
        mining_ = false;
        return;
    }
    if (following_ && seed_ == at.seed && galaxy_ == at.galaxy && system_ == at.system->id && hub_ == at.hub) return;
    following_ = true;
    seed_ = at.seed;
    galaxy_ = at.galaxy;
    system_ = at.system->id;
    hub_ = at.hub;
    nodes_.clear();
    mining_ = false;
    bool lit = false;
    for (const Planet& p : at.system->planets)
        if (p.gate) lit = gateLitAtStart(seed_, {galaxy_, system_, p.index}, hub_);
    for (const ResourceNode& node : systemResources(*at.system, galaxy_, hub_, lit)) {
        GroundNode n;
        n.node = node;
        n.sizeM = nodeSizeM(node);
        n.spot = host_.stand(node, n.sizeM);
        n.cluster = int(nodes_.size());
        for (const GroundNode& o : nodes_)
            if (o.node.planet == node.planet && o.node.kind == node.kind && length(o.atKm() - n.atKm()) * 1000.0 < kClusterM) {
                n.cluster = o.cluster;
                break;
            }
        nodes_.push_back(n);
    }
}

void Gathering::look(const GatherSituation& at) {
    left_.clear();
    for (GroundNode& n : nodes_) {
        const PlanetKey world = worldOf(n);
        NodeNote& note = host_.notes()[world][n.node.id];
        n.gone = host_.taken(world, n.node.id, at.now);
        if (n.gone) note.left = -1;             // whole again when it comes back
        n.left = note.left >= 0 ? note.left : play::kDeposit;
        if (n.node.planet == at.nearPlanet && !note.seen && length(at.pilotKm - n.atKm()) * 1000.0 < kSeeM) {
            note.seen = true;
            host_.holdChanged();
        }
        n.seen = note.seen;
        n.located = n.seen || host_.probed(world, n.node.core());
        if (n.gone) continue;
        auto r = std::find_if(left_.begin(), left_.end(), [&](const WorldResources& w) { return w.planet == n.node.planet; });
        if (r == left_.end()) r = left_.insert(left_.end(), WorldResources{n.node.planet, 0, 0});
        ++(n.node.core() ? r->cores : r->minerals);
    }
}

// The nearest node in reach, unless the ship or the console is nearer.
int Gathering::usable(const GatherSituation& at) const {
    if (!at.handsFree) return -1;
    int best = -1;
    double nearest = std::min(play::kReachM, at.otherM);
    for (size_t i = 0; i < nodes_.size(); ++i) {
        const GroundNode& n = nodes_[i];
        if (n.gone || n.node.planet != at.nearPlanet) continue;
        const double d = std::max(0.0, distanceM(at.pilotKm, n) - n.sizeM);
        if (d > nearest) continue;
        nearest = d;
        best = int(i);
    }
    return best;
}

dvec3 Gathering::pushWalkerOut(const dvec3& feetKm, int planet, double radiusM) const {
    dvec3 feet = feetKm;
    for (const GroundNode& n : nodes_) {
        if (n.gone || n.node.planet != planet) continue;
        const dvec3 off = (feet - n.atKm()) * 1000.0;
        const double up = dot(off, n.spot.dir), keep = kSolidShare * n.sizeM + radiusM;
        if (std::fabs(up) > kSolidHeights * n.sizeM) continue;      // he passes above
        const dvec3 flat = off - n.spot.dir * up;
        const double away = length(flat);
        if (away >= keep) continue;
        // In the very middle no side is nearer than another: any will do.
        const dvec3 out = away > 1e-3 ? flat / away : normalize(cross(n.spot.dir, std::fabs(n.spot.dir.y) < 0.9 ? dvec3(0, 1, 0) : dvec3(1, 0, 0)));
        feet += out * ((keep - away) / 1000.0);
    }
    return feet;
}

bool Gathering::interact(const GatherSituation& at) {
    const int i = usable(at);
    if (i < 0) return false;
    GroundNode& n = nodes_[size_t(i)];
    Hold& hold = host_.hold();
    if (n.node.core()) {
        if (hold.cores >= play::kCoresHeld) {
            host_.notify(fmt("The hold is full: it takes %d energy cores", play::kCoresHeld));
            return true;
        }
        n.gone = true;
        ++hold.cores;
        host_.take(worldOf(n), n.node.id);
        host_.holdChanged();
        host_.sound(Sound::Target);
        host_.notify(fmt("Energy core picked up  -  %d of %d in the hold", hold.cores, play::kCoresHeld));
        return true;
    }
    if (hold.materials >= play::kMaterialsHeld - kNothing) {
        host_.notify(fmt("The hold is full: it takes %.0f units of materials", play::kMaterialsHeld));
        return true;
    }
    mining_ = true;
    mined_ = 0;
    host_.sound(Sound::Step);
    return true;
}

void Gathering::mine(double dt, const GatherSituation& at) {
    if (!at.holding) mining_ = false;
    if (!mining_) return;
    const int i = usable(at);
    if (i < 0 || nodes_[size_t(i)].node.core()) return;      // out of reach: it goes on if he comes back, the key still down
    GroundNode& n = nodes_[size_t(i)];
    Hold& hold = host_.hold();
    const double units = std::max(0.0, std::min({play::kMinePerS * dt, n.left, play::kMaterialsHeld - hold.materials}));
    hold.materials += units;
    n.left -= units;
    host_.notes()[worldOf(n)][n.node.id].left = n.left;
    if (units > 0) host_.holdChanged();
    mined_ += units;
    if (mined_ >= 1.0) {
        mined_ -= 1.0;
        host_.sound(Sound::Step);
    }
    if (n.left <= kNothing) {
        n.gone = true;
        host_.notes()[worldOf(n)][n.node.id].left = -1;       // whole again when it comes back
        host_.take(worldOf(n), n.node.id);
        host_.sound(Sound::Target);
        host_.notify(fmt("Nothing is left here  -  %.0f units of materials in the hold", hold.materials));
    }
    if (hold.materials >= play::kMaterialsHeld - kNothing) {
        hold.materials = play::kMaterialsHeld;
        mining_ = false;
        host_.notify(fmt("The hold is full: it takes %.0f units of materials", play::kMaterialsHeld));
    }
}

std::string Gathering::prompt(const GatherSituation& at) const {
    const int i = usable(at);
    if (i < 0) return {};
    const GroundNode& n = nodes_[size_t(i)];
    const std::string key = host_.keyName(Action::Interact);
    if (n.node.core()) return key + ": pick up the energy core";
    return "Hold " + key + (n.node.kind == ResourceKind::Debris ? ": salvage" : ": mine") + fmt(" (%d left)", int(std::ceil(n.left - kNothing)));
}

std::vector<GroundMarker> Gathering::markers(const GatherSituation& at) const {
    std::vector<GroundMarker> out;
    if (!at.system || at.nearPlanet < 0 || at.nearPlanet >= int(at.system->planets.size())) return out;
    if (length(at.pilotKm) > kMarkRadii * at.system->planets[size_t(at.nearPlanet)].radiusKm) return out;
    for (size_t first = 0; first < nodes_.size(); ++first) {
        // Each cluster once, from its first node.
        if (nodes_[first].node.planet != at.nearPlanet || nodes_[first].cluster != int(first)) continue;
        GroundMarker all;
        all.kind = nodes_[first].node.kind;
        all.count = 0;
        std::vector<GroundMarker> each;
        for (size_t i = first; i < nodes_.size(); ++i) {
            const GroundNode& n = nodes_[i];
            if (n.cluster != int(first) || n.gone || !n.located) continue;
            all.atKm += n.atKm();
            ++all.count;
            each.push_back({n.node.kind, n.atKm(), 1, length(at.pilotKm - n.atKm()) * 1000.0});
        }
        if (all.count == 0) continue;
        all.atKm = all.atKm / double(all.count);
        all.distanceM = length(at.pilotKm - all.atKm) * 1000.0;
        if (all.distanceM < kEachM) out.insert(out.end(), each.begin(), each.end());
        else out.push_back(all);
    }
    std::erase_if(out, [&](const GroundMarker& m) { return hidden(at.pilotKm, m.atKm); });
    std::sort(out.begin(), out.end(), [](const GroundMarker& a, const GroundMarker& b) { return a.distanceM < b.distanceM; });
    return out;
}

}  // namespace wx
