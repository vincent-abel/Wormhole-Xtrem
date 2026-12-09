#include "render/effects_renderer.h"

#include <algorithm>
#include <cmath>

#include "render/gl_util.h"

namespace wx {

namespace {

constexpr int kDust = 0, kExhaust = 1, kPlasma = 2;

// Every patch is two triangles made from the vertex number alone; where a patch is and how it looks
// follow from its number, the time, and the kind of effect.
const char* kParticleVs = R"(#version 450 core
uniform mat4 uViewProj;
uniform vec3 uCamRight, uCamUp;
uniform vec3 uOrigin;        // km, relative to the camera
uniform mat3 uAxes;          // the emitter's axes in the world
uniform vec3 uNozzle[3];     // metres, in the emitter's axes
uniform float uTime, uAmount, uExtent;
uniform int uKind;
out vec2 vCorner; out float vFade; out float vAge; out float vSeed;
float hash1(float x) { return fract(sin(x * 91.3458) * 47453.5453); }
void main() {
    int id = gl_VertexID / 6, corner = gl_VertexID % 6;
    vec2 q = vec2(corner == 1 || corner == 2 || corner == 4 ? 1.0 : -1.0, corner == 2 || corner == 4 || corner == 5 ? 1.0 : -1.0);
    float k = float(id);
    vec3 p;                  // metres, in the emitter's axes
    vec3 stretch = vec3(0.0);
    float size, age;
    if (uKind == 0) {
        // Dust: thrown out from under the ship along the ground, rising and slowing as it goes.
        float life = 1.6 + 1.4 * hash1(k * 1.7);
        age = fract(uTime / life + hash1(k * 3.3));
        float a = hash1(k * 5.1) * 6.2832 + age * 0.6 * (hash1(k * 6.7) - 0.5);
        float reach = 5.0 + uExtent * (1.0 - pow(1.0 - age, 2.2)) * (0.55 + 0.45 * hash1(k * 7.9));
        float lift = 0.5 + (2.0 + 7.0 * hash1(k * 9.3)) * age * age + 0.8 * sin(age * 9.0 + k);
        p = vec3(cos(a) * reach, lift, sin(a) * reach);
        size = 1.6 + 6.5 * age + 1.5 * hash1(k * 11.1);
        vFade = uAmount * smoothstep(0.0, 0.10, age) * pow(1.0 - age, 1.6) * 0.55;
    } else if (uKind == 1) {
        // Exhaust: a stream of glowing gas from each nozzle, widening and fading.
        float life = 0.30 + 0.15 * hash1(k * 1.3);
        age = fract(uTime / life + hash1(k * 2.9));
        vec3 from = uNozzle[id % 3];
        float spread = 0.25 + 1.6 * age;
        p = from + vec3((hash1(k * 4.1) - 0.5) * spread, (hash1(k * 5.3) - 0.5) * spread, 0.6 + uExtent * age);
        size = 0.9 + 2.2 * age;
        vFade = uAmount * smoothstep(0.0, 0.08, age) * pow(1.0 - age, 2.0);
    } else {
        // Plasma: streaks that start on the shock ahead of the bow and stream back past the hull.
        float life = 0.35 + 0.25 * hash1(k * 1.9);
        age = fract(uTime / life + hash1(k * 3.7));
        float a = hash1(k * 5.9) * 6.2832;
        float back = -14.0 + uExtent * age;                       // along the emitter's z, which points downstream
        float ring = 1.6 + 4.2 * sqrt(max(back + 15.0, 0.0) / 30.0) * (0.75 + 0.25 * hash1(k * 7.1));
        p = vec3(cos(a) * ring, sin(a) * ring * 0.8, back);
        stretch = vec3(0.0, 0.0, 4.0 + 5.0 * hash1(k * 8.3));
        size = 0.28 + 0.45 * hash1(k * 9.1);
        vFade = uAmount * smoothstep(0.0, 0.1, age) * pow(1.0 - age, 1.4);
    }
    vec3 centre = uOrigin + uAxes * (p * 0.001);
    vec3 across = uCamRight, along = uCamUp;
    float longer = 1.0;
    if (stretch != vec3(0.0)) {
        // A streak lies along the flow as it is seen on the screen.
        vec3 flow = uAxes * normalize(stretch);
        vec3 seen = flow - cross(uCamRight, uCamUp) * dot(flow, cross(uCamRight, uCamUp));
        if (length(seen) > 1e-3) {
            along = normalize(seen);
            across = normalize(cross(along, cross(uCamRight, uCamUp)));
        }
        longer = length(stretch) / size;
    }
    vec3 pos = centre + (across * q.x * size + along * q.y * size * longer) * 0.001;
    vCorner = q;
    vAge = age;
    vSeed = hash1(k * 13.7);
    gl_Position = uViewProj * vec4(pos, 1.0);
})";
const char* kParticleFs = R"(#version 450 core
in vec2 vCorner; in float vFade; in float vAge; in float vSeed;
uniform vec3 uColor;
uniform int uKind;
uniform sampler3D uNoise;
uniform float uTime;
out vec4 oCol;
void main() {
    float r2 = dot(vCorner, vCorner);
    if (r2 > 1.0) discard;
    float soft = exp(-r2 * 2.2) * (1.0 - r2);
    if (uKind == 0) {
        // Dust is torn into wisps, not a round puff.
        float wisp = texture(uNoise, vec3(vCorner * 0.35 + vSeed * 7.0, vSeed * 3.0 + uTime * 0.07)).r;
        float a = soft * vFade * smoothstep(0.25, 0.75, wisp + 0.25 * (1.0 - r2));
        oCol = vec4(uColor * (0.8 + 0.4 * wisp), a);
    } else if (uKind == 1) {
        // Hot gas: white-blue at the nozzle, the colour of the engines further back.
        vec3 col = mix(vec3(1.0, 1.0, 1.0), uColor, smoothstep(0.0, 0.35, vAge));
        oCol = vec4(col * soft * vFade, 1.0);
    } else {
        // Plasma: white-yellow where it is born, orange then deep red as it cools.
        vec3 col = mix(vec3(1.0, 0.95, 0.75), vec3(1.0, 0.42, 0.10), smoothstep(0.0, 0.3, vAge));
        col = mix(col, vec3(0.7, 0.10, 0.03), smoothstep(0.4, 1.0, vAge));
        float core = exp(-vCorner.x * vCorner.x * 5.0) * (1.0 - vCorner.y * vCorner.y);
        oCol = vec4(col * core * vFade, 1.0);
    }
})";

// Hot gas bends the light that crosses it: behind the nozzles the picture is redrawn a little
// displaced, the displacement moving with the gas.
const char* kShimmerVs = R"(#version 450 core
uniform mat4 uViewProj;
uniform vec3 uFrom, uTo;      // km: the axis of the plume
uniform vec3 uSide;           // km: half its width, across the line of sight
out vec2 vAt;
void main() {
    int corner = gl_VertexID % 6;
    vec2 q = vec2(corner == 1 || corner == 2 || corner == 4 ? 1.0 : 0.0, corner == 2 || corner == 4 || corner == 5 ? 1.0 : -1.0);
    vAt = q;
    gl_Position = uViewProj * vec4(mix(uFrom, uTo, q.x) + uSide * q.y * (0.6 + 0.9 * q.x), 1.0);
})";
const char* kShimmerFs = R"(#version 450 core
in vec2 vAt;
uniform sampler2D uPicture;
uniform sampler3D uNoise;
uniform vec2 uPixel;          // 1 / size of the picture
uniform float uTime, uAmount;
out vec4 oCol;
void main() {
    vec2 uv = gl_FragCoord.xy * uPixel;
    float mask = (1.0 - vAt.y * vAt.y) * smoothstep(0.0, 0.06, vAt.x) * pow(1.0 - vAt.x, 1.3);
    vec3 at = vec3(vAt.x * 3.0 - uTime * 2.6, vAt.y * 1.6, uTime * 0.5);
    vec2 bend = vec2(texture(uNoise, at).r, texture(uNoise, at.yzx + 0.37).r) - 0.5;
    bend += (vec2(texture(uNoise, at * 2.7 + 0.5).r, texture(uNoise, at.zxy * 2.7).r) - 0.5) * 0.5;
    vec2 moved = uv + bend * mask * uAmount * 22.0 * uPixel;
    oCol = vec4(texture(uPicture, moved).rgb, clamp(mask * 4.0, 0.0, 1.0));
})";

void setAxes(GLuint prog, const char* name, const dvec3 axes[3]) {
    const float m[9] = {float(axes[0].x), float(axes[0].y), float(axes[0].z), float(axes[1].x), float(axes[1].y),
                        float(axes[1].z), float(axes[2].x), float(axes[2].y), float(axes[2].z)};
    glUniformMatrix3fv(glGetUniformLocation(prog, name), 1, GL_FALSE, m);
}

}  // namespace

EffectsRenderer::EffectsRenderer() {
    particleProgram_ = makeProgram("effect particles", kParticleVs, kParticleFs);
    shimmerProgram_ = makeProgram("heat shimmer", kShimmerVs, kShimmerFs);
    noise_ = makeNoiseTexture3D();
    glGenVertexArrays(1, &vao_);
}

EffectsRenderer::~EffectsRenderer() {
    glDeleteProgram(particleProgram_);
    glDeleteProgram(shimmerProgram_);
    glDeleteTextures(1, &noise_);
    glDeleteVertexArrays(1, &vao_);
    if (copyFbo_) {
        glDeleteFramebuffers(1, &copyFbo_);
        glDeleteTextures(1, &copyTexture_);
    }
}

void EffectsRenderer::particles(const EffectsView& view, int kind, int count, const dvec3& originKm, const dvec3 axes[3], const float color[3], double amount,
                                double extent) {
    glUseProgram(particleProgram_);
    setMat4(particleProgram_, "uViewProj", view.viewProj);
    setVec3(particleProgram_, "uCamRight", view.camera.right);
    setVec3(particleProgram_, "uCamUp", view.camera.up);
    setVec3(particleProgram_, "uOrigin", originKm);
    setAxes(particleProgram_, "uAxes", axes);
    float nozzles[9];
    for (int i = 0; i < 3; ++i) {
        nozzles[i * 3] = float(view.nozzleM[i].x);
        nozzles[i * 3 + 1] = float(view.nozzleM[i].y);
        nozzles[i * 3 + 2] = float(view.nozzleM[i].z);
    }
    glUniform3fv(glGetUniformLocation(particleProgram_, "uNozzle"), 3, nozzles);
    setFloat(particleProgram_, "uTime", std::fmod(view.time, 3600.0));
    setFloat(particleProgram_, "uAmount", amount);
    setFloat(particleProgram_, "uExtent", extent);
    setInt(particleProgram_, "uKind", kind);
    glUniform3f(glGetUniformLocation(particleProgram_, "uColor"), color[0], color[1], color[2]);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_3D, noise_);
    setInt(particleProgram_, "uNoise", 0);
    glDrawArrays(GL_TRIANGLES, 0, count * 6);
}

void EffectsRenderer::draw(const EffectsView& view) {
    const double burn = view.hyperspace ? 1.0 : view.thrust;
    if (burn < 0.01 && view.dust < 0.01 && view.heat < 0.01) return;
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_GREATER);
    glDepthMask(GL_FALSE);
    glDisable(GL_CULL_FACE);
    glEnable(GL_BLEND);
    glBindVertexArray(vao_);
    // The ship's axes as an emitter: x right, y up, z towards the stern.
    const dvec3 shipAxes[3] = {view.ship.right, view.ship.up, -view.ship.fwd};

    // Dust, under everything else.
    if (view.dust > 0.01) {
        const dvec3 east = normalize(cross(view.up, std::fabs(view.up.y) < 0.9 ? dvec3(0, 1, 0) : dvec3(1, 0, 0)));
        const dvec3 ground[3] = {east, view.up, cross(east, view.up)};
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        particles(view, kDust, 420, view.groundKm, ground, view.dustColor, view.dust, 34.0);
    }

    // Shimmer: the picture so far is copied, then redrawn displaced where the hot gas is.
    const double shimmer = burn * view.air;
    if (shimmer > 0.02 && view.pictureFbo && view.width > 0) {
        if (copyW_ != view.width || copyH_ != view.height) {
            if (copyFbo_) {
                glDeleteFramebuffers(1, &copyFbo_);
                glDeleteTextures(1, &copyTexture_);
            }
            glGenTextures(1, &copyTexture_);
            glBindTexture(GL_TEXTURE_2D, copyTexture_);
            glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, view.width, view.height);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glGenFramebuffers(1, &copyFbo_);
            glBindFramebuffer(GL_FRAMEBUFFER, copyFbo_);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, copyTexture_, 0);
            copyW_ = view.width;
            copyH_ = view.height;
        }
        glBindFramebuffer(GL_READ_FRAMEBUFFER, view.pictureFbo);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, copyFbo_);
        glBlitFramebuffer(0, 0, view.width, view.height, 0, 0, view.width, view.height, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        glBindFramebuffer(GL_FRAMEBUFFER, view.pictureFbo);
        glUseProgram(shimmerProgram_);
        setMat4(shimmerProgram_, "uViewProj", view.viewProj);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, copyTexture_);
        setInt(shimmerProgram_, "uPicture", 0);
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_3D, noise_);
        setInt(shimmerProgram_, "uNoise", 1);
        glActiveTexture(GL_TEXTURE0);
        glUniform2f(glGetUniformLocation(shimmerProgram_, "uPixel"), 1.0f / float(view.width), 1.0f / float(view.height));
        setFloat(shimmerProgram_, "uTime", std::fmod(view.time, 3600.0));
        setFloat(shimmerProgram_, "uAmount", shimmer);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        for (const dvec3& nozzle : view.nozzleM) {
            const dvec3 from = view.shipKm + (view.ship.right * nozzle.x + view.ship.up * nozzle.y - view.ship.fwd * nozzle.z) / 1000.0;
            const dvec3 to = from - view.ship.fwd * ((16.0 + 22.0 * burn) / 1000.0);
            // Across the plume as the camera sees it.
            const dvec3 mid = normalize((from + to) * 0.5);
            dvec3 side = cross(mid, view.ship.fwd);
            if (length(side) < 0.05) side = view.camera.right;      // looking straight down the plume
            setVec3(shimmerProgram_, "uFrom", from);
            setVec3(shimmerProgram_, "uTo", to);
            setVec3(shimmerProgram_, "uSide", normalize(side) * (2.2 / 1000.0));
            glDrawArrays(GL_TRIANGLES, 0, 6);
        }
    }

    // Light: the exhaust, and the plasma of an entry.
    glBlendFunc(GL_ONE, GL_ONE);
    if (burn > 0.01) {
        const float blue[3] = {0.20f, 0.42f, 1.0f}, white[3] = {0.75f, 0.85f, 1.0f};
        particles(view, kExhaust, 150, view.shipKm, shipAxes, view.hyperspace ? white : blue, 0.14 * burn, 9.0 + 16.0 * burn);
    }
    if (view.heat > 0.01) {
        // Downstream of the air the ship meets.
        const dvec3 back = -view.velDir;
        dvec3 across = cross(back, view.ship.up);
        if (length(across) < 0.05) across = view.ship.right;
        across = normalize(across);
        const dvec3 stream[3] = {across, cross(back, across), back};
        const float none[3] = {0, 0, 0};
        particles(view, kPlasma, 220, view.shipKm, stream, none, 0.30 * view.heat, 42.0);
    }
    glBindVertexArray(0);
    glDisable(GL_BLEND);
    glDepthMask(GL_TRUE);
    glDisable(GL_DEPTH_TEST);
}

}  // namespace wx
