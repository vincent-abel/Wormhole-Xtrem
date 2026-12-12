#include "planet/rivers.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <thread>

#include "core/hash.h"

namespace wx {

namespace {

constexpr double kCellKm = 24.0;          // of the grid that finds the stretches of river near a point
constexpr double kRiseKm = 0.15;          // ground that rises less than this on the way down is cut through
constexpr double kSteepest = 0.015;       // a river falls by this at most over a length
constexpr double kHeadKm = 6.0;           // length over which the valley opens above a spring
constexpr double kSpringKm = 0.07;        // how much higher than the rest of its valley a river springs, at most
constexpr double kEndLakeKm = 4.5;        // the last water is level over this far from its end
constexpr double kLongestKm = 12.0;       // between two points of a river

double square(double x) { return x * x; }
uint64_t cellKey(const dvec3& p) {
    const auto axis = [](double v) { return uint64_t(int64_t(std::floor(v)) + (int64_t(1) << 20)) & ((uint64_t(1) << 21) - 1); };
    return (axis(p.x) << 42) | (axis(p.y) << 21) | axis(p.z);
}

// Half the width of a river that far below its spring.
double halfWidthKm(double km) { return km > 0 ? std::min(0.002 + 0.018 * smoothstep(0.0, 4.0, km) + 0.0125 * std::sqrt(km), 0.16) : 0.0; }

// The step at which each cell of a grid was met: a table by hash, much quicker here than the standard one.
class Steps {
public:
    const uint32_t* find(uint64_t key) const {
        const Entry& e = slots_[slotOf(key)];
        return e.key == key ? &e.step : nullptr;
    }
    // The step of a cell met before, or null for a new one, which takes this step.
    uint32_t* add(uint64_t key, uint32_t step) {
        size_t slot = slotOf(key);
        if (slots_[slot].key == key) return &slots_[slot].step;
        if (2 * ++used_ > slots_.size()) {
            const std::vector<Entry> before = std::move(slots_);
            slots_.assign(before.size() * 2, {});
            for (const Entry& e : before)
                if (e.key != ~0ull) slots_[slotOf(e.key)] = e;
            slot = slotOf(key);
        }
        slots_[slot] = {key, step};
        return nullptr;
    }

private:
    struct Entry {
        uint64_t key = ~0ull;
        uint32_t step = 0;
    };
    size_t slotOf(uint64_t key) const {
        size_t slot = size_t(mix64(key)) & (slots_.size() - 1);
        while (slots_[slot].key != key && slots_[slot].key != ~0ull) slot = (slot + 1) & (slots_.size() - 1);
        return slot;
    }
    std::vector<Entry> slots_ = std::vector<Entry>(1 << 14);
    size_t used_ = 0;
};

// Does `work` for every number below `count` on a few threads, in no particular order.
template <typename Work>
void inParallel(size_t count, size_t atOnce, const Work& work) {
    std::atomic<size_t> next{0};
    const auto run = [&] {
        for (size_t first; (first = next.fetch_add(atOnce)) < count;)
            for (size_t i = first; i < std::min(first + atOnce, count); ++i) work(i);
    };
    std::vector<std::thread> others;
    const size_t threads = std::min<size_t>({std::thread::hardware_concurrency(), 8, (count + atOnce - 1) / atOnce});
    for (size_t i = 1; i < threads; ++i) others.emplace_back(run);
    run();
    for (std::thread& t : others) t.join();
}

// Follows the lines on which the field is zero. Each is met at many places, the starts: from every one it is
// followed to the next start along it, on any thread, and these pieces are then put end to end in the order
// of the starts. So the lines do not depend on the threads.
class Tracer {
public:
    struct Line {
        std::vector<dvec3> dirs;
        std::vector<RiverGround> ground;
        bool closed = false;
    };

    Tracer(double radiusKm, const RiverMap::Left& left, const RiverMap::Distance& distance, const RiverMap::Ground& ground)
        : radius_(radiusKm), step_(std::min(2.4, radiusKm / 2500.0)), left_(left), distance_(distance), ground_(ground) {}

    template <typename Take>
    void trace(const Take& take) {
        findStarts();
        std::vector<Piece> ahead(starts_.size()), behind(starts_.size());
        inParallel(starts_.size(), 32, [&](size_t i) { follow(i, 1.0, ahead[i]); });
        std::vector<uint8_t> reached(starts_.size(), 0), done(starts_.size(), 0);
        for (const Piece& piece : ahead)
            if (piece.next >= 0) reached[size_t(piece.next)] = 1;
        inParallel(starts_.size(), 32, [&](size_t i) { if (!reached[i]) follow(i, -1.0, behind[i]); });
        // Those that no other leads to first, then what is left of the rings.
        for (const bool rings : {false, true})
            for (size_t i = 0; i < starts_.size(); ++i) {
                if (done[i] || (!rings && reached[i])) continue;
                Line line;
                line.dirs.assign(behind[i].line.dirs.rbegin(), behind[i].line.dirs.rend());
                line.ground.assign(behind[i].line.ground.rbegin(), behind[i].line.ground.rend());
                for (int64_t at = int64_t(i); at >= 0; at = ahead[size_t(at)].next) {
                    line.closed = at == int64_t(i) && done[i];
                    if (done[size_t(at)]) break;
                    done[size_t(at)] = 1;
                    const Line& piece = ahead[size_t(at)].line;
                    line.dirs.push_back(starts_[size_t(at)].dir);
                    line.ground.push_back(starts_[size_t(at)].ground);
                    line.dirs.insert(line.dirs.end(), piece.dirs.begin(), piece.dirs.end());
                    line.ground.insert(line.ground.end(), piece.ground.begin(), piece.ground.end());
                }
                cut(line, take);
            }
    }

private:
    struct Start {
        dvec3 dir, slope;
        RiverGround ground;
    };
    struct Piece {
        Line line;                 // without the starts at its ends
        int64_t next = -1;
    };

    // A net of points over the planet: between two of them on either side of a line there is a start.
    void findStarts() {
        constexpr int n = 110;
        std::vector<std::vector<Start>> found(6 * n + 6);      // of each row of each face
        std::vector<dvec3> dirs(size_t(6 * (n + 1) * (n + 1)));
        std::vector<uint8_t> side(dirs.size());
        const auto at = [](size_t row, int i) { return row * size_t(n + 1) + size_t(i); };
        inParallel(found.size(), 8, [&](size_t row) {
            const int face = int(row) / (n + 1), j = int(row) % (n + 1);
            for (int i = 0; i <= n; ++i) {
                const double a = std::tan((2.0 * i / n - 1.0) * kPi / 4.0), b = std::tan((2.0 * j / n - 1.0) * kPi / 4.0);
                const double s = face & 1 ? -1.0 : 1.0;
                dirs[at(row, i)] = normalize(face / 2 == 0 ? dvec3(s, a, b) : face / 2 == 1 ? dvec3(a, s, b) : dvec3(a, b, s));
                side[at(row, i)] = left_(dirs[at(row, i)]);
            }
        });
        inParallel(found.size(), 8, [&](size_t row) {
            const int j = int(row) % (n + 1);
            for (int i = 0; i <= n; ++i) {
                const size_t k = at(row, i);
                for (const size_t other : {i < n ? k + 1 : k, j < n ? k + size_t(n + 1) : k}) {
                    if (side[k] == side[other]) continue;
                    // Nearer to the line by halves.
                    dvec3 low = dirs[k], high = dirs[other];
                    if (!ground_(normalize(low + high)).flows) continue;
                    for (int pass = 0; pass < 6; ++pass) {
                        const dvec3 middle = normalize(low + high);
                        (left_(middle) == (side[k] != 0) ? low : high) = middle;
                    }
                    Start start;
                    start.dir = normalize(low + high);
                    if (!settle(start.dir, start.slope)) continue;
                    start.ground = ground_(start.dir);
                    if (start.ground.flows && !start.ground.sea) found[row].push_back(start);
                }
            }
        });
        // One only where there are several together; and each in all the cells of a grid it is near.
        for (const std::vector<Start>& row : found)
            for (const Start& start : row) {
                if (startNear(start.dir, 2.0 * step_, -1) >= 0) continue;
                const dvec3 p = start.dir * (radius_ / kGrid / step_);
                const uint32_t index = uint32_t(starts_.size());
                starts_.push_back(start);
                for (int dx = 0; dx < 2; ++dx)
                    for (int dy = 0; dy < 2; ++dy)
                        for (int dz = 0; dz < 2; ++dz) {
                            const uint64_t key = cellKey(p + dvec3(dx - 0.5, dy - 0.5, dz - 0.5));
                            lists_.push_back({index, 0});
                            const uint32_t entry = uint32_t(lists_.size());
                            if (uint32_t* head = cells_.add(key, entry)) {
                                lists_.back().second = *head;
                                *head = entry;
                            }
                        }
            }
    }
    // The start nearest to a point, within a distance in km; -1 if none, or the one left out.
    int64_t startNear(const dvec3& at, double withinKm, int64_t leftOut) const {
        const uint32_t* head = cells_.find(cellKey(at * (radius_ / kGrid / step_)));
        int64_t best = -1;
        double least = square(withinKm / radius_);
        for (uint32_t entry = head ? *head : 0; entry; entry = lists_[entry - 1].second) {
            const uint32_t i = lists_[entry - 1].first;
            const dvec3 off = starts_[i].dir - at;
            if (int64_t(i) == leftOut || dot(off, off) >= least) continue;
            least = dot(off, off);
            best = int64_t(i);
        }
        return best;
    }
    // Moves a point onto the line near it; `slope` takes how the distance grows there, per km.
    bool settle(dvec3& at, dvec3& slope) const {
        for (int pass = 0; pass < 4; ++pass) {
            const double value = distance_(at, slope), steep = length(slope);
            if (steep < 0.05) return false;
            const double off = value / steep;
            at = normalize(at - slope * (std::clamp(off, -step_, step_) / (steep * radius_)));
            if (std::fabs(off) < 0.4 * step_) return true;
        }
        return false;
    }
    // What is known of the way so far, and whether it goes on.
    struct Way {
        Line& out;
        RiverGround last;          // of the point before those still to be judged
        int past, beyond = 0;
        bool wasSea = false;
    };
    // Reads the ground under the last points of the line. It changes little over a few of them, so that only
    // the last is read, and those before it where something changes on the way. False at the end of the way.
    bool judge(Way& way) const {
        const size_t first = way.out.ground.size(), count = way.out.dirs.size() - first;
        if (count == 0) return true;
        const RiverGround from = way.last, to = ground_(way.out.dirs.back());
        const bool same = from.flows && to.flows && !from.sea && !to.sea && std::min(from.levelKm, to.levelKm) > 0.06;
        for (size_t i = 0; i < count; ++i) {
            RiverGround g = to;
            if (i + 1 < count) {
                const double t = double(i + 1) / double(count);
                if (same) g.levelKm = lerp(from.levelKm, to.levelKm, t), g.lake = lerp(from.lake, to.lake, t);
                else g = ground_(way.out.dirs[first + i]);
            }
            bool ends = !g.flows && !g.sea && way.wasSea;
            if (!ends) {
                way.wasSea = g.sea;
                if (way.beyond > 0 || !g.flows || g.sea) ++way.beyond;
                way.out.ground.push_back(g);
                ends = way.beyond >= way.past || (g.sea && way.beyond > 2);
            }
            if (ends) {
                way.out.dirs.resize(way.out.ground.size());
                return false;
            }
        }
        way.last = to;
        return true;
    }
    // Follows the line one way from a start to the next, or until it leaves the land or the country of the
    // rivers, and a little past that, where the valley fades.
    void follow(size_t start, double side, Piece& piece) const {
        dvec3 at = starts_[start].dir, slope = starts_[start].slope;
        Line& out = piece.line;
        Way way{out, starts_[start].ground, int(std::ceil(kHeadKm / step_))};
        for (int n = 0; n < 3000; ++n) {
            const dvec3 from = at, along = normalize(cross(at, slope)) * side;
            at = normalize(at + along * (step_ / radius_));
            if (!settle(at, slope) || dot(at - from, along) <= 0) break;
            const int64_t met = startNear(at, 0.8 * step_, n < 3 ? int64_t(start) : -1);
            if (met >= 0 && dot(starts_[size_t(met)].slope, slope) > 0) {
                if (!judge(way)) return;
                if (way.beyond == 0) {
                    if (side > 0) piece.next = met;
                    return;
                }
            }
            out.dirs.push_back(at);
            if (out.dirs.size() - out.ground.size() == 4 && !judge(way)) return;
        }
        judge(way);
    }
    // Whether a line runs through the same place, the same way, at two of its points.
    bool isRing(const Line& line, size_t a, size_t b) const {
        if (line.closed || length(line.dirs[a] - line.dirs[b]) * radius_ > 1.2 * step_) return false;
        return dot(normalize(line.dirs[a + 1] - line.dirs[a]), normalize(line.dirs[b] - line.dirs[b - 1])) > 0.5;
    }
    // Two lines may all but touch: no river keeps to both. A line is cut where it goes on along another or
    // round itself.
    template <typename Take>
    void cut(Line& line, const Take& take) {
        const uint32_t before = steps_;
        size_t first = 0;
        int met = 0;
        const auto give = [&](size_t end) {
            if (first == 0 && end == line.dirs.size()) return take(line);
            if (end <= first) return;
            Line part;
            part.dirs.assign(line.dirs.begin() + ptrdiff_t(first), line.dirs.begin() + ptrdiff_t(end));
            part.ground.assign(line.ground.begin() + ptrdiff_t(first), line.ground.begin() + ptrdiff_t(end));
            take(part);
        };
        for (size_t i = 0; i < line.dirs.size(); ++i) {
            ++steps_;
            bool taken = false;
            const dvec3 cell = line.dirs[i] * (radius_ / step_);
            for (const uint64_t key : {cellKey(cell), cellKey(cell + dvec3(0.5, 0.5, 0.5)) ^ (uint64_t(1) << 63)}) {
                uint32_t* step = seen_.add(key, steps_);
                if (!step) continue;
                if (*step > before && *step + 8 < steps_ && isRing(line, *step - before - 1, i)) {
                    // Back where it was, between two starts: the line is closed, and goes round once.
                    Line ring;
                    ring.closed = true;
                    const size_t from = *step - before - 1, to = i - (length(line.dirs[i - 1] - line.dirs[from]) * radius_ < 0.5 * step_);
                    ring.dirs.assign(line.dirs.begin() + ptrdiff_t(from), line.dirs.begin() + ptrdiff_t(to));
                    ring.ground.assign(line.ground.begin() + ptrdiff_t(from), line.ground.begin() + ptrdiff_t(to));
                    steps_ = before + uint32_t(line.dirs.size());
                    return take(ring);
                }
                if (*step <= before || *step + 4 < steps_) taken = true;
                else *step = steps_;
            }
            line.ground[i].taken = taken;
            met = taken ? met + 1 : 0;
            if (met == 7) give(i);
            if (met >= 7) first = i + 1;
        }
        give(line.dirs.size());
    }

    static constexpr double kGrid = 4.0;       // steps of a cell of the grid of the starts
    double radius_, step_;
    const RiverMap::Left& left_;
    const RiverMap::Distance& distance_;
    const RiverMap::Ground& ground_;
    std::vector<Start> starts_;
    Steps cells_;                                           // of that grid: their last entry in lists_, from 1
    std::vector<std::pair<uint32_t, uint32_t>> lists_;      // a start, and the entry before it in the same cell
    Steps seen_;                                            // the cells the lines go through, and at which step
    uint32_t steps_ = 0;
};

}  // namespace

RiverMap::RiverMap(double radiusKm, const Left& left, const Distance& distance, const Ground& ground) : radiusKm_(radiusKm) {
    Tracer(radiusKm, left, distance, ground).trace([this](const Tracer::Line& line) { addLine(line.dirs, line.ground, line.closed); });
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
    // It comes down from a spring on higher ground.
    const double rise = std::min(kSpringKm, 0.2 * level[0]);
    for (size_t i = 0; i < n; ++i) level[i] += rise * square(1.0 - smoothstep(0.0, kHeadKm + 9.0, along[i]));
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
    }
    // Where it runs nearly straight and even, a few of its points are enough.
    const auto between = [&](size_t a, size_t b) {
        const dvec3 chord = p[b].dir - p[a].dir;
        for (size_t i = a + 1; i < b; ++i) {
            const double t = dot(p[i].dir - p[a].dir, chord) / dot(chord, chord);
            const auto off = [&](float RiverPoint::*what) { return std::fabs(lerp(double(p[a].*what), double(p[b].*what), t) - double(p[i].*what)); };
            if (length(p[i].dir - p[a].dir - chord * t) * radiusKm_ > 0.12 || off(&RiverPoint::levelKm) > 0.0008 || off(&RiverPoint::halfKm) > 0.0015 || off(&RiverPoint::lake) > 0.02 || off(&RiverPoint::valley) > 0.02) return false;
        }
        return true;
    };
    points_.push_back(p[0]);
    for (size_t i = 0; i + 1 < n;) {
        size_t next = i + 1;
        while (next + 1 < n && along[next + 1] - along[i] < kLongestKm && between(i, next + 1)) ++next;
        points_.push_back(p[next]);
        i = next;
    }
    river.count = uint32_t(points_.size()) - river.first;
    rivers_.push_back(river);
}

void RiverMap::index() {
    if (points_.empty()) return;
    // The cells within reach of each stretch.
    struct Entry {
        uint32_t cell, point;
    };
    std::vector<Entry> entries;
    entries.reserve(points_.size() * 10);
    std::vector<Cell> found;               // in the order they are met
    size_t size = size_t(1) << 14;
    std::vector<uint32_t> slots(size, 0);  // by hash: which of them, plus one
    const auto slotOf = [&](uint64_t key) {
        size_t slot = size_t(mix64(key)) & (size - 1);
        while (slots[slot] && found[slots[slot] - 1].key != key) slot = (slot + 1) & (size - 1);
        return slot;
    };
    const double ground = radiusKm_ / kCellKm;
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
                        if (std::fabs(dot(c, c) - ground * ground - square(0.88)) >= 1.76 * ground) continue;
                        const uint64_t key = cellKey(c);
                        size_t slot = slotOf(key);
                        if (!slots[slot]) {
                            found.push_back({key, 0, 0});
                            if (2 * found.size() > size) {
                                size *= 2;
                                slots.assign(size, 0);
                                for (uint32_t k = 0; k + 1 < found.size(); ++k) slots[slotOf(found[k].key)] = k + 1;
                                slot = slotOf(key);
                            }
                            slots[slot] = uint32_t(found.size());
                        }
                        ++found[slots[slot] - 1].count;
                        entries.push_back({slots[slot] - 1, i});
                    }
        }
    uint32_t total = 0;
    for (Cell& c : found) {
        c.first = total;
        total += c.count;
        c.count = 0;
    }
    segments_.resize(total);
    for (const Entry& e : entries) segments_[found[e.cell].first + found[e.cell].count++] = e.point;
    cells_.assign(size, {});
    for (size_t slot = 0; slot < size; ++slot)
        if (slots[slot]) cells_[slot] = found[slots[slot] - 1];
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
