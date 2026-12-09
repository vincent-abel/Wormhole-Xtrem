#include "render/black_hole.h"

#include "render/gl_util.h"

namespace wx {

namespace {

const char* kVs = R"(#version 450 core
out vec2 vNdc;
void main() {
    vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2)) * 2.0 - 1.0;
    vNdc = p;
    gl_Position = vec4(p, 0.0, 1.0);
})";

// Lengths are in Schwarzschild radii, so the horizon is the unit sphere. Photon paths follow
// d2x/dt2 = -1.5 h^2 x / r^5 (h = angular momentum), which reproduces the Schwarzschild deflection.
const char* kFs = R"(#version 450 core
in vec2 vNdc;
uniform sampler2D uScene;
uniform vec3 uCam, uRight, uUp, uFwd, uDiskN;
uniform vec2 uTan;
uniform float uTime, uWhiteout;
out vec4 oCol;

const float kLens = 60.0;      // rays passing farther than this use the weak-field formula
const float kStart = 200.0;    // integration starts and ends on this sphere
const float kDiskIn = 3.0, kDiskOut = 14.0;

vec3 background(vec3 d) {
    float z = dot(d, uFwd);
    if (z <= 0.02) return vec3(0.0);
    vec2 uv = vec2(dot(d, uRight) / (z * uTan.x), dot(d, uUp) / (z * uTan.y)) * 0.5 + 0.5;
    vec2 edge = smoothstep(vec2(0.0), vec2(0.03), uv) * smoothstep(vec2(0.0), vec2(0.03), 1.0 - uv);
    return texture(uScene, clamp(uv, 0.0, 1.0)).rgb * edge.x * edge.y;
}

vec4 disk(vec3 p, vec3 v) {
    float rho = length(p);
    if (rho < kDiskIn || rho > kDiskOut) return vec4(0.0);
    vec3 a = normalize(cross(uDiskN, vec3(0.31, 0.87, 0.38)));
    vec3 c = cross(uDiskN, a);
    float phi = atan(dot(p, c), dot(p, a));
    // Gas orbits faster near the hole; the side moving towards the viewer is brighter and bluer.
    vec3 orbit = normalize(cross(uDiskN, p));
    float beta = sqrt(0.5 / rho);
    float doppler = 1.0 / (1.0 - beta * dot(orbit, -normalize(v)));
    float spin = uTime * 6.0 / pow(rho, 1.5);
    float streaks = 0.62 + 0.38 * sin(phi * 9.0 + rho * 2.6 - spin * 9.0) * sin(rho * 6.3 - phi * 3.0 + spin * 3.0);
    float edges = smoothstep(kDiskIn, kDiskIn + 0.5, rho) * (1.0 - smoothstep(kDiskOut - 4.0, kDiskOut, rho));
    float heat = pow(kDiskIn / rho, 1.3);
    vec3 color = mix(vec3(1.0, 0.30, 0.05), vec3(1.0, 0.85, 0.60), heat);
    float intensity = 16.0 * pow(kDiskIn / rho, 2.0) * streaks * edges * doppler * doppler * doppler;
    return vec4(color * intensity, clamp(0.25 + intensity * 0.3, 0.0, 0.96) * edges);
}

void main() {
    vec3 rd = normalize(uRight * (vNdc.x * uTan.x) + uUp * (vNdc.y * uTan.y) + uFwd);
    vec3 ro = uCam;
    float r0 = length(ro);
    float tca = -dot(ro, rd);
    vec3 nearest = ro + rd * tca;
    float b = length(nearest);
    vec3 col;
    if (b > kLens || (tca < 0.0 && r0 > kLens)) {
        vec3 d = rd;
        if (tca > 0.0 && b < 4000.0) d = normalize(rd - nearest / b * (2.0 / b));
        col = background(d);
    } else {
        vec3 p = ro;
        if (r0 > kStart) p = ro + rd * (tca - sqrt(kStart * kStart - b * b));
        vec3 v = rd;
        vec3 hv = cross(p, v);
        float h2 = dot(hv, hv);
        float trans = 1.0;
        bool swallowed = false;
        col = vec3(0.0);
        for (int i = 0; i < 180; ++i) {
            float r = length(p);
            if (r < 1.0) { swallowed = true; break; }
            if (r > kStart * 1.001 && dot(p, v) > 0.0) break;
            float dt = clamp(0.1 * r, 0.02, 12.0);
            v += -1.5 * h2 * p / pow(r, 5.0) * dt;
            vec3 pn = p + v * dt;
            float s0 = dot(p, uDiskN), s1 = dot(pn, uDiskN);
            if (s0 * s1 < 0.0) {
                vec4 d = disk(mix(p, pn, s0 / (s0 - s1)), v);
                col += trans * d.rgb;
                trans *= 1.0 - d.a;
            }
            p = pn;
        }
        if (!swallowed) col += trans * background(normalize(v));
    }
    oCol = vec4(mix(col, vec3(6.0), uWhiteout), 1.0);
})";

}  // namespace

BlackHoleRenderer::BlackHoleRenderer() {
    program_ = makeProgram("black hole", kVs, kFs);
    glGenVertexArrays(1, &vao_);
}

BlackHoleRenderer::~BlackHoleRenderer() {
    glDeleteVertexArrays(1, &vao_);
    glDeleteProgram(program_);
}

void BlackHoleRenderer::apply(GLuint sceneTexture, const BlackHoleView& view) {
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glUseProgram(program_);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, sceneTexture);
    setInt(program_, "uScene", 0);
    setVec3(program_, "uCam", view.camRs);
    setVec3(program_, "uRight", view.basis.right);
    setVec3(program_, "uUp", view.basis.up);
    setVec3(program_, "uFwd", view.basis.fwd);
    setVec3(program_, "uDiskN", view.diskNormal);
    glUniform2f(glGetUniformLocation(program_, "uTan"), float(view.tanHalfFovY * view.aspect), float(view.tanHalfFovY));
    setFloat(program_, "uTime", view.time);
    setFloat(program_, "uWhiteout", view.whiteout);
    glBindVertexArray(vao_);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glBindVertexArray(0);
}

}  // namespace wx
