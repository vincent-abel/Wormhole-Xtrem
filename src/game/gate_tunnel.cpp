#include "game/gate_tunnel.h"

#include <algorithm>
#include <chrono>
#include <cmath>

#include "core/math.h"

namespace wx {

void GateTunnel::start(std::shared_ptr<const Galaxy> galaxy, const dvec3& fromLy, const dvec3& toLy, double transitSeconds) {
    galaxy_ = std::move(galaxy);
    from_ = fromLy;
    to_ = toLy;
    const size_t cap = size_t(clampd(std::round(transitSeconds * 2.0), 6.0, double(kPathStarCap)));
    search_ = PathStarSearch(*galaxy_, from_, to_, kPathStarRadiusLy, cap);
    searching_ = true;
    stars_.clear();
}

void GateTunnel::step(bool needed) {
    if (!searching_) return;
    if (!needed) {
        searching_ = false;
        return;
    }
    if (search_.done()) return;
    const auto start = std::chrono::steady_clock::now();
    while (!search_.step(1) && std::chrono::steady_clock::now() - start < std::chrono::microseconds(1500)) {}
    stars_ = search_.result();
}

void GateTunnel::enter(const dvec3& viewUp) {
    fwd_ = normalize(to_ - from_);
    right_ = cross(fwd_, viewUp);
    if (length(right_) < 1e-6) right_ = cross(fwd_, dvec3(1, 0, 0));
    right_ = normalize(right_);
    up_ = cross(right_, fwd_);
}

// The way is run at an even pace, so that the far side, reached half-way through the time, is also
// half-way along it. Each star met grows out of the mouth as it nears and sweeps past when the
// traveller goes by it, on its own side of the way; it is seen as it would be in perspective, with
// the distance ahead taken as the time left to it, so that it is seen to come even on a way across
// the galaxy. The far end of the tunnel swings away from a near star, and the galaxy's band lies
// where the plane of the disk is seen from the way.
TunnelView GateTunnel::view(double inside, double total, bool inTunnel) const {
    constexpr int kMaxShown = TunnelView::kMaxShown;
    static_assert(kPathStarCap <= size_t(kMaxShown));
    TunnelView v;
    double bendX = 0, bendY = 0;
    total = std::max(total, 1e-3);
    const double progress = inTunnel ? clampd(inside / total, 0.0, 1.0) : 0.0;
    if (inTunnel) {
        for (const PathStar& star : stars_) {
            const double left = star.along * total - inside;   // seconds until the traveller goes by it
            const double sx = dot(star.offset, right_), sy = dot(star.offset, up_);
            const double side = std::max(std::hypot(sx, sy), 1e-9);
            const double near = std::min(side / kPathStarRadiusLy, 1.0);   // 0 on the line .. 1 at the edge
            // A star close to the line comes out of the mouth later and sweeps past faster.
            if (left > 0.02) {
                const double reach = (0.09 + 0.26 * near) / left;   // how far from the centre it is seen
                const double rise = smoothstep(0.012, 0.06, reach);
                if (rise > 0 && reach < 2.5 && v.shown < kMaxShown) {
                    // Its size grows with its true radius and as it nears; its light with how bright it
                    // would be at its closest, both held within what stays readable.
                    const double size = 0.003 + clampd(0.055 * std::pow(std::max(star.radius, 0.01), 0.3), 0.02, 0.12) * reach;
                    const double light = clampd(1.15 + 0.35 * std::log10(std::max(star.lum, 1e-6) / std::pow(std::max(side, 0.3), 2.0)), 0.45, 2.4);
                    float rgb[3];
                    starLightRgb(star.temp, rgb);
                    v.at[v.shown * 4 + 0] = float(sx / side * reach);
                    v.at[v.shown * 4 + 1] = float(sy / side * reach);
                    v.at[v.shown * 4 + 2] = float(std::min(size, 0.4));
                    v.at[v.shown * 4 + 3] = float(light * rise);
                    for (int c = 0; c < 3; ++c) v.tint[v.shown * 3 + c] = rgb[c];
                    ++v.shown;
                }
            }
            // The way bends away from it while it nears, most for a bright star close to the line.
            const double swerve = (1.0 - 0.7 * near) * clampd(0.6 + 0.15 * std::log10(std::max(star.lum, 1e-4)), 0.3, 1.2) *
                                  std::exp(-std::pow((left - 0.7) / 1.0, 2.0));
            bendX -= sx / side * swerve * 0.22;
            bendY -= sy / side * swerve * 0.22;
        }
        // A slow wander of its own, so that the way is never quite straight.
        const double rush = inside * 8.0;
        bendX += 0.08 * std::sin(rush * 0.31) + 0.04 * std::sin(rush * 0.83 + 1.3);
        bendY += 0.06 * std::cos(rush * 0.27 + 0.4) + 0.03 * std::sin(rush * 0.71);
        const double bend = std::hypot(bendX, bendY);
        if (bend > 0.32) {
            bendX *= 0.32 / bend;
            bendY *= 0.32 / bend;
        }
    }
    // The plane of the galaxy (y = 0), seen from the way: its normal in the traveller's frame. Above
    // the disk its band sinks below the way, the more so the higher.
    const dvec3 here = from_ + (to_ - from_) * progress;
    const dvec3 normal(0.0, 1.0, 0.0);
    const double height = galaxy_ ? std::tanh(here.y / (2.0 * galaxy_->params().diskScaleHeight)) * 0.5 : 0.0;
    v.band[0] = float(dot(normal, right_));
    v.band[1] = float(dot(normal, up_));
    v.band[2] = float(dot(normal, fwd_));
    v.band[3] = float(height);
    // As many streaking stars as the real crowd round the way: as many as near the Sun at one half.
    constexpr double kSunNeighbourhood = 0.0037;   // stars per cubic light-year
    v.crowd = float(galaxy_ ? clampd(0.5 + 0.18 * std::log2(std::max(galaxy_->density(here), 1e-9) / kSunNeighbourhood), 0.0, 1.0) : 0.5);
    v.bend[0] = float(bendX);
    v.bend[1] = float(bendY);
    return v;
}

}  // namespace wx
