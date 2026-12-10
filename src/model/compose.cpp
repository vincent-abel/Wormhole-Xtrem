#include "model/compose.h"

#include <algorithm>

#include "model/turn.h"

namespace wx::model {

namespace {

// Mirror x (when asked), scale, turn about +Y (+Z towards +X), place: as a 3x4 row-major matrix.
void makeXform(const PrefabRef& r, bool mirrorAll, float out[12]) {
    double cd = 1, sd = 0;
    cosSin(r.yaw, cd, sd);
    const float c = float(cd), s = float(sd);
    const float mx = r.mirrorX ? -1.0f : 1.0f;
    // rows of R(yaw): x' = c x + s z ; z' = -s x + c z
    float m[12] = {c * r.scale * mx, 0, s * r.scale, r.at[0],
                   0, r.scale, 0, r.at[1],
                   -s * r.scale * mx, 0, c * r.scale, r.at[2]};
    if (mirrorAll)
        for (int k = 0; k < 4; ++k) m[k] = -m[k];
    std::copy(m, m + 12, out);
}

void growBox(float lo[3], float hi[3], const float p[3], bool& any) {
    for (int k = 0; k < 3; ++k) {
        lo[k] = any ? std::min(lo[k], p[k]) : p[k];
        hi[k] = any ? std::max(hi[k], p[k]) : p[k];
    }
    any = true;
}

Box placeBox(const Box& b, const float m[12]) {
    float lo[3] = {0, 0, 0}, hi[3] = {0, 0, 0};
    bool any = false;
    for (int corner = 0; corner < 8; ++corner) {
        const float p[3] = {b.cx + (corner & 1 ? b.halfW : -b.halfW), corner & 2 ? b.top : b.bottom, b.cz + (corner & 4 ? b.halfD : -b.halfD)};
        float q[3];
        xformPoint(m, p, q);
        growBox(lo, hi, q, any);
    }
    return {0.5f * (lo[0] + hi[0]), 0.5f * (lo[2] + hi[2]), lo[1], hi[1], 0.5f * (hi[0] - lo[0]), 0.5f * (hi[2] - lo[2])};
}

}  // namespace

void xformPoint(const float m[12], const float p[3], float out[3]) {
    float r[3];
    for (int k = 0; k < 3; ++k) r[k] = m[k * 4] * p[0] + m[k * 4 + 1] * p[1] + m[k * 4 + 2] * p[2] + m[k * 4 + 3];
    std::copy(r, r + 3, out);
}

bool composePrefab(const Prefab& p, const ModelCatalog& cat, const Choice& choice, Composed& out) {
    out = Composed();
    if (choice.refModel.size() != p.refs.size() || choice.refSeeds.size() != p.refs.size()) return false;
    bool any = false;
    // Boxes given by a prefab stand in for those of everything in it: whether a nest, or one it stands in, has some.
    auto boxed = [&](int nest) {
        for (; nest >= 0; nest = p.nests[size_t(nest)].parent)
            if (!p.nests[size_t(nest)].colliders.empty()) return true;
        return !p.colliders.empty();
    };
    std::vector<bool> shown(p.nests.size(), false);   // nests with something drawn
    for (size_t r = 0; r < p.refs.size(); ++r) {
        const int mi = choice.refModel[r];
        if (mi < 0) continue;
        if (size_t(mi) >= cat.models.size()) return false;
        const Model& m = cat.models[size_t(mi)];
        Placed placed;
        placed.model = mi;
        placed.parts = keptParts(m, choice.refSeeds[r]);
        placed.tint = choice.tint;
        makeXform(p.refs[r], choice.mirror, placed.xform);
        for (int corner = 0; corner < 8; ++corner) {
            const float q[3] = {corner & 1 ? m.hi[0] : m.lo[0], corner & 2 ? m.hi[1] : m.lo[1], corner & 4 ? m.hi[2] : m.lo[2]};
            float w[3];
            xformPoint(placed.xform, q, w);
            growBox(out.lo, out.hi, w, any);
        }
        for (int n = p.refs[r].nest; n >= 0; n = p.nests[size_t(n)].parent) shown[size_t(n)] = true;
        if (!boxed(p.refs[r].nest))
            for (const Box& b : m.colliders.empty() ? m.autoColliders : m.colliders) out.solids.push_back(placeBox(b, placed.xform));
        for (const Socket& k : m.sockets) {
            Socket s = k;
            const float q[3] = {k.x, k.y, k.z};
            float w[3];
            xformPoint(placed.xform, q, w);
            s.x = w[0];
            s.y = w[1];
            s.z = w[2];
            const bool mirrored = p.refs[r].mirrorX != choice.mirror;
            s.yaw = (choice.mirror ? -p.refs[r].yaw : p.refs[r].yaw) + (mirrored ? -k.yaw : k.yaw);
            out.sockets.push_back(s);
        }
        out.placed.push_back(std::move(placed));
    }
    const float flip = choice.mirror ? -1.0f : 1.0f;
    auto add = [&](const std::vector<Box>& boxes, const std::vector<Socket>& sockets) {
        for (Box b : boxes) {
            b.cx *= flip;
            out.solids.push_back(b);
        }
        for (Socket k : sockets) {
            k.x *= flip;
            if (choice.mirror) k.yaw = -k.yaw;
            out.sockets.push_back(k);
        }
    };
    static const std::vector<Box> kNone;
    for (size_t n = 0; n < p.nests.size(); ++n)
        if (shown[n]) add(boxed(p.nests[n].parent) ? kNone : p.nests[n].colliders, p.nests[n].sockets);
    add(p.colliders, p.sockets);
    return true;
}

}  // namespace wx::model
