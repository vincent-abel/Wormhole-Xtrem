#include "render/arch_meshes.h"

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
    case ArchShape::Count:     break;
    }
    return verts;
}

ArchMeshLibrary::~ArchMeshLibrary() {
    destroy();
}

void ArchMeshLibrary::init() {
    if (initialized_) return;
    glGenBuffers(kArchShapeCount, vbos_.data());
    for (int s = 0; s < kArchShapeCount; ++s) {
        const std::vector<ArchVertex> verts = generateArchMesh(static_cast<ArchShape>(s));
        counts_[size_t(s)] = GLsizei(verts.size());
        glBindBuffer(GL_ARRAY_BUFFER, vbos_[size_t(s)]);
        glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(verts.size() * sizeof(ArchVertex)), verts.data(), GL_STATIC_DRAW);
    }
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    initialized_ = true;
}

void ArchMeshLibrary::destroy() {
    if (!initialized_) return;
    glDeleteBuffers(kArchShapeCount, vbos_.data());
    vbos_.fill(0);
    counts_.fill(0);
    initialized_ = false;
}

void ArchMeshLibrary::attachVertexBuffer(ArchShape shape) const {
    const size_t idx = size_t(shape);
    glBindBuffer(GL_ARRAY_BUFFER, vbos_[idx]);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(ArchVertex), reinterpret_cast<const void*>(0));
    glVertexAttribDivisor(0, 0);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(ArchVertex),
                          reinterpret_cast<const void*>(3 * sizeof(float)));
    glVertexAttribDivisor(1, 0);
}

GLsizei ArchMeshLibrary::vertexCount(ArchShape shape) const {
    return counts_[size_t(shape)];
}

}  // namespace wx
