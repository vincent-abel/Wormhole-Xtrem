// The architectural primitives as plain triangles, with no graphics dependency, so that the tests
// can check them.
#include "world/arch_mesh.h"

#include <algorithm>
#include <cmath>

#include "core/math.h"

namespace wx {

namespace {

struct Vec3 {
    float x = 0.0f, y = 0.0f, z = 0.0f;
    Vec3 operator+(const Vec3& o) const { return {x + o.x, y + o.y, z + o.z}; }
    Vec3 operator-(const Vec3& o) const { return {x - o.x, y - o.y, z - o.z}; }
    Vec3 operator*(float s) const { return {x * s, y * s, z * s}; }
};

Vec3 cross3(const Vec3& a, const Vec3& b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

Vec3 norm3(const Vec3& v) {
    const float l = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
    return l > 1e-6f ? Vec3{v.x / l, v.y / l, v.z / l} : Vec3{0.0f, 1.0f, 0.0f};
}

void pushTri(std::vector<ArchVertex>& out, const Vec3& a, const Vec3& b, const Vec3& c) {
    const Vec3 n = norm3(cross3(b - a, c - a));
    out.push_back({a.x, a.y, a.z, n.x, n.y, n.z});
    out.push_back({b.x, b.y, b.z, n.x, n.y, n.z});
    out.push_back({c.x, c.y, c.z, n.x, n.y, n.z});
}

void pushTriN(std::vector<ArchVertex>& out, const Vec3& a, const Vec3& na, const Vec3& b, const Vec3& nb,
              const Vec3& c, const Vec3& nc) {
    out.push_back({a.x, a.y, a.z, na.x, na.y, na.z});
    out.push_back({b.x, b.y, b.z, nb.x, nb.y, nb.z});
    out.push_back({c.x, c.y, c.z, nc.x, nc.y, nc.z});
}

void pushQuad(std::vector<ArchVertex>& out, const Vec3& a, const Vec3& b, const Vec3& c, const Vec3& d) {
    pushTri(out, a, b, c);
    pushTri(out, a, c, d);
}

void pushQuadN(std::vector<ArchVertex>& out, const Vec3& a, const Vec3& na, const Vec3& b, const Vec3& nb,
               const Vec3& c, const Vec3& nc, const Vec3& d, const Vec3& nd) {
    pushTriN(out, a, na, b, nb, c, nc);
    pushTriN(out, a, na, c, nc, d, nd);
}

// 1. BevelBox: vertical corners and top rim beveled at 45 degrees, flat bottom y=0.
void buildBevelBox(std::vector<ArchVertex>& out) {
    constexpr float b = 0.085f;
    constexpr float s = 1.0f - b;
    constexpr float h = 1.0f - b;

    const Vec3 bot[8] = {
        { s, 0.0f,  1.0f}, { 1.0f, 0.0f,  s}, { 1.0f, 0.0f, -s}, { s, 0.0f, -1.0f},
        {-s, 0.0f, -1.0f}, {-1.0f, 0.0f, -s}, {-1.0f, 0.0f,  s}, {-s, 0.0f,  1.0f},
    };
    Vec3 mid[8];
    for (int i = 0; i < 8; ++i) mid[i] = {bot[i].x, h, bot[i].z};

    const Vec3 top[4] = {
        { s, 1.0f,  s}, { s, 1.0f, -s}, {-s, 1.0f, -s}, {-s, 1.0f,  s},
    };

    // Vertical walls and vertical corner chamfers (7->0->1->... goes CCW from +Y).
    for (int i = 0; i < 8; ++i) {
        const int next = (i + 1) & 7;
        pushQuad(out, bot[i], bot[next], mid[next], mid[i]);
    }
    const Vec3 botCenter{0.0f, 0.0f, 0.0f};
    for (int i = 0; i < 8; ++i) {
        const int next = (i + 1) & 7;
        pushTri(out, botCenter, bot[next], bot[i]);
    }
    pushQuad(out, mid[7], mid[0], top[0], top[3]);
    pushTri(out, mid[0], mid[1], top[0]);
    pushQuad(out, mid[1], mid[2], top[1], top[0]);
    pushTri(out, mid[2], mid[3], top[1]);
    pushQuad(out, mid[3], mid[4], top[2], top[1]);
    pushTri(out, mid[4], mid[5], top[2]);
    pushQuad(out, mid[5], mid[6], top[3], top[2]);
    pushTri(out, mid[6], mid[7], top[3]);
    pushQuad(out, top[3], top[0], top[1], top[2]);
}

// 2. TaperBox: bottom [-1,1], top [-0.66, 0.66], slightly beveled top rim
void buildTaperBox(std::vector<ArchVertex>& out) {
    constexpr float t = 0.68f;
    const Vec3 b[4] = {{-1, 0, 1}, {1, 0, 1}, {1, 0, -1}, {-1, 0, -1}};
    const Vec3 u[4] = {{-t, 1, t}, {t, 1, t}, {t, 1, -t}, {-t, 1, -t}};
    for (int i = 0; i < 4; ++i) {
        const int n = (i + 1) & 3;
        pushQuad(out, b[i], b[n], u[n], u[i]);
    }
    pushQuad(out, u[0], u[1], u[2], u[3]);  // +Y top
    pushQuad(out, b[3], b[2], b[1], b[0]);  // -Y bottom
}

// 3. SlantRoof: sloped wedge rising from y=0 at z=-1 to y=1 at z=+1
void buildSlantRoof(std::vector<ArchVertex>& out) {
    const Vec3 fl{-1, 0, -1}, fr{1, 0, -1};
    const Vec3 bl{-1, 0,  1}, br{1, 0,  1};
    const Vec3 tl{-1, 1,  1}, tr{1, 1,  1};
    pushQuad(out, tl, tr, fr, fl);  // sloped top (+Y, -Z normal)
    pushQuad(out, bl, br, tr, tl);  // vertical back (+Z)
    pushQuad(out, fl, fr, br, bl);  // bottom (-Y)
    pushTri(out, fl, bl, tl);       // -X side triangle
    pushTri(out, br, fr, tr);       // +X side triangle
}

// 4. GableRoof: pitched gable roof with ridge along Z (x=0, y=1, z in [-1, 1])
void buildGableRoof(std::vector<ArchVertex>& out) {
    const Vec3 bfl{-1, 0,  1}, bfr{1, 0,  1}, bbr{1, 0, -1}, bbl{-1, 0, -1};
    const Vec3 rf{0, 1,  1}, rb{0, 1, -1};
    pushQuad(out, bfr, bbr, rb, rf);  // +X slope
    pushQuad(out, bbl, bfl, rf, rb);  // -X slope
    pushTri(out, bfl, bfr, rf);       // +Z gable triangle
    pushTri(out, bbr, bbl, rb);       // -Z gable triangle
    pushQuad(out, bbr, bfr, bfl, bbl);  // bottom -Y
}

// 5. HipRoof: 4-way hipped roof with ridge along Z from z=-0.42 to +0.42 at y=1
void buildHipRoof(std::vector<ArchVertex>& out) {
    constexpr float r = 0.42f;
    const Vec3 bfl{-1, 0,  1}, bfr{1, 0,  1}, bbr{1, 0, -1}, bbl{-1, 0, -1};
    const Vec3 rf{0, 1, r}, rb{0, 1, -r};
    pushQuad(out, bfr, bbr, rb, rf);    // +X trapezoid
    pushQuad(out, bbl, bfl, rf, rb);    // -X trapezoid
    pushTri(out, bfl, bfr, rf);         // +Z hip triangle
    pushTri(out, bbr, bbl, rb);         // -Z hip triangle
    pushQuad(out, bbr, bfr, bfl, bbl);  // bottom -Y
}

// 6. Cone: smooth circular cone radius 1 in XZ, apex (0,1,0)
void buildCone(std::vector<ArchVertex>& out) {
    constexpr int kSegs = 24;
    const float invR2 = 1.0f / std::sqrt(2.0f);
    const Vec3 bottomC{0, 0, 0};
    for (int i = 0; i < kSegs; ++i) {
        const float a0 = float(2.0 * kPi * double(i) / double(kSegs));
        const float a1 = float(2.0 * kPi * double(i + 1) / double(kSegs));
        const float am = 0.5f * (a0 + a1);
        const Vec3 p0{std::sin(a0), 0.0f, std::cos(a0)};
        const Vec3 p1{std::sin(a1), 0.0f, std::cos(a1)};
        const Vec3 apex{0.0f, 1.0f, 0.0f};
        const Vec3 n0{std::sin(a0) * invR2, invR2, std::cos(a0) * invR2};
        const Vec3 n1{std::sin(a1) * invR2, invR2, std::cos(a1) * invR2};
        const Vec3 nm{std::sin(am) * invR2, invR2, std::cos(am) * invR2};
        pushTriN(out, p0, n0, p1, n1, apex, nm);
        pushTri(out, bottomC, p1, p0);
    }
}

// 7. Cylinder: smooth barrel radius 1 in XZ, y in [0, 1], crisp flat caps
void buildCylinder(std::vector<ArchVertex>& out) {
    constexpr int kSegs = 24;
    const Vec3 topC{0, 1, 0};
    const Vec3 botC{0, 0, 0};
    for (int i = 0; i < kSegs; ++i) {
        const float a0 = float(2.0 * kPi * double(i) / double(kSegs));
        const float a1 = float(2.0 * kPi * double(i + 1) / double(kSegs));
        const Vec3 n0{std::sin(a0), 0.0f, std::cos(a0)};
        const Vec3 n1{std::sin(a1), 0.0f, std::cos(a1)};
        const Vec3 b0{n0.x, 0.0f, n0.z}, b1{n1.x, 0.0f, n1.z};
        const Vec3 t0{n0.x, 1.0f, n0.z}, t1{n1.x, 1.0f, n1.z};
        pushQuadN(out, b0, n0, b1, n1, t1, n1, t0, n0);
        pushTri(out, topC, t0, t1);
        pushTri(out, botC, b1, b0);
    }
}

// 8. Dome: smooth hemisphere radius 1 in XZ, y in [0, 1]
void buildDome(std::vector<ArchVertex>& out) {
    constexpr int kSlices = 24;
    constexpr int kStacks = 9;
    const Vec3 botC{0, 0, 0};
    for (int st = 0; st < kStacks; ++st) {
        const float phi0 = float((kPi * 0.5) * double(st) / double(kStacks));
        const float phi1 = float((kPi * 0.5) * double(st + 1) / double(kStacks));
        const float y0 = std::cos(phi0), r0 = std::sin(phi0);
        const float y1 = std::cos(phi1), r1 = std::sin(phi1);
        for (int sl = 0; sl < kSlices; ++sl) {
            const float th0 = float(2.0 * kPi * double(sl) / double(kSlices));
            const float th1 = float(2.0 * kPi * double(sl + 1) / double(kSlices));
            const Vec3 p00{r0 * std::sin(th0), y0, r0 * std::cos(th0)};
            const Vec3 p01{r0 * std::sin(th1), y0, r0 * std::cos(th1)};
            const Vec3 p10{r1 * std::sin(th0), y1, r1 * std::cos(th0)};
            const Vec3 p11{r1 * std::sin(th1), y1, r1 * std::cos(th1)};
            if (st == 0) {
                pushTriN(out, p00, norm3(p00), p10, norm3(p10), p11, norm3(p11));
            } else {
                pushQuadN(out, p00, norm3(p00), p10, norm3(p10), p11, norm3(p11), p01, norm3(p01));
            }
            if (st == kStacks - 1) {
                pushTri(out, botC, p11, p10);
            }
        }
    }
}

// 9. Arch: pierced architectural portal along Z with two solid piers + semicircular crown
void buildArch(std::vector<ArchVertex>& out) {
    constexpr float kPierX = 0.70f;
    constexpr float kSpringY = 0.44f;
    constexpr float kCrownY = 0.80f;
    constexpr int kSegs = 16;

    auto pushPier = [&](float x0, float x1) {
        const Vec3 f0{x0, 0, 1}, f1{x1, 0, 1}, f2{x1, kSpringY, 1}, f3{x0, kSpringY, 1};
        const Vec3 b0{x0, 0, -1}, b1{x1, 0, -1}, b2{x1, kSpringY, -1}, b3{x0, kSpringY, -1};
        pushQuad(out, f0, f1, f2, f3);  // front +Z
        pushQuad(out, b1, b0, b3, b2);  // back -Z
        pushQuad(out, f1, b1, b2, f2);  // +X inner/outer
        pushQuad(out, b0, f0, f3, b3);  // -X inner/outer
        pushQuad(out, b1, b0, f0, f1);  // bottom -Y
    };
    pushPier(-1.0f, -kPierX);
    pushPier(kPierX, 1.0f);

    Vec3 inner[kSegs + 1];
    Vec3 outer[kSegs + 1];
    for (int i = 0; i <= kSegs; ++i) {
        const float u = float(i) / float(kSegs);
        const float ang = float(kPi) * (1.0f - u);
        inner[i] = {kPierX * std::cos(ang), kSpringY + (kCrownY - kSpringY) * std::sin(ang), 0.0f};
        if (i < 4) {
            outer[i] = {-1.0f, kSpringY + (1.0f - kSpringY) * (float(i) / 4.0f), 0.0f};
        } else if (i <= 12) {
            outer[i] = {-1.0f + 2.0f * (float(i - 4) / 8.0f), 1.0f, 0.0f};
        } else {
            outer[i] = {1.0f, 1.0f - (1.0f - kSpringY) * (float(i - 12) / 4.0f), 0.0f};
        }
    }

    for (int i = 0; i < kSegs; ++i) {
        const Vec3 if0{inner[i].x, inner[i].y, 1.0f};
        const Vec3 if1{inner[i + 1].x, inner[i + 1].y, 1.0f};
        const Vec3 of0{outer[i].x, outer[i].y, 1.0f};
        const Vec3 of1{outer[i + 1].x, outer[i + 1].y, 1.0f};

        const Vec3 ib0{inner[i].x, inner[i].y, -1.0f};
        const Vec3 ib1{inner[i + 1].x, inner[i + 1].y, -1.0f};
        const Vec3 ob0{outer[i].x, outer[i].y, -1.0f};
        const Vec3 ob1{outer[i + 1].x, outer[i + 1].y, -1.0f};

        pushQuad(out, of0, if0, if1, of1);  // front +Z spandrel
        pushQuad(out, ib0, ob0, ob1, ib1);  // back -Z spandrel
        pushQuad(out, ib1, if1, if0, ib0);  // inner arch intrados
        pushQuad(out, of0, of1, ob1, ob0);  // outer rim / top lintel
    }
}

// 10. Sawtooth: industrial 3-bay north-light sawtooth roof with skylight steps
void buildSawtooth(std::vector<ArchVertex>& out) {
    constexpr int kBays = 3;
    constexpr float kBaseY = 0.12f;
    // Bottom slab
    const Vec3 b0{-1, 0, 1}, b1{1, 0, 1}, b2{1, 0, -1}, b3{-1, 0, -1};
    const Vec3 m0{-1, kBaseY, 1}, m1{1, kBaseY, 1}, m2{1, kBaseY, -1}, m3{-1, kBaseY, -1};
    pushQuad(out, b0, b1, m1, m0);  // +Z skirt
    pushQuad(out, b2, b3, m3, m2);  // -Z skirt
    pushQuad(out, b1, b2, m2, m1);  // +X skirt
    pushQuad(out, b3, b0, m0, m3);  // -X skirt
    pushQuad(out, b3, b2, b1, b0);  // bottom -Y

    for (int i = 0; i < kBays; ++i) {
        const float x0 = -1.0f + 2.0f * float(i) / float(kBays);
        const float x1 = -1.0f + 2.0f * float(i + 1) / float(kBays);
        const float xp = x0 + (x1 - x0) * 0.78f;

        const Vec3 fl{x0, kBaseY, 1}, fr{x1, kBaseY, 1}, fp{xp, 1.0f, 1};
        const Vec3 bl{x0, kBaseY, -1}, br{x1, kBaseY, -1}, bp{xp, 1.0f, -1};
        pushTri(out, fl, fr, fp);        // +Z gable
        pushTri(out, br, bl, bp);        // -Z gable
        pushQuad(out, fl, fp, bp, bl);   // long pitched slope
        pushQuad(out, fp, fr, br, bp);   // steep skylight face
    }
}

// 11. Foliage: 4 overlapping sculpted organic foliage spheres inside [-1,1]x[0,1]x[-1,1]
void buildFoliage(std::vector<ArchVertex>& out) {
    struct Puff {
        float cx, cy, cz;
        float rx, ry, rz;
        float phase;
    };
    const Puff puffs[4] = {
        { 0.00f, 0.56f,  0.00f, 0.62f, 0.44f, 0.62f, 0.3f},
        { 0.40f, 0.42f,  0.22f, 0.52f, 0.36f, 0.52f, 1.7f},
        {-0.42f, 0.46f,  0.16f, 0.50f, 0.36f, 0.50f, 3.1f},
        { 0.04f, 0.40f, -0.40f, 0.52f, 0.36f, 0.50f, 4.9f},
    };
    constexpr int kSlices = 14;
    constexpr int kStacks = 8;

    for (const Puff& p : puffs) {
        auto vertAt = [&](int st, int sl, Vec3& pos, Vec3& norm) {
            const float phi = float(kPi) * float(st) / float(kStacks);
            const float th = float(2.0 * kPi) * float(sl) / float(kSlices);
            const float sp = std::sin(phi);
            const Vec3 dir{sp * std::sin(th), std::cos(phi), sp * std::cos(th)};
            const float bump = 1.0f + 0.06f * std::sin(dir.x * 5.0f + p.phase) * std::cos(dir.z * 5.0f - p.phase);
            pos = {p.cx + dir.x * p.rx * bump, p.cy + dir.y * p.ry * bump, p.cz + dir.z * p.rz * bump};
            norm = norm3({dir.x / p.rx, dir.y / p.ry, dir.z / p.rz});
        };

        for (int st = 0; st < kStacks; ++st) {
            for (int sl = 0; sl < kSlices; ++sl) {
                Vec3 p00, n00, p01, n01, p10, n10, p11, n11;
                vertAt(st, sl, p00, n00);
                vertAt(st, sl + 1, p01, n01);
                vertAt(st + 1, sl, p10, n10);
                vertAt(st + 1, sl + 1, p11, n11);
                if (st > 0) pushTriN(out, p00, n00, p10, n10, p11, n11);
                if (st < kStacks - 1) pushTriN(out, p00, n00, p11, n11, p01, n01);
            }
        }
    }
}

// An axis-aligned box from (x0, y0, z0) to (x1, y1, z1), all six faces.
void pushBox(std::vector<ArchVertex>& out, float x0, float x1, float y0, float y1, float z0, float z1) {
    const Vec3 a{x0, y0, z1}, b{x1, y0, z1}, c{x1, y1, z1}, d{x0, y1, z1};
    const Vec3 e{x0, y0, z0}, f{x1, y0, z0}, g{x1, y1, z0}, h{x0, y1, z0};
    pushQuad(out, a, b, c, d);  // +Z
    pushQuad(out, f, e, h, g);  // -Z
    pushQuad(out, b, f, g, c);  // +X
    pushQuad(out, e, a, d, h);  // -X
    pushQuad(out, d, c, g, h);  // +Y
    pushQuad(out, e, f, b, a);  // -Y
}

// A bar of half thickness `t` in the x-y plane from p to q, through z in [z0, z1].
void pushBar(std::vector<ArchVertex>& out, float px, float py, float qx, float qy, float t, float z0, float z1) {
    const float dx = qx - px, dy = qy - py, l = std::sqrt(dx * dx + dy * dy);
    const float nx = -dy / l * t, ny = dx / l * t;
    const Vec3 a{px - nx, py - ny, z1}, b{qx - nx, qy - ny, z1}, c{qx + nx, qy + ny, z1}, d{px + nx, py + ny, z1};
    const Vec3 e{px - nx, py - ny, z0}, f{qx - nx, qy - ny, z0}, g{qx + nx, qy + ny, z0}, h{px + nx, py + ny, z0};
    pushQuad(out, a, b, c, d);
    pushQuad(out, f, e, h, g);
    pushQuad(out, e, f, b, a);
    pushQuad(out, d, c, g, h);
}

// 12. Brace: a frame of four bars with both diagonals between its inner corners.
void buildBrace(std::vector<ArchVertex>& out) {
    constexpr float b = 0.055f;
    pushBox(out, -1.0f, 1.0f, 0.0f, b, -1.0f, 1.0f);
    pushBox(out, -1.0f, 1.0f, 1.0f - b, 1.0f, -1.0f, 1.0f);
    pushBox(out, -1.0f, -1.0f + b, b, 1.0f - b, -1.0f, 1.0f);
    pushBox(out, 1.0f - b, 1.0f, b, 1.0f - b, -1.0f, 1.0f);
    // The diagonals stay inside the frame: their ends are pulled in by their own half thickness.
    constexpr float t = 0.03f, i = 1.0f - b - 0.04f, lo = b + 0.02f, hi = 1.0f - b - 0.02f;
    pushBar(out, -i, lo, i, hi, t, -0.8f, 0.8f);
    pushBar(out, -i, hi, i, lo, t, -0.8f, 0.8f);
}

// 13. Crenel: a wall up to 0.55 crowned by five merlons.
void buildCrenel(std::vector<ArchVertex>& out) {
    constexpr float kWallY = 0.55f;
    pushBox(out, -1.0f, 1.0f, 0.0f, kWallY, -1.0f, 1.0f);
    for (int k = 0; k < 5; ++k) {
        const float x0 = -1.0f + float(2 * k) * (2.0f / 9.0f);
        pushBox(out, x0, x0 + 2.0f / 9.0f, kWallY, 1.0f, -1.0f, 1.0f);
    }
}

// 14. Dormer: a cheek-walled box under a little gable roof whose ridge runs along z.
void buildDormer(std::vector<ArchVertex>& out) {
    constexpr float kEaveY = 0.58f, kWallX = 0.78f;
    pushBox(out, -kWallX, kWallX, 0.0f, kEaveY, -1.0f, 0.86f);
    // The roof overhangs the cheeks and the front.
    const Vec3 bfl{-1, kEaveY - 0.06f, 1}, bfr{1, kEaveY - 0.06f, 1}, bbr{1, kEaveY - 0.06f, -1}, bbl{-1, kEaveY - 0.06f, -1};
    const Vec3 rf{0, 1, 1}, rb{0, 1, -1};
    pushQuad(out, bfr, bbr, rb, rf);
    pushQuad(out, bbl, bfl, rf, rb);
    pushTri(out, bfl, bfr, rf);
    pushTri(out, bbr, bbl, rb);
    pushQuad(out, bbr, bfr, bfl, bbl);
}

// 15. Spire: an eight-sided needle that tapers in a slight curve, on a collar, with a ring a third of the way up.
void buildSpire(std::vector<ArchVertex>& out) {
    constexpr int kSides = 8;
    // Profile of {radius, height} from the bottom to the tip.
    const float profile[][2] = {{1.0f, 0.0f}, {1.0f, 0.05f}, {0.74f, 0.08f}, {0.62f, 0.30f}, {0.78f, 0.32f},
                                {0.78f, 0.35f}, {0.52f, 0.37f}, {0.36f, 0.58f}, {0.20f, 0.78f}, {0.08f, 0.93f}, {0.0f, 1.0f}};
    const int rows = int(sizeof(profile) / sizeof(profile[0]));
    for (int r = 0; r + 1 < rows; ++r)
        for (int i = 0; i < kSides; ++i) {
            const float a0 = float(2.0 * kPi * (i + 0.5) / kSides), a1 = float(2.0 * kPi * (i + 1.5) / kSides);
            const Vec3 p00{profile[r][0] * std::sin(a0), profile[r][1], profile[r][0] * std::cos(a0)};
            const Vec3 p01{profile[r][0] * std::sin(a1), profile[r][1], profile[r][0] * std::cos(a1)};
            const Vec3 p10{profile[r + 1][0] * std::sin(a0), profile[r + 1][1], profile[r + 1][0] * std::cos(a0)};
            const Vec3 p11{profile[r + 1][0] * std::sin(a1), profile[r + 1][1], profile[r + 1][0] * std::cos(a1)};
            if (profile[r + 1][0] <= 0.0f) pushTri(out, p00, p01, p10);
            else pushQuad(out, p00, p01, p11, p10);
        }
    for (int i = 0; i < kSides; ++i) {
        const float a0 = float(2.0 * kPi * (i + 0.5) / kSides), a1 = float(2.0 * kPi * (i + 1.5) / kSides);
        pushTri(out, {0, 0, 0}, {std::sin(a1), 0, std::cos(a1)}, {std::sin(a0), 0, std::cos(a0)});
    }
}

// 16. Palisade: seven six-sided stakes along x, sharpened at the top.
void buildPalisade(std::vector<ArchVertex>& out) {
    constexpr int kStakes = 7, kSides = 6;
    constexpr float kShaftY = 0.80f;
    const float rx = 1.0f / kStakes;
    for (int s = 0; s < kStakes; ++s) {
        const float cx = -1.0f + rx * float(2 * s + 1);
        const float lean = 0.03f * float((s * 5) % 3 - 1);
        for (int i = 0; i < kSides; ++i) {
            const float a0 = float(2.0 * kPi * i / kSides), a1 = float(2.0 * kPi * (i + 1) / kSides);
            const Vec3 b0{cx + 0.92f * rx * std::sin(a0), 0, 0.92f * std::cos(a0)}, b1{cx + 0.92f * rx * std::sin(a1), 0, 0.92f * std::cos(a1)};
            const Vec3 t0{b0.x, kShaftY + lean, b0.z}, t1{b1.x, kShaftY + lean, b1.z};
            const Vec3 tip{cx, 1.0f, 0.0f};
            pushQuad(out, b0, b1, t1, t0);
            pushTri(out, t0, t1, tip);
        }
    }
}

// 17. FinRow: ten blades, each a fiftieth of the width thick, set across the full depth.
void buildFinRow(std::vector<ArchVertex>& out) {
    constexpr int kFins = 10;
    constexpr float t = 0.02f;
    for (int k = 0; k < kFins; ++k) {
        const float cx = -1.0f + t + (2.0f - 2.0f * t) * float(k) / float(kFins - 1);
        pushBox(out, cx - t, cx + t, 0.0f, 1.0f, -1.0f, 1.0f);
    }
}

}  // namespace

std::vector<ArchVertex> generateArchMesh(ArchShape shape) {
    std::vector<ArchVertex> verts;
    switch (shape) {
    case ArchShape::BevelBox:  buildBevelBox(verts);  break;
    case ArchShape::TaperBox:  buildTaperBox(verts);  break;
    case ArchShape::SlantRoof: buildSlantRoof(verts); break;
    case ArchShape::GableRoof: buildGableRoof(verts); break;
    case ArchShape::HipRoof:   buildHipRoof(verts);   break;
    case ArchShape::Cone:      buildCone(verts);      break;
    case ArchShape::Cylinder:  buildCylinder(verts);  break;
    case ArchShape::Dome:      buildDome(verts);      break;
    case ArchShape::Arch:      buildArch(verts);      break;
    case ArchShape::Sawtooth:  buildSawtooth(verts);  break;
    case ArchShape::Foliage:   buildFoliage(verts);   break;
    case ArchShape::Brace:     buildBrace(verts);     break;
    case ArchShape::Crenel:    buildCrenel(verts);    break;
    case ArchShape::Dormer:    buildDormer(verts);    break;
    case ArchShape::Spire:     buildSpire(verts);     break;
    case ArchShape::Palisade:  buildPalisade(verts);  break;
    case ArchShape::FinRow:    buildFinRow(verts);    break;
    case ArchShape::Count:     break;
    }
    return verts;
}

}  // namespace wx

namespace wx {

namespace {

struct LoftFrame {
    float scale = 1.0f, turn = 0.0f, dScale = 0.0f;   // dScale: change of the scale per metre up
};

LoftFrame loftFrameAt(const LoftSpec& s, float y) {
    const float span = std::max(0.01f, s.loftTop - s.loftBottom);
    const float t = std::clamp((y - s.loftBottom) / span, 0.0f, 1.0f);
    const float pi = float(kPi);
    LoftFrame f;
    f.scale = (1.0f + (s.taper - 1.0f) * t) * (1.0f + s.bulge * std::sin(pi * t));
    f.turn = s.twist * t;
    const bool inside = y > s.loftBottom && y < s.loftTop;
    f.dScale = inside ? ((s.taper - 1.0f) * (1.0f + s.bulge * std::sin(pi * t)) +
                         (1.0f + (s.taper - 1.0f) * t) * s.bulge * pi * std::cos(pi * t)) / span
                      : 0.0f;
    return f;
}

// A point of the superellipse of half sizes (a, b) at angle `theta`, and its outward normal.
void superPoint(float a, float b, float e, float theta, float& x, float& z, float& nx, float& nz) {
    const float c = std::cos(theta), s = std::sin(theta);
    const float p = 2.0f / e;
    const float ac = std::pow(std::fabs(c), p), as = std::pow(std::fabs(s), p);
    x = a * std::copysign(ac, c);
    z = b * std::copysign(as, s);
    // Gradient of |x/a|^e + |z/b|^e.
    const float gx = std::copysign(std::pow(std::fabs(x / a), e - 1.0f), x) / a;
    const float gz = std::copysign(std::pow(std::fabs(z / b), e - 1.0f), z) / b;
    const float l = std::sqrt(gx * gx + gz * gz);
    if (l > 1e-8f) {
        nx = gx / l;
        nz = gz / l;
    } else {
        nx = c;
        nz = s;
    }
}

struct OutlinePoint {
    float x, z, nx, nz, u;
};

// The outline sampled clockwise seen from above (so `u` runs along cross(up, normal)), its first
// point repeated at the end so that `u` can wrap.
std::vector<OutlinePoint> loftOutline(float a, float b, float e, int n, float& length) {
    std::vector<OutlinePoint> pts(size_t(n) + 1);
    length = 0.0f;
    for (int i = 0; i <= n; ++i) {
        const float theta = -2.0f * float(kPi) * float(i % n) / float(n);
        OutlinePoint& o = pts[size_t(i)];
        superPoint(a, b, e, theta, o.x, o.z, o.nx, o.nz);
        if (i > 0) length += std::hypot(o.x - pts[size_t(i) - 1].x, o.z - pts[size_t(i) - 1].z);
        o.u = length;
    }
    return pts;
}

}  // namespace

void buildLoftMesh(const LoftSpec& spec, float halfW, float halfD, float bottom, float top, int lod,
                   std::vector<LoftVertex>& vertices, std::vector<uint32_t>& indices) {
    if (spec.kind == LoftKind::None || top <= bottom) return;
    const bool sculpted = spec.twist != 0.0f || spec.bulge != 0.0f || spec.taper != 1.0f;
    const int around = lod == 0 ? (spec.exponent > 3.0f ? 64 : 48) : (spec.exponent > 3.0f ? 24 : 16);
    float length = 1.0f;
    // A band stands out from the outline, but stays inside the box grown by `out`.
    const float grow = spec.kind == LoftKind::Band ? spec.out : 0.0f;
    const std::vector<OutlinePoint> ref = loftOutline(halfW, halfD, spec.exponent, around, length);
    const size_t firstIndex = indices.size();     // the triangles of this mesh start here

    auto place = [&](const OutlinePoint& o, float y, float outBy, float ny, bool flatUp) {
        const LoftFrame f = loftFrameAt(spec, y);
        const float c = std::cos(f.turn), s = std::sin(f.turn);
        const float px = o.x * f.scale + o.nx * outBy, pz = o.z * f.scale + o.nz * outBy;
        LoftVertex v;
        v.px = px * c - pz * s;
        v.pz = px * s + pz * c;
        v.py = y;
        float nx = o.nx * c - o.nz * s, nz = o.nx * s + o.nz * c, nyy = ny;
        if (!flatUp && ny == 0.0f) nyy = -f.dScale * (o.x * o.nx + o.z * o.nz);
        if (flatUp) nx = nz = 0.0f;
        const float l = std::sqrt(nx * nx + nyy * nyy + nz * nz);
        v.nx = nx / l;
        v.ny = nyy / l;
        v.nz = nz / l;
        v.u = o.u;
        v.len = length;
        vertices.push_back(v);
    };
    // A strip of quads between two rings of the outline already placed at `r0` and `r1`.
    auto strip = [&](uint32_t r0, uint32_t r1) {
        for (int i = 0; i < around; ++i) {
            const uint32_t a = r0 + uint32_t(i), b = r0 + uint32_t(i) + 1, c = r1 + uint32_t(i) + 1, d = r1 + uint32_t(i);
            indices.insert(indices.end(), {a, b, c, a, c, d});
        }
    };
    auto ring = [&](float y, float outBy, float ny, bool flatUp) {
        const uint32_t start = uint32_t(vertices.size());
        for (const OutlinePoint& o : ref) place(o, y, outBy, ny, flatUp);
        return start;
    };

    if (spec.kind == LoftKind::Body) {
        int levels = 1;
        if (sculpted) levels = std::max(1, int(std::ceil((top - bottom) / (lod == 0 ? 7.0f : 28.0f))));
        uint32_t prev = ring(bottom, 0.0f, 0.0f, false);
        for (int k = 1; k <= levels; ++k) {
            const uint32_t next = ring(bottom + (top - bottom) * float(k) / float(levels), 0.0f, 0.0f, false);
            strip(prev, next);
            prev = next;
        }
        // The roof: a fan from the middle, over a ring of its own facing up.
        const uint32_t edge = ring(top, 0.0f, 1.0f, true);
        const uint32_t centre = uint32_t(vertices.size());
        LoftVertex m;
        m.py = top;
        m.len = length;
        vertices.push_back(m);
        for (int i = 0; i < around; ++i) indices.insert(indices.end(), {centre, edge + uint32_t(i) + 1, edge + uint32_t(i)});
    } else {
        // Bottom face, outer face, top face; the inner edges tuck 0.1 m into the wall.
        const float in = -0.1f;
        const uint32_t b0 = ring(bottom, in, -1.0f, true), b1 = ring(bottom, grow, -1.0f, true);
        const uint32_t s0 = ring(bottom, grow, 0.0f, false), s1 = ring(top, grow, 0.0f, false);
        const uint32_t t0 = ring(top, grow, 1.0f, true), t1 = ring(top, in, 1.0f, true);
        // Flat faces: fix up the normals that `place` zeroed sideways.
        for (uint32_t i = b0; i < s0; ++i) vertices[i].ny = -1.0f;
        strip(b1, b0);
        strip(s0, s1);
        strip(t0, t1);
    }

    // Wind every triangle of this mesh counter-clockwise seen from outside, whatever way the rings
    // ran. Only its own: `indices` may already hold other meshes, whose vertices are elsewhere.
    for (size_t t = firstIndex; t < indices.size(); t += 3) {
        const LoftVertex &a = vertices[indices[t]], &b = vertices[indices[t + 1]], &c = vertices[indices[t + 2]];
        const Vec3 n = cross3(Vec3{b.px - a.px, b.py - a.py, b.pz - a.pz}, Vec3{c.px - a.px, c.py - a.py, c.pz - a.pz});
        const float dot = n.x * (a.nx + b.nx + c.nx) + n.y * (a.ny + b.ny + c.ny) + n.z * (a.nz + b.nz + c.nz);
        if (dot < 0.0f) std::swap(indices[t + 1], indices[t + 2]);
    }
}

}  // namespace wx
