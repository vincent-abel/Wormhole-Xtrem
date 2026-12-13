// Whether a ball round a point of a site's view can be seen through a view-projection: the four side
// planes of its frustum (a shadow caster's box has no near plane worth testing, since what stands
// before it still throws its shadow), for culling instanced things on the CPU.
#pragma once
#include <algorithm>
#include <cmath>

#include "core/math.h"
#include "render/site_common.h"

namespace wx {

struct ViewFrustum {
    double plane[4][4];
    explicit ViewFrustum(const Mat4& vp) {
        const float* m = vp.m;
        for (int k = 0; k < 4; ++k) {
            const int r = k / 2;
            const double s = k % 2 == 0 ? 1.0 : -1.0;
            double p[4];
            for (int c = 0; c < 4; ++c) p[c] = double(m[c * 4 + 3]) + s * double(m[c * 4 + r]);
            const double l = std::sqrt(p[0] * p[0] + p[1] * p[1] + p[2] * p[2]);
            for (int c = 0; c < 4; ++c) plane[k][c] = p[c] / std::max(l, 1e-30);
        }
    }
    // `relKm`: the point as the shaders place it (relative to the camera, km); `radiusKm`: the ball's.
    bool sees(const dvec3& relKm, double radiusKm) const {
        for (const auto& p : plane)
            if (p[0] * relKm.x + p[1] * relKm.y + p[2] * relKm.z + p[3] < -radiusKm) return false;
        return true;
    }
};

// A point of the site's own metres (x east, y up, z north) as the shaders place it: km from the camera.
inline dvec3 siteRelativeKm(const SiteView& view, const dvec3& m) { return view.originKm + (view.east * m.x + view.up * m.y + view.north * m.z) / 1000.0; }

}  // namespace wx
