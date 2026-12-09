#include "render/crowd_renderer.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <string>
#include <utility>

#include "core/hash.h"
#include "render/crowd_common.h"
#include "render/figure_pose.h"
#include "render/plaza_life_renderer.h"
#include "render/traffic_renderer.h"

namespace wx {

namespace {

// People are drawn in full within the first distance, simplified up to the second, as a few hundred
// triangles up to the third, and not at all beyond.
constexpr double kLodM[kFigureLods] = {24.0, 90.0, 430.0};
constexpr int kMaxPeople = 1024;
// The ground a ship on the plaza takes, with room to walk round it: half its width and half its length.
constexpr double kShipHalfWidthM = 12.5, kShipHalfLengthM = 27.0;
// One row of the bone texture per person: three texels per bone, then five texels of looks.
constexpr int kLookTexel = kFigureBones * 3, kRowTexels = kLookTexel + 5;

const char* kPeopleVs = R"(
layout(location=0) in vec3 aPos; layout(location=1) in vec3 aNormal;
layout(location=2) in vec4 aBone;    // bone A, bone B, share of B, material
layout(location=3) in vec3 aExtra;   // shade, along the part, round the part
uniform sampler2D uBones;            // one row per person
uniform int uRow0;
uniform vec3 uJoints[13];
out vec3 vRel; out vec3 vNormal; out vec3 vBody; out vec3 vExtra;
flat out int vMaterial; flat out vec4 vTop; flat out vec4 vLegs; flat out vec4 vHair; flat out vec4 vLook;
vec4 texel(int index) { return texelFetch(uBones, ivec2(index, uRow0 + gl_InstanceID), 0); }
void carry(int bone, vec3 p, vec3 n, out vec3 q, out vec3 m) {
    vec4 a = texel(bone * 3), b = texel(bone * 3 + 1), c = texel(bone * 3 + 2);
    q = vec3(dot(a.xyz, p) + a.w, dot(b.xyz, p) + b.w, dot(c.xyz, p) + c.w);
    m = vec3(dot(a.xyz, n), dot(b.xyz, n), dot(c.xyz, n));
}
void main() {
    int boneA = int(aBone.x + 0.5), boneB = int(aBone.y + 0.5);
    vec4 spot = texel(39), look = texel(40);
    // Build: a heavier person is deeper in the trunk and thicker in the limbs.
    vec3 p = aPos;
    if (boneA <= 1) p.xz *= vec2(1.0 + 0.45 * (look.y - 1.0), look.y);
    else if (boneA >= 3 && boneA <= 10) p.xz = uJoints[boneA].xz + (p.xz - uJoints[boneA].xz) * (1.0 + 0.7 * (look.y - 1.0));
    vec3 pa, pb, na, nb;
    carry(boneA, p, aNormal, pa, na);
    carry(boneB, p, aNormal, pb, nb);
    p = mix(pa, pb, aBone.z) * look.x;
    vec3 n = normalize(mix(na, nb, aBone.z));
    float c = cos(spot.w), s = sin(spot.w);
    vec3 local = vec3(spot.x + p.x * c + p.z * s, spot.y + p.y, spot.z - p.x * s + p.z * c);
    vRel = placed(castShadow(local));
    vNormal = uAxes * vec3(n.x * c + n.z * s, n.y, -n.x * s + n.z * c);
    vBody = aPos;
    vExtra = aExtra;
    vMaterial = int(aBone.w + 0.5);
    vTop = texel(41);
    vLegs = texel(42);
    vHair = texel(43);
    vLook = look;
    gl_Position = uViewProj * vec4(vRel, 1.0);
})";

const char* kPeopleFs = R"(
in vec3 vRel; in vec3 vNormal; in vec3 vBody; in vec3 vExtra;
flat in int vMaterial; flat in vec4 vTop; flat in vec4 vLegs; flat in vec4 vHair; flat in vec4 vLook;
uniform float uCast, uShadowLight;
uniform int uVariant, uLod;
out vec4 oCol;
const vec3 kHeadCentre = vec3(0.0, 1.640, 0.012);
// Turns a normal by the slope of a height field given in metres (folds, weave, locks of hair).
vec3 bumped(vec3 n, float height) {
    vec3 p = vRel * 1000.0;
    vec3 dp1 = dFdx(p), dp2 = dFdy(p);
    float dh1 = dFdx(height), dh2 = dFdy(height);
    vec3 r1 = cross(dp2, n), r2 = cross(n, dp1);
    float det = dot(dp1, r1);
    vec3 grad = sign(det) * (dh1 * r1 + dh2 * r2);
    return normalize(abs(det) * n - grad);
}
void main() {
    if (uCast > 0.5) { oCol = vec4(0.0, 0.0, 0.0, uShadowLight); return; }
    vec3 n = normalize(vNormal);
    vec3 view = normalize(-vRel);
    if (dot(n, view) < 0.0) n = -n;          // both sides of a sheet are lit as seen
    float dist = length(vRel) * 1000.0;
    float near = 1.0 - smoothstep(6.0, 30.0, dist);          // fine detail only shows from near
    vec3 skin = mix(vec3(0.30, 0.19, 0.13), vec3(0.87, 0.67, 0.56), vLook.z);
    skin = mix(skin, vec3(0.78, 0.60, 0.42), 0.35 * (1.0 - abs(vLook.z * 2.0 - 1.0)));
    vec3 albedo = skin;
    float gloss = 0.12, shine = 24.0, wrap = 0.0;
    float height = 0.0;                                       // of folds and the like, metres
    bool coat = uVariant == 1, dress = uVariant == 3;
    int material = vMaterial;
    // A short-sleeved shirt bares the forearm and the lower half of the upper arm.
    bool shortSleeves = vLook.w > 0.5 && !coat;
    if (material == 6) material = shortSleeves && vExtra.y > 0.21 ? 0 : 1;
    if (material == 7) material = shortSleeves ? 0 : 1;
    if (material == 0 || material == 5) {
        wrap = 0.35;
        gloss = 0.10;
        albedo *= 0.92 + 0.12 * rich(vBody * 23.0);
        if (material == 5) {
            // The face. Directions from the centre of the head, as the mesh was built.
            vec3 d = normalize(vBody - kHeadCentre);
            if (d.z > 0.0) {
                float side = d.x > 0.0 ? 1.0 : -1.0;
                vec2 eye = (d.xy - vec2(side * 0.335, 0.075)) / vec2(0.105, 0.048);
                float white = 1.0 - smoothstep(0.80, 1.05, length(eye));
                vec2 centre = (d.xy - vec2(side * 0.335, 0.072)) / 0.048;
                float iris = 1.0 - smoothstep(0.78, 0.95, length(centre));
                float pupil = 1.0 - smoothstep(0.30, 0.42, length(centre));
                vec3 irisColour = mix(vec3(0.20, 0.12, 0.06), vec3(0.25, 0.38, 0.45), step(0.72, vHair.w));
                albedo = mix(albedo, vec3(0.86, 0.85, 0.82), white);
                albedo = mix(albedo, irisColour * (0.6 + 0.6 * length(centre)), white * iris);
                albedo = mix(albedo, vec3(0.02), white * pupil);
                // Lashes over the eye, brow above it.
                float lash = (1.0 - smoothstep(0.0, 0.14, abs(length(eye) - 0.98))) * step(0.0, eye.y) * 0.45 * near;
                albedo = mix(albedo, vec3(0.05, 0.04, 0.04), lash);
                vec2 brow = vec2((abs(d.x) - 0.33) / 0.17, (d.y - 0.185 - 0.03 * (1.0 - pow((abs(d.x) - 0.33) / 0.17, 2.0))) / 0.022);
                float browMask = (1.0 - smoothstep(0.7, 1.1, abs(brow.x))) * (1.0 - smoothstep(0.6, 1.2, abs(brow.y)));
                albedo = mix(albedo, vHair.rgb * 0.8, browMask * 0.85);
                // Lips, darker where they meet; a little colour on the cheeks; a shadow of beard on some men.
                vec2 lip = vec2(d.x / 0.19, (d.y + 0.505) / 0.055);
                float lips = 1.0 - smoothstep(0.75, 1.05, length(lip));
                vec3 lipColour = mix(skin * vec3(0.80, 0.52, 0.52), vec3(0.62, 0.14, 0.18), uVariant >= 2 ? 0.55 * vTop.w : 0.0);
                albedo = mix(albedo, lipColour, lips);
                albedo *= 1.0 - 0.45 * lips * (1.0 - smoothstep(0.0, 0.16, abs(lip.y - 0.1)));
                albedo = mix(albedo, albedo * vec3(1.10, 0.86, 0.84), 0.6 * exp(-dot((d.xy - vec2(side * 0.48, -0.20)) / 0.2, (d.xy - vec2(side * 0.48, -0.20)) / 0.2)));
                if (uVariant < 2 && vLegs.w > 0.6) albedo = mix(albedo, vHair.rgb * 0.7 + 0.08, 0.38 * smoothstep(-0.25, -0.5, d.y) * (0.7 + 0.3 * rich(vBody * 160.0)));
                gloss = mix(gloss, 0.9, white);
                shine = mix(shine, 120.0, white);
            }
            // From far there is no shell of hair: the scalp itself is coloured.
            if (uLod == 2) {
                float line = 0.02 + 0.50 * smoothstep(-0.2, 0.6, d.z) - 0.42 * smoothstep(0.1, -0.8, d.z);
                albedo = mix(albedo, vHair.rgb, step(line, d.y));
            }
        }
    }
    if (material == 1 || material == 8) {
        // Shirt, coat or dress. Cloth: a weave, folds that run round the trunk and down what hangs.
        albedo = vTop.rgb;
        float front = step(0.0, vBody.z);
        if (coat) {
            // A coat open on a shirt: lapels, a row of buttons, the shirt in the opening.
            float opening = (vBody.y - 1.20) * 0.42;
            float inside = front * step(abs(vBody.x), opening) * step(vBody.y, 1.50) * float(vMaterial == 1);
            albedo = mix(albedo, vec3(0.86, 0.87, 0.90) * (0.9 + 0.1 * vTop.w), inside);
            albedo *= 1.0 - 0.45 * front * (1.0 - smoothstep(0.0, 0.012, abs(abs(vBody.x) - max(opening, 0.008)))) * step(1.0, vBody.y);
            albedo *= 1.0 - 0.5 * front * (1.0 - smoothstep(0.008, 0.012, length(vec2(vBody.x - 0.03, mod(vBody.y, 0.11) - 0.055)))) * step(vBody.y, 1.2) * step(0.78, vBody.y);
            gloss = 0.08;
        } else if (!dress) {
            // A shirt: the button band, the collar, and a belt where it meets the trousers.
            albedo *= 1.0 - 0.22 * front * (1.0 - smoothstep(0.010, 0.014, abs(vBody.x))) * step(1.0, vBody.y);
            albedo = mix(albedo, albedo * 1.12 + 0.03, smoothstep(1.435, 1.445, vBody.y));
            if (vTop.w > 0.5) albedo *= 0.86 + 0.14 * step(0.5, fract(vBody.x * 38.0)) * near + 0.07 * (1.0 - near);    // stripes
        } else {
            // A dress: a band at the waist, the neckline open on the skin.
            albedo *= 1.0 - 0.3 * (1.0 - smoothstep(0.012, 0.018, abs(vBody.y - 1.045)));
            float neck = front * step(length(vec2(vBody.x * 1.1, vBody.y - 1.47)), 0.115) + step(1.435, vBody.y) * step(abs(vBody.x), 0.10);
            if (vMaterial == 1 && neck > 0.5) { albedo = skin; wrap = 0.35; }
            if (vTop.w > 0.6) albedo *= 0.82 + 0.30 * smoothstep(0.35, 0.65, rich(vBody * vec3(13.0, 13.0, 13.0)));           // a print
        }
        float folds = rich(vec3(vBody.x * 7.0, vBody.y * 19.0, vBody.z * 7.0 + vLook.z * 9.0)) * 0.006 + rich(vBody * vec3(31.0, 13.0, 31.0)) * 0.002;
        if (material == 8) folds = rich(vec3(atan(vBody.x, vBody.z) * 5.0, vBody.y * 2.5, vLook.z * 9.0)) * 0.012;
        height = folds + (rich(vBody * 97.0) - 0.5) * 0.0006 * near;
    }
    if (material == 2) {
        // Trousers: a crease down the front, folds behind the knee and at the ankle, a belt.
        albedo = vLegs.rgb;
        float knee = exp(-pow((vBody.y - 0.50) / 0.07, 2.0)) + exp(-pow((vBody.y - 0.14) / 0.06, 2.0)) + 0.5 * exp(-pow((vBody.y - 0.86) / 0.05, 2.0));
        height = rich(vec3(vBody.x * 9.0, vBody.y * 30.0, vBody.z * 9.0 + vLook.z * 5.0)) * (0.003 + 0.007 * knee) + rich(vBody * 41.0) * 0.0012;
        height += (rich(vBody * 113.0) - 0.5) * 0.0006 * near;
        albedo *= 0.93 + 0.14 * rich(vBody * vec3(60.0, 9.0, 60.0));           // the fade of worn cloth
        if (vBody.y > 0.955) {
            // Belt and buckle.
            float belt = step(0.975, vBody.y);
            albedo = mix(albedo, vec3(0.07, 0.05, 0.04), belt);
            float buckle = belt * step(0.0, vBody.z) * step(abs(vBody.x), 0.022);
            albedo = mix(albedo, vec3(0.75, 0.70, 0.55), buckle);
            gloss = mix(gloss, 0.8, max(buckle, belt * 0.3));
            height *= 1.0 - belt;
        }
    }
    if (material == 3) {
        // Shoes: leather over a darker sole.
        albedo = mix(vec3(0.05, 0.04, 0.04), vec3(0.32, 0.20, 0.12), vLegs.w * vLegs.w) * (0.9 + 0.2 * rich(vBody * 50.0));
        albedo = mix(albedo, vec3(0.03), step(vBody.y, 0.016));
        albedo = mix(albedo, vec3(0.85), 0.55 * step(0.4, vLegs.w) * step(vBody.y, 0.028) * step(0.016, vBody.y));
        gloss = 0.55; shine = 50.0;
    }
    if (material == 4) {
        // Hair: locks that catch the light along their length.
        albedo = vHair.rgb * (0.85 + 0.3 * rich(vec3(vExtra.z * 37.0, vExtra.y * 3.0, vLook.z)));
        height = sin(vExtra.z * 300.0 + rich(vec3(vExtra.z * 9.0, vExtra.y * 5.0, 0.3)) * 6.0) * 0.0005 * near + rich(vec3(vExtra.z * 21.0, vExtra.y * 2.0, 0.7)) * 0.003;
        gloss = 0.45; shine = 26.0;
    }
    // The palette is written as colours look on a screen; light works on what they reflect.
    albedo = pow(albedo, vec3(1.7));
    if (near > 0.01 && height != 0.0) n = bumped(n, height * near);
    // Light: the sun, softened on skin as if a little of it went through; the sky; and the places the
    // light does not reach well (under the arms, between the legs, under the chin).
    float sun = dot(n, uSunDir);
    float direct = max(mix(sun, sun * 0.5 + 0.5, wrap), 0.0);
    float grey = dot(uSky, vec3(0.3, 0.5, 0.2));
    float upward = 0.5 + 0.5 * dot(n, uAxesUp);
    vec3 ambient = mix(vec3(grey), uSky, 0.45) * (0.22 + 0.30 * upward) + vec3(0.10, 0.09, 0.08) * grey * (1.0 - upward);
    float open = vExtra.x;
    vec3 col = albedo * (direct * uSunColor * (0.55 + 0.45 * open) + ambient * open + 0.02);
    if (wrap > 0.0) col += albedo * vec3(0.30, 0.08, 0.04) * uSunColor * max(0.0, 0.5 - abs(sun)) * 0.6;       // the red of thin skin
    vec3 h = normalize(uSunDir + view);
    float fresnel = pow(1.0 - max(dot(n, view), 0.0), 4.0);
    col += uSunColor * pow(max(dot(n, h), 0.0), shine) * gloss * step(0.0, sun) * open;
    col += ambient * fresnel * 0.25 * open;
    oCol = vec4(haze(col, length(vRel)), 1.0);
})";

// Darkens the pixels the shadows marked, or clears the marks.
const char* kScreenVs = R"(#version 450 core
void main() {
    vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2)) * 2.0 - 1.0;
    gl_Position = vec4(p, 0.0, 1.0);
})";
const char* kScreenFs = R"(#version 450 core
out vec4 oCol;
void main() { oCol = vec4(0.0, 0.0, 0.0, 1.0); })";

// Colours people wear and are. Each is picked from the person's seed.
struct Rgb {
    float r, g, b;
};
const Rgb kTops[] = {{0.85f, 0.86f, 0.88f}, {0.80f, 0.82f, 0.86f}, {0.10f, 0.12f, 0.20f}, {0.14f, 0.14f, 0.15f}, {0.45f, 0.47f, 0.50f}, {0.62f, 0.55f, 0.42f},
                     {0.35f, 0.10f, 0.12f}, {0.16f, 0.28f, 0.20f}, {0.20f, 0.33f, 0.52f}, {0.72f, 0.62f, 0.20f}, {0.55f, 0.20f, 0.12f}, {0.30f, 0.45f, 0.48f},
                     {0.68f, 0.48f, 0.52f}, {0.25f, 0.22f, 0.32f}, {0.50f, 0.36f, 0.24f}, {0.76f, 0.74f, 0.66f}};
const Rgb kCoats[] = {{0.07f, 0.08f, 0.10f}, {0.12f, 0.13f, 0.18f}, {0.22f, 0.23f, 0.25f}, {0.33f, 0.27f, 0.20f}, {0.42f, 0.36f, 0.28f}, {0.16f, 0.19f, 0.16f},
                      {0.28f, 0.12f, 0.10f}, {0.50f, 0.50f, 0.52f}};
const Rgb kLegs[] = {{0.06f, 0.07f, 0.09f}, {0.10f, 0.13f, 0.22f}, {0.16f, 0.22f, 0.36f}, {0.22f, 0.22f, 0.24f}, {0.36f, 0.33f, 0.27f}, {0.50f, 0.45f, 0.36f},
                     {0.14f, 0.12f, 0.10f}, {0.28f, 0.30f, 0.34f}};
const Rgb kHairs[] = {{0.03f, 0.025f, 0.02f}, {0.07f, 0.045f, 0.03f}, {0.16f, 0.09f, 0.045f}, {0.30f, 0.17f, 0.08f}, {0.52f, 0.38f, 0.18f}, {0.66f, 0.54f, 0.32f},
                      {0.36f, 0.12f, 0.05f}, {0.48f, 0.47f, 0.46f}, {0.75f, 0.74f, 0.72f}};

template <typename T, size_t N>
const T& pick(const T (&list)[N], Rng& rng) { return list[size_t(rng.rangeInt(0, int(N) - 1))]; }

// Moves a point out of a round obstacle without a jump: what lay within the radius is pressed into
// its outer half, so a path through the middle bends round it.
void stepAside(double& x, double& z, double ox, double oz, double radius) {
    const double dx = x - ox, dz = z - oz, d = std::hypot(dx, dz);
    if (d >= radius || d < 1e-6) return;
    const double pushed = 0.5 * (radius + d);
    x = ox + dx / d * pushed;
    z = oz + dz / d * pushed;
}

}  // namespace

CrowdRenderer::CrowdRenderer() {
    const std::string vs = std::string("#version 450 core\n") + kSitePlacementGlsl + kCastGlsl + kPeopleVs;
    const std::string fs = std::string("#version 450 core\n") + kSiteLightingGlsl + kPeopleFs;
    peopleProgram_ = makeProgram("people", vs.c_str(), fs.c_str());
    screenProgram_ = makeProgram("shadow screen", kScreenVs, kScreenFs);
    noise_ = makeNoiseTexture3D();
    glGenVertexArrays(1, &emptyVao_);

    for (int variant = 0; variant < kFigureVariants; ++variant)
        for (int lod = 0; lod < kFigureLods; ++lod) {
            const FigureMesh mesh = buildFigure(variant, lod);
            FigureBuffers& f = figures_[variant][lod];
            f.count = GLsizei(mesh.indices.size());
            glGenVertexArrays(1, &f.vao);
            glGenBuffers(1, &f.vbo);
            glGenBuffers(1, &f.ibo);
            glBindVertexArray(f.vao);
            glBindBuffer(GL_ARRAY_BUFFER, f.vbo);
            glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(mesh.vertices.size() * sizeof(FigureVertex)), mesh.vertices.data(), GL_STATIC_DRAW);
            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, f.ibo);
            glBufferData(GL_ELEMENT_ARRAY_BUFFER, GLsizeiptr(mesh.indices.size() * sizeof(uint32_t)), mesh.indices.data(), GL_STATIC_DRAW);
            glEnableVertexAttribArray(0);
            glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(FigureVertex), reinterpret_cast<void*>(offsetof(FigureVertex, px)));
            glEnableVertexAttribArray(1);
            glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(FigureVertex), reinterpret_cast<void*>(offsetof(FigureVertex, nx)));
            glEnableVertexAttribArray(2);
            glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, sizeof(FigureVertex), reinterpret_cast<void*>(offsetof(FigureVertex, boneA)));
            glEnableVertexAttribArray(3);
            glVertexAttribPointer(3, 3, GL_FLOAT, GL_FALSE, sizeof(FigureVertex), reinterpret_cast<void*>(offsetof(FigureVertex, shade)));
        }
    glBindVertexArray(0);

    glGenTextures(1, &boneTexture_);
    glBindTexture(GL_TEXTURE_2D, boneTexture_);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA32F, kRowTexels, kMaxPeople);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glBindTexture(GL_TEXTURE_2D, 0);

    traffic_ = std::make_unique<TrafficRenderer>();
    life_ = std::make_unique<PlazaLifeRenderer>();
}

CrowdRenderer::~CrowdRenderer() {
    for (auto& variant : figures_)
        for (FigureBuffers& f : variant) {
            glDeleteBuffers(1, &f.vbo);
            glDeleteBuffers(1, &f.ibo);
            glDeleteVertexArrays(1, &f.vao);
        }
    glDeleteVertexArrays(1, &emptyVao_);
    glDeleteTextures(1, &boneTexture_);
    glDeleteTextures(1, &noise_);
    glDeleteProgram(peopleProgram_);
    glDeleteProgram(screenProgram_);
}

void CrowdRenderer::setSite(const Site& site) {
    site_ = site;
    traffic_->setSite(site);
    life_->setSite(site);
}

// Works out where everyone near the camera is and what each bone does, and writes one row of the bone
// texture per person, grouped by kind of figure and level of detail.
void CrowdRenderer::updatePeople(const SiteView& view) {
    struct Entry {
        int variant, lod;
        float row[kRowTexels * 4];
    };
    static thread_local std::vector<Entry> entries;
    entries.clear();
    const bool pilotOnFoot = view.cameraM.y < 3.2;
    const bool shipDown = length(view.shipM) > 0.01 && view.shipM.y < 9.0;
    const double shipAngle = std::atan2(view.shipDir.x, view.shipDir.z);
    // A walker's place, bent round the pilot on foot and the ship on the ground.
    auto placeOf = [&](const Walker& w, double time, WalkerState& state) {
        state = walkerState(w, time);
        double x = state.x, z = state.z;
        if (w.kind != WalkerKind::Walks) return std::pair<double, double>(x, z);
        if (pilotOnFoot) stepAside(x, z, view.cameraM.x, view.cameraM.z, 2.2);
        if (shipDown) {
            // The ship's footprint is longer than wide: measured along and across the hull.
            const double c = std::cos(shipAngle), s = std::sin(shipAngle);
            const double dx = x - view.shipM.x, dz = z - view.shipM.z;
            double across = (dx * c - dz * s) / kShipHalfWidthM, along = (dx * s + dz * c) / kShipHalfLengthM;
            stepAside(across, along, 0.0, 0.0, 1.0);
            across *= kShipHalfWidthM;
            along *= kShipHalfLengthM;
            x = view.shipM.x + across * c + along * s;
            z = view.shipM.z - across * s + along * c;
        }
        return std::pair<double, double>(x, z);
    };
    for (const Walker& w : site_.walkers) {
        if (int(entries.size()) >= kMaxPeople) break;
        WalkerState state, ahead;
        const auto [x, z] = placeOf(w, view.time, state);
        const double away = std::hypot(x - view.cameraM.x, z - view.cameraM.z);
        const double dist = std::hypot(away, view.cameraM.y);
        if (dist > kLodM[kFigureLods - 1]) continue;
        Rng rng(hashCombine(uint64_t(w.seed), 0x4C4F4F4Bull));
        Entry e;
        e.variant = rng.rangeInt(0, kFigureVariants - 1);
        e.lod = dist < kLodM[0] ? 0 : (dist < kLodM[1] ? 1 : 2);
        const bool woman = e.variant >= 2;
        const double scale = (woman ? rng.range(1.54, 1.76) : rng.range(1.66, 1.92)) / 1.75;
        const double girth = rng.range(0.90, 1.22);
        // Heading: along the path as it is walked now, which turns away with the path when it bends.
        double heading = state.heading;
        if (w.kind == WalkerKind::Walks && state.moving > 0.02) {
            const auto [x2, z2] = placeOf(w, view.time + 0.2, ahead);
            if (std::hypot(x2 - x, z2 - z) > 0.02) {
                const double bent = std::atan2(x2 - x, z2 - z);
                heading += std::remainder(bent - heading, 2 * kPi) * (1.0 - std::fabs(double(state.curve)) * 0.8) * 0.999;
            }
        }
        // What the eyes go to: the gate for those who came to see it or who stop on their way; the
        // pilot, for those who stand, when the pilot comes close.
        FigureMotion motion;
        motion.act = w.kind == WalkerKind::Walks ? FigureAct::Walks : (w.kind == WalkerKind::Talks ? FigureAct::Talks : FigureAct::Watches);
        motion.walked = state.walked / scale;
        motion.pace = double(w.speed) / scale;
        motion.moving = state.moving;
        motion.curve = state.curve;
        motion.time = view.time + double(w.phase);
        motion.seed = w.seed;
        auto lookAt = [&](double tx, double ty, double tz, double weight) {
            const double yaw = std::remainder(std::atan2(tx - x, tz - z) - heading, 2 * kPi);
            motion.lookYaw = yaw;
            motion.lookPitch = std::atan2(ty - 1.6 * scale, std::hypot(tx - x, tz - z));
            motion.looking = weight * (1.0 - smoothstep(1.6, 2.6, std::fabs(yaw)));
        };
        if (w.kind == WalkerKind::Watches) lookAt(0.0, kGateCentreHeightM, 0.0, 1.0);
        else if (w.kind == WalkerKind::Walks && w.pauseAt >= 0) lookAt(0.0, kGateCentreHeightM, 0.0, 1.0 - state.moving);
        if (pilotOnFoot && w.kind != WalkerKind::Walks && away < 4.5) {
            const double notice = 1.0 - smoothstep(2.5, 4.5, away);
            if (notice > motion.looking * 0.8) lookAt(view.cameraM.x, view.cameraM.y, view.cameraM.z, notice);
        }
        const FigurePose pose = figurePose(motion);
        float* out = e.row;
        for (const BoneTransform& b : pose.bones) {
            const float m[12] = {float(b.x.x), float(b.y.x), float(b.z.x), float(b.t.x), float(b.x.y), float(b.y.y), float(b.z.y), float(b.t.y),
                                 float(b.x.z), float(b.y.z), float(b.z.z), float(b.t.z)};
            out = std::copy(m, m + 12, out);
        }
        const Rgb top = e.variant == 1 ? pick(kCoats, rng) : pick(kTops, rng), legs = pick(kLegs, rng);
        const double age = rng.uniform();
        Rgb hair = pick(kHairs, rng);
        if (age < 0.6 && hair.r > 0.4 && hair.b > 0.4) hair = kHairs[1];        // grey hair is for the old
        const float skin = float(rng.uniform()), shortSleeves = rng.uniform() < 0.35 ? 1.0f : 0.0f, pattern = float(rng.uniform());
        const float shoes = float(rng.uniform()), eyes = float(rng.uniform());
        const double groundY = -(x * x + z * z) / (2.0 * view.planetRadiusM);
        const float looks[20] = {float(x), float(groundY), float(z), float(heading),
                                 float(scale), float(girth), skin, shortSleeves,
                                 top.r, top.g, top.b, pattern,
                                 legs.r, legs.g, legs.b, shoes,
                                 hair.r, hair.g, hair.b, eyes};
        std::copy(looks, looks + 20, out);
        entries.push_back(e);
    }
    // Rows in the order they are drawn: one run per kind and level.
    rows_.resize(entries.size() * size_t(kRowTexels) * 4);
    int row = 0;
    for (int variant = 0; variant < kFigureVariants; ++variant)
        for (int lod = 0; lod < kFigureLods; ++lod) {
            Group& g = groups_[variant][lod];
            g.row0 = row;
            for (const Entry& e : entries) {
                if (e.variant != variant || e.lod != lod) continue;
                std::copy(e.row, e.row + kRowTexels * 4, rows_.begin() + std::ptrdiff_t(row) * kRowTexels * 4);
                ++row;
            }
            g.count = row - g.row0;
        }
    peopleDrawn_ = row;
    if (row > 0) {
        glBindTexture(GL_TEXTURE_2D, boneTexture_);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, kRowTexels, row, GL_RGBA, GL_FLOAT, rows_.data());
        glBindTexture(GL_TEXTURE_2D, 0);
    }
}

void CrowdRenderer::drawPeople(const SiteView& view, bool shadows) {
    if (peopleDrawn_ == 0) return;
    setSiteCommon(peopleProgram_, view, noise_);
    setCast(peopleProgram_, view, shadows);
    setFloat(peopleProgram_, "uShadowLight", shadowLight(view));
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, boneTexture_);
    setInt(peopleProgram_, "uBones", 1);
    glActiveTexture(GL_TEXTURE0);
    float joints[kFigureBones * 3];
    for (int i = 0; i < kFigureBones; ++i) {
        joints[i * 3] = float(kFigureJoints[i].x);
        joints[i * 3 + 1] = float(kFigureJoints[i].y);
        joints[i * 3 + 2] = float(kFigureJoints[i].z);
    }
    glUniform3fv(glGetUniformLocation(peopleProgram_, "uJoints"), kFigureBones, joints);
    for (int variant = 0; variant < kFigureVariants; ++variant)
        for (int lod = 0; lod < kFigureLods; ++lod) {
            const Group& g = groups_[variant][lod];
            if (g.count == 0) continue;
            // A shadow does not need the finest mesh.
            const FigureBuffers& f = figures_[variant][shadows ? std::max(lod, 1) : lod];
            setInt(peopleProgram_, "uRow0", g.row0);
            setInt(peopleProgram_, "uVariant", variant);
            setInt(peopleProgram_, "uLod", lod);
            glBindVertexArray(f.vao);
            glDrawElementsInstanced(GL_TRIANGLES, f.count, GL_UNSIGNED_INT, nullptr, g.count);
        }
    glBindVertexArray(0);
}

void CrowdRenderer::draw(const SiteView& view) {
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_GREATER);
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    if (site_.city) {
        updatePeople(view);
        drawPeople(view, false);
    } else {
        peopleDrawn_ = 0;
    }
    traffic_->draw(view, false);
    life_->draw(view, false);

    // Shadows. The flattened casters mark the pixels they cover in the alpha channel, with how much
    // light is left there; then the whole picture is multiplied by its alpha.
    if (shadowLight(view) < 0.995) {
        glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_TRUE);
        glDepthMask(GL_FALSE);
        glDisable(GL_DEPTH_TEST);
        glUseProgram(screenProgram_);
        glBindVertexArray(emptyVao_);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        glEnable(GL_DEPTH_TEST);
        if (site_.city) drawPeople(view, true);
        traffic_->draw(view, true);
        life_->draw(view, true);
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_FALSE);
        glDisable(GL_DEPTH_TEST);
        glEnable(GL_BLEND);
        glBlendFunc(GL_ZERO, GL_DST_ALPHA);
        glUseProgram(screenProgram_);
        glBindVertexArray(emptyVao_);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        glDisable(GL_BLEND);
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        glEnable(GL_DEPTH_TEST);
        glDepthMask(GL_TRUE);
    }
    // What is blended over the rest: the water of the fountains and the like.
    life_->drawBlended(view);
    glBindVertexArray(0);
}

}  // namespace wx
