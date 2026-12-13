#include "render/alien_renderer.h"

#include <algorithm>
#include <cmath>
#include <string>

#include "core/hash.h"
#include "render/crowd_common.h"

namespace wx {

namespace {

constexpr int kFolkFloats = 16, kShipFloats = 8;
constexpr double kFineFolkM = 70.0, kFineShipM = 450.0;

// Shared by both programs: turns, and the light of the sun dimmed by the city's shadows.
const char* kTurnGlsl = R"(
uniform float uTime;
// Turned about y: +z goes towards +x for a positive angle (headings are from north towards east).
vec3 turnY(vec3 p, float a) { float c = cos(a), s = sin(a); return vec3(p.x * c + p.z * s, p.y, -p.x * s + p.z * c); }
// Pitched about x: +z goes up for a positive angle.
vec3 turnX(vec3 p, float a) { float c = cos(a), s = sin(a); return vec3(p.x, p.y * c + p.z * s, -p.y * s + p.z * c); }
// Rolled about z: +y goes towards +x for a positive angle (leaning right).
vec3 turnZ(vec3 p, float a) { float c = cos(a), s = sin(a); return vec3(p.x * c + p.y * s, -p.x * s + p.y * c, p.z); }
)";

const char* kAlienLightGlsl = R"(
uniform float uCast, uShadowLight;
uniform int uPeople;
// As lit(), with the sunlight dimmed by `sun`, a highlight of the given sharpness and strength.
vec3 shine(vec3 albedo, vec3 n, vec3 view, float sun, float sharp, float gloss) {
    float grey = dot(uSky, vec3(0.3, 0.5, 0.2));
    float upward = 0.5 + 0.5 * dot(n, uAxesUp);
    vec3 ambient = mix(vec3(grey), uSky, 0.45) * (0.22 + 0.30 * upward) + vec3(0.10, 0.09, 0.08) * grey * (1.0 - upward);
    float nl = max(dot(n, uSunDir), 0.0);
    vec3 h = normalize(uSunDir + view);
    float spec = pow(max(dot(n, h), 0.0), sharp) * gloss * step(0.0, nl);
    vec3 mirror = reflect(-view, n);
    vec3 sky = uSky * mix(0.35, 1.0, smoothstep(-0.1, 0.25, dot(mirror, uAxesUp))) + 0.01;
    float fres = pow(1.0 - max(dot(n, view), 0.0), 5.0);
    return albedo * (nl * uSunColor * sun + ambient + 0.02) + uSunColor * spec * sun + sky * gloss * (0.04 + 0.5 * fres);
}
)";

const char* kFolkVs = R"(
layout(location=0) in vec3 aPos; layout(location=1) in vec3 aNormal; layout(location=2) in vec3 aInfo;   // part, weight, mat
layout(location=3) in vec4 aWhere;   // x, y, z, heading
layout(location=4) in vec4 aGait;    // metres walked, 0 standing .. 1 at full pace, seed, attention to the pilot
layout(location=5) in vec4 aLook;    // head turned (radians, from the body), raised, size, greeting 0..1
layout(location=6) in vec4 aMood;    // fear 0..1, mood (alien_folk.h), metres it moved east and north since the last frame
uniform int uPeople;
uniform vec3 uPivot[12];
out vec3 vRel, vNormal, vModel, vSite;
out vec2 vMotion;                    // how far the point moved on the screen since the last frame, in NDC
out float vMat, vWeight;
flat out float vSeed, vAlert, vGesture, vFear;
void main() {
    int part = int(aInfo.x + 0.5);
    float w = aInfo.y;
    vec3 p = aPos, n = aNormal;
    float walked = aGait.x, seed = aGait.z, alert = aGait.w;
    // Running is a longer stride, not wilder legs.
    float moving = min(aGait.y, 1.25);
    float greet = aLook.w, fear = aMood.x;
    float t = uTime + seed * 61.0;
    // A greeting comes and goes in beats.
    float beat = greet * (0.5 + 0.5 * sin(t * 6.0));
    if (uPeople == 1) {
        // Six legs in two tripods: the front and back legs of one side with the middle one of the other.
        float ph = walked / 1.15 * 6.2831853;
        if (part >= 1 && part <= 6) {
            int k = part - 1, side = k % 2, pair = k / 2;
            float off = ((pair + side) % 2 == 0) ? 0.0 : 3.14159265;
            float sw = sin(ph + off) * 0.38 * moving;
            // Greeting, it lifts and paws with one front leg; afraid, it tucks its legs under it.
            if (part == 1) sw -= greet * (0.7 + 0.35 * sin(t * 6.0));
            sw += fear * 0.25 * (pair == 0 ? 1.0 : pair == 2 ? -1.0 : 0.0);
            vec3 piv = uPivot[part];
            p = piv + turnX(p - piv, sw);
            n = turnX(n, sw);
            p.y += max(0.0, cos(ph + off)) * 0.12 * moving * w;
        } else if (part == 7) {
            vec3 piv = uPivot[7];
            // It nods as it greets, and draws its neck in when afraid.
            float raise = aLook.y + 0.06 * sin(t * 0.6) - 0.05 * moving * sin(ph * 2.0) + 0.30 * beat - 0.45 * fear;
            p = piv + turnY(turnX(p - piv, raise), aLook.x);
            n = turnY(turnX(n, raise), aLook.x);
        } else if (part == 8) {
            vec3 piv = uPivot[8];
            float sway = 0.28 * sin(t * 1.3 + ph * 0.5) * (0.4 + 0.6 * moving) + 0.35 * greet * sin(t * 9.0);
            p = piv + turnY(p - piv, sway);
            n = turnY(n, sway);
        }
        p.y += 0.035 * sin(ph * 2.0) * moving;
        if (part == 0 || part >= 7) p.y -= 0.22 * fear;
    } else if (uPeople == 2) {
        // Three legs stepping one after the other; the body sways a little over them.
        float ph = walked / 1.7 * 6.2831853;
        if (part >= 1 && part <= 3) {
            float off = float(part - 1) * 2.0943951;
            float sw = sin(ph + off) * 0.34 * moving;
            vec3 piv = uPivot[part];
            p = piv + turnX(p - piv, sw);
            n = turnX(n, sw);
            p.y += max(0.0, cos(ph + off)) * 0.16 * moving * w;
        } else if (part == 7) {
            vec3 piv = uPivot[7];
            // It bows its lens as it greets, and lifts it high when alarmed.
            float raise = aLook.y + 0.04 * sin(t * 0.9) - 0.55 * greet * smoothstep(0.2, 0.9, 0.5 + 0.5 * sin(t * 2.6)) + 0.35 * fear;
            p = piv + turnY(turnX(p - piv, raise), aLook.x + 0.15 * sin(t * 0.37) * (1.0 - alert) + 0.25 * fear * sin(t * 11.0));
            n = turnY(turnX(n, raise), aLook.x);
        }
        if (part == 0 || part == 7) {
            float roll = 0.05 * sin(ph * 3.0) * moving;
            p = vec3(0.0, 1.6, 0.0) + turnZ(p - vec3(0.0, 1.6, 0.0), roll);
            n = turnZ(n, roll);
            p.y += 0.05 * sin(ph * 3.0 + 1.0) * moving;
        }
        // Afraid, it crouches on its stilts.
        if (part == 0 || part == 7) p.y -= 0.35 * fear;
        else if (part >= 1 && part <= 3) p.y -= 0.35 * fear * (1.0 - w);
    } else {
        // A bell that pulses as it drifts, its tendrils trailing behind, its arms reaching for the pilot.
        // Its bell beats faster as it greets or takes fright.
        float pulse = sin(t * (2.1 + 2.5 * greet + 4.0 * fear));
        if (part == 0 && p.y > 1.3) {
            float rim = 1.0 - smoothstep(1.45, 2.18, p.y);
            p.xz *= (1.0 + 0.07 * pulse * rim) * (1.0 - 0.10 * fear * rim);
        } else if (part >= 1 && part <= 8) {
            float k = float(part);
            float wt = pow(w, 1.5);
            p += wt * vec3(0.10 * sin(t * 1.3 + k * 0.9), 0.05 * sin(t * 1.7 + k) + 0.10 * moving + 0.45 * fear, 0.10 * cos(t * 1.1 + k * 1.3) - 0.55 * moving);
        } else if (part == 9 || part == 10) {
            vec3 piv = uPivot[part];
            // Raised to the pilot, waved in greeting, folded up in fright.
            float reach = alert * 1.05 * (1.0 - fear) + 0.10 * sin(t * 1.2 + float(part)) + greet * (0.9 + 0.55 * sin(t * 6.0 + float(part) * 1.7)) - 0.6 * fear;
            p = piv + turnX(p - piv, reach);
            n = turnX(n, reach);
        }
        float tilt = -0.16 * moving + 0.10 * alert * (1.0 - fear) - 0.12 * fear;
        p = vec3(0.0, 1.5, 0.0) + turnX(p - vec3(0.0, 1.5, 0.0), tilt);
        n = turnX(n, tilt);
        p.y += 0.07 * sin(t * 1.05) + 0.03 * pulse;
    }
    p *= aLook.z;
    vec3 local = aWhere.xyz + turnY(p, aWhere.w);
    vSite = local;
    vRel = placed(castShadow(local));
    vec4 now = uViewProj * vec4(vRel, 1.0), before = uViewProj * vec4(placed(castShadow(local - vec3(aMood.z, 0.0, aMood.w))), 1.0);
    vMotion = now.xy / now.w - before.xy / max(before.w, 1e-6);
    vNormal = uAxes * turnY(n, aWhere.w);
    vModel = aPos;
    vMat = aInfo.z;
    vWeight = w;
    vSeed = seed;
    vAlert = alert;
    vGesture = greet;
    vFear = fear;
    gl_Position = uViewProj * vec4(vRel, 1.0);
})";

const char* kFolkFs = R"(
in vec3 vRel, vNormal, vModel, vSite;
in vec2 vMotion;
in float vMat, vWeight;
flat in float vSeed, vAlert, vGesture, vFear;
uniform int uMotion;                 // 1: only the motion on the screen is drawn (drawMotion())
out vec4 oCol;
void main() {
    if (uCast > 0.5) { oCol = vec4(0.0, 0.0, 0.0, uShadowLight); return; }
    if (uMotion == 1) { oCol = vec4(vMotion, 0.0, 1.0); return; }
    vec3 n = normalize(vNormal), view = normalize(-vRel);
    if (dot(n, view) < 0.0) n = -n;
    float sun = cityShadow(vSite + vec3(0.0, 0.3, 0.0));
    int mat = int(vMat + 0.5);
    float pick = fract(vSeed * 7.13);
    vec3 col, glow = vec3(0.0);
    float fres = pow(1.0 - max(dot(n, view), 0.0), 3.0);
    if (uPeople == 1) {
        // Oomri: hide mottled in sand, slate or rust, darker bands across the back, a pale belly.
        vec3 hide = pick < 0.34 ? vec3(0.52, 0.40, 0.24) : pick < 0.67 ? vec3(0.28, 0.38, 0.38) : vec3(0.50, 0.25, 0.16);
        float mottle = rich(vModel * 5.0 + vSeed * 9.0);
        float band = smoothstep(0.35, 0.75, sin(vModel.z * 13.0 + mottle * 2.5)) * smoothstep(1.0, 1.25, vModel.y) * step(abs(vModel.x), 0.32);
        vec3 a = hide * (0.75 + 0.5 * mottle) * (1.0 - 0.45 * band);
        if (mat == 1) a = vec3(0.78, 0.72, 0.58) * (0.85 + 0.3 * mottle);
        if (mat == 3) a = vec3(0.10, 0.08, 0.06);
        col = shine(a, n, view, sun, 24.0, 0.10);
        if (mat == 2) {
            col = vec3(0.04);
            glow = mix(vec3(0.80, 1.0, 0.40), vec3(1.0, 0.55, 0.30), vFear) * (0.6 + 1.6 * uNight + 2.2 * vAlert + 2.5 * vGesture);
        }
    } else if (uPeople == 2) {
        // Vessik: glossy plates of pale chitin, a lens of crystal lit from within.
        vec3 shell = pick < 0.34 ? vec3(0.66, 0.63, 0.74) : pick < 0.67 ? vec3(0.46, 0.52, 0.66) : vec3(0.72, 0.62, 0.60);
        vec3 nacre = 0.5 + 0.5 * cos(6.2831 * (fres + vec3(0.0, 0.33, 0.67)) + vSeed * 5.0);
        vec3 a = shell * mix(vec3(1.0), 0.7 + 0.6 * nacre, 0.25);
        if (mat == 1) a = shell * vec3(0.7, 0.8, 1.1) * 0.8;
        if (mat == 3) a = vec3(0.06, 0.06, 0.08);
        col = shine(a, n, view, sun, 90.0, 0.55);
        if (mat == 2) {
            float pulse = 0.8 + 0.2 * sin(uTime * 3.0 + vSeed * 20.0);
            col = shine(vec3(0.05, 0.04, 0.10), n, view, sun, 200.0, 0.9);
            glow = mix(mix(vec3(0.55, 0.45, 1.0), vec3(0.85, 0.95, 1.0), vAlert), vec3(1.0, 0.35, 0.45), vFear) * (0.8 + 1.4 * uNight + 1.8 * vAlert + 3.0 * vGesture) * pulse;
        }
    } else {
        // Taluun: a bell as clear as a jelly, lighter at its rim, glowing at night; a warm core.
        vec3 tint = pick < 0.34 ? vec3(0.86, 0.66, 0.86) : pick < 0.67 ? vec3(0.56, 0.84, 0.80) : vec3(0.95, 0.78, 0.56);
        float veins = rich(vModel * vec3(2.0, 6.0, 2.0) + vSeed * 4.0);
        vec3 a = tint * (0.55 + 0.25 * veins);
        if (mat == 1) a = tint * vec3(0.85, 0.7, 0.9) * (0.6 + 0.3 * veins);
        if (mat == 3) a = tint * 0.3;
        col = shine(a, n, view, sun, 40.0, 0.35);
        col += tint * fres * (0.25 + 0.9 * uNight) * (0.6 + 0.4 * veins);
        glow = tint * (0.02 + 0.25 * uNight) * (1.0 - vWeight * 0.7);
        if (mat == 2) glow = mix(vec3(1.0, 0.72, 0.36), vec3(0.55, 0.85, 1.0), vFear) * (0.7 + 1.8 * uNight + 1.5 * vAlert + 2.0 * vGesture + 1.5 * vFear);
    }
    oCol = vec4(haze(col + glow, length(vRel)), 1.0);
})";

const char* kShipVs = R"(
layout(location=0) in vec3 aPos; layout(location=1) in vec3 aNormal; layout(location=2) in vec3 aInfo;   // part, weight, mat
layout(location=3) in vec4 aWhere;   // x, y, z, heading
layout(location=4) in vec4 aTilt;    // bank, the ring's turn, seed, 1 while parked
uniform float uCentreY;              // the hull's axis, about which the ring turns
out vec3 vRel, vNormal, vModel, vSite;
out float vMat;
flat out float vSeed, vParked;
void main() {
    vec3 p = aPos, n = aNormal;
    if (int(aInfo.x + 0.5) == 1) {
        vec3 c = vec3(0.0, uCentreY, 0.0);
        p = c + turnZ(p - c, aTilt.y);
        n = turnZ(n, aTilt.y);
    }
    vec3 c = vec3(0.0, uCentreY, 0.0);
    p = c + turnZ(p - c, aTilt.x);
    n = turnZ(n, aTilt.x);
    vec3 local = aWhere.xyz + turnY(p, aWhere.w);
    vSite = local;
    vRel = placed(castShadow(local));
    vNormal = uAxes * turnY(n, aWhere.w);
    vModel = aPos;
    vMat = aInfo.z;
    vSeed = aTilt.z;
    vParked = aTilt.w;
    gl_Position = uViewProj * vec4(vRel, 1.0);
})";

const char* kShipFs = R"(
in vec3 vRel, vNormal, vModel, vSite;
in float vMat;
flat in float vSeed, vParked;
out vec4 oCol;
void main() {
    if (uCast > 0.5) { oCol = vec4(0.0, 0.0, 0.0, uShadowLight); return; }
    vec3 n = normalize(vNormal), view = normalize(-vRel);
    if (dot(n, view) < 0.0) n = -n;
    float sun = cityShadow(vSite + vec3(0.0, 0.5, 0.0));
    int mat = int(vMat + 0.5);
    float pick = fract(vSeed * 5.31);
    float fres = pow(1.0 - max(dot(n, view), 0.0), 3.0);
    vec3 col, glow = vec3(0.0);
    float pulse = 0.85 + 0.15 * sin(uTime * 2.0 + vSeed * 30.0);
    if (uPeople == 1) {
        // Oomri: a grown shell, ribbed, with the sheen of nacre; petals like dry leaves; green light.
        vec3 shell = pick < 0.5 ? vec3(0.86, 0.80, 0.70) : vec3(0.84, 0.68, 0.60);
        float rings = sin(vModel.z * 1.6 + rich(vModel * 0.2) * 4.0);
        vec3 nacre = 0.5 + 0.5 * cos(6.2831 * (fres * 1.2 + vec3(0.0, 0.33, 0.67)) + vSeed * 4.0);
        vec3 a = shell * (0.85 + 0.08 * rings) * mix(vec3(1.0), 0.7 + 0.6 * nacre, 0.25);
        float gloss = 0.3;
        if (mat == 1) { a = vec3(0.62, 0.52, 0.26) * (0.7 + 0.5 * rich(vModel * 1.3)); gloss = 0.08; glow = vec3(0.4, 0.5, 0.1) * 0.15 * pow(max(dot(-view, uSunDir), 0.0), 4.0); }
        if (mat == 3) { a = vec3(0.20, 0.15, 0.10); gloss = 0.1; }
        if (mat == 4) { a = vec3(0.02, 0.06, 0.04); gloss = 0.9; glow = vec3(0.5, 1.0, 0.4) * 0.6 * uNight; }
        col = shine(a, n, view, sun, mat == 4 ? 160.0 : 30.0, gloss);
        if (mat == 2) { col = vec3(0.03); glow = vec3(0.62, 1.0, 0.46) * (1.2 + 2.0 * uNight) * pulse; }
    } else if (uPeople == 2) {
        // Vessik: a crystal deep in colour with veins of light, a ring of dark metal edged with fire.
        vec3 tint = pick < 0.5 ? vec3(0.58, 0.46, 0.98) : vec3(0.42, 0.60, 1.0);
        vec3 a = tint * 0.14;
        float gloss = 0.85, sharp = 220.0;
        if (mat == 4) {
            float v = rich(vModel * 0.08 + vSeed);
            float vein = smoothstep(0.58, 0.64, v) - smoothstep(0.64, 0.72, v);
            glow = tint * ((0.06 + 0.9 * uNight) * (0.3 + 2.0 * vein) + fres * (0.15 + 0.5 * uNight));
        }
        if (mat == 3 || mat == 1) { a = vec3(0.05, 0.05, 0.07); gloss = 0.6; sharp = 60.0; }
        col = shine(a, n, view, sun, sharp, gloss);
        if (mat == 2) { col = vec3(0.03); glow = mix(tint, vec3(1.0), 0.4) * (1.5 + 2.5 * uNight) * pulse; }
    } else {
        // Taluun: a hull of oiled planks, a sail striped in saffron and cream.
        vec3 wood = pick < 0.5 ? vec3(0.50, 0.32, 0.18) : vec3(0.58, 0.40, 0.22);
        float plank = smoothstep(0.0, 0.08, abs(fract(vModel.y * 2.6) - 0.5) - 0.42);
        float grain = rich(vec3(vModel.x * 4.0, vModel.y * 4.0, vModel.z * 0.4));
        vec3 a = wood * (0.75 + 0.35 * grain) * (1.0 - 0.35 * plank);
        float gloss = 0.12;
        if (mat == 1) {
            float stripe = step(0.5, fract(vModel.y * 0.45 + vSeed));
            a = mix(pick < 0.5 ? vec3(0.95, 0.60, 0.14) : vec3(0.80, 0.18, 0.13), vec3(0.92, 0.88, 0.80), stripe) * (0.85 + 0.2 * rich(vModel * 3.0));
            glow = a * uSunColor * 0.25 * (1.0 - uNight) * pow(max(dot(-view, uSunDir), 0.0), 2.0);
            gloss = 0.03;
        }
        if (mat == 3) { a = vec3(0.24, 0.15, 0.09) * (0.8 + 0.4 * grain); }
        col = shine(a, n, view, sun, 30.0, gloss);
        if (mat == 2) { col = vec3(0.04); glow = vec3(1.0, 0.74, 0.36) * (1.2 + 2.0 * uNight) * pulse; }
    }
    oCol = vec4(haze(col + glow, length(vRel)), 1.0);
})";

}  // namespace

AlienRenderer::AlienRenderer() {
    const std::string common = std::string(kCastGlsl) + kTurnGlsl;
    const std::string folkVs = common + kFolkVs, shipVs = common + kShipVs;
    const std::string folkFs = std::string(kAlienLightGlsl) + kFolkFs, shipFs = std::string(kAlienLightGlsl) + kShipFs;
    folkProgram_ = siteProgram("alien folk", folkVs.c_str(), folkFs.c_str());
    shipProgram_ = siteProgram("alien ships", shipVs.c_str(), shipFs.c_str());
    noise_ = makeNoiseTexture3D();
}

AlienRenderer::~AlienRenderer() {
    release();
    glDeleteProgram(folkProgram_);
    glDeleteProgram(shipProgram_);
    glDeleteTextures(1, &noise_);
}

void AlienRenderer::release() {
    auto drop = [](Mesh& m) {
        glDeleteBuffers(1, &m.vbo);
        glDeleteBuffers(1, &m.instances);
        glDeleteVertexArrays(1, &m.vao);
        m = {};
    };
    for (Mesh& m : bodies_) drop(m);
    for (auto& design : shipMeshes_)
        for (Mesh& m : design) drop(m);
    built_ = People::Human;
}

void AlienRenderer::upload(Mesh& mesh, const std::vector<AlienVertex>& vertices, int instanceFloats) {
    glGenVertexArrays(1, &mesh.vao);
    glGenBuffers(1, &mesh.vbo);
    glGenBuffers(1, &mesh.instances);
    glBindVertexArray(mesh.vao);
    glBindBuffer(GL_ARRAY_BUFFER, mesh.vbo);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(vertices.size() * sizeof(AlienVertex)), vertices.data(), GL_STATIC_DRAW);
    constexpr GLsizei stride = sizeof(AlienVertex);
    for (GLuint i = 0; i < 3; ++i) {
        glEnableVertexAttribArray(i);
        glVertexAttribPointer(i, 3, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<void*>(size_t(i) * 3 * sizeof(float)));
    }
    glBindBuffer(GL_ARRAY_BUFFER, mesh.instances);
    for (GLuint i = 0; i < GLuint(instanceFloats / 4); ++i) {
        glEnableVertexAttribArray(3 + i);
        glVertexAttribPointer(3 + i, 4, GL_FLOAT, GL_FALSE, GLsizei(instanceFloats * sizeof(float)), reinterpret_cast<void*>(size_t(i) * 4 * sizeof(float)));
        glVertexAttribDivisor(3 + i, 1);
    }
    glBindVertexArray(0);
    mesh.count = GLsizei(vertices.size());
}

void AlienRenderer::setSite(const Site& site) {
    site_ = site;
    active_ = alienPeople(site.people) && site.city;
    lastTime_ = -1;
    ships_ = active_ ? planAlienShips(site) : std::vector<AlienShipPlan>{};
    folk_.setSite(active_ ? site : Site{}, ships_);
    if (!active_ || built_ == site.people) return;
    release();
    for (int lod = 0; lod < kAlienLods; ++lod) {
        const AlienBody body = buildAlienBody(site.people, lod);
        upload(bodies_[lod], body.vertices, kFolkFloats);
        if (lod == 0) body_ = body;
    }
    for (int design = 0; design < kAlienShipDesigns; ++design)
        for (int lod = 0; lod < kAlienLods; ++lod) {
            const AlienShip ship = buildAlienShip(site.people, design, lod);
            upload(shipMeshes_[design][lod], ship.vertices, kShipFloats);
            shipCentre_[design] = ship.centreY;
        }
    built_ = site.people;
}

void AlienRenderer::draw(const SiteView& view, bool shadows) {
    if (!active_) return;
    if (!shadows && view.time != lastTime_) {
        FolkSurroundings around;
        around.cameraM = view.cameraM;
        {
            // The camera's right and forward, from the rows of the view (x and w of the clip space).
            const float* m = view.viewProj.m;
            const dvec3 right = normalize(dvec3(m[0], m[4], m[8])), ahead = normalize(dvec3(m[3], m[7], m[11]));
            auto inSite = [&](const dvec3& v) { return dvec3(dot(v, view.east), dot(v, view.up), dot(v, view.north)); };
            around.cameraRight = inSite(right);
            around.cameraAhead = inSite(ahead);
        }
        around.onFoot = view.cameraM.y < 6.0;
        around.shipHere = view.shipHere;
        around.shipM = view.shipM;
        around.shipDir = view.shipDir;
        // Where each was, for how far it moves (none after a jump in time).
        const bool step = lastTime_ >= 0.0 && view.time > lastTime_ && view.time - lastTime_ < 0.25;
        before_.resize(folk_.poses().size() * 2);
        for (size_t i = 0; i < folk_.poses().size(); ++i) {
            before_[i * 2] = folk_.poses()[i].x;
            before_[i * 2 + 1] = folk_.poses()[i].z;
        }
        folk_.update(view.time, around);
        if (!step || before_.size() != folk_.poses().size() * 2) before_.clear();
        lastTime_ = view.time;
    }
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_GREATER);
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    drawFolk(view, shadows);
    drawShips(view, shadows);
    glBindVertexArray(0);
}

void AlienRenderer::drawFolk(const SiteView& view, bool shadows) {
    for (auto& r : rows_) r.clear();
    const double eyeY = view.cameraM.y;
    for (const FolkPose& s : folk_.poses()) {
        const size_t i = size_t(&s - folk_.poses().data());
        const float movedX = before_.empty() ? 0.0f : s.x - before_[i * 2], movedZ = before_.empty() ? 0.0f : s.z - before_[i * 2 + 1];
        const double ground = -(double(s.x) * s.x + double(s.z) * s.z) / (2.0 * view.planetRadiusM);
        const dvec3 at(s.x, ground, s.z);
        const double dist = length(at - view.cameraM);
        if (dist > kFolkWithinM || (shadows && dist > 160.0)) continue;
        // Its head turns to the pilot as it attends to him, further than its body.
        const double toPilot = std::atan2(view.cameraM.x - s.x, view.cameraM.z - s.z);
        const double headTurn = clampd(std::remainder(toPilot - double(s.heading), 2.0 * kPi), -1.1, 1.1) * s.attention;
        const double raise = std::atan2(eyeY - double(body_.height), std::max(dist, 1.0)) * s.attention;
        const int lod = dist < kFineFolkM ? 0 : 1;
        rows_[lod].insert(rows_[lod].end(), {s.x, float(ground), s.z, s.heading, float(s.walked), s.moving, s.seed, s.attention, float(headTurn), float(raise),
                                             s.size, s.gesture, s.fear, float(int(s.mood)), movedX, movedZ});
    }
    setSiteCommon(folkProgram_, view, noise_);
    setCast(folkProgram_, view, shadows);
    setFloat(folkProgram_, "uShadowLight", shadowLight(view));
    setInt(folkProgram_, "uPeople", int(site_.people));
    glUniform3fv(glGetUniformLocation(folkProgram_, "uPivot"), kAlienParts, body_.pivots.data());
    for (int lod = 0; lod < kAlienLods; ++lod) {
        if (rows_[lod].empty()) continue;
        const Mesh& m = bodies_[shadows ? 1 : lod];
        glBindBuffer(GL_ARRAY_BUFFER, m.instances);
        glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(rows_[lod].size() * sizeof(float)), rows_[lod].data(), GL_STREAM_DRAW);
        glBindVertexArray(m.vao);
        glDrawArraysInstanced(GL_TRIANGLES, 0, m.count, GLsizei(rows_[lod].size() / kFolkFloats));
    }
}

void AlienRenderer::drawMotion(const SiteView& view) {
    if (!active_) return;
    glEnable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    glUseProgram(folkProgram_);
    setInt(folkProgram_, "uMotion", 1);
    drawFolk(view, false);
    setInt(folkProgram_, "uMotion", 0);
}

void AlienRenderer::drawShips(const SiteView& view, bool shadows) {
    std::vector<float> rows[kAlienShipDesigns][kAlienLods];
    for (const AlienShipPlan& plan : ships_) {
        float at[5];
        alienShipAt(plan, site_.people, view.time, at);
        const double ground = -(double(at[0]) * at[0] + double(at[2]) * at[2]) / (2.0 * view.planetRadiusM);
        const dvec3 where(at[0], at[1] + ground, at[2]);
        const double dist = length(where - view.cameraM);
        if (shadows && at[1] > 90.0f) continue;      // too high for its shadow to be seen as its own
        const int lod = dist < kFineShipM ? 0 : 1;
        const float ringTurn = float(std::fmod(view.time * (plan.parked ? 0.25 : 0.9) + double(plan.seed) * 6.0, 2.0 * kPi));
        rows[plan.design][lod].insert(rows[plan.design][lod].end(),
                                      {at[0], float(where.y), at[2], at[3], at[4], ringTurn, plan.seed, plan.parked ? 1.0f : 0.0f});
    }
    setSiteCommon(shipProgram_, view, noise_);
    setCast(shipProgram_, view, shadows);
    setFloat(shipProgram_, "uShadowLight", shadowLight(view));
    setInt(shipProgram_, "uPeople", int(site_.people));
    for (int design = 0; design < kAlienShipDesigns; ++design) {
        setFloat(shipProgram_, "uCentreY", shipCentre_[design]);
        for (int lod = 0; lod < kAlienLods; ++lod) {
            if (rows[design][lod].empty()) continue;
            const Mesh& m = shipMeshes_[design][shadows ? 1 : lod];
            glBindBuffer(GL_ARRAY_BUFFER, m.instances);
            glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(rows[design][lod].size() * sizeof(float)), rows[design][lod].data(), GL_STREAM_DRAW);
            glBindVertexArray(m.vao);
            glDrawArraysInstanced(GL_TRIANGLES, 0, m.count, GLsizei(rows[design][lod].size() / kShipFloats));
        }
    }
}

}  // namespace wx
