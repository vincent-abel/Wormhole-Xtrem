// The real stars met on the way between two gates.
//
// The tunnel between two gates runs straight from one to the other. The stars that lie near that
// line are those the traveller sees go by: this finds them, the brightest at closest approach first,
// spread along the way. A long way across the galaxy holds far too many stars to look at all of them,
// so it is cut into sections and only a window round the middle of each section is searched, wide
// for the rare bright stars and narrow for the numerous faint ones. The cost is bounded whatever the
// length of the way, and the search can be run a few cells at a time so that it never stalls a frame.
#pragma once
#include <cstddef>
#include <vector>

#include "core/math.h"
#include "galaxy/galaxy.h"

namespace wx {

constexpr double kPathStarRadiusLy = 4.0;   // how far from the line a star may lie
constexpr size_t kPathStarCap = 32;         // the most stars kept

struct PathStar {
    StarId id;
    double along = 0;     // 0 at the start of the way .. 1 at its end
    dvec3 offset;         // from the line to the star, square to the way, light-years (galactic frame)
    double temp = 0;      // kelvin
    double lum = 0;       // solar luminosities
    double radius = 0;    // solar radii
    StarClass cls = StarClass::M;
};

class PathStarSearch {
public:
    PathStarSearch() = default;
    // `galaxy` must outlive the search.
    PathStarSearch(const Galaxy& galaxy, const dvec3& from, const dvec3& to, double radiusLy = kPathStarRadiusLy,
                   size_t cap = kPathStarCap);
    // Searches up to `maxCells` more cells; true once every cell has been searched. The result does
    // not depend on how the work is split.
    bool step(size_t maxCells);
    bool done() const { return next_ >= work_.size(); }
    size_t cellsTotal() const { return work_.size(); }
    size_t cellsDone() const { return next_; }
    // The stars kept among the cells searched so far, in their order along the way.
    std::vector<PathStar> result() const;

private:
    struct Interval {
        double t0, t1;   // light-years along the way
    };
    struct Work {
        CellKey cell;
        std::vector<Interval> spans;   // the parts of the way this cell is searched for
        double first = 0;              // where along the way its earliest span starts
    };
    struct Candidate {
        StarId id;
        Star star;
        double t;          // light-years along the way
        dvec3 offset;
        double score;      // brightness at closest approach
    };
    void keep(size_t section, const Candidate& c);

    const Galaxy* galaxy_ = nullptr;
    dvec3 from_, dir_;
    double length_ = 0, radius_ = 0;
    size_t cap_ = 0, sections_ = 0, perSection_ = 0;
    std::vector<Work> work_;
    size_t next_ = 0;
    std::vector<std::vector<Candidate>> best_;   // per section, brightest first
};

// The whole search at once.
std::vector<PathStar> findPathStars(const Galaxy& galaxy, const dvec3& from, const dvec3& to, double radiusLy = kPathStarRadiusLy,
                                    size_t cap = kPathStarCap);

}  // namespace wx
