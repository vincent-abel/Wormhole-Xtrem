// The trees of the far forest as they are kept on the GPU (WildFarProp, WildFarPlant): those of one
// model in patches round the point of the ground they are given in, so that each frame only the
// patches in sight are drawn, at the cost of a test a patch.
#pragma once
#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

#include "core/math.h"
#include "render/view_frustum.h"

namespace wx {

constexpr int kFarTreeFloats = 16;   // floats a tree: x, y, z (metres), then what each renderer keeps

// The trees of the far forest of a renderer, ready for the GPU: all of them, and the patches of each
// of its models (worked out away from the GL thread, handed over on it).
struct FarPatch;
struct FarForestBuffer;

struct FarPatch {
    int first = 0, count = 0;    // its trees, in the list of all of them
    dvec3 middle;                // of the ball round them, metres
    double radiusM = 0;
    bool near = false;           // within `nearM` of the point (see binFarTrees)
};

struct FarForestBuffer {
    std::vector<float> all;
    std::vector<std::vector<FarPatch>> groups;
};

// Appends the trees of one model (`trees`, kFarTreeFloats each) to `all`, patch after patch: first those
// within `nearM` of the point, then the rest, each ring cut in sectors round the point. `tallM`: the
// most a tree reaches above its foot (or below it, the ground as drawn).
inline std::vector<FarPatch> binFarTrees(const std::vector<float>& trees, std::vector<float>& all, double nearM, double tallM) {
    constexpr int kSectors = 16;
    const double rings[3] = {nearM, std::max(nearM * 2.0, 1500.0), 1e30};
    auto binOf = [&](const float* t) {
        const double r = std::hypot(double(t[0]), double(t[2]));
        const int ring = r < rings[0] ? 0 : (r < rings[1] ? 1 : 2);
        const double a = std::atan2(double(t[2]), double(t[0])) / (2.0 * kPi) + 0.5;
        return ring * kSectors + std::clamp(int(a * kSectors), 0, kSectors - 1);
    };
    const size_t n = trees.size() / kFarTreeFloats;
    std::vector<std::pair<int, size_t>> order(n);
    for (size_t i = 0; i < n; ++i) order[i] = {binOf(&trees[i * kFarTreeFloats]), i};
    std::sort(order.begin(), order.end());
    std::vector<FarPatch> patches;
    const int base = int(all.size() / kFarTreeFloats);
    for (size_t k = 0; k < n;) {
        size_t e = k;
        dvec3 lo(1e30, 1e30, 1e30), hi(-1e30, -1e30, -1e30);
        for (; e < n && order[e].first == order[k].first; ++e) {
            const float* t = &trees[order[e].second * kFarTreeFloats];
            lo = dvec3(std::min(lo.x, double(t[0])), std::min(lo.y, double(t[1])), std::min(lo.z, double(t[2])));
            hi = dvec3(std::max(hi.x, double(t[0])), std::max(hi.y, double(t[1])), std::max(hi.z, double(t[2])));
            all.insert(all.end(), t, t + kFarTreeFloats);
        }
        FarPatch p;
        p.first = base + int(k);
        p.count = int(e - k);
        p.middle = (lo + hi) * 0.5;
        p.radiusM = length(hi - lo) * 0.5 + tallM;
        p.near = order[k].first < kSectors;
        patches.push_back(p);
        k = e;
    }
    return patches;
}

// The runs of trees in sight (first, count), those of patches that follow each other in one run;
// `nearOnly`: of the near patches alone.
inline void farRuns(const std::vector<FarPatch>& patches, const SiteView& view, const ViewFrustum& frustum, bool nearOnly, std::vector<std::pair<int, int>>& runs) {
    runs.clear();
    for (const FarPatch& p : patches) {
        if (nearOnly && !p.near) continue;
        if (!frustum.sees(siteRelativeKm(view, p.middle), p.radiusM / 1000.0)) continue;
        if (!runs.empty() && runs.back().first + runs.back().second == p.first) runs.back().second += p.count;
        else runs.push_back({p.first, p.count});
    }
}

}  // namespace wx
