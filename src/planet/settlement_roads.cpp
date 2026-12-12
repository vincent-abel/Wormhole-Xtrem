// The roads between neighbouring settlements (SettlementMap): which places they join, and the way each
// takes over the ground.
#include <algorithm>
#include <cmath>
#include <mutex>
#include <queue>

#include "planet/settlements.h"

namespace wx {

namespace {

constexpr double kReachKm = 14.0;        // neighbours further apart than this are not joined
constexpr double kGateReachKm = 19.0;    // the gate city's levelled ground alone reaches 6.5 km
constexpr double kApart = 0.55;          // radians between two roads that leave the same place
constexpr double kGateStreetsM = 400.0;  // a road runs this far into the gate city, whose ground covers it
constexpr double kRoadCellKm = 2.0;      // of the grid that finds the roads near a point

uint64_t packed(int64_t x, int64_t y, int64_t z) {
    const auto axis = [](int64_t v) { return uint64_t(v + (int64_t(1) << 20)) & ((uint64_t(1) << 21) - 1); };
    return (axis(x) << 42) | (axis(y) << 21) | axis(z);
}
uint64_t cellOf(const dvec3& dir, double perCell, int dx = 0, int dy = 0, int dz = 0) {
    const dvec3 p = dir * perCell;
    return packed(int64_t(std::floor(p.x)) + dx, int64_t(std::floor(p.y)) + dy, int64_t(std::floor(p.z)) + dz);
}

// How far to the side of the straight line a road may go to find its way.
double corridorM(double lengthM) { return std::clamp(0.28 * lengthM, 250.0, 2500.0); }

}  // namespace

struct SettlementMap::RoadStore {
    struct Entry {
        std::once_flag once;
        RoadPath path;
        // Spheres round stretches of it, to pass over quickly what is far from a point.
        struct Stretch {
            size_t first, last;
            dvec3 centre;
            double radius;
        };
        std::vector<Stretch> stretches;
    };
    explicit RoadStore(size_t count) : entries(count) {}
    std::vector<Entry> entries;
};

bool SettlementMap::parted(const dvec3& a, const dvec3& b) const {
    if (!water_) return false;
    const int n = std::max(1, int(std::ceil(length(b - a) * radiusKm_ / 0.2)));
    int before = 0;
    bool across = false;
    for (int k = 0; k <= n; ++k) {
        const int side = water_(normalize(a + (b - a) * (double(k) / n))).side;
        if (side != 0 && before != 0 && side != before) across = !across;
        before = side;
    }
    return across;
}

void SettlementMap::joinNeighbours() {
    linksOf_.assign(list_.size(), {});
    const double perCell = radiusKm_ / kGateReachKm;
    std::unordered_map<uint64_t, std::vector<uint32_t>> near;
    for (uint32_t i = 0; i < list_.size(); ++i) near[cellOf(list_[i].dir, perCell)].push_back(i);
    auto kmBetween = [&](uint32_t i, uint32_t j) { return length(list_[i].dir - list_[j].dir) * radiusKm_; };
    std::vector<std::vector<std::pair<double, uint32_t>>> found(list_.size());   // distance, other
    for (uint32_t i = 0; i < list_.size(); ++i) {
        for (int dx = -1; dx <= 1; ++dx)
            for (int dy = -1; dy <= 1; ++dy)
                for (int dz = -1; dz <= 1; ++dz) {
                    const auto it = near.find(cellOf(list_[i].dir, perCell, dx, dy, dz));
                    if (it == near.end()) continue;
                    for (uint32_t j : it->second)
                        if (const double km = j == i ? 1e300 : kmBetween(i, j); km < (list_[i].gate || list_[j].gate ? kGateReachKm : kReachKm)) found[i].emplace_back(km, j);
                }
        std::sort(found[i].begin(), found[i].end());
    }
    // Two places are joined when no third one is nearer to both: the roads go from neighbour to
    // neighbour, hold each group of places together and do not cross each other.
    struct Candidate {
        double km;
        uint32_t a, b;
        bool over = false;      // only to join the two banks of a river
    };
    std::vector<Candidate> candidates;
    std::vector<int> banks(list_.size(), 0);      // which side of a river near it each is on
    if (finder_)
        for (uint32_t i = 0; i < list_.size(); ++i) banks[i] = water_(list_[i].dir).side;
    for (uint32_t i = 0; i < list_.size(); ++i)
        for (const auto& [km, j] : found[i]) {
            if (j <= i) continue;
            bool between = false;
            for (const auto& [other, k] : found[i]) {
                if (other >= km) break;
                if (k != j && kmBetween(k, j) < km) {
                    between = true;
                    break;
                }
            }
            if (!between) candidates.push_back({km, i, j});
            // Two places that face each other over a river may be joined by a bridge all the same.
            else if (banks[i] * banks[j] < 0 && !list_[i].gate && !list_[j].gate) candidates.push_back({km, i, j, true});
        }
    std::sort(candidates.begin(), candidates.end(), [](const Candidate& p, const Candidate& q) { return p.over != q.over ? q.over : p.km != q.km ? p.km < q.km : (p.a != q.a ? p.a < q.a : p.b < q.b); });
    auto bearing = [&](uint32_t from, const dvec3& to) {
        dvec3 east, north;
        settlementAxes(list_[from].dir, east, north);
        const dvec3 off = to - list_[from].dir;
        return std::atan2(dot(off, north), dot(off, east));
    };
    auto roomFor = [&](const Settlement& s, double heading) {
        if (s.gate) return true;
        if (s.exitCount >= kMaxExits) return false;
        for (int k = 0; k < s.exitCount; ++k)
            if (std::fabs(std::remainder(heading - double(s.exits[k]), 2.0 * kPi)) < kApart) return false;
        return true;
    };
    for (const Candidate& c : height_ ? candidates : std::vector<Candidate>{}) {
        Settlement &a = list_[c.a], &b = list_[c.b];
        double toB = bearing(c.a, b.dir), toA = bearing(c.b, a.dir);
        if (!roomFor(a, toB) || !roomFor(b, toA)) continue;
        if (sea_) {
            // No road over an arm of the sea.
            int wet = 0;
            for (int k = 1; k <= 8; ++k) wet += height_(normalize(a.dir + (b.dir - a.dir) * (k / 9.0)), 8) < 0.0;
            if (wet > 2) continue;
        }
        // Whether the way from one point to another would cross a road already chosen.
        auto crosses = [&](const dvec3& from, const dvec3& to) {
            const dvec3 plane = cross(from, to);
            for (const RoadLink& l : links_) {
                if (l.a == c.a || l.a == c.b || l.b == c.a || l.b == c.b) continue;
                const dvec3 &p = list_[l.a].dir, &q = list_[l.b].dir;
                if (dot(p - from, p - from) * radiusKm_ * radiusKm_ > 4.0 * kGateReachKm * kGateReachKm) continue;
                const dvec3 other = cross(p, q);
                if (dot(plane, p) * dot(plane, q) < 0 && dot(other, from) * dot(other, to) < 0) return true;
            }
            return false;
        };
        RoadLink link;
        const bool apart = parted(a.dir, b.dir);
        if (c.over && !apart) continue;
        if (apart) {
            // Over a river only by a bridge, of which there are so many.
            if (!finder_ || bridges_.size() >= kMostBridges) continue;
            const SettlementKind least = std::min(a.gate ? b.kind : a.kind, b.gate ? a.kind : b.kind);
            Bridge bridge;
            if (!finder_(a.dir, b.dir, 0.8 * corridorM(c.km * 1000.0) / 1000.0, roadHalfWidthM(least) + 0.9, bridge)) continue;
            bool crowded = false;
            for (const Bridge& other : bridges_) crowded = crowded || length(other.a - bridge.a) * radiusKm_ < kBridgesApartKm;
            if (crowded || parted(a.dir, bridge.a) || parted(b.dir, bridge.b) || crosses(a.dir, bridge.a) || crosses(bridge.a, bridge.b) || crosses(bridge.b, b.dir)) continue;
            toB = bearing(c.a, bridge.a);
            toA = bearing(c.b, bridge.b);
            if (!roomFor(a, toB) || !roomFor(b, toA)) continue;
            link.bridge = int(bridges_.size());
            bridges_.push_back(bridge);
        }
        link.a = c.a;
        link.b = c.b;
        if (!a.gate) link.exitA = a.exitCount, a.exits[a.exitCount++] = float(toB);
        if (!b.gate) link.exitB = b.exitCount, b.exits[b.exitCount++] = float(toA);
        const uint32_t index = uint32_t(links_.size());
        linksOf_[c.a].push_back(index);
        linksOf_[c.b].push_back(index);
        links_.push_back(link);
        // Every cell its corridor may cross, on both sides of its bridge.
        const double cell = radiusKm_ / kRoadCellKm;
        std::vector<uint64_t> cells;
        auto corridor = [&](const dvec3& from, const dvec3& to) {
            const double km = length(to - from) * radiusKm_;
            const int reach = int(std::ceil((corridorM(km * 1000.0) / 1000.0 + 0.1) / kRoadCellKm)), steps = int(std::ceil(km / kRoadCellKm)) + 1;
            for (int k = 0; k <= steps; ++k) {
                const dvec3 d = normalize(from + (to - from) * (double(k) / steps));
                for (int dx = -reach; dx <= reach; ++dx)
                    for (int dy = -reach; dy <= reach; ++dy)
                        for (int dz = -reach; dz <= reach; ++dz) {
                            // Only those that meet the ground.
                            const dvec3 p = d * cell;
                            const dvec3 middle((std::floor(p.x) + dx + 0.5), (std::floor(p.y) + dy + 0.5), (std::floor(p.z) + dz + 0.5));
                            if (std::fabs(length(middle) - cell) < 0.9) cells.push_back(cellOf(d, cell, dx, dy, dz));
                        }
            }
        };
        if (link.bridge < 0) {
            corridor(a.dir, b.dir);
        } else {
            corridor(a.dir, bridges_.back().a);
            corridor(bridges_.back().a, bridges_.back().b);
            corridor(bridges_.back().b, b.dir);
        }
        std::sort(cells.begin(), cells.end());
        cells.erase(std::unique(cells.begin(), cells.end()), cells.end());
        for (uint64_t key : cells) roadGrid_[key].push_back(index);
    }
    for (Settlement& s : list_) {
        if (s.gate) continue;
        s.joined = s.exitCount;
        // At least two ways out of each: a track into its fields where no neighbour is near.
        const uint32_t seed = groundSeed(s.seed);
        if (s.exitCount == 0) s.exits[s.exitCount++] = float(double(groundUnit(groundHash(seed ^ 0xE1u))) * 2.0 * kPi - kPi);
        if (s.exitCount == 1) s.exits[s.exitCount++] = float(std::remainder(double(s.exits[0]) + kPi + (double(groundUnit(groundHash(seed ^ 0xE2u))) - 0.5), 2.0 * kPi));
    }
    store_ = std::make_shared<RoadStore>(links_.size());
}

void SettlementMap::layRoad(size_t index, RoadPath& out) const {
    const RoadLink& link = links_[index];
    const Settlement &a = list_[link.a], &b = list_[link.b];
    const double radiusM = radiusKm_ * 1000.0;
    // A road takes the width of the larger place's roads near it, and of the smaller one's near that.
    const SettlementKind least = std::min(a.gate ? b.kind : a.kind, b.gate ? a.kind : b.kind);
    out.halfWidthA = a.gate ? roadHalfWidthM(least) : roadHalfWidthM(a.kind);
    out.halfWidthB = b.gate ? roadHalfWidthM(least) : roadHalfWidthM(b.kind);

    // Where it leaves each place: along the last metres of the road through its fields, or, at the gate
    // city, from inside its streets.
    auto leaving = [&](const Settlement& s, int exit, const dvec3& other) {
        std::vector<dvec3> way;
        dvec3 east, north;
        settlementAxes(s.dir, east, north);
        auto at = [&](double x, double z) { return normalize(s.dir + (east * x + north * z) / radiusM); };
        if (exit < 0) {
            const dvec3 off = other - s.dir;
            const double heading = std::atan2(dot(off, north), dot(off, east));
            for (double t = kGateStreetsM; t < double(s.radiusM) + 200.0; t += 200.0) way.push_back(at(t * std::cos(heading), t * std::sin(heading)));
            return way;
        }
        const double c = std::cos(double(s.exits[exit])), sn = std::sin(double(s.exits[exit])), edge = fieldsRadiusM(s.kind);
        for (double t = edge - 45.0; t <= edge + 1e-6; t += 15.0) {
            const double off = roadOffsetM(groundSeed(s.seed), exit, t);
            way.push_back(at(t * c - off * sn, t * sn + off * c));
        }
        return way;
    };
    const Bridge* bridge = link.bridge >= 0 ? &bridges_[size_t(link.bridge)] : nullptr;
    const std::vector<dvec3> first = leaving(a, link.exitA, bridge ? bridge->a : b.dir);
    std::vector<dvec3> last = leaving(b, link.exitB, bridge ? bridge->b : a.dir);
    std::reverse(last.begin(), last.end());
    const dvec3 outward = normalize(first.back() - first[first.size() - 2]), inward = normalize(last.front() - last[1]);

    // Between two points, the cheapest way over a grid laid along the straight line: each stretch costs its
    // length, more where it climbs, far more through water, houses or the fields of others.
    // It leaves the first along `leaves` and comes to the other against `comes`.
    auto layWay = [&](const dvec3& from, const dvec3& leaves, const dvec3& to, const dvec3& comes) {
        const dvec3 along0 = to - from, up = normalize(from + to);
        const double lengthM = length(along0) * radiusM;
        const dvec3 along = normalize(along0 - up * dot(along0, up)), side = cross(up, along);
        const double step = std::clamp(lengthM / 50.0, 45.0, 400.0);
        const int n = std::max(1, int(std::lround(lengthM / step)));
        const double stepA = lengthM / n;
        const int half = std::max(2, int(corridorM(lengthM) / step)), across = 2 * half + 1, count = (n + 1) * across;
        std::vector<dvec3> dirs(static_cast<size_t>(count));
        std::vector<double> heights(size_t(count), 1e300), burden(size_t(count), 1.0), cost(size_t(count), 1e300);
        std::vector<int> back(size_t(count), -1);
        auto visit = [&](int node) {
            const size_t k = size_t(node);
            if (heights[k] < 1e299) return;
            const double u = double(node / across) / n, v = (node % across - half) * step / radiusM;
            dirs[k] = normalize(from + along0 * u + side * v);
            heights[k] = levelled(dirs[k], 16);
            if (sea_ && heights[k] < 0.004) burden[k] = 40.0;
            // A river narrower than the steps of the grid would be stepped over.
            if (water_ && water_(dirs[k]).bankKm < step * 0.0012) burden[k] = 40.0;
            if (const auto it = grid_.find(cellKey(dirs[k])); it != grid_.end())
                for (uint32_t other : it->second) {
                    const Settlement& s = list_[other];
                    const double m = length(dirs[k] - s.dir) * radiusM;
                    if (m < builtGroundM(double(s.radiusM)) * 1.2) burden[k] = std::max(burden[k], 40.0);
                    else if (m < fieldsRadiusM(s.kind) * 0.97) burden[k] = std::max(burden[k], 4.0);
                }
        };
        const int start = half, goal = n * across + half;
        using Item = std::pair<double, int>;
        std::priority_queue<Item, std::vector<Item>, std::greater<Item>> open;
        cost[size_t(start)] = 0;
        visit(start);
        open.emplace(lengthM, start);
        static const int kMoves[16][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}, {1, 1}, {1, -1}, {-1, 1}, {-1, -1}, {2, 1}, {2, -1}, {-2, 1}, {-2, -1}, {1, 2}, {1, -2}, {-1, 2}, {-1, -2}};
        auto ahead = [&](int node) { return std::hypot((n - node / across) * stepA, (node % across - half) * step); };
        while (!open.empty()) {
            const auto [estimate, node] = open.top();
            open.pop();
            if (node == goal) break;
            if (estimate > cost[size_t(node)] + ahead(node) + 1e-6) continue;
            const int i = node / across, j = node % across;
            for (const auto& move : kMoves) {
                const int i2 = i + move[0], j2 = j + move[1];
                if (i2 < 0 || i2 > n || j2 < 0 || j2 >= across) continue;
                const int next = i2 * across + j2;
                visit(next);
                const double m = std::hypot(move[0] * stepA, move[1] * step);
                const double grade = std::fabs(heights[size_t(next)] - heights[size_t(node)]) * 1000.0 / m;
                const double total = cost[size_t(node)] + m * (1.0 + std::min((grade / 0.05) * (grade / 0.05), 60.0)) * std::max(burden[size_t(node)], burden[size_t(next)]);
                if (total < cost[size_t(next)] - 1e-9) {
                    cost[size_t(next)] = total;
                    back[size_t(next)] = node;
                    open.emplace(total + ahead(next), next);
                }
            }
        }
        std::vector<dvec3> middle;
        for (int node = back[size_t(goal)]; node >= 0 && node != start; node = back[size_t(node)]) middle.push_back(dirs[size_t(node)]);
        std::reverse(middle.begin(), middle.end());

        // It goes on a little the way it leaves each place, so that it bends off instead of breaking; then
        // the corners are cut three times over (Chaikin), the ends kept.
        const double lead = std::min(110.0, lengthM * 0.12) / radiusM;
        std::vector<dvec3> way;
        way.push_back(from);
        way.push_back(from + leaves * (lead * 0.5));
        way.push_back(from + leaves * lead);
        way.insert(way.end(), middle.begin(), middle.end());
        way.push_back(to + comes * lead);
        way.push_back(to + comes * (lead * 0.5));
        way.push_back(to);
        for (int pass = 0; pass < 3; ++pass) {
            std::vector<dvec3> soft;
            soft.push_back(way.front());
            for (size_t k = 0; k + 1 < way.size(); ++k) {
                soft.push_back(way[k] * 0.75 + way[k + 1] * 0.25);
                soft.push_back(way[k] * 0.25 + way[k + 1] * 0.75);
            }
            soft.push_back(way.back());
            way = std::move(soft);
        }
        return way;
    };
    // Even steps, each on the ground as it is at its finest, or on the deck of the bridge.
    auto add = [&](const dvec3& p) {
        const dvec3 d = normalize(p);
        out.points.push_back({d, levelled(d, 24), false});
    };
    auto lay = [&](const std::vector<dvec3>& whole) {
        add(whole.front());
        double carried = 0;
        for (size_t k = 0; k + 1 < whole.size(); ++k) {
            const double m = length(whole[k + 1] - whole[k]) * radiusM;
            double t = kRoadStepM - carried;
            for (; t < m; t += kRoadStepM) add(whole[k] + (whole[k + 1] - whole[k]) * (t / m));
            carried = m - (t - kRoadStepM);
        }
        if (carried > 1.0) add(whole.back());
    };
    std::vector<dvec3> whole(first.begin(), first.end() - 1);
    const std::vector<dvec3> way = bridge ? layWay(first.back(), outward, bridge->a, normalize(bridge->a - bridge->b)) : layWay(first.back(), outward, last.front(), inward);
    whole.insert(whole.end(), way.begin(), way.end());
    if (bridge) {
        lay(whole);
        const int steps = int(std::ceil(bridge->length / (0.5 * kRoadStepM)));
        for (int k = 1; k < steps; ++k) {
            const double t = double(k) / steps;
            out.points.push_back({normalize(bridge->a + (bridge->b - bridge->a) * t), bridge->waterKm + (bridge->deckAt(t * bridge->length) - 0.25) / 1000.0, true});
        }
        whole = layWay(bridge->b, normalize(bridge->b - bridge->a), last.front(), inward);
    }
    whole.insert(whole.end(), last.begin() + 1, last.end());
    lay(whole);
}

const RoadPath& SettlementMap::road(size_t link) const {
    RoadStore::Entry& e = store_->entries[link];
    std::call_once(e.once, [&] {
        layRoad(link, e.path);
        constexpr size_t kPoints = 16;
        for (size_t first = 0; first + 1 < e.path.points.size(); first += kPoints) {
            RoadStore::Entry::Stretch s;
            s.first = first;
            s.last = std::min(first + kPoints, e.path.points.size() - 1);
            s.centre = (e.path.points[s.first].dir + e.path.points[s.last].dir) * 0.5;
            s.radius = 0;
            for (size_t k = s.first; k <= s.last; ++k) s.radius = std::max(s.radius, length(e.path.points[k].dir - s.centre));
            e.stretches.push_back(s);
        }
    });
    return e.path;
}

double SettlementMap::countryRoadM(const dvec3& dir) const {
    const auto it = roadGrid_.find(cellOf(dir, radiusKm_ / kRoadCellKm));
    if (it == roadGrid_.end()) return 1e9;
    const double radiusM = radiusKm_ * 1000.0;
    double best = 1e9;
    for (uint32_t link : it->second) {
        const RoadPath& path = road(link);
        for (const RoadStore::Entry::Stretch& s : store_->entries[link].stretches) {
            if (length(dir - s.centre) > s.radius + 40.0 / radiusM) continue;
            for (size_t k = s.first; k < s.last; ++k) {
                const dvec3 p = path.points[k].dir, d = path.points[k + 1].dir - p;
                const double t = std::clamp(dot(dir - p, d) / std::max(dot(d, d), 1e-30), 0.0, 1.0);
                const double half = lerp(path.halfWidthA, path.halfWidthB, double(k) / double(path.points.size()));
                best = std::min(best, length(dir - p - d * t) * radiusM - half);
            }
        }
    }
    return best;
}

}  // namespace wx
