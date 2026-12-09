// An unbounded universe of galaxies.
//
// Space is cut into cubic cells of about two million light-years, indexed by 64-bit integers. A cell
// holds at most one galaxy, which is a pure function of (universe seed, cell): its place inside the
// cell, its orientation and its shape. The cell at the origin always holds the home galaxy.
//
// Each galaxy has its own frame: the origin at its centre, y along its axis. The ship's position is
// kept in the frame of the galaxy it is in, so numbers stay small however far that galaxy is.
#pragma once
#include <optional>
#include <string>

#include "galaxy/galaxy.h"

namespace wx {

struct GalaxyCell {
    int64_t x = 0, y = 0, z = 0;
    bool operator==(const GalaxyCell& o) const { return x == o.x && y == o.y && z == o.z; }
};
struct GalaxyCellHash {
    size_t operator()(const GalaxyCell& c) const;
};

struct GalaxyDesc {
    GalaxyCell cell;
    dvec3 offset;            // centre of the galaxy inside its cell, light-years from the cell's corner
    Quat rot;                // galaxy frame -> universe axes
    GalaxyParams params;
    std::string name;
    std::string classLabel;  // e.g. "SBb", "E3", "Irr"
};

class Universe {
public:
    static constexpr double kCellLy = 2097152.0;

    explicit Universe(uint64_t seed) : seed_(seed) {}
    uint64_t seed() const { return seed_; }

    std::optional<GalaxyDesc> galaxyAt(const GalaxyCell& cell) const;
    GalaxyDesc home() const { return *galaxyAt({0, 0, 0}); }

    // Centre of `to` seen from the centre of `from`, along the universe axes, in light-years.
    static dvec3 separation(const GalaxyDesc& from, const GalaxyDesc& to);
    // Conversions between the frames of two galaxies.
    static dvec3 convertPoint(const GalaxyDesc& from, const GalaxyDesc& to, const dvec3& p);
    static dvec3 convertDirection(const GalaxyDesc& from, const GalaxyDesc& to, const dvec3& v);
    static Quat convertOrientation(const GalaxyDesc& from, const GalaxyDesc& to, const Quat& q);
    // Universe cell that contains a point given in a galaxy's frame.
    static GalaxyCell cellOfPoint(const GalaxyDesc& frame, const dvec3& p);

private:
    uint64_t seed_;
};

}  // namespace wx
