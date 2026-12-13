#include "render/post_effects.h"

#include <algorithm>
#include <stdexcept>
#include <string>

#include "render/gl_util.h"
#include "render/shadow_map.h"

namespace wx {
namespace {

const char* kScreenVs = R"(#version 450 core
void main() {
    vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
})";

// Ambient occlusion at half resolution. The depth is reversed and infinite: distance = near / depth.
const char* kOcclusionFs = R"(
uniform sampler2D uDepth;        // full resolution
uniform float uNearM;
uniform vec2 uTan;               // tangents of the half fields of view, across and up
uniform vec3 uRight, uUp, uFwd;  // the camera's axes in the world
uniform vec3 uSun;
uniform float uDay, uStrength;
out vec2 oAo;
const int kSamples = 12;
const float kRadiusM = 3.0;
ivec2 fullSize;
// A point of the picture in the camera's frame, metres: x right, y up, z ahead.
vec3 viewAt(ivec2 px) {
    px = clamp(px, ivec2(0), fullSize - 1);
    float z = uNearM / max(texelFetch(uDepth, px, 0).r, 1e-12);
    vec2 ndc = (vec2(px) + 0.5) / vec2(fullSize) * 2.0 - 1.0;
    return vec3(ndc * uTan * z, z);
}
void main() {
    fullSize = textureSize(uDepth, 0);
    ivec2 px = ivec2(gl_FragCoord.xy) * 2;
    vec3 p = viewAt(px);
    if (texelFetch(uDepth, px, 0).r <= 0.0 || p.z > 700.0) { oAo = vec2(1.0, min(p.z, 60000.0)); return; }
    // The surface's normal, from whichever neighbours lie on the same surface.
    vec3 r = viewAt(px + ivec2(2, 0)) - p, l = p - viewAt(px - ivec2(2, 0));
    vec3 u = viewAt(px + ivec2(0, 2)) - p, d = p - viewAt(px - ivec2(0, 2));
    // A pixel nearer than its neighbours on both sides is a blade of grass, a twig or a wire: it has no
    // surface round it to find a normal from, nor corners to be darkened in.
    float here = texelFetch(uDepth, px, 0).r;
    float gap = 0.015 * here;
    bool thinX = here - texelFetch(uDepth, clamp(px + ivec2(2, 0), ivec2(0), fullSize - 1), 0).r > gap &&
                 here - texelFetch(uDepth, clamp(px - ivec2(2, 0), ivec2(0), fullSize - 1), 0).r > gap;
    bool thinY = here - texelFetch(uDepth, clamp(px + ivec2(0, 2), ivec2(0), fullSize - 1), 0).r > gap &&
                 here - texelFetch(uDepth, clamp(px - ivec2(0, 2), ivec2(0), fullSize - 1), 0).r > gap;
    if (thinX || thinY) { oAo = vec2(1.0, p.z); return; }
    vec3 dx = abs(r.z) < abs(l.z) ? r : l, dy = abs(u.z) < abs(d.z) ? u : d;
    vec3 n = normalize(cross(dx, dy));
    if (dot(n, p) > 0.0) n = -n;
    // Directions round the normal, turned from pixel to pixel; the blur evens out the pattern.
    float noise = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
    vec3 t = normalize(abs(n.y) < 0.9 ? cross(n, vec3(0.0, 1.0, 0.0)) : cross(n, vec3(1.0, 0.0, 0.0)));
    vec3 b = cross(n, t);
    float radius = kRadiusM * (1.0 + p.z * 0.004);
    float occluded = 0.0;
    for (int i = 0; i < kSamples; ++i) {
        float f = (float(i) + 0.5) / float(kSamples);
        float phi = float(i) * 2.39996 + noise * 6.28318;
        float rr = sqrt(f);
        vec3 dir = t * (rr * cos(phi)) + b * (rr * sin(phi)) + n * sqrt(1.0 - f);
        float reach = mix(0.12, 1.0, fract(f * 7.0 + noise));
        vec3 s = p + dir * (radius * reach * sqrt(reach)) + n * 0.03;
        if (s.z <= 0.05) continue;
        vec2 uv = s.xy / (s.z * uTan) * 0.5 + 0.5;
        if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) continue;
        vec3 q = viewAt(ivec2(uv * vec2(fullSize)));
        float near = smoothstep(0.0, 1.0, radius / max(abs(p.z - q.z), 1e-3));
        occluded += step(q.z, s.z - 0.02) * near;
    }
    float ao = 1.0 - occluded / float(kSamples);
    ao = ao * ao * ao;
    // Most of the light on a sunlit face is the sun's, which corners do not hide: the factor is strong
    // in the shade, light in the sun.
    vec3 world = uRight * p.x + uUp * p.y + uFwd * p.z;
    vec3 nw = uRight * n.x + uUp * n.y + uFwd * n.z;
    float fade;
    float shadow = sunShadowAt(world * 0.001 + nw * 0.0003, fade);
    shadow = shadow < 0.0 ? 1.0 : mix(shadow, 1.0, fade);
    float sunlit = shadow * smoothstep(0.0, 0.3, dot(nw, uSun)) * uDay;
    float k = uStrength * mix(1.0, 0.6, sunlit) * (1.0 - smoothstep(300.0, 700.0, p.z));
    oAo = vec2(1.0 - k * (1.0 - ao), p.z);
}
)";

// Blur along one axis, without mixing what lies at different distances.
const char* kBlurFs = R"(#version 450 core
uniform sampler2D uSrc;
uniform ivec2 uDir;
out vec2 oAo;
void main() {
    ivec2 size = textureSize(uSrc, 0);
    ivec2 px = ivec2(gl_FragCoord.xy);
    vec2 c = texelFetch(uSrc, px, 0).rg;
    float tolerance = 0.04 * c.g + 0.1;
    float sum = 0.0, weights = 0.0;
    for (int i = -4; i <= 4; ++i) {
        vec2 s = texelFetch(uSrc, clamp(px + uDir * i, ivec2(0), size - 1), 0).rg;
        float w = exp(-float(i * i) / 10.0) * max(0.0, 1.0 - abs(s.g - c.g) / tolerance);
        sum += s.r * w;
        weights += w;
    }
    oAo = vec2(sum / max(weights, 1e-4), c.g);
}
)";

// The occlusion laid on the full picture (multiplied in by blending).
const char* kApplyFs = R"(#version 450 core
uniform sampler2D uAo;       // factor, distance in metres
uniform sampler2D uDepth;
uniform float uNearM;
out vec4 oCol;
void main() {
    vec2 full = vec2(textureSize(uDepth, 0));
    vec2 uv = gl_FragCoord.xy / full;
    float z = uNearM / max(texelFetch(uDepth, ivec2(gl_FragCoord.xy), 0).r, 1e-12);
    float f = 1.0;
    if (z < 700.0) {
        vec2 t = fract(uv * vec2(textureSize(uAo, 0)) - 0.5);
        vec4 m = textureGather(uAo, uv, 0), d = textureGather(uAo, uv, 1);
        vec4 w = vec4((1.0 - t.x) * t.y, t.x * t.y, t.x * (1.0 - t.y), (1.0 - t.x) * (1.0 - t.y));
        w *= max(vec4(1e-3), 1.0 - abs(d - z) / (0.04 * z + 0.1));
        f = dot(m, w) / dot(w, vec4(1.0));
    }
    oCol = vec4(f, f, f, 1.0);
}
)";

// Bloom: the first step keeps what is brighter than the threshold, the next ones halve the picture,
// then each level gets the one below it, spread a little, added.
const char* kPrefilterFs = R"(#version 450 core
uniform sampler2D uSrc;
uniform float uThreshold;
out vec3 oCol;
float luma(vec3 c) { return dot(c, vec3(0.2126, 0.7152, 0.0722)); }
void main() {
    vec2 texel = 1.0 / vec2(textureSize(uSrc, 0));
    vec2 uv = gl_FragCoord.xy * 2.0 * texel;
    vec3 sum = vec3(0.0);
    float weights = 0.0;
    for (int i = 0; i < 4; ++i) {
        vec2 o = vec2((i & 1) == 0 ? -1.0 : 1.0, (i & 2) == 0 ? -1.0 : 1.0);
        vec3 c = min(texture(uSrc, uv + o * texel).rgb, vec3(60.0));
        float w = 1.0 / (1.0 + luma(c));       // a single very bright pixel does not flicker
        sum += c * w;
        weights += w;
    }
    vec3 c = sum / weights;
    float bright = max(c.r, max(c.g, c.b));
    float knee = 0.5 * uThreshold;
    float soft = clamp(bright - uThreshold + knee, 0.0, 2.0 * knee);
    soft = soft * soft / (4.0 * knee + 1e-4);
    oCol = c * max(soft, bright - uThreshold) / max(bright, 1e-4);
}
)";
const char* kDownFs = R"(#version 450 core
uniform sampler2D uSrc;
out vec3 oCol;
void main() {
    vec2 texel = 1.0 / vec2(textureSize(uSrc, 0));
    vec2 uv = gl_FragCoord.xy * 2.0 * texel;
    vec3 c = texture(uSrc, uv + vec2(-1.0, -1.0) * texel).rgb + texture(uSrc, uv + vec2(1.0, -1.0) * texel).rgb
           + texture(uSrc, uv + vec2(-1.0, 1.0) * texel).rgb + texture(uSrc, uv + vec2(1.0, 1.0) * texel).rgb;
    oCol = c * 0.25;
}
)";
const char* kUpFs = R"(#version 450 core
uniform sampler2D uSrc;
uniform vec2 uDstSize;
out vec3 oCol;
void main() {
    vec2 texel = 1.0 / vec2(textureSize(uSrc, 0));
    vec2 uv = gl_FragCoord.xy / uDstSize;
    vec3 c = vec3(0.0);
    for (int y = -1; y <= 1; ++y)
        for (int x = -1; x <= 1; ++x) c += texture(uSrc, uv + vec2(x, y) * texel).rgb * float((2 - abs(x)) * (2 - abs(y)));
    oCol = c / 16.0;
}
)";

GLuint renderTexture(GLenum format, int w, int h, GLuint& fbo) {
    GLuint t;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glTexStorage2D(GL_TEXTURE_2D, 1, format, w, h);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t, 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) throw std::runtime_error("post-effect framebuffer is incomplete");
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    return t;
}

void screenState() {
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
}

}  // namespace

AmbientOcclusion::AmbientOcclusion() {
    const std::string fs = std::string("#version 450 core\n") + kSunShadowGlsl + kOcclusionFs;
    aoProgram_ = makeProgram("ambient occlusion", kScreenVs, fs.c_str());
    blurProgram_ = makeProgram("ambient occlusion blur", kScreenVs, kBlurFs);
    applyProgram_ = makeProgram("ambient occlusion apply", kScreenVs, kApplyFs);
    glGenFramebuffers(1, &applyFbo_);
    glGenVertexArrays(1, &vao_);
}

AmbientOcclusion::~AmbientOcclusion() {
    resize(0, 0);
    glDeleteProgram(aoProgram_);
    glDeleteProgram(blurProgram_);
    glDeleteProgram(applyProgram_);
    glDeleteFramebuffers(1, &applyFbo_);
    glDeleteVertexArrays(1, &vao_);
}

void AmbientOcclusion::resize(int width, int height) {
    if (texA_) {
        glDeleteTextures(1, &texA_);
        glDeleteTextures(1, &texB_);
        glDeleteFramebuffers(1, &fboA_);
        glDeleteFramebuffers(1, &fboB_);
        texA_ = texB_ = fboA_ = fboB_ = 0;
    }
    w_ = width;
    h_ = height;
    if (w_ <= 0 || h_ <= 0) return;
    texA_ = renderTexture(GL_RG16F, w_, h_, fboA_);
    texB_ = renderTexture(GL_RG16F, w_, h_, fboB_);
}

void AmbientOcclusion::compute(GLuint depth, int width, int height, const View& v) {
    const int w = std::max(1, width / 2), h = std::max(1, height / 2);
    if (w != w_ || h != h_) resize(w, h);
    screenState();
    glBindVertexArray(vao_);
    glViewport(0, 0, w_, h_);

    glBindFramebuffer(GL_FRAMEBUFFER, fboA_);
    glUseProgram(aoProgram_);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, depth);
    setInt(aoProgram_, "uDepth", 0);
    nearM_ = v.nearKm * 1000.0;
    setFloat(aoProgram_, "uNearM", nearM_);
    glUniform2f(glGetUniformLocation(aoProgram_, "uTan"), float(v.tanHalf * v.aspect), float(v.tanHalf));
    setVec3(aoProgram_, "uRight", v.camera.right);
    setVec3(aoProgram_, "uUp", v.camera.up);
    setVec3(aoProgram_, "uFwd", v.camera.fwd);
    setVec3(aoProgram_, "uSun", v.sunDir);
    setFloat(aoProgram_, "uDay", v.day);
    setFloat(aoProgram_, "uStrength", v.strength);
    // Any frame will do: this program reads the maps only through points relative to the camera.
    bindSunShadows(aoProgram_, dvec3(0, 0, 0), dvec3(1, 0, 0), dvec3(0, 1, 0), dvec3(0, 0, 1));
    glDrawArrays(GL_TRIANGLES, 0, 3);

    glUseProgram(blurProgram_);
    setInt(blurProgram_, "uSrc", 0);
    glBindFramebuffer(GL_FRAMEBUFFER, fboB_);
    glBindTexture(GL_TEXTURE_2D, texA_);
    glUniform2i(glGetUniformLocation(blurProgram_, "uDir"), 1, 0);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glBindFramebuffer(GL_FRAMEBUFFER, fboA_);
    glBindTexture(GL_TEXTURE_2D, texB_);
    glUniform2i(glGetUniformLocation(blurProgram_, "uDir"), 0, 1);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glBindVertexArray(0);
}

void AmbientOcclusion::apply(GLuint color, GLuint depth, int width, int height) {
    // A framebuffer of the colour alone: the depth is read, so it must not be attached.
    glBindFramebuffer(GL_FRAMEBUFFER, applyFbo_);
    if (color != applyTarget_) {
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, color, 0);
        applyTarget_ = color;
    }
    screenState();
    glViewport(0, 0, width, height);
    glEnable(GL_BLEND);
    glBlendFunc(GL_DST_COLOR, GL_ZERO);
    glUseProgram(applyProgram_);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, depth);
    setInt(applyProgram_, "uDepth", 1);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, texA_);
    setInt(applyProgram_, "uAo", 0);
    setFloat(applyProgram_, "uNearM", nearM_);
    glBindVertexArray(vao_);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glBindVertexArray(0);
    glDisable(GL_BLEND);
}

Bloom::Bloom() {
    prefilterProgram_ = makeProgram("bloom prefilter", kScreenVs, kPrefilterFs);
    downProgram_ = makeProgram("bloom down", kScreenVs, kDownFs);
    upProgram_ = makeProgram("bloom up", kScreenVs, kUpFs);
    glGenVertexArrays(1, &vao_);
}

Bloom::~Bloom() {
    resize(0, 0);
    for (GLuint p : {prefilterProgram_, downProgram_, upProgram_}) glDeleteProgram(p);
    glDeleteVertexArrays(1, &vao_);
}

size_t Bloom::bytes() const {
    size_t total = 0;
    for (const Level& l : levels_) total += size_t(l.w) * size_t(l.h) * 4u;
    return total;
}

void Bloom::resize(int width, int height) {
    for (Level& l : levels_) {
        glDeleteTextures(1, &l.tex);
        glDeleteFramebuffers(1, &l.fbo);
    }
    levels_.clear();
    w_ = width;
    h_ = height;
    if (w_ <= 0 || h_ <= 0) return;
    int w = std::max(1, w_ / 2), h = std::max(1, h_ / 2);
    for (int i = 0; i < 6 && w >= 4 && h >= 4; ++i) {
        Level l;
        l.w = w;
        l.h = h;
        l.tex = renderTexture(GL_R11F_G11F_B10F, w, h, l.fbo);
        levels_.push_back(l);
        w = std::max(1, w / 2);
        h = std::max(1, h / 2);
    }
}

void Bloom::compute(GLuint scene, int width, int height, double threshold) {
    if (width != w_ || height != h_) resize(width, height);
    if (levels_.empty()) return;
    screenState();
    glBindVertexArray(vao_);
    glActiveTexture(GL_TEXTURE0);
    glUseProgram(prefilterProgram_);
    setInt(prefilterProgram_, "uSrc", 0);
    setFloat(prefilterProgram_, "uThreshold", threshold);
    glBindFramebuffer(GL_FRAMEBUFFER, levels_[0].fbo);
    glViewport(0, 0, levels_[0].w, levels_[0].h);
    glBindTexture(GL_TEXTURE_2D, scene);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glUseProgram(downProgram_);
    setInt(downProgram_, "uSrc", 0);
    for (size_t i = 1; i < levels_.size(); ++i) {
        glBindFramebuffer(GL_FRAMEBUFFER, levels_[i].fbo);
        glViewport(0, 0, levels_[i].w, levels_[i].h);
        glBindTexture(GL_TEXTURE_2D, levels_[i - 1].tex);
        glDrawArrays(GL_TRIANGLES, 0, 3);
    }
    glUseProgram(upProgram_);
    setInt(upProgram_, "uSrc", 0);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE);
    for (size_t i = levels_.size() - 1; i > 0; --i) {
        glBindFramebuffer(GL_FRAMEBUFFER, levels_[i - 1].fbo);
        glViewport(0, 0, levels_[i - 1].w, levels_[i - 1].h);
        glUniform2f(glGetUniformLocation(upProgram_, "uDstSize"), float(levels_[i - 1].w), float(levels_[i - 1].h));
        glBindTexture(GL_TEXTURE_2D, levels_[i].tex);
        glDrawArrays(GL_TRIANGLES, 0, 3);
    }
    glDisable(GL_BLEND);
    glBindVertexArray(0);
}

}  // namespace wx
