#include "galaxy/path_stars.h"

#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace wx {

namespace {

constexpr double kSectionLy = 32.0;                                // the shortest section
constexpr size_t kMaxSections = 32;
constexpr double kWindowLy[kLevels] = {32.0, 128.0, 512.0, 2048.0};  // searched round the middle of a section
constexpr double kEndClearLy = 1.0;   // the suns of the two gates are not met on the way, they are its ends

}  // namespace

PathStarSearch::PathStarSearch(const Galaxy& galaxy, const dvec3& from, const dvec3& to, double radiusLy, size_t cap)
    : galaxy_(&galaxy), from_(from), radius_(radiusLy), cap_(cap) {
    const dvec3 way = to - from;
    length_ = length(way);
    if (length_ < 1e-6 || cap_ == 0) return;
    dir_ = way / length_;
    // No more sections than stars kept, so that each has its place.
    sections_ = std::clamp<size_t>(size_t(std::ceil(length_ / kSectionLy)), 1, std::min(kMaxSections, cap_));
    perSection_ = std::min(cap_, (2 * cap_ + sections_ - 1) / sections_);
    best_.resize(sections_);

    // The cells to search, each with the parts of the way it is searched for.
    std::unordered_map<CellKey, size_t, CellKeyHash> index;
    const double sectionLy = length_ / double(sections_);
    for (int level = 0; level < kLevels; ++level) {
        const double s = kCellSize[level];
        const double step = s * 0.5;
        const double margin = radius_ + step * 0.5;   // any point of the cylinder lies within this of a sample, on each axis
        for (size_t k = 0; k < sections_; ++k) {
            const double mid = (double(k) + 0.5) * sectionLy;
            const double half = 0.5 * std::min(sectionLy, kWindowLy[level]);
            const Interval span{mid - half, mid + half};
            const int samples = int(std::ceil((span.t1 - span.t0) / step)) + 1;
            for (int i = 0; i < samples; ++i) {
                const dvec3 p = from_ + dir_ * (span.t0 + (span.t1 - span.t0) * double(i) / double(std::max(samples - 1, 1)));
                const CellKey lo = Galaxy::cellAt(level, p - dvec3(margin, margin, margin));
                const CellKey hi = Galaxy::cellAt(level, p + dvec3(margin, margin, margin));
                for (int x = lo.x; x <= hi.x; ++x)
                    for (int y = lo.y; y <= hi.y; ++y)
                        for (int z = lo.z; z <= hi.z; ++z) {
                            const CellKey key{level, x, y, z};
                            // A cell whose centre is too far from the line to reach it holds no star of the way.
                            const dvec3 c = Galaxy::cellOrigin(key) + dvec3(s, s, s) * 0.5 - from_;
                            const double along = dot(c, dir_);
                            if (length(c - dir_ * along) > radius_ + s * 0.8661) continue;
                            auto [it, fresh] = index.try_emplace(key, work_.size());
                            if (fresh) work_.push_back({key, {span}, span.t0});
                            Work& w = work_[it->second];
                            Interval& last = w.spans.back();
                            if (!fresh && span.t0 > last.t1 + 1e-9) w.spans.push_back(span);
                            else if (!fresh) last.t1 = std::max(last.t1, span.t1);
                        }
            }
        }
    }
    // The beginning of the way first, so that what comes first is found first.
    std::stable_sort(work_.begin(), work_.end(), [](const Work& a, const Work& b) { return a.first < b.first; });
}

void PathStarSearch::keep(size_t section, const Candidate& c) {
    std::vector<Candidate>& list = best_[section];
    if (list.size() >= perSection_ && c.score <= list.back().score) return;
    auto at = std::upper_bound(list.begin(), list.end(), c.score, [](double score, const Candidate& o) { return score > o.score; });
    list.insert(at, c);
    if (list.size() > perSection_) list.pop_back();
}

bool PathStarSearch::step(size_t maxCells) {
    const double sectionLy = length_ / double(std::max<size_t>(sections_, 1));
    for (size_t n = 0; n < maxCells && next_ < work_.size(); ++n, ++next_) {
        const Work& w = work_[next_];
        const std::vector<Star> stars = galaxy_->generateCell(w.cell);
        for (uint32_t i = 0; i < uint32_t(stars.size()); ++i) {
            const dvec3 v = Galaxy::starPosition(w.cell, stars[i]) - from_;
            const double t = dot(v, dir_);
            if (t <= kEndClearLy || t >= length_ - kEndClearLy) continue;
            const dvec3 offset = v - dir_ * t;
            const double perp = length(offset);
            if (perp > radius_) continue;
            if (length(v) < kEndClearLy || length(v - dir_ * length_) < kEndClearLy) continue;
            bool inSpan = false;
            for (const Interval& span : w.spans) inSpan = inSpan || (t >= span.t0 && t <= span.t1);
            if (!inSpan) continue;
            const double closest = std::max(perp, 0.05);
            keep(std::min(sections_ - 1, size_t(t / sectionLy)),
                 {StarId{w.cell, i}, stars[i], t, offset, double(stars[i].lum) / (closest * closest)});
        }
    }
    return done();
}

std::vector<PathStar> PathStarSearch::result() const {
    // The best of every section first, then the second best of each, and so on: the way is never
    // left empty for long while one crowded stretch takes every place.
    // Within one round, the brightest first.
    std::vector<const Candidate*> chosen, round;
    for (size_t rank = 0; rank < perSection_ && chosen.size() < cap_; ++rank) {
        round.clear();
        for (size_t k = 0; k < sections_; ++k)
            if (rank < best_[k].size()) round.push_back(&best_[k][rank]);
        std::stable_sort(round.begin(), round.end(), [](const Candidate* a, const Candidate* b) { return a->score > b->score; });
        for (size_t i = 0; i < round.size() && chosen.size() < cap_; ++i) chosen.push_back(round[i]);
    }
    std::sort(chosen.begin(), chosen.end(), [](const Candidate* a, const Candidate* b) { return a->t < b->t; });
    std::vector<PathStar> out;
    out.reserve(chosen.size());
    for (const Candidate* c : chosen) {
        const StarInfo info = galaxy_->describe(c->id, c->star);
        PathStar p;
        p.id = c->id;
        p.along = c->t / length_;
        p.offset = c->offset;
        p.temp = info.temp;
        p.lum = info.lum;
        p.radius = info.radius;
        p.cls = info.cls;
        out.push_back(p);
    }
    return out;
}

std::vector<PathStar> findPathStars(const Galaxy& galaxy, const dvec3& from, const dvec3& to, double radiusLy, size_t cap) {
    PathStarSearch search(galaxy, from, to, radiusLy, cap);
    search.step(search.cellsTotal());
    return search.result();
}

}  // namespace wx
