#include "render/gate_renderer.h"

#include <cmath>
#include <cstddef>

namespace wx {

namespace {

const char* kPropVs = R"(
layout(location=0) in vec3 aPos; layout(location=1) in vec3 aNormal; layout(location=2) in vec3 aCol; layout(location=3) in float aGlow;
out vec3 vRel; out vec3 vNormal; out vec3 vCol; out float vGlow; out vec3 vLocal;
void main() {
    vRel = placed(aPos);
    vLocal = aPos;
    vNormal = uAxes * aNormal;
    vCol = aCol;
    vGlow = aGlow;
    gl_Position = uViewProj * vec4(vRel, 1.0);
})";
const char* kPropFs = R"(
in vec3 vRel; in vec3 vNormal; in vec3 vCol; in float vGlow; in vec3 vLocal;
uniform int uLocks;
uniform int uDialled[7];
uniform float uOpen, uDial, uLockFlash;
out vec4 oCol;
void main() {
    vec3 n = normalize(vNormal);
    int kind = int(vGlow + 0.5);
    // Angle round the ring, from the top going clockwise as seen from the south: 0..1.
    vec2 ringAt = vLocal.xy - vec2(0.0, 5.9);
    float turn = fract((1.5708 - atan(ringAt.y, ringAt.x)) / 6.2832);
    // Stone and metal: grain at two sizes; the steps are laid in slabs, the ring is cast in segments.
    float grain = rich(vLocal * 0.19) * 0.6 + rich(vLocal * 1.7) * 0.4;
    vec3 albedo = vCol * (0.70 + 0.6 * grain);
    if (kind == 0 && vLocal.y < 1.25 && length(vLocal.xz) < 9.2) {
        float around = atan(vLocal.z, vLocal.x) / 6.2832 * 28.0;
        float joint = min(fract(around), 1.0 - fract(around)) * 6.2832 * length(vLocal.xz) / 28.0;
        albedo *= (0.88 + 0.24 * hash(vec2(floor(around), floor(vLocal.y * 2.5)))) * (1.0 - 0.45 * line(joint, 0.025) * step(0.5, n.y + 0.5));
    }
    if (kind == 0 && vLocal.y > 1.3 && abs(vLocal.z) < 0.6) {
        float seg = fract(turn * 36.0);
        albedo *= 1.0 - 0.55 * line(min(seg, 1.0 - seg) * 0.77, 0.03);
        albedo *= 0.9 + 0.2 * texture(uNoise, vec3(turn * 40.0, length(ringAt) * 2.0, 0.4)).r;
    }
    vec3 col = lit(albedo, n);
    col += uSunColor * pow(max(dot(reflect(normalize(vRel), n), uSunDir), 0.0), 30.0) * 0.30;
    // The open gate lights what stands near it, with the flicker of water.
    vec3 toGate = vec3(0.0, 5.9, 0.0) - vLocal;
    float reach = 1.0 / (1.0 + dot(toGate, toGate) / 40.0);
    col += albedo * vec3(0.25, 0.55, 1.0) * uOpen * reach * 1.6 * (0.8 + 0.2 * sin(uTime * 7.0 + vLocal.x * 2.0));
    if (kind >= 1 && kind <= 7) {
        // Lock lamps: lit ones breathe, the one that has just locked flashes.
        bool on = kind <= uLocks;
        float flash = kind == uLocks ? uLockFlash : 0.0;
        col += on ? vec3(3.0, 1.1, 0.25) * (0.85 + 0.15 * sin(uTime * 6.0 + float(kind))) + vec3(4.0, 3.0, 2.0) * flash : vec3(0.10, 0.04, 0.02);
    }
    if (kind == 8) {
        // Console: a grid of keys under a line of light that sweeps across.
        vec2 key = vec2(vLocal.x / 0.2, (vLocal.z + 16.45) / 0.142);
        float cap = step(0.14, fract(key.x)) * step(0.14, fract(key.y));
        float sweep = exp(-pow(fract(uTime * 0.35) * 1.6 - 0.3 - (vLocal.x + 0.6) / 1.2, 2.0) * 60.0);
        col += vec3(0.20, 0.80, 1.0) * (0.25 + 0.75 * cap) * (0.7 + 0.25 * hash(floor(key)) + 1.5 * sweep);
    }
    if (kind == 9) {
        // Inner track: while the gate dials, lights chase each other round it; open, it glows steadily.
        float chase = pow(0.5 + 0.5 * sin(turn * 6.2832 * 5.0 - uTime * 7.0), 8.0);
        col += vec3(0.30, 0.65, 1.0) * (0.12 + 1.6 * uOpen + 2.4 * uDial * chase);
    }
    if (kind == 10) {
        // Signs cut in the ring: the ones of the address burn amber, the others glimmer, and all of
        // them shimmer in turn while the gate is open.
        int sign = int(floor(turn * 36.0));
        bool dialled = false;
        for (int i = 0; i < 7; ++i) dialled = dialled || uDialled[i] == sign;
        vec3 idle = vec3(0.35, 0.60, 0.80) * (0.10 + 0.9 * uOpen * (0.55 + 0.45 * sin(turn * 6.2832 * 3.0 - uTime * 2.5)));
        col = dialled ? vec3(3.2, 1.3, 0.30) * (0.8 + 0.2 * sin(uTime * 5.0 + float(sign))) : albedo * 0.3 + idle;
    }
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
uniform float uOpen;
out vec4 oCol;
void main() {
    float r = length(vDisc) / 3.95;
    if (r > 1.0) discard;
    // A standing sheet of light that ripples like water. While it forms it turns on itself, the
    // turn slowing down as the sheet settles; a bright front runs from the centre to the rim.
    float forming = 1.0 - smoothstep(0.0, 1.0, uOpen);
    float twist = forming * 5.0 * (1.0 - r);
    vec2 p = vec2(vDisc.x * cos(twist) - vDisc.y * sin(twist), vDisc.x * sin(twist) + vDisc.y * cos(twist));
    float a = atan(p.y, p.x);
    float n1 = texture(uNoise, vec3(p * 0.22, uTime * 0.11)).r;
    float n2 = texture(uNoise, vec3(p * 0.61 + 3.0, uTime * 0.23)).r;
    float ripple = sin(r * 26.0 - uTime * 3.2 + n1 * 9.0 + sin(a * 3.0) * 0.6) * 0.5 + 0.5;
    // Every few seconds a slow ring spreads out from the middle.
    float swell = exp(-pow((r - fract(uTime * 0.22)) * 9.0, 2.0)) * (1.0 - fract(uTime * 0.22));
    vec3 col = mix(vec3(0.05, 0.25, 0.75), vec3(0.55, 0.85, 1.0), n1 * 0.6 + n2 * 0.4);
    col += vec3(0.8, 0.95, 1.0) * (pow(ripple, 6.0) * 0.45 + swell * 0.5);
    col *= 1.4 + 1.2 * smoothstep(0.75, 1.0, r);          // brighter along the rim
    float front = exp(-pow((r - uOpen * 1.15) * 9.0, 2.0)) * forming;
    col += vec3(1.6, 1.9, 2.2) * (front * 2.5 + forming * (1.0 - r) * 1.5);
    // Opening: the sheet spreads from the centre.
    float spread = smoothstep(r - 0.15, r, uOpen * 1.15);
    oCol = vec4(col * 1.6, spread * (0.88 + 0.12 * n2));
})";

struct PropVertex {
    float px, py, pz, nx, ny, nz, r, g, b, glow;
};
struct Tone {
    float r, g, b;
};
constexpr Tone kStone{0.50f, 0.49f, 0.47f}, kStoneDark{0.34f, 0.33f, 0.32f}, kRing{0.36f, 0.38f, 0.42f}, kRingLight{0.52f, 0.54f, 0.58f},
    kTrack{0.10f, 0.14f, 0.20f}, kLamp{0.22f, 0.10f, 0.05f}, kPanel{0.05f, 0.12f, 0.16f}, kPlate{0.20f, 0.21f, 0.24f}, kSign{0.55f, 0.60f, 0.66f};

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
    // A box given by its centre and three half axes, which need not follow x, y and z.
    void block(const dvec3& centre, const dvec3& u, const dvec3& v, const dvec3& w, Tone t, float glow = 0) {
        dvec3 p[8];
        for (int i = 0; i < 8; ++i) p[i] = centre + u * (i & 1 ? 1.0 : -1.0) + v * (i & 2 ? 1.0 : -1.0) + w * (i & 4 ? 1.0 : -1.0);
        const int faces[6][4] = {{0, 1, 3, 2}, {4, 5, 7, 6}, {0, 1, 5, 4}, {2, 3, 7, 6}, {0, 2, 6, 4}, {1, 3, 7, 5}};
        for (const auto& f : faces) quad(p[f[0]], p[f[1]], p[f[2]], p[f[3]], t, centre, glow);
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
    // The 36 signs of the addresses, each cut in a plate on both faces of the ring, in the order of
    // their numbers from the top going round.
    for (int k = 0; k < kGateSymbols; ++k) {
        double a = kPi / 2 - 2 * kPi * (k + 0.5) / kGateSymbols;
        const dvec3 out(std::cos(a), std::sin(a), 0), along(std::sin(a), -std::cos(a), 0);
        const dvec3 at = centre + out * kGateRadiusM;
        for (double face : {-1.0, 1.0}) {
            const dvec3 depth(0, 0, face);
            b.block(at + depth * 0.36, along * 0.29, out * 0.29, depth * 0.085, kPlate);
            auto point = [&](int index) { return at + depth * 0.452 + along * ((index % 3 - 1) * 0.19 * face) + out * ((1 - index / 3) * 0.19); };
            for (const GlyphStroke& stroke : gateGlyph(k)) {
                const dvec3 from = point(stroke.from), to = point(stroke.to);
                const dvec3 side = normalize(cross(to - from, depth)) * 0.028;
                b.quad(from - side, from + side, to + side, to - side, kSign, at, 10.0f);
            }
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

}  // namespace

GateRenderer::GateRenderer() {
    propProgram_ = siteProgram("gate", kPropVs, kPropFs);
    surfaceProgram_ = siteProgram("gate surface", kSurfaceVs, kSurfaceFs);
    noise_ = makeNoiseTexture3D();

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
    glBindVertexArray(0);
}

GateRenderer::~GateRenderer() {
    for (GLuint b : {propVbo_, surfaceVbo_}) glDeleteBuffers(1, &b);
    for (GLuint v : {propVao_, surfaceVao_}) glDeleteVertexArrays(1, &v);
    for (GLuint p : {propProgram_, surfaceProgram_}) glDeleteProgram(p);
    glDeleteTextures(1, &noise_);
}

void GateRenderer::draw(const SiteView& view) {
    setSiteCommon(propProgram_, view, noise_);
    setInt(propProgram_, "uLocks", view.locks);
    setFloat(propProgram_, "uOpen", view.gateOpen);
    setFloat(propProgram_, "uDial", view.dial);
    setFloat(propProgram_, "uLockFlash", view.lockFlash);
    glUniform1iv(glGetUniformLocation(propProgram_, "uDialled"), kGateLength, view.dialled);
    glBindVertexArray(propVao_);
    glDrawArrays(GL_TRIANGLES, 0, propCount_);
    glBindVertexArray(0);
}

void GateRenderer::drawSurface(const SiteView& view) {
    if (view.gateOpen <= 0.001) return;
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    setSiteCommon(surfaceProgram_, view, noise_);
    setFloat(surfaceProgram_, "uOpen", view.gateOpen);
    glBindVertexArray(surfaceVao_);
    glDrawArrays(GL_TRIANGLES, 0, surfaceCount_);
    glBindVertexArray(0);
    glDisable(GL_BLEND);
}

}  // namespace wx
