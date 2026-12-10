#include "model/tangents.h"

#include <cmath>

namespace wx::model {

void generateTangents(GltfPrimitive& p) {
    const size_t n = p.vertexCount();
    if (n == 0 || p.nrm.size() != n * 3 || p.uv0.size() != n * 2) return;
    std::vector<double> t(n * 3, 0.0), b(n * 3, 0.0);
    for (size_t i = 0; i + 2 < p.idx.size(); i += 3) {
        const uint32_t v[3] = {p.idx[i], p.idx[i + 1], p.idx[i + 2]};
        double e1[3], e2[3];
        for (int k = 0; k < 3; ++k) {
            e1[k] = double(p.pos[v[1] * 3 + k]) - p.pos[v[0] * 3 + k];
            e2[k] = double(p.pos[v[2] * 3 + k]) - p.pos[v[0] * 3 + k];
        }
        const double du1 = double(p.uv0[v[1] * 2]) - p.uv0[v[0] * 2], dv1 = double(p.uv0[v[1] * 2 + 1]) - p.uv0[v[0] * 2 + 1];
        const double du2 = double(p.uv0[v[2] * 2]) - p.uv0[v[0] * 2], dv2 = double(p.uv0[v[2] * 2 + 1]) - p.uv0[v[0] * 2 + 1];
        const double det = du1 * dv2 - du2 * dv1;
        if (std::fabs(det) < 1e-20) continue;
        const double r = 1.0 / det;
        double sdir[3], tdir[3];
        for (int k = 0; k < 3; ++k) {
            sdir[k] = (dv2 * e1[k] - dv1 * e2[k]) * r;
            tdir[k] = (du1 * e2[k] - du2 * e1[k]) * r;
        }
        for (uint32_t vi : v)
            for (int k = 0; k < 3; ++k) {
                t[vi * 3 + k] += sdir[k];
                b[vi * 3 + k] += tdir[k];
            }
    }
    p.tan.assign(n * 4, 0.0f);
    for (size_t i = 0; i < n; ++i) {
        const double nx = p.nrm[i * 3], ny = p.nrm[i * 3 + 1], nz = p.nrm[i * 3 + 2];
        double tx = t[i * 3], ty = t[i * 3 + 1], tz = t[i * 3 + 2];
        const double d = nx * tx + ny * ty + nz * tz;
        tx -= nx * d;
        ty -= ny * d;
        tz -= nz * d;
        double len = std::sqrt(tx * tx + ty * ty + tz * tz);
        if (len < 1e-12) {
            // No usable UV direction: any vector across the normal.
            if (std::fabs(nx) < 0.9) { tx = 0; ty = -nz; tz = ny; }
            else { tx = nz; ty = 0; tz = -nx; }
            len = std::sqrt(tx * tx + ty * ty + tz * tz);
            if (len < 1e-12) { tx = 1; ty = 0; tz = 0; len = 1; }
        }
        tx /= len;
        ty /= len;
        tz /= len;
        // Handedness: glTF's V runs down the picture and its normal maps have their green upwards, so
        // w (n x t) must point against the accumulated direction of V.
        const double cx = ny * tz - nz * ty, cy = nz * tx - nx * tz, cz = nx * ty - ny * tx;
        const double w = (cx * b[i * 3] + cy * b[i * 3 + 1] + cz * b[i * 3 + 2]) > 0.0 ? -1.0 : 1.0;
        p.tan[i * 4] = float(tx);
        p.tan[i * 4 + 1] = float(ty);
        p.tan[i * 4 + 2] = float(tz);
        p.tan[i * 4 + 3] = float(w);
    }
}

}  // namespace wx::model
