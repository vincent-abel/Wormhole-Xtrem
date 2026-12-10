// The tunnel between two gates as the traveller sees it: the real stars met on the way to the world
// dialled, searched a little every frame from the moment its gate opens, and what the picture shows
// of them, of the bends of the way and of the galaxy's band at each moment of the crossing.
#pragma once

#include <memory>
#include <vector>

#include "galaxy/galaxy.h"
#include "galaxy/path_stars.h"

namespace wx {

// What the tunnel's shader is given at one moment.
struct TunnelView {
    static constexpr int kMaxShown = 32;      // as many as uPathAt holds
    int shown = 0;                            // stars in sight
    float at[kMaxShown * 4] = {};             // each: where it is round the tunnel (xy), its size, its brightness
    float tint[kMaxShown * 3] = {};
    float bend[2] = {0, 0};                   // where the far end has swung to, away from the suns met
    float band[4] = {0, 0, 0, 0};             // the galactic plane: its normal across the view (xyz), and how far it has sunk
    float crowd = 0.5f;                       // 0..1, how few stars there are round the way .. how many
};

class GateTunnel {
public:
    // Starts the search for the stars of the way between two stars of a galaxy, for a tunnel of
    // `transitSeconds`: about two for every second of it, so that they come one after another
    // rather than in a crowd.
    void start(std::shared_ptr<const Galaxy> galaxy, const dvec3& fromLy, const dvec3& toLy, double transitSeconds);
    bool searching() const { return searching_; }
    // A couple of milliseconds of that search, the first cells being those of the beginning of the
    // way; `needed` false (a gate closed unused, a tunnel left) ends it.
    void step(bool needed);
    // Stepping in: the tunnel is seen as the traveller looked, straight ahead along the way, the
    // head kept up.
    void enter(const dvec3& viewUp);
    // What is seen `inside` seconds into a tunnel of `total` seconds; `inTunnel` false gives the
    // view of no tunnel (no stars, no bend).
    TunnelView view(double inside, double total, bool inTunnel) const;
    const std::vector<PathStar>& stars() const { return stars_; }

private:
    std::shared_ptr<const Galaxy> galaxy_;    // the search reads it
    PathStarSearch search_;
    bool searching_ = false;
    std::vector<PathStar> stars_;
    dvec3 from_, to_;                         // the two ends of the way, galactic light-years
    dvec3 right_{1, 0, 0}, up_{0, 1, 0}, fwd_{0, 0, -1};   // the traveller's view on stepping in
};

}  // namespace wx
