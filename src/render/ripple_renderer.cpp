#include "render/ripple_renderer.h"

#include "render/gl_util.h"

namespace wx {

namespace {

constexpr int kDropsPerSplash = 90;

const char* kInstanceGlsl = R"(#version 450 core
layout(location=0) in vec4 aAt;       // km from the camera; w: age in seconds
layout(location=1) in vec4 aUp;       // w: strength
layout(location=2) in vec2 aLook;     // seed, 1 for a splash
uniform mat4 uViewProj;
)";

// A square of the surface round the place, large enough for its rings to spread in.
const char* kRingVs = R"(
out vec3 vRel;
out vec2 vAt;                         // metres from the middle
flat out vec3 vUp, vEast, vNorth;
flat out float vAge, vStrength, vSeed, vSplash;
void main() {
    vec2 corner = vec2(gl_VertexID & 1, gl_VertexID >> 1) * 2.0 - 1.0;
    vUp = aUp.xyz;
    vEast = normalize(cross(abs(vUp.y) < 0.9 ? vec3(0, 1, 0) : vec3(1, 0, 0), vUp));
    vNorth = cross(vUp, vEast);
    vAge = aAt.w; vStrength = aUp.w; vSeed = aLook.x; vSplash = aLook.y;
    vAt = corner * (1.5 + 1.15 * vAge);
    vRel = aAt.xyz + (vEast * vAt.x + vNorth * vAt.y + vUp * 0.02) * 0.001;
    gl_Position = uViewProj * vec4(vRel, 1.0);
})";
const char* kRingFs = R"(#version 450 core
in vec3 vRel;
in vec2 vAt;
flat in vec3 vUp, vEast, vNorth;
flat in float vAge, vStrength, vSeed, vSplash;
uniform vec3 uSunDir, uSunColor, uSky;
uniform float uLife;
out vec4 oCol;                        // premultiplied
float vhash(vec2 p) { return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453); }
float vnoise(vec2 p) {
    vec2 i = floor(p), f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(vhash(i), vhash(i + vec2(1, 0)), f.x), mix(vhash(i + vec2(0, 1)), vhash(i + vec2(1, 1)), f.x), f.y);
}
float mirror(vec3 n, vec3 view) { return pow(1.0 - clamp(dot(n, -view), 0.0, 1.0), 5.0); }
float glint(vec3 n, vec3 view) { return pow(max(dot(n, normalize(uSunDir - view)), 0.0), 90.0); }
void main() {
    float r = length(vAt), left = 1.0 - vAge / uLife;
    vec2 outwards = vAt / max(r, 1e-3);
    vec3 view = normalize(vRel);
    // A train of three or four waves that lengthens as it goes, uneven round the ring.
    float front = 0.15 + 1.1 * vAge, spread = 0.22 + 0.22 * vAge;
    float uneven = 0.7 + 0.6 * vnoise(outwards * 2.3 + vSeed * 37.0 + vAge * 0.4);
    float train = exp(-pow((r - front) / spread, 2.0)) + 0.45 * exp(-pow((r - front * 0.45) / (spread * 0.9), 2.0));
    float slope = vStrength * 0.62 * uneven * train * left * left / sqrt(0.6 + r) * sin((r - front) * 6.2832 / (0.34 + 0.07 * vAge));
    vec3 n = normalize(vUp - (vEast * outwards.x + vNorth * outwards.y) * slope);
    // What the waves change in the light of the surface: the sky they mirror, the sun they catch.
    float day = smoothstep(-0.05, 0.15, dot(vUp, uSunDir));
    vec3 change = uSky * (0.75 * 0.8 * (mirror(n, view) - mirror(vUp, view)) + 0.45 * dot(n - vUp, normalize(uSunDir + vUp * 0.5)));
    change += uSunColor * day * vec3(0.10, 0.16, 0.18) * dot(n - vUp, normalize(uSunDir - vUp * dot(uSunDir, vUp) + vEast * 0.2)) * 1.6;
    change += uSunColor * day * 0.9 * (glint(n, view) - glint(vUp, view));
    // Foam where something went in, torn and soon gone.
    mat2 turn = mat2(0.80, 0.60, -0.60, 0.80);
    vec2 f1 = turn * vAt * 9.0 + vSeed * 91.0, f2 = turn * f1 * 2.7, f3 = turn * f2 * 2.9, f4 = turn * f3 * 3.1;
    float froth = vnoise(f1) * 0.34 + vnoise(f2) * 0.26 + vnoise(f3) * 0.22 + vnoise(f4) * 0.18;
    float patch_ = 0.14 + (0.34 + 0.80 * vSplash) * vStrength * (1.0 - exp(-vAge * 2.5));
    float foam = smoothstep(0.46, 0.92, froth + 0.34 * (1.0 - smoothstep(patch_ * 0.2, patch_, r)) - 0.22 * vAge / (0.9 + vSplash)) * (1.0 - smoothstep(patch_ * 0.7, patch_ * 1.3, r));
    // And a little of it on the crests while they are young.
    foam += 0.5 * vStrength * smoothstep(0.55, 0.8, froth) * smoothstep(0.10, 0.30, slope) * exp(-vAge * 1.4);
    foam = clamp(foam * smoothstep(0.0, 0.4, left) * min(0.45 + vStrength, 1.0), 0.0, 0.65);
    vec3 white = vec3(0.80) * (max(dot(vUp, uSunDir), 0.0) * uSunColor + uSky * 0.45 + 0.015);
    float edge = 1.0 - smoothstep(0.85, 1.0, max(abs(vAt.x), abs(vAt.y)) / (1.5 + 1.15 * vAge));
    float dark = clamp(-dot(change, vec3(0.33)) * 2.2, 0.0, 0.6);
    oCol = vec4(max(change, 0.0) * (1.0 - foam) + white * foam, max(foam, dark)) * edge;
    if (max(oCol.a, max(oCol.g, oCol.b)) < 0.002) discard;
})";

// The drops of a splash: each thrown up and out, falling back on the surface.
const char* kDropVs = R"(
uniform vec3 uRight, uTop;            // the camera's axes
out vec2 vCorner;
flat out float vShow;
float hash1(float x) { return fract(sin(x * 91.3458) * 47453.5453); }
void main() {
    int id = gl_VertexID / 6, c = gl_VertexID % 6;
    vCorner = vec2(c == 1 || c == 2 || c == 4 ? 1.0 : -1.0, c == 2 || c == 4 || c == 5 ? 1.0 : -1.0);
    float k = float(id) + aLook.x * 61.0, strength = aUp.w, age = aAt.w;
    vec3 up = aUp.xyz, east = normalize(cross(abs(up.y) < 0.9 ? vec3(0, 1, 0) : vec3(1, 0, 0), up)), north = cross(up, east);
    float a = hash1(k * 5.1) * 6.2832, rise = (1.2 + 3.6 * hash1(k * 7.7)) * (0.35 + 0.65 * strength), away = (0.4 + 1.9 * hash1(k * 3.3)) * (0.4 + 0.6 * strength);
    float start = 0.12 * hash1(k * 9.1), t = max(age - start, 0.0);
    float height = rise * t - 4.9 * t * t;
    vec3 at = (east * cos(a) + north * sin(a)) * (0.25 + away * t) + up * height;
    float size = (0.0028 + 0.0075 * hash1(k * 11.3) * hash1(k * 2.9)) * (0.6 + 0.4 * strength) * (1.0 + 1.2 * t);
    size = max(size, 0.0009 * length(aAt.xyz) * 1000.0);     // a pixel or so from further off
    vShow = aLook.y > 0.5 && height > 0.0 && t > 0.0 ? 0.6 * smoothstep(0.0, 0.05, t) : 0.0;
    vec3 rel = aAt.xyz + (at + (uRight * vCorner.x + uTop * vCorner.y * 1.2) * size) * 0.001;
    gl_Position = vShow > 0.0 ? uViewProj * vec4(rel, 1.0) : vec4(2.0, 2.0, 2.0, 1.0);
})";
const char* kDropFs = R"(#version 450 core
in vec2 vCorner;
flat in float vShow;
uniform vec3 uSunColor, uSky;
uniform float uSunUp;
out vec4 oCol;
void main() {
    float d = dot(vCorner, vCorner);
    if (d > 1.0) discard;
    float a = vShow * (1.0 - d * d) * (0.55 + 0.45 * d);      // clearer in the middle
    oCol = vec4((vec3(0.62, 0.70, 0.74) * (uSunUp * uSunColor + uSky * 0.6) + 0.01) * a, a);
})";

}  // namespace

RippleRenderer::RippleRenderer() {
    const std::string head = kInstanceGlsl;
    ringProgram_ = makeProgram("ripples", (head + kRingVs).c_str(), kRingFs);
    dropProgram_ = makeProgram("splash drops", (head + kDropVs).c_str(), kDropFs);
    glGenVertexArrays(1, &vao_);
    glGenBuffers(1, &instances_);
    glBindVertexArray(vao_);
    glBindBuffer(GL_ARRAY_BUFFER, instances_);
    const GLint sizes[3] = {4, 4, 2};
    for (GLuint i = 0; i < 3; ++i) {
        glEnableVertexAttribArray(i);
        glVertexAttribPointer(i, sizes[i], GL_FLOAT, GL_FALSE, 10 * sizeof(float), reinterpret_cast<const void*>(size_t(i) * 4 * sizeof(float)));
        glVertexAttribDivisor(i, 1);
    }
    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
}

RippleRenderer::~RippleRenderer() {
    glDeleteBuffers(1, &instances_);
    glDeleteVertexArrays(1, &vao_);
    glDeleteProgram(ringProgram_);
    glDeleteProgram(dropProgram_);
}

void RippleRenderer::draw(const RippleView& view) {
    if (view.ripples.empty()) return;
    std::vector<float> data;
    bool splashes = false;
    for (const Ripple& r : view.ripples) {
        data.insert(data.end(), {float(r.atKm.x), float(r.atKm.y), float(r.atKm.z), float(r.age), float(r.up.x), float(r.up.y), float(r.up.z), r.strength, r.seed,
                                 r.splash ? 1.0f : 0.0f});
        splashes = splashes || r.splash;
    }
    glBindBuffer(GL_ARRAY_BUFFER, instances_);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(data.size() * sizeof(float)), data.data(), GL_STREAM_DRAW);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_GREATER);
    glDepthMask(GL_FALSE);
    glDisable(GL_CULL_FACE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glBindVertexArray(vao_);
    for (GLuint program : {ringProgram_, dropProgram_}) {
        if (program == dropProgram_ && !splashes) continue;
        glUseProgram(program);
        setMat4(program, "uViewProj", view.viewProj);
        glUniform3f(glGetUniformLocation(program, "uSunColor"), view.sunColor[0], view.sunColor[1], view.sunColor[2]);
        glUniform3f(glGetUniformLocation(program, "uSky"), view.skyColor[0], view.skyColor[1], view.skyColor[2]);
        if (program == ringProgram_) {
            setVec3(program, "uSunDir", view.sunDir);
            setFloat(program, "uLife", kLifeSeconds);
            glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, GLsizei(view.ripples.size()));
        } else {
            setVec3(program, "uRight", view.camera.right);
            setVec3(program, "uTop", view.camera.up);
            setFloat(program, "uSunUp", smoothstep(-0.05, 0.30, dot(view.ripples.front().up, view.sunDir)));
            glDrawArraysInstanced(GL_TRIANGLES, 0, 6 * kDropsPerSplash, GLsizei(view.ripples.size()));
        }
    }
    glBindVertexArray(0);
    glDisable(GL_BLEND);
    glDepthMask(GL_TRUE);
    glDisable(GL_DEPTH_TEST);
}

}  // namespace wx
