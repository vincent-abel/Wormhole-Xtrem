#include "render/site_renderer.h"

#include <cmath>
#include <cstddef>

#include "core/hash.h"
#include "render/gl_util.h"

namespace wx {

namespace {

constexpr double kPeopleRangeM = 280.0;

// Every program places a point given in the site's metres the same way.
const char* kPlacement = R"(
uniform mat4 uViewProj;
uniform mat3 uAxes;        // columns: east, up, north
uniform vec3 uOrigin;      // km, relative to the camera
vec3 placed(vec3 metres) { return uOrigin + uAxes * (metres * 0.001); }
)";
const char* kLighting = R"(
uniform vec3 uSunDir, uSunColor, uSky;
uniform float uNight;      // 0 by day .. 1 at night
vec3 lit(vec3 albedo, vec3 n) {
    return albedo * (max(dot(n, uSunDir), 0.0) * uSunColor + uSky * 0.35 + 0.02);
}
vec3 haze(vec3 col, float distKm) { return mix(col, uSky * (1.0 - uNight), 1.0 - exp(-distKm / 14.0)); }
)";

const char* kBuildingVs = R"(
layout(location=0) in vec3 aPos; layout(location=1) in vec3 aNormal;
layout(location=2) in vec4 aBox;    // x, z, half width, half depth
layout(location=3) in vec4 aInfo;   // height, style, seed
out vec3 vRel; out vec3 vNormal; out vec2 vFace; out vec3 vInfo; out float vRoof;
void main() {
    vec3 local = vec3(aBox.x + aPos.x * aBox.z, mix(-4.0, aInfo.x, aPos.y), aBox.y + aPos.z * aBox.w);
    vRel = placed(local);
    vNormal = uAxes * aNormal;
    vFace = vec2(abs(aNormal.x) > 0.5 ? local.z : local.x, local.y);
    vInfo = aInfo.xyz;
    vRoof = aNormal.y;
    gl_Position = uViewProj * vec4(vRel, 1.0);
})";
const char* kBuildingFs = R"(
in vec3 vRel; in vec3 vNormal; in vec2 vFace; in vec3 vInfo; in float vRoof;
out vec4 oCol;
float hash(vec2 p) { return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453); }
void main() {
    const vec3 walls[4] = vec3[4](vec3(0.62, 0.60, 0.57), vec3(0.72, 0.62, 0.48), vec3(0.36, 0.40, 0.46), vec3(0.80, 0.80, 0.78));
    int style = int(vInfo.y + 0.5);
    vec3 wall = walls[style] * (0.85 + 0.3 * fract(vInfo.z * 7.31));
    vec3 n = normalize(vNormal);
    vec3 col;
    if (vRoof > 0.5) {
        col = lit(wall * 0.45, n);
    } else {
        // Floors of windows; taller glass on the ground floor.
        vec2 size = style == 2 ? vec2(2.2, 3.4) : vec2(3.4, 3.6);
        vec2 cell = vFace / size;
        vec2 f = fract(cell), id = floor(cell);
        float window = step(0.16, f.x) * step(f.x, 0.84) * step(0.20, f.y) * step(f.y, 0.80) * step(0.5, vFace.y);
        if (style == 2) window = step(0.06, f.x) * step(0.08, f.y) * step(0.5, vFace.y);       // glass tower
        float chance = hash(id + vInfo.z * 13.7);
        float lights = window * step(1.0 - 0.06 - 0.55 * uNight, chance);
        vec3 glass = uSky * 0.55 * (1.0 - uNight) + vec3(0.03, 0.04, 0.06);
        float glint = pow(max(dot(reflect(normalize(vRel), n), uSunDir), 0.0), 40.0);
        col = mix(lit(wall, n), lit(glass, n) + glass * 0.4 + uSunColor * glint * 0.8, window);
        col += vec3(1.0, 0.80, 0.52) * lights * (0.5 + 1.6 * uNight) * (0.6 + 0.4 * hash(id * 1.7));
    }
    oCol = vec4(haze(col, length(vRel)), 1.0);
})";

const char* kPropVs = R"(
layout(location=0) in vec3 aPos; layout(location=1) in vec3 aNormal; layout(location=2) in vec3 aCol; layout(location=3) in float aGlow;
out vec3 vRel; out vec3 vNormal; out vec3 vCol; out float vGlow;
void main() {
    vRel = placed(aPos);
    vNormal = uAxes * aNormal;
    vCol = aCol;
    vGlow = aGlow;
    gl_Position = uViewProj * vec4(vRel, 1.0);
})";
const char* kPropFs = R"(
in vec3 vRel; in vec3 vNormal; in vec3 vCol; in float vGlow;
uniform int uLocks;
uniform float uOpen;
out vec4 oCol;
void main() {
    vec3 n = normalize(vNormal);
    vec3 col = lit(vCol, n);
    col += uSunColor * pow(max(dot(reflect(normalize(vRel), n), uSunDir), 0.0), 30.0) * 0.25;
    int glow = int(vGlow + 0.5);
    if (glow >= 1 && glow <= 7) col += (glow <= uLocks ? vec3(3.0, 1.1, 0.25) : vec3(0.10, 0.04, 0.02));   // lock lamps
    if (glow == 8) col += vec3(0.25, 0.85, 1.0) * 0.9;                                                      // console panel
    if (glow == 9) col += vec3(0.30, 0.65, 1.0) * (0.15 + 1.6 * uOpen);                                     // inner track of the ring
    oCol = vec4(haze(col, length(vRel)), 1.0);
})";

const char* kSurfaceVs = R"(
layout(location=0) in vec3 aPos;
out vec3 vRel; out vec2 vDisc;
void main() {
    vRel = placed(aPos);
    vDisc = aPos.xy - vec2(0.0, 5.9);
    gl_Position = uViewProj * vec4(vRel, 1.0);
})";
const char* kSurfaceFs = R"(
in vec3 vRel; in vec2 vDisc;
uniform sampler3D uNoise;
uniform float uOpen, uTime;
out vec4 oCol;
void main() {
    float r = length(vDisc) / 3.95;
    if (r > 1.0) discard;
    // A standing sheet of light that ripples like water.
    float a = atan(vDisc.y, vDisc.x);
    float n1 = texture(uNoise, vec3(vDisc * 0.22, uTime * 0.11)).r;
    float n2 = texture(uNoise, vec3(vDisc * 0.61 + 3.0, uTime * 0.23)).r;
    float ripple = sin(r * 26.0 - uTime * 3.2 + n1 * 9.0 + sin(a * 3.0) * 0.6) * 0.5 + 0.5;
    vec3 col = mix(vec3(0.05, 0.25, 0.75), vec3(0.55, 0.85, 1.0), n1 * 0.6 + n2 * 0.4);
    col += vec3(0.8, 0.95, 1.0) * pow(ripple, 6.0) * 0.45;
    col *= 1.4 + 1.2 * smoothstep(0.75, 1.0, r);          // brighter along the rim
    // Opening: the sheet spreads from the centre.
    float spread = smoothstep(r - 0.15, r, uOpen * 1.15);
    oCol = vec4(col * 1.6, spread * (0.88 + 0.12 * n2));
})";

const char* kPeopleVs = R"(
layout(location=0) in vec3 aPos; layout(location=1) in vec3 aNormal; layout(location=2) in float aPart;
layout(location=3) in vec4 aWho;     // x, z, heading, stride phase
layout(location=4) in vec3 aShirt;
out vec3 vRel; out vec3 vNormal; out vec3 vCol;
vec3 swing(vec3 p, float pivot, float angle) {
    float c = cos(angle), s = sin(angle);
    p.y -= pivot;
    return vec3(p.x, pivot + p.y * c - p.z * s, p.y * s + p.z * c);
}
void main() {
    int part = int(aPart + 0.5);
    vec3 p = aPos, n = aNormal;
    float stride = sin(aWho.w) * 0.55;
    if (part == 2) p = swing(p, 0.86, stride);
    if (part == 3) p = swing(p, 0.86, -stride);
    if (part == 4) p = swing(p, 1.42, -stride * 0.8);
    if (part == 5) p = swing(p, 1.42, stride * 0.8);
    p.y += abs(cos(aWho.w)) * 0.03;                        // a slight bob with each step
    float c = cos(aWho.z), s = sin(aWho.z);
    vec3 local = vec3(aWho.x + p.x * c + p.z * s, p.y, aWho.y - p.x * s + p.z * c);
    vRel = placed(local);
    vNormal = uAxes * vec3(n.x * c + n.z * s, n.y, -n.x * s + n.z * c);
    vCol = part == 0 || part >= 4 ? aShirt : (part == 1 ? vec3(0.78, 0.60, 0.48) : vec3(0.13, 0.14, 0.20));
    gl_Position = uViewProj * vec4(vRel, 1.0);
})";
const char* kPeopleFs = R"(
in vec3 vRel; in vec3 vNormal; in vec3 vCol;
out vec4 oCol;
void main() { oCol = vec4(haze(lit(vCol, normalize(vNormal)), length(vRel)), 1.0); })";

struct PropVertex {
    float px, py, pz, nx, ny, nz, r, g, b, glow;
};
struct Tone {
    float r, g, b;
};
constexpr Tone kStone{0.50f, 0.49f, 0.47f}, kStoneDark{0.34f, 0.33f, 0.32f}, kRing{0.36f, 0.38f, 0.42f}, kRingLight{0.52f, 0.54f, 0.58f},
    kTrack{0.10f, 0.14f, 0.20f}, kLamp{0.22f, 0.10f, 0.05f}, kPanel{0.05f, 0.12f, 0.16f};

struct PropBuilder {
    std::vector<PropVertex> verts;
    void tri(dvec3 a, dvec3 b, dvec3 c, Tone t, const dvec3& inside, float glow = 0) {
        dvec3 n = normalize(cross(b - a, c - a));
        if (dot(n, (a + b + c) / 3.0 - inside) < 0) n = -n;
        for (const dvec3& p : {a, b, c}) verts.push_back({float(p.x), float(p.y), float(p.z), float(n.x), float(n.y), float(n.z), t.r, t.g, t.b, glow});
    }
    void quad(dvec3 a, dvec3 b, dvec3 c, dvec3 d, Tone t, const dvec3& inside, float glow = 0) {
        tri(a, b, c, t, inside, glow);
        tri(a, c, d, t, inside, glow);
    }
    void box(const dvec3& lo, const dvec3& hi, Tone t, float glow = 0) {
        const dvec3 c = (lo + hi) * 0.5;
        dvec3 p[8];
        for (int i = 0; i < 8; ++i) p[i] = {i & 1 ? hi.x : lo.x, i & 2 ? hi.y : lo.y, i & 4 ? hi.z : lo.z};
        const int faces[6][4] = {{0, 1, 3, 2}, {4, 5, 7, 6}, {0, 1, 5, 4}, {2, 3, 7, 6}, {0, 2, 6, 4}, {1, 3, 7, 5}};
        for (const auto& f : faces) quad(p[f[0]], p[f[1]], p[f[2]], p[f[3]], t, c, glow);
    }
    void drum(double radius, double y0, double y1, Tone side, Tone top) {
        const int seg = 48;
        const dvec3 inside(0, 0.5 * (y0 + y1), 0);
        for (int i = 0; i < seg; ++i) {
            double a0 = 2 * kPi * i / seg, a1 = 2 * kPi * (i + 1) / seg;
            dvec3 p0(radius * std::cos(a0), 0, radius * std::sin(a0)), p1(radius * std::cos(a1), 0, radius * std::sin(a1));
            quad(p0 + dvec3(0, y0, 0), p1 + dvec3(0, y0, 0), p1 + dvec3(0, y1, 0), p0 + dvec3(0, y1, 0), side, inside);
            tri(dvec3(0, y1, 0), p0 + dvec3(0, y1, 0), p1 + dvec3(0, y1, 0), top, inside);
        }
    }
};

std::vector<PropVertex> buildGate() {
    PropBuilder b;
    // Three round steps.
    b.drum(9.0, -1.0, 0.4, kStoneDark, kStone);
    b.drum(7.5, 0.4, 0.8, kStoneDark, kStone);
    b.drum(6.0, 0.8, 1.2, kStoneDark, kStone);
    // The ring: a torus standing in the east-up plane, in 36 segments of two tones, with a darker
    // track on its inner side that lights up when the gate is open.
    const dvec3 centre(0, kGateCentreHeightM, 0);
    const int around = 72, across = 14;
    const double minor = 0.55;
    auto ring = [&](int i, int j) {
        double a = 2 * kPi * i / around, c = 2 * kPi * j / across;
        double r = kGateRadiusM + minor * std::cos(c);
        return centre + dvec3(r * std::cos(a), r * std::sin(a), minor * 0.75 * std::sin(c));
    };
    for (int i = 0; i < around; ++i) {
        const dvec3 core = centre + dvec3(kGateRadiusM * std::cos(2 * kPi * (i + 0.5) / around), kGateRadiusM * std::sin(2 * kPi * (i + 0.5) / around), 0);
        for (int j = 0; j < across; ++j) {
            const bool inner = std::cos(2 * kPi * (j + 0.5) / across) < -0.55;
            const Tone tone = inner ? kTrack : ((i / 2) % 2 ? kRing : kRingLight);
            b.quad(ring(i, j), ring(i + 1, j), ring(i + 1, j + 1), ring(i, j + 1), tone, core, inner ? 9.0f : 0.0f);
        }
    }
    // Seven lock lamps around the ring, numbered from the top going round.
    for (int k = 0; k < kGateLength; ++k) {
        double a = kPi / 2 - 2 * kPi * k / kGateLength;
        dvec3 out(std::cos(a), std::sin(a), 0), along(-std::sin(a), std::cos(a), 0);
        dvec3 at = centre + out * (kGateRadiusM + 0.55);
        const dvec3 depth(0, 0, 0.62);
        dvec3 p[8];
        for (int i = 0; i < 8; ++i)
            p[i] = at + along * (i & 1 ? 0.42 : -0.42) + out * (i & 2 ? 0.34 : -0.20) + depth * (i & 4 ? 1.0 : -1.0);
        const int faces[6][4] = {{0, 1, 3, 2}, {4, 5, 7, 6}, {0, 1, 5, 4}, {2, 3, 7, 6}, {0, 2, 6, 4}, {1, 3, 7, 5}};
        for (const auto& f : faces) b.quad(p[f[0]], p[f[1]], p[f[2]], p[f[3]], kLamp, at, float(k + 1));
    }
    // The dialling console: a pedestal with a slanted, glowing panel facing whoever looks at the gate.
    const double z = -kConsoleDistanceM;
    b.box({-0.45, 0.0, z - 0.30}, {0.45, 0.95, z + 0.30}, kStoneDark);
    b.quad({-0.60, 0.95, z - 0.45}, {0.60, 0.95, z - 0.45}, {0.60, 1.25, z + 0.40}, {-0.60, 1.25, z + 0.40}, kPanel, {0, 0.5, z}, 8.0f);
    b.quad({-0.60, 0.95, z - 0.45}, {0.60, 0.95, z - 0.45}, {0.60, 0.90, z + 0.40}, {-0.60, 0.90, z + 0.40}, kStoneDark, {0, 1.6, z});
    return b.verts;
}

struct FigureVertex {
    float px, py, pz, nx, ny, nz, part;
};
std::vector<FigureVertex> buildFigure() {
    std::vector<FigureVertex> verts;
    auto box = [&](dvec3 lo, dvec3 hi, float part) {
        dvec3 p[8];
        for (int i = 0; i < 8; ++i) p[i] = {i & 1 ? hi.x : lo.x, i & 2 ? hi.y : lo.y, i & 4 ? hi.z : lo.z};
        const int faces[6][4] = {{0, 1, 3, 2}, {4, 5, 7, 6}, {0, 1, 5, 4}, {2, 3, 7, 6}, {0, 2, 6, 4}, {1, 3, 7, 5}};
        const dvec3 normals[6] = {{0, 0, -1}, {0, 0, 1}, {0, -1, 0}, {0, 1, 0}, {-1, 0, 0}, {1, 0, 0}};
        for (int f = 0; f < 6; ++f)
            for (int i : {0, 1, 2, 0, 2, 3}) {
                const dvec3& q = p[faces[f][i]];
                verts.push_back({float(q.x), float(q.y), float(q.z), float(normals[f].x), float(normals[f].y), float(normals[f].z), part});
            }
    };
    box({-0.22, 0.86, -0.12}, {0.22, 1.46, 0.12}, 0);     // torso
    box({-0.11, 1.50, -0.11}, {0.11, 1.74, 0.11}, 1);     // head
    box({-0.20, 0.0, -0.10}, {-0.02, 0.86, 0.10}, 2);     // legs
    box({0.02, 0.0, -0.10}, {0.20, 0.86, 0.10}, 3);
    box({-0.34, 0.86, -0.08}, {-0.24, 1.42, 0.08}, 4);    // arms
    box({0.24, 0.86, -0.08}, {0.34, 1.42, 0.08}, 5);
    return verts;
}

GLuint program(const char* name, const char* vs, const char* fs) {
    const std::string v = std::string("#version 450 core\n") + kPlacement + vs;
    const std::string f = std::string("#version 450 core\n") + kLighting + fs;
    return makeProgram(name, v.c_str(), f.c_str());
}

}  // namespace

SiteRenderer::SiteRenderer() {
    buildingProgram_ = program("buildings", kBuildingVs, kBuildingFs);
    propProgram_ = program("gate", kPropVs, kPropFs);
    surfaceProgram_ = program("gate surface", kSurfaceVs, kSurfaceFs);
    peopleProgram_ = program("people", kPeopleVs, kPeopleFs);
    noise_ = makeNoiseTexture3D();

    // Unit box for the buildings: x and z in -1..1, y in 0..1.
    std::vector<float> cube;
    {
        dvec3 p[8];
        for (int i = 0; i < 8; ++i) p[i] = {i & 1 ? 1.0 : -1.0, i & 2 ? 1.0 : 0.0, i & 4 ? 1.0 : -1.0};
        const int faces[6][4] = {{0, 1, 3, 2}, {4, 5, 7, 6}, {0, 1, 5, 4}, {2, 3, 7, 6}, {0, 2, 6, 4}, {1, 3, 7, 5}};
        const dvec3 normals[6] = {{0, 0, -1}, {0, 0, 1}, {0, -1, 0}, {0, 1, 0}, {-1, 0, 0}, {1, 0, 0}};
        for (int f = 0; f < 6; ++f)
            for (int i : {0, 1, 2, 0, 2, 3}) {
                const dvec3& q = p[faces[f][i]];
                cube.insert(cube.end(), {float(q.x), float(q.y), float(q.z), float(normals[f].x), float(normals[f].y), float(normals[f].z)});
            }
    }
    glGenVertexArrays(1, &cubeVao_);
    glGenBuffers(1, &cubeVbo_);
    glGenBuffers(1, &buildingVbo_);
    glBindVertexArray(cubeVao_);
    glBindBuffer(GL_ARRAY_BUFFER, cubeVbo_);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(cube.size() * sizeof(float)), cube.data(), GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 6 * sizeof(float), nullptr);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 6 * sizeof(float), reinterpret_cast<void*>(3 * sizeof(float)));
    glBindBuffer(GL_ARRAY_BUFFER, buildingVbo_);
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, 8 * sizeof(float), nullptr);
    glVertexAttribDivisor(2, 1);
    glEnableVertexAttribArray(3);
    glVertexAttribPointer(3, 4, GL_FLOAT, GL_FALSE, 8 * sizeof(float), reinterpret_cast<void*>(4 * sizeof(float)));
    glVertexAttribDivisor(3, 1);

    std::vector<PropVertex> gate = buildGate();
    propCount_ = GLsizei(gate.size());
    glGenVertexArrays(1, &propVao_);
    glGenBuffers(1, &propVbo_);
    glBindVertexArray(propVao_);
    glBindBuffer(GL_ARRAY_BUFFER, propVbo_);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(gate.size() * sizeof(PropVertex)), gate.data(), GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(PropVertex), reinterpret_cast<void*>(offsetof(PropVertex, px)));
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(PropVertex), reinterpret_cast<void*>(offsetof(PropVertex, nx)));
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 3, GL_FLOAT, GL_FALSE, sizeof(PropVertex), reinterpret_cast<void*>(offsetof(PropVertex, r)));
    glEnableVertexAttribArray(3);
    glVertexAttribPointer(3, 1, GL_FLOAT, GL_FALSE, sizeof(PropVertex), reinterpret_cast<void*>(offsetof(PropVertex, glow)));

    // The surface of the open gate: a disc filling the ring.
    std::vector<float> disc;
    const int seg = 48;
    for (int i = 0; i < seg; ++i) {
        double a0 = 2 * kPi * i / seg, a1 = 2 * kPi * (i + 1) / seg;
        disc.insert(disc.end(), {0.0f, float(kGateCentreHeightM), 0.0f, float(3.95 * std::cos(a0)), float(kGateCentreHeightM + 3.95 * std::sin(a0)), 0.0f,
                                 float(3.95 * std::cos(a1)), float(kGateCentreHeightM + 3.95 * std::sin(a1)), 0.0f});
    }
    surfaceCount_ = GLsizei(disc.size() / 3);
    glGenVertexArrays(1, &surfaceVao_);
    glGenBuffers(1, &surfaceVbo_);
    glBindVertexArray(surfaceVao_);
    glBindBuffer(GL_ARRAY_BUFFER, surfaceVbo_);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(disc.size() * sizeof(float)), disc.data(), GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 3 * sizeof(float), nullptr);

    std::vector<FigureVertex> figure = buildFigure();
    figureCount_ = GLsizei(figure.size());
    glGenVertexArrays(1, &figureVao_);
    glGenBuffers(1, &figureVbo_);
    glGenBuffers(1, &peopleVbo_);
    glBindVertexArray(figureVao_);
    glBindBuffer(GL_ARRAY_BUFFER, figureVbo_);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(figure.size() * sizeof(FigureVertex)), figure.data(), GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(FigureVertex), reinterpret_cast<void*>(offsetof(FigureVertex, px)));
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(FigureVertex), reinterpret_cast<void*>(offsetof(FigureVertex, nx)));
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 1, GL_FLOAT, GL_FALSE, sizeof(FigureVertex), reinterpret_cast<void*>(offsetof(FigureVertex, part)));
    glBindBuffer(GL_ARRAY_BUFFER, peopleVbo_);
    glEnableVertexAttribArray(3);
    glVertexAttribPointer(3, 4, GL_FLOAT, GL_FALSE, 7 * sizeof(float), nullptr);
    glVertexAttribDivisor(3, 1);
    glEnableVertexAttribArray(4);
    glVertexAttribPointer(4, 3, GL_FLOAT, GL_FALSE, 7 * sizeof(float), reinterpret_cast<void*>(4 * sizeof(float)));
    glVertexAttribDivisor(4, 1);
    glBindVertexArray(0);
}

SiteRenderer::~SiteRenderer() {
    for (GLuint b : {cubeVbo_, buildingVbo_, propVbo_, surfaceVbo_, figureVbo_, peopleVbo_}) glDeleteBuffers(1, &b);
    for (GLuint v : {cubeVao_, propVao_, surfaceVao_, figureVao_}) glDeleteVertexArrays(1, &v);
    for (GLuint p : {buildingProgram_, propProgram_, surfaceProgram_, peopleProgram_}) glDeleteProgram(p);
    glDeleteTextures(1, &noise_);
}

void SiteRenderer::setSite(const Site& site) {
    site_ = site;
    std::vector<float> data;
    data.reserve(site_.buildings.size() * 8);
    for (const Building& b : site_.buildings)
        data.insert(data.end(), {b.x, b.z, b.halfW, b.halfD, b.height, float(b.style), float(b.seed % 4096) / 4096.0f, 0.0f});
    glBindBuffer(GL_ARRAY_BUFFER, buildingVbo_);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(data.size() * sizeof(float)), data.data(), GL_STATIC_DRAW);
}

void SiteRenderer::setCommon(GLuint prog, const SiteView& view) const {
    glUseProgram(prog);
    setMat4(prog, "uViewProj", view.viewProj);
    const float axes[9] = {float(view.east.x), float(view.east.y), float(view.east.z), float(view.up.x),    float(view.up.y),
                           float(view.up.z),   float(view.north.x), float(view.north.y), float(view.north.z)};
    glUniformMatrix3fv(glGetUniformLocation(prog, "uAxes"), 1, GL_FALSE, axes);
    setVec3(prog, "uOrigin", view.originKm);
    setVec3(prog, "uSunDir", view.sunDir);
    glUniform3f(glGetUniformLocation(prog, "uSunColor"), view.sunColor[0], view.sunColor[1], view.sunColor[2]);
    glUniform3f(glGetUniformLocation(prog, "uSky"), view.skyColor[0], view.skyColor[1], view.skyColor[2]);
    setFloat(prog, "uNight", 1.0 - smoothstep(-0.10, 0.18, dot(view.up, view.sunDir)));
}

void SiteRenderer::draw(const SiteView& view) {
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_GREATER);
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);

    if (!site_.buildings.empty()) {
        setCommon(buildingProgram_, view);
        glBindVertexArray(cubeVao_);
        glDrawArraysInstanced(GL_TRIANGLES, 0, 36, GLsizei(site_.buildings.size()));
    }

    setCommon(propProgram_, view);
    setInt(propProgram_, "uLocks", view.locks);
    setFloat(propProgram_, "uOpen", view.gateOpen);
    glBindVertexArray(propVao_);
    glDrawArrays(GL_TRIANGLES, 0, propCount_);

    // People near the camera.
    std::vector<float> people;
    for (const Walker& w : site_.walkers) {
        float x, z, heading;
        walkerPosition(w, view.time, x, z, heading);
        if (std::hypot(double(x) - view.cameraM.x, double(z) - view.cameraM.z) > kPeopleRangeM) continue;
        Rng rng(w.seed);
        const double stride = double(w.phase) + view.time * double(w.speed) * 4.2;
        people.insert(people.end(), {x, z, heading, float(std::fmod(stride, 2 * kPi)), float(rng.range(0.15, 0.85)), float(rng.range(0.15, 0.85)),
                                     float(rng.range(0.15, 0.85))});
    }
    if (!people.empty()) {
        setCommon(peopleProgram_, view);
        glBindBuffer(GL_ARRAY_BUFFER, peopleVbo_);
        glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(people.size() * sizeof(float)), people.data(), GL_STREAM_DRAW);
        glBindVertexArray(figureVao_);
        glDrawArraysInstanced(GL_TRIANGLES, 0, figureCount_, GLsizei(people.size() / 7));
    }

    if (view.gateOpen > 0.001) {
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        setCommon(surfaceProgram_, view);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_3D, noise_);
        setInt(surfaceProgram_, "uNoise", 0);
        setFloat(surfaceProgram_, "uOpen", view.gateOpen);
        setFloat(surfaceProgram_, "uTime", view.time);
        glBindVertexArray(surfaceVao_);
        glDrawArrays(GL_TRIANGLES, 0, surfaceCount_);
        glDisable(GL_BLEND);
    }
    glBindVertexArray(0);
    glDisable(GL_DEPTH_TEST);
}

}  // namespace wx
