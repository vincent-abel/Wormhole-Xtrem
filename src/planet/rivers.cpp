#include "planet/rivers.h"

#include <algorithm>
#include <cmath>
#include <unordered_map>

#include "core/hash.h"

namespace wx {

namespace {

constexpr double kCellKm = 24.0;          // of the grid that finds the stretches of river near a point
constexpr double kRiseKm = 0.15;          // ground that rises less than this on the way down is cut through
constexpr double kSteepest = 0.015;       // a river falls by this at most over a length
constexpr double kHeadKm = 6.0;           // length over which the valley opens above a spring
constexpr double kEndLakeKm = 4.5;        // the last water is level over this far from its end

double square(double x) { return x * x; }
uint64_t cellKey(const dvec3& p) {
    const auto axis = [](double v) { return uint64_t(int64_t(std::floor(v)) + (int64_t(1) << 20)) & ((uint64_t(1) << 21) - 1); };
    return (axis(p.x) << 42) | (axis(p.y) << 21) | axis(p.z);
}

// Half the width of a river that far below its spring.
double halfWidthKm(double km) { return std::min(0.02 + 0.0125 * std::sqrt(std::max(km, 0.0)), 0.16); }

// Follows the lines on which the field is zero.
class Tracer {
public:
    Tracer(double radiusKm, const RiverMap::Distance& distance, const RiverMap::Ground& ground)
        : radius_(radiusKm), step_(std::min(2.4, radiusKm / 2500.0)), distance_(distance), ground_(ground) {}

    struct Line {
        std::vector<dvec3> dirs;
        std::vector<RiverGround> ground;
        bool closed = false;
    };

    // The line through a point near one; false when there is none or when it is known already.
    bool follow(dvec3 at, Line& line) {
        dvec3 slope;
        if (!settle(at, slope) || known(at)) return false;
        const RiverGround here = ground_(at);
        if (!here.flows || here.sea) return false;
        line = {};
        Line back;
        line_ = steps_;
        line.closed = walk(at, slope, here, 1.0, line);
        if (!line.closed) walk(at, slope, here, -1.0, back);
        std::reverse(back.dirs.begin(), back.dirs.end());
        std::reverse(back.ground.begin(), back.ground.end());
        back.dirs.push_back(at);
        back.ground.push_back(here);
        line.dirs.insert(line.dirs.begin(), back.dirs.begin(), back.dirs.end());
        line.ground.insert(line.ground.begin(), back.ground.begin(), back.ground.end());
        return true;
    }

private:
    uint64_t cellOf(const dvec3& at) const { return cellKey(at * (radius_ / step_)); }
    bool known(const dvec3& at) const {
        const dvec3 p = at * (radius_ / step_);
        for (int dx = -1; dx <= 1; ++dx)
            for (int dy = -1; dy <= 1; ++dy)
                for (int dz = -1; dz <= 1; ++dz)
                    if (seen_.count(cellKey(p + dvec3(dx, dy, dz)))) return true;
        return false;
    }
    // Moves a point onto the line near it; `slope` takes how the distance grows there, per km.
    bool settle(dvec3& at, dvec3& slope) const {
        for (int pass = 0; pass < 4; ++pass) {
            const double value = distance_(at, &slope), steep = length(slope);
            if (steep < 0.05) return false;
            const double off = value / steep;
            at = normalize(at - slope * (std::clamp(off, -step_, step_) / (steep * radius_)));
            if (std::fabs(off) < 0.4 * step_) return true;
        }
        return false;
    }
    // Follows the line one way until it leaves the land or the country of the rivers, and a little past
    // that, where the valley fades. True when it came back to where it started.
    bool walk(dvec3 at, dvec3 slope, const RiverGround& here, double way, Line& out) {
        const dvec3 start = at;
        const int past = int(std::ceil(kHeadKm / step_));
        int beyond = 0, met = 0;
        bool wasSea = here.sea;
        seen_.emplace(cellOf(at), ++steps_);
        for (int n = 0; n < 6000 && beyond < past; ++n) {
            const dvec3 from = at, along = normalize(cross(at, slope)) * way;
            at = normalize(at + along * (step_ / radius_));
            if (!settle(at, slope) || dot(at - from, along) <= 0) return false;
            if (n > 4 && length(at - start) * radius_ < 1.1 * step_) return true;
            // Two lines may all but touch: no river keeps to both. It ends where it would go on along another
            // or round itself for ever.
            ++steps_;
            bool taken = false, again = false;
            const dvec3 cell = at * (radius_ / step_);
            for (const uint64_t key : {cellKey(cell), cellKey(cell + dvec3(0.5, 0.5, 0.5)) ^ (uint64_t(1) << 63)}) {
                const auto before = seen_.emplace(key, steps_);
                if (before.second) continue;
                if (before.first->second <= line_) taken = true;
                else if (before.first->second + 4 < steps_) again = true;
                else before.first->second = steps_;
            }
            met = taken || again ? met + 1 : 0;
            if (met > 6) return false;
            RiverGround g = ground_(at);
            g.taken = taken || again;
            if (!g.flows && !g.sea && wasSea) return false;
            wasSea = g.sea;
            if (beyond > 0 || !g.flows || g.sea) ++beyond;
            out.dirs.push_back(at);
            out.ground.push_back(g);
            if (g.sea && beyond > 2) return false;
        }
        return false;
    }

    double radius_, step_;
    const RiverMap::Distance& distance_;
    const RiverMap::Ground& ground_;
    std::unordered_map<uint64_t, uint32_t> seen_;      // the cells the lines go through, and at which step
    uint32_t steps_ = 0, line_ = 0;                   // line_: the last step of the lines before this one
};

}  // namespace

RiverMap::RiverMap(double radiusKm, const Distance& distance, const Ground& ground) : radiusKm_(radiusKm) {
    // A net of points over the planet: between two of them on either side of a line there is one to follow.
    const int n = 110;
    Tracer tracer(radiusKm, distance, ground);
    Tracer::Line line;
    std::vector<dvec3> dirs(size_t((n + 1) * (n + 1)));
    std::vector<double> value(dirs.size());
    for (int face = 0; face < 6; ++face) {
        for (int j = 0; j <= n; ++j)
            for (int i = 0; i <= n; ++i) {
                const double a = std::tan((2.0 * i / n - 1.0) * kPi / 4.0), b = std::tan((2.0 * j / n - 1.0) * kPi / 4.0);
                const double s = face & 1 ? -1.0 : 1.0;
                const dvec3 d = face / 2 == 0 ? dvec3(s, a, b) : face / 2 == 1 ? dvec3(a, s, b) : dvec3(a, b, s);
                const size_t k = size_t(j * (n + 1) + i);
                dirs[k] = normalize(d);
                value[k] = distance(dirs[k], nullptr);
            }
        for (int j = 0; j <= n; ++j)
            for (int i = 0; i <= n; ++i) {
                const size_t k = size_t(j * (n + 1) + i);
                for (const size_t other : {i < n ? k + 1 : k, j < n ? k + size_t(n + 1) : k}) {
                    if ((value[k] < 0) == (value[other] < 0)) continue;
                    // Nearer to the line by halves.
                    dvec3 low = dirs[k], high = dirs[other];
                    if (!ground(normalize(low + high)).flows) continue;
                    for (int pass = 0; pass < 7; ++pass) {
                        const dvec3 middle = normalize(low + high);
                        ((distance(middle, nullptr) < 0) == (value[k] < 0) ? low : high) = middle;
                    }
                    if (tracer.follow(normalize(low + high), line)) addLine(line.dirs, line.ground, line.closed);
                }
            }
    }
    index();
}

// Cuts a line into rivers: one starts on each side of every height along it and runs down to the next low.
void RiverMap::addLine(const std::vector<dvec3>& lineDirs, const std::vector<RiverGround>& lineGround, bool closed) {
    std::vector<dvec3> dirs = lineDirs;
    std::vector<RiverGround> ground = lineGround;
    if (dirs.size() < 4) return;
    if (closed) {
        // Cut open at its highest point.
        size_t top = 0;
        for (size_t i = 0; i < ground.size(); ++i)
            if (ground[i].levelKm > ground[top].levelKm) top = i;
        std::rotate(dirs.begin(), dirs.begin() + ptrdiff_t(top), dirs.end());
        std::rotate(ground.begin(), ground.begin() + ptrdiff_t(top), ground.end());
        dirs.push_back(dirs.front());
        ground.push_back(ground.front());
    }
    // The heights and the lows that differ by more than a river can cut through, in turn.
    const size_t n = ground.size();
    std::vector<size_t> turns;
    size_t high = 0, low = 0;
    int way = 0;
    for (size_t i = 1; i < n; ++i) {
        const double level = ground[i].levelKm;
        if (level > ground[high].levelKm) high = i;
        if (level < ground[low].levelKm) low = i;
        if (way >= 0 && level < ground[high].levelKm - kRiseKm) {
            turns.push_back(high);
            way = -1;
            low = i;
        } else if (way <= 0 && level > ground[low].levelKm + kRiseKm) {
            turns.push_back(low);
            way = 1;
            high = i;
        }
    }
    if (turns.empty()) {
        // All of it nearly level: one river from the higher end to the lower.
        if (ground.front().levelKm >= ground.back().levelKm) addRiver(dirs, ground, 0, n - 1);
        else addRiver(dirs, ground, n - 1, 0);
        return;
    }
    turns.push_back(way < 0 ? low : high);
    if (turns.front() != 0) turns.insert(turns.begin(), 0);
    if (turns.back() != n - 1) turns.push_back(n - 1);
    for (size_t k = 0; k + 1 < turns.size(); ++k) {
        size_t a = turns[k], b = turns[k + 1];
        if (a == b) continue;
        if (ground[a].levelKm < ground[b].levelKm) std::swap(a, b);
        addRiver(dirs, ground, a, b);
    }
}

void RiverMap::addRiver(const std::vector<dvec3>& dirs, const std::vector<RiverGround>& ground, size_t spring, size_t end) {
    const ptrdiff_t step = end > spring ? 1 : -1;
    std::vector<RiverPoint> p;
    std::vector<double> level, along;
    std::vector<uint8_t> lake;
    double km = 0;
    bool sea = false;
    for (size_t i = spring;; i += size_t(step)) {
        if (!p.empty()) km += length(dirs[i] - p.back().dir) * radiusKm_;
        RiverPoint q;
        q.dir = dirs[i];
        p.push_back(q);
        level.push_back(std::max(ground[i].levelKm, 0.0));
        lake.push_back(ground[i].lake > 0.05);
        along.push_back(km);
        sea = ground[i].sea;
        if (ground[i].taken) return;
        if (i == end) break;
    }
    // A lake at the edge of the country of the rivers lies inside it, and its valley closes past it.
    const size_t n = p.size();
    size_t last = n - 1;
    if (!sea)
        for (size_t i = end; last > 0 && !ground[i].flows; i -= size_t(step)) --last;
    const double endKm = along[last];
    if (endKm < kShortestKm) return;
    // The water never rises on the way down, stands level in the lakes, and falls nowhere too fast.
    for (int pass = 0; pass < 6; ++pass) {
        const double least = *std::min_element(level.begin(), level.end());
        for (size_t i = 0; i < n; ++i)
            if (!sea && endKm - along[i] < kEndLakeKm) level[i] = least;
        for (size_t i = 0; i < n;) {
            size_t j = i;
            while (j < n && lake[j]) ++j;
            if (j > i) {
                // With a little of the river on both sides of it.
                const size_t from = i > 1 ? i - 2 : 0, to = std::min(j + 1, n - 1);
                double lowest = 1e9;
                for (size_t k = from; k <= to; ++k) lowest = std::min(lowest, level[k]);
                for (size_t k = from; k <= to; ++k) level[k] = lowest;
                i = j;
            } else ++i;
        }
        for (size_t i = n - 1; i-- > 0;) level[i] = std::min(level[i], level[i + 1] + kSteepest * (along[i + 1] - along[i]));
        for (size_t i = 1; i < n; ++i) level[i] = std::min(level[i], level[i - 1]);
    }
    River river;
    river.first = uint32_t(points_.size());
    river.count = uint32_t(n);
    river.toSea = sea;
    for (size_t i = 0; i < n; ++i) {
        RiverPoint& q = p[i];
        q.levelKm = float(level[i]);
        // The valley opens over the first kilometres; the spring is where it is open.
        const double below = along[i] - kHeadKm;
        const double past = std::max(along[i] - endKm, 0.0);
        q.valley = float(smoothstep(0.0, kHeadKm, along[i]) * (n - 1 > last ? smoothstep(along[n - 1] - endKm, 1.0, past) : 1.0));
        q.halfKm = below > 0 ? float(halfWidthKm(below)) : 0.0f;
        q.lake = sea ? 0.0f : float(smoothstep(3.2, 1.2, std::fabs(endKm - along[i])));
        points_.push_back(q);
    }
    rivers_.push_back(river);
}

void RiverMap::index() {
    // The cells within reach of each stretch, found twice over: to count them, then to fill their lists.
    const double ground = radiusKm_ / kCellKm;
    auto forEach = [&](auto&& take) {
        for (const River& r : rivers_)
            for (uint32_t i = r.first; i + 1 < r.first + r.count; ++i) {
                const dvec3 middle = (points_[i].dir + points_[i + 1].dir) * (0.5 * ground);
                const double reach = square(kReachKm / kCellKm + 0.5 * length(points_[i].dir - points_[i + 1].dir) * ground);
                const dvec3 cell(std::floor(middle.x), std::floor(middle.y), std::floor(middle.z)), in = middle - cell;
                // How far the stretch is from the cells on each side of its own, along each axis.
                const double gapX[3] = {square(in.x), 0, square(1 - in.x)}, gapY[3] = {square(in.y), 0, square(1 - in.y)}, gapZ[3] = {square(in.z), 0, square(1 - in.z)};
                for (int dx = -1; dx <= 1; ++dx)
                    for (int dy = -1; dy <= 1; ++dy)
                        for (int dz = -1; dz <= 1; ++dz) {
                            if (gapX[dx + 1] + gapY[dy + 1] + gapZ[dz + 1] > reach) continue;
                            const dvec3 c = cell + dvec3(dx + 0.5, dy + 0.5, dz + 0.5);
                            // Only those that meet the ground.
                            if (std::fabs(length(c) - ground) < 0.88) take(cellKey(c), i);
                        }
            }
    };
    if (points_.empty()) return;
    size_t size = 1024, used = 0;
    cells_.assign(size, {});
    auto slotOf = [&](uint64_t key) {
        size_t slot = size_t(mix64(key)) & (size - 1);
        while (cells_[slot].key != key && cells_[slot].key != ~0ull) slot = (slot + 1) & (size - 1);
        return slot;
    };
    forEach([&](uint64_t key, uint32_t) {
        size_t slot = slotOf(key);
        if (cells_[slot].key == ~0ull) {
            if (2 * ++used > size) {
                const std::vector<Cell> before = std::move(cells_);
                size *= 2;
                cells_.assign(size, {});
                for (const Cell& c : before)
                    if (c.key != ~0ull) cells_[slotOf(c.key)] = c;
                slot = slotOf(key);
            }
            cells_[slot].key = key;
        }
        ++cells_[slot].count;
    });
    uint32_t total = 0;
    for (Cell& c : cells_) {
        c.first = total;
        total += c.count;
        c.count = 0;
    }
    segments_.resize(total);
    forEach([&](uint64_t key, uint32_t i) {
        Cell& c = cells_[slotOf(key)];
        segments_[c.first + c.count++] = i;
    });
}

const RiverMap::Cell* RiverMap::cellAt(const dvec3& dir) const {
    if (cells_.empty()) return nullptr;
    const uint64_t key = cellKey(dir * (radiusKm_ / kCellKm));
    const size_t mask = cells_.size() - 1;
    for (size_t slot = size_t(mix64(key)) & mask;; slot = (slot + 1) & mask) {
        if (cells_[slot].key == key) return &cells_[slot];
        if (cells_[slot].key == ~0ull) return nullptr;
    }
}

bool RiverMap::at(const dvec3& dir, RiverPoint& out, double* awayKm) const {
    const Cell* cell = cellAt(dir);
    if (!cell) return false;
    double total = 0, level = 0, half = 0, lake = 0, valley = 0, nearest = 1e30;
    const double scale = radiusKm_ * radiusKm_;
    for (uint32_t k = cell->first; k < cell->first + cell->count; ++k) {
        const RiverPoint &a = points_[segments_[k]], &b = points_[segments_[k] + 1];
        const dvec3 along = b.dir - a.dir, off = dir - a.dir;
        const double t = std::clamp(dot(off, along) / std::max(dot(along, along), 1e-30), 0.0, 1.0);
        const dvec3 rest = off - along * t;
        const double away = dot(rest, rest) * scale;
        nearest = std::min(nearest, away);
        const double near = 1.0 / (away + 0.02), weight = near * near * near;
        total += weight;
        level += weight * (double(a.levelKm) + (double(b.levelKm) - double(a.levelKm)) * t);
        half += weight * (double(a.halfKm) + (double(b.halfKm) - double(a.halfKm)) * t);
        lake += weight * (double(a.lake) + (double(b.lake) - double(a.lake)) * t);
        valley += weight * (double(a.valley) + (double(b.valley) - double(a.valley)) * t);
    }
    if (nearest >= kReachKm * kReachKm) return false;
    out.dir = dir;
    if (awayKm) *awayKm = std::sqrt(nearest);
    out.levelKm = float(level / total);
    out.halfKm = float(half / total);
    out.lake = float(lake / total);
    out.valley = float(valley / total * smoothstep(kReachKm, 0.75 * kReachKm, std::sqrt(nearest)));
    return out.valley > 0;
}

}  // namespace wx
