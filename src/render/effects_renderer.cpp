#include "render/effects_renderer.h"

#include <algorithm>
#include <cmath>

#include "render/gl_util.h"

namespace wx {

namespace {

constexpr int kDust = 0, kPlasma = 1;

// Every patch is two triangles made from the vertex number alone; where a patch is and how it looks
// follow from its number, the time, and the kind of effect.
const char* kParticleVs = R"(#version 450 core
uniform mat4 uViewProj;
uniform vec3 uCamRight, uCamUp;
uniform vec3 uOrigin;        // km, relative to the camera
uniform mat3 uAxes;          // the emitter's axes in the world
uniform float uTime, uAmount, uExtent;
uniform int uKind;
uniform float uWet;          // 1: spray off water instead of dust
out vec2 vCorner; out float vDrop; out float vFade; out float vAge; out float vSeed;
float hash1(float x) { return fract(sin(x * 91.3458) * 47453.5453); }
void main() {
    int id = gl_VertexID / 6, corner = gl_VertexID % 6;
    vec2 q = vec2(corner == 1 || corner == 2 || corner == 4 ? 1.0 : -1.0, corner == 2 || corner == 4 || corner == 5 ? 1.0 : -1.0);
    float k = float(id);
    vec3 p;                  // metres, in the emitter's axes
    vec3 stretch = vec3(0.0);
    float size, age;
    vDrop = 0.0;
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
        if (uWet > 0.5) {
            // Spray hugs the water, and half of it is drops that are thrown out and fall back.
            p.y = 0.2 + (lift - 0.5) * 0.35;
            size *= 0.62;
            if (hash1(k * 15.1) < 0.6) {
                vDrop = 1.0;
                float thrown = 9.0 * age, out_ = 6.0 + uExtent * 0.75 * age * (0.4 + 0.6 * hash1(k * 7.9));
                p = vec3(cos(a) * out_, max((2.0 + 5.0 * hash1(k * 9.3)) * 4.0 * age * (0.75 - age), 0.0) + 0.02 * thrown, sin(a) * out_);
                size = 0.05 + 0.13 * hash1(k * 11.1) * hash1(k * 4.3);
                vFade = uAmount * smoothstep(0.0, 0.05, age) * (1.0 - smoothstep(0.6, 0.78, age));
            }
        }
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
in vec2 vCorner; in float vDrop; in float vFade; in float vAge; in float vSeed;
uniform vec3 uColor;
uniform int uKind;
uniform sampler3D uNoise;
uniform float uTime;
out vec4 oCol;
void main() {
    float r2 = dot(vCorner, vCorner);
    if (r2 > 1.0) discard;
    float soft = exp(-r2 * 2.2) * (1.0 - r2);
    if (vDrop > 0.5) {
        oCol = vec4(uColor * 1.25, vFade * (1.0 - r2 * r2));
    } else if (uKind == 0) {
        // Dust is torn into wisps, not a round puff.
        float wisp = texture(uNoise, vec3(vCorner * 0.35 + vSeed * 7.0, vSeed * 3.0 + uTime * 0.07)).r;
        float a = soft * vFade * smoothstep(0.25, 0.75, wisp + 0.25 * (1.0 - r2));
        oCol = vec4(uColor * (0.8 + 0.4 * wisp), a);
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

// Camera-local biome atmospheric weather motes (lava embers, desert dust, ice snow, terran pollen,
// ocean mist) wrapped in a world-anchored 3D box around the camera for zero-CPU, zero-pop drift.
const char* kMoteVs = R"(#version 450 core
uniform mat4 uViewProj;
uniform vec3 uCamRight, uCamUp;
uniform mat3 uAxes;          // local planet frame: east, up, north
uniform vec3 uCamWrap;       // camera position in local frame modulo uBoxM (metres)
uniform float uTime, uAmount, uBoxM;
uniform int uMoteKind;       // 1 Embers, 2 Dust, 3 Snow, 4 Pollen, 5 Mist
out vec2 vCorner; out float vFade; out float vSeed;
float hash1(float x) { return fract(sin(x * 91.3458) * 47453.5453); }
void main() {
    int id = gl_VertexID / 6, corner = gl_VertexID % 6;
    vec2 q = vec2(corner == 1 || corner == 2 || corner == 4 ? 1.0 : -1.0,
                  corner == 2 || corner == 4 || corner == 5 ? 1.0 : -1.0);
    float k = float(id);
    float h1 = hash1(k * 1.37 + 0.11);
    float h2 = hash1(k * 2.71 + 0.37);
    float h3 = hash1(k * 4.19 + 0.73);
    float h4 = hash1(k * 6.13 + 0.29);
    float h5 = hash1(k * 8.53 + 0.61);

    vec3 base = vec3(h1, h2, h3) * uBoxM;
    vec3 drift = vec3(0.0);
    float size = 0.03;
    float stretchX = 1.0, stretchY = 1.0;

    if (uMoteKind == 1) {
        // Lava embers: rising warm thermal sparks with swirling buoyancy.
        float rise = 0.95 + 1.25 * h4;
        float ph = h5 * 6.2832;
        drift = vec3(0.35 * uTime + 1.3 * sin(uTime * 0.45 + ph),
                     rise * uTime,
                     0.25 * uTime + 1.1 * cos(uTime * 0.38 + ph * 1.3));
        size = 0.022 + 0.042 * h4 * h5;
        stretchY = 1.45;
    } else if (uMoteKind == 2) {
        // Desert dust: steady golden wind-drifted motes with gentle undulation.
        float wind = 1.8 + 1.5 * h4;
        float ph = h5 * 6.2832;
        drift = vec3(wind * uTime,
                     0.35 * sin(uTime * 0.55 + ph),
                     wind * 0.38 * uTime + 0.5 * cos(uTime * 0.42 + ph));
        size = 0.020 + 0.034 * h4;
        stretchX = 1.35;
    } else if (uMoteKind == 3) {
        // Ice snow: gentle drifting snow crystals swaying down in a light breeze.
        float fall = 0.55 + 0.60 * h4;
        float ph = h5 * 6.2832;
        drift = vec3(0.45 * uTime + 0.85 * sin(uTime * 0.52 + ph),
                     -fall * uTime,
                     0.30 * uTime + 0.75 * cos(uTime * 0.44 + ph * 1.2));
        size = 0.022 + 0.030 * h4;
    } else if (uMoteKind == 4) {
        // Terran pollen: delicate sunlit motes floating lazily in warm air.
        float ph = h5 * 6.2832;
        drift = vec3((0.20 + 0.25 * h4) * uTime + 0.65 * sin(uTime * 0.32 + ph),
                     0.28 * sin(uTime * 0.27 + ph * 1.4),
                     (0.12 + 0.18 * h4) * uTime + 0.55 * cos(uTime * 0.29 + ph));
        size = 0.016 + 0.022 * h4;
    } else {
        // Ocean coastal mist: subtle fine spray/mist motes drifting on sea air.
        float ph = h5 * 6.2832;
        drift = vec3((0.55 + 0.45 * h4) * uTime + 0.55 * sin(uTime * 0.35 + ph),
                     0.18 * sin(uTime * 0.30 + ph * 1.2),
                     (0.30 + 0.25 * h4) * uTime + 0.45 * cos(uTime * 0.31 + ph));
        size = 0.022 + 0.030 * h4;
    }

    vec3 rel = mod(base + drift - uCamWrap + 0.5 * uBoxM, uBoxM) - 0.5 * uBoxM;
    float d = length(rel);
    float fade = uAmount * smoothstep(0.9, 2.8, d) * smoothstep(0.5 * uBoxM, 0.30 * uBoxM, d);
    vec3 centreKm = (uAxes * rel) * 0.001;
    vec3 pos = centreKm + (uCamRight * (q.x * size * stretchX) + uCamUp * (q.y * size * stretchY)) * 0.001;

    vCorner = q;
    vFade = fade;
    vSeed = h5;
    gl_Position = uViewProj * vec4(pos, 1.0);
})";

const char* kMoteFs = R"(#version 450 core
in vec2 vCorner; in float vFade; in float vSeed;
uniform vec3 uTint;
uniform float uTime;
uniform int uMoteKind;
out vec4 oCol;
void main() {
    float r2 = dot(vCorner, vCorner);
    if (r2 > 1.0 || vFade <= 0.002) discard;
    float soft = exp(-r2 * 3.4) * (1.0 - r2);
    if (uMoteKind == 1) {
        // Glowing lava embers: bright golden core -> warm orange -> deep ember red.
        float pulse = 0.72 + 0.28 * sin(uTime * 2.1 + vSeed * 25.13);
        float core = exp(-r2 * 7.5);
        vec3 col = mix(vec3(1.0, 0.22, 0.03), vec3(1.0, 0.68, 0.16), smoothstep(0.0, 0.65, soft));
        col = mix(col, vec3(1.0, 0.94, 0.65), core * 0.65);
        oCol = vec4(col * (soft * 0.95 + core * 0.55) * vFade * pulse, 1.0);
    } else if (uMoteKind == 2) {
        // Golden desert dust motes.
        vec3 col = vec3(0.96, 0.78, 0.48) * uTint;
        oCol = vec4(col, soft * vFade * 0.34);
    } else if (uMoteKind == 3) {
        // Crisp crystalline snow flakes.
        float glint = 0.85 + 0.15 * sin(uTime * 1.8 + vSeed * 19.0);
        float core = exp(-r2 * 6.5);
        vec3 col = vec3(0.93, 0.97, 1.0) * uTint * glint;
        oCol = vec4(col, (soft * 0.48 + core * 0.22) * vFade);
    } else if (uMoteKind == 4) {
        // Subtle sunlit Terran pollen motes.
        vec3 col = vec3(1.0, 0.95, 0.78) * uTint;
        oCol = vec4(col, soft * vFade * 0.28);
    } else {
        // Subtle cool coastal mist motes.
        vec3 col = vec3(0.86, 0.94, 1.0) * uTint;
        oCol = vec4(col, soft * vFade * 0.24);
    }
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
    moteProgram_ = makeProgram("atmospheric motes", kMoteVs, kMoteFs);
    noise_ = makeNoiseTexture3D();
    glGenVertexArrays(1, &vao_);
}

EffectsRenderer::~EffectsRenderer() {
    glDeleteProgram(particleProgram_);
    glDeleteProgram(shimmerProgram_);
    glDeleteProgram(moteProgram_);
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
    setFloat(particleProgram_, "uTime", std::fmod(view.time, 3600.0));
    setFloat(particleProgram_, "uAmount", amount);
    setFloat(particleProgram_, "uExtent", extent);
    setInt(particleProgram_, "uKind", kind);
    setFloat(particleProgram_, "uWet", kind == kDust && view.wet ? 1.0 : 0.0);
    glUniform3f(glGetUniformLocation(particleProgram_, "uColor"), color[0], color[1], color[2]);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_3D, noise_);
    setInt(particleProgram_, "uNoise", 0);
    glDrawArrays(GL_TRIANGLES, 0, count * 6);
}

void EffectsRenderer::drawMotes(const EffectsView& view) {
    if (view.motes == EffectsView::MoteKind::None || view.moteAmount <= 0.01) return;
    const int kind = int(view.motes);
    const double boxM = view.motes == EffectsView::MoteKind::Snow ? 34.0 : 26.0;
    const int count = view.motes == EffectsView::MoteKind::Embers ? 480
                    : view.motes == EffectsView::MoteKind::Snow   ? 380
                    : view.motes == EffectsView::MoteKind::Dust   ? 300
                                                                  : 260;
    const dvec3 up = normalize(view.moteUp);
    const dvec3 east = normalize(cross(up, std::fabs(up.y) < 0.9 ? dvec3(0, 1, 0) : dvec3(1, 0, 0)));
    const dvec3 north = cross(east, up);
    const dvec3 axes[3] = {east, up, north};
    auto wrapM = [&](double km) {
        const double m = km * 1000.0;
        return float(m - std::floor(m / boxM) * boxM);
    };
    const float camWrap[3] = {wrapM(dot(view.camWorldKm, east)), wrapM(dot(view.camWorldKm, up)), wrapM(dot(view.camWorldKm, north))};

    if (view.motes == EffectsView::MoteKind::Embers) glBlendFunc(GL_ONE, GL_ONE);
    else glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    glUseProgram(moteProgram_);
    setMat4(moteProgram_, "uViewProj", view.viewProj);
    setVec3(moteProgram_, "uCamRight", view.camera.right);
    setVec3(moteProgram_, "uCamUp", view.camera.up);
    setAxes(moteProgram_, "uAxes", axes);
    glUniform3fv(glGetUniformLocation(moteProgram_, "uCamWrap"), 1, camWrap);
    setFloat(moteProgram_, "uTime", std::fmod(view.time, 3600.0));
    setFloat(moteProgram_, "uAmount", view.moteAmount);
    setFloat(moteProgram_, "uBoxM", boxM);
    setInt(moteProgram_, "uMoteKind", kind);
    glUniform3fv(glGetUniformLocation(moteProgram_, "uTint"), 1, view.moteTint);
    glDrawArrays(GL_TRIANGLES, 0, count * 6);
}

void EffectsRenderer::draw(const EffectsView& view) {
    const double burn = view.hyperspace ? 1.0 : view.thrust;
    const bool hasMotes = view.motes != EffectsView::MoteKind::None && view.moteAmount > 0.01;
    if (burn < 0.01 && view.dust < 0.01 && view.heat < 0.01 && !hasMotes) return;
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_GREATER);
    glDepthMask(GL_FALSE);
    glDisable(GL_CULL_FACE);
    glEnable(GL_BLEND);
    glBindVertexArray(vao_);

    // Ambient biome weather motes near a planet's surface.
    if (hasMotes) drawMotes(view);

    // Dust, under everything else.
    if (view.dust > 0.01) {
        const dvec3 east = normalize(cross(view.up, std::fabs(view.up.y) < 0.9 ? dvec3(0, 1, 0) : dvec3(1, 0, 0)));
        const dvec3 ground[3] = {east, view.up, cross(east, view.up)};
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        particles(view, kDust, view.wet ? 1100 : 420, view.groundKm, ground, view.dustColor, view.dust, 34.0);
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
        for (int i = 0; i < view.nozzles; ++i) {
            const dvec3& nozzle = view.nozzleM[i];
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

    // Light: the plasma of an entry. The flames themselves belong to the ship, which draws them.
    glBlendFunc(GL_ONE, GL_ONE);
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
