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
const float kRadiusM = 3.6;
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
    // in the shade, lighter in the sun -- but never gone, so that a tree, a rock or a ship still sits
    // on the ground where it stands.
    vec3 world = uRight * p.x + uUp * p.y + uFwd * p.z;
    vec3 nw = uRight * n.x + uUp * n.y + uFwd * n.z;
    float fade;
    float shadow = sunShadowAt(world * 0.001 + nw * 0.0003, fade);
    shadow = shadow < 0.0 ? 1.0 : mix(shadow, 1.0, fade);
    float sunlit = shadow * smoothstep(0.0, 0.3, dot(nw, uSun)) * uDay;
    float k = uStrength * mix(0.95, 0.55, sunlit) * (1.0 - smoothstep(300.0, 700.0, p.z));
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

// Temporal antialiasing: the picture now, blended with its history followed back through the depth.
// Blending and clamping are done on colours squeezed by their brightness (c / (1 + luma)), so that a
// spark of the sun on the water weighs no more than the pixels round it.
const char* kTemporalFs = R"(#version 450 core
uniform sampler2D uCurrent;      // the HDR picture now
uniform sampler2D uDepth;        // its depth (reversed, infinite: distance = near / depth)
uniform sampler2D uHistory;      // the last result: colour, and the distance in metres it was seen at
uniform float uNearM;
uniform vec2 uTan;               // tangents of the half fields of view, across and up
uniform vec3 uRight, uUp, uFwd;
uniform mat3 uTurn;
uniform vec3 uShiftM;
uniform mat4 uPrevViewProj;
uniform float uReset;
uniform vec2 uJitter;            // where the pixels of the picture now were seen, from their centres
uniform sampler2D uObjectMotion; // how far what walks moved on the picture since the last frame (NDC)
uniform float uObjectMoves;      // 0 when nothing does
layout(location = 0) out vec4 oCol;
layout(location = 1) out float oMotion;
const float kSky = 60000.0;
float luma(vec3 c) { return dot(c, vec3(0.2126, 0.7152, 0.0722)); }
vec3 squeeze(vec3 c) { return c / (1.0 + luma(c)); }
vec3 unsqueeze(vec3 c) { return c / max(1.0 - luma(c), 1e-3); }
vec3 toYCoCg(vec3 c) { return vec3(0.25 * c.r + 0.5 * c.g + 0.25 * c.b, 0.5 * c.r - 0.5 * c.b, -0.25 * c.r + 0.5 * c.g - 0.25 * c.b); }
vec3 fromYCoCg(vec3 c) { return vec3(c.x + c.y - c.z, c.x + c.z, c.x - c.y - c.z); }
// The history at uv, through a Catmull-Rom filter in five bilinear reads, so that it does not blur
// over the frames.
vec3 historyAt(vec2 uv, vec2 size) {
    vec2 pos = uv * size, centre = floor(pos - 0.5) + 0.5, f = pos - centre;
    vec2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f)), w1 = 1.0 + f * f * (-2.5 + 1.5 * f);
    vec2 w2 = f * (0.5 + f * (2.0 - 1.5 * f)), w3 = f * f * (-0.5 + 0.5 * f);
    vec2 w12 = w1 + w2, t12 = (centre + w2 / w12) / size;
    vec2 t0 = (centre - 1.0) / size, t3 = (centre + 2.0) / size;
    vec3 c = texture(uHistory, vec2(t12.x, t0.y)).rgb * (w12.x * w0.y)
           + texture(uHistory, vec2(t0.x, t12.y)).rgb * (w0.x * w12.y)
           + texture(uHistory, t12).rgb * (w12.x * w12.y)
           + texture(uHistory, vec2(t3.x, t12.y)).rgb * (w3.x * w12.y)
           + texture(uHistory, vec2(t12.x, t3.y)).rgb * (w12.x * w3.y);
    float weights = w12.x * w0.y + w0.x * w12.y + w12.x * w12.y + w3.x * w12.y + w12.x * w3.y;
    return max(c / weights, vec3(0.0));
}
void main() {
    ivec2 size = textureSize(uCurrent, 0), px = ivec2(gl_FragCoord.xy);
    // The colours round the pixel now, their mean and spread; and the nearest depth among them, which
    // is followed back, so that the edges of what stands in front keep their own history.
    // Each pixel of the picture now was seen uJitter pixels aside of its centre: the colour at the
    // centre is filtered from the nine round it by how near they were seen to it, so that what the
    // frames add is the same place each time and a still view settles instead of trembling.
    vec3 m1 = vec3(0.0), m2 = vec3(0.0), here = vec3(0.0), centre = vec3(0.0);
    float nearest = 0.0, weights = 0.0;
    ivec2 nearestPx = px;
    for (int y = -1; y <= 1; ++y)
        for (int x = -1; x <= 1; ++x) {
            ivec2 q = clamp(px + ivec2(x, y), ivec2(0), size - 1);
            vec3 c = toYCoCg(squeeze(min(texelFetch(uCurrent, q, 0).rgb, vec3(65000.0))));
            if (x == 0 && y == 0) centre = c;
            vec2 d = vec2(x, y) - uJitter;
            float w = exp(-3.0 * dot(d, d));
            here += c * w;
            weights += w;
            m1 += c;
            m2 += c * c;
            float dd = texelFetch(uDepth, q, 0).r;
            if (dd > nearest) { nearest = dd; nearestPx = q; }
        }
    here /= weights;
    m1 /= 9.0;
    vec3 sigma = sqrt(max(m2 / 9.0 - m1 * m1, vec3(0.0)));
    // The distance of the pixel's point from the camera, kept with the result for the next frame.
    vec2 ndcHere = (vec2(px) + 0.5) / vec2(size) * 2.0 - 1.0;
    float centreDepth = texelFetch(uDepth, px, 0).r;
    float distNow = centreDepth > 0.0 ? min(length(vec3(ndcHere * uTan, 1.0)) * uNearM / centreDepth, kSky) : kSky;
    // Where the nearest point was seen from the camera of the last frame. The history is of the view
    // without its jitter, which the pixels average out: it is followed from the pixel's centre.
    vec2 ndc = (vec2(nearestPx) + 0.5) / vec2(size) * 2.0 - 1.0;
    vec3 ray = uRight * (ndc.x * uTan.x) + uUp * (ndc.y * uTan.y) + uFwd;
    vec3 before;
    float expected;
    if (nearest > 0.0) {
        before = uTurn * (ray * (uNearM / nearest)) + uShiftM;
        expected = min(length(before), kSky);
    } else {
        before = ray;
        expected = kSky;
    }
    // Its motion on the picture, carried over to this pixel.
    vec4 clip = uPrevViewProj * vec4(before, 1.0);
    vec2 uv = clip.xy / clip.w * 0.5 + 0.5 + vec2(px - nearestPx) / vec2(size);
    // A passer-by was where he walked from: his history is followed back there.
    if (uObjectMoves > 0.5) uv -= texelFetch(uObjectMotion, nearestPx, 0).xy * 0.5;
    float fresh = uReset;
    if (clip.w <= 0.0 || any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) fresh = 1.0;
    // What the history showed there: if everything round that place was nearer than the point, it
    // showed what stood in front of it then and has moved away since (a passer-by, the ship's legs).
    // Far off, a point nearer than the history is kept: a house smaller than a pixel is in one frame
    // and not in the next, and the clamping below deals with what has come in front. Near by, the
    // history must have been at the point's own distance: a passer-by walking over the ground behind
    // him takes none of it.
    ivec2 hp = clamp(ivec2(uv * vec2(size)), ivec2(0), size - 1);
    float hi = 0.0, closest = 1e9;
    for (int y = -1; y <= 1; ++y)
        for (int x = -1; x <= 1; ++x) {
            float h = texelFetch(uHistory, clamp(hp + ivec2(x, y), ivec2(0), size - 1), 0).a;
            hi = max(hi, h);
            closest = min(closest, abs(h - expected));
        }
    float slack = 0.04 * expected + 0.3;
    float seenFar = 1.0 - smoothstep(slack, 2.0 * slack, expected - hi);
    float seenNear = 1.0 - smoothstep(slack, 2.0 * slack, closest);
    float seen = mix(seenNear, seenFar, smoothstep(40.0, 150.0, expected));
    vec3 past = toYCoCg(squeeze(historyAt(uv, vec2(size))));
    // How far the picture has moved under the pixel since the last frame, in pixels.
    float moved = length((uv - (vec2(px) + 0.5) / vec2(size)) * vec2(size));
    // 1 for a view that does not move; 1 for what is near and passes quickly across the picture.
    float still = 1.0 - smoothstep(0.02, 0.6, moved);
    float nearMoving = (1.0 - smoothstep(20.0, 300.0, distNow)) * smoothstep(0.15, 2.0, moved);
    // Kept within the colours round the pixel now: clipped towards their mean, closer the faster the
    // picture moves, and more of the frame now then, so that nothing smears. A still view is allowed
    // a little more: what the jitter shows of a thin edge differs from frame to frame, and it is the
    // average of those that is wanted.
    vec3 extent = sigma * mix(mix(1.5, 1.0, smoothstep(1.0, 6.0, moved)), 1.6, still) + vec3(0.002);
    vec3 offset = past - m1;
    vec3 apart = abs(offset) / (sigma + vec3(0.004));
    vec3 reach = abs(offset) / extent;
    float most = max(reach.x, max(reach.y, reach.z));
    if (most > 1.0) past = m1 + offset / most;
    // A history far outside those colours showed something else that has moved since (a passer-by
    // walks: only the camera's motion is followed). Near by it is let go quickly, or he would leave a
    // veil behind; far off it is not, for there it is the shimmer of the houses a pixel wide.
    float changed = smoothstep(1.5, 4.0, max(apart.x, max(apart.y, apart.z))) * (1.0 - smoothstep(60.0, 400.0, distNow));
    // Far off, even while it moves, the history holds: the houses a pixel wide stop shimmering. Near
    // by, where the edges are many pixels long and the multisampling smooths them, what passes quickly
    // is mostly the frame now, sharpened (present): the passers-by and the grass stay crisp. In a still
    // view the far settles over thirty frames and the near over a few, so that a passer-by walking
    // through it leaves no veil.
    float keep = mix(0.95, 0.84, smoothstep(2.0, 12.0, moved));
    keep = mix(keep, 0.4, nearMoving);
    keep = mix(keep, mix(0.72, 0.97, smoothstep(15.0, 150.0, distNow)), still);
    keep = mix(keep, min(keep, 0.45), changed);
    keep *= seen * (1.0 - fresh);
    // The filtered centre stands for the frame now, but for what is near and moves fast, where the
    // motion hides the jitter and the filter would only soften it: there the pixel as it was drawn.
    vec3 now = mix(here, centre, nearMoving);
    vec3 col = unsqueeze(fromYCoCg(mix(now, past, keep)));
    oCol = vec4(max(col, vec3(0.0)), distNow);
    // How much the result is to be sharpened when it is shown: more where it has been resampled while
    // moving, least where it is still.
    oMotion = max(smoothstep(0.3, 3.0, moved), 1.0 - keep) * (1.0 - 0.6 * still);
}
)";

// The result laid into the scene's target, sharpened a little: the blend over the frames softens it.
// Never beyond the colours round each pixel, so that no edge gets a halo.
const char* kSharpenFs = R"(#version 450 core
uniform sampler2D uSrc;
uniform sampler2D uMotion;       // how much each pixel is sharpened, 0 .. 1 (written by the resolve)
uniform float uAmount;
out vec4 oCol;
float luma(vec3 c) { return dot(c, vec3(0.2126, 0.7152, 0.0722)); }
vec3 squeeze(vec3 c) { return c / (1.0 + luma(c)); }
vec3 unsqueeze(vec3 c) { return c / max(1.0 - luma(c), 1e-3); }
void main() {
    ivec2 size = textureSize(uSrc, 0), px = ivec2(gl_FragCoord.xy);
    vec3 c = squeeze(texelFetch(uSrc, px, 0).rgb);
    vec3 n = squeeze(texelFetch(uSrc, clamp(px + ivec2(0, 1), ivec2(0), size - 1), 0).rgb);
    vec3 s = squeeze(texelFetch(uSrc, clamp(px - ivec2(0, 1), ivec2(0), size - 1), 0).rgb);
    vec3 e = squeeze(texelFetch(uSrc, clamp(px + ivec2(1, 0), ivec2(0), size - 1), 0).rgb);
    vec3 w = squeeze(texelFetch(uSrc, clamp(px - ivec2(1, 0), ivec2(0), size - 1), 0).rgb);
    vec3 lo = min(c, min(min(n, s), min(e, w))), hi = max(c, max(max(n, s), max(e, w)));
    float amount = uAmount * mix(1.0, 1.6, texelFetch(uMotion, px, 0).r);
    vec3 sharp = clamp(c + (4.0 * c - n - s - e - w) * (0.25 * amount), lo, hi);
    oCol = vec4(unsqueeze(sharp), 1.0);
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

TemporalAntialiasing::TemporalAntialiasing() {
    program_ = makeProgram("temporal antialiasing", kScreenVs, kTemporalFs);
    sharpenProgram_ = makeProgram("temporal antialiasing sharpen", kScreenVs, kSharpenFs);
    glGenVertexArrays(1, &vao_);
}

TemporalAntialiasing::~TemporalAntialiasing() {
    resize(0, 0);
    glDeleteProgram(program_);
    glDeleteProgram(sharpenProgram_);
    glDeleteVertexArrays(1, &vao_);
}

void TemporalAntialiasing::present(double amount) {
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glDisable(GL_BLEND);
    glUseProgram(sharpenProgram_);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, tex_[current_]);
    setInt(sharpenProgram_, "uSrc", 0);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, motion_);
    setInt(sharpenProgram_, "uMotion", 1);
    glActiveTexture(GL_TEXTURE0);
    setFloat(sharpenProgram_, "uAmount", amount);
    glBindVertexArray(vao_);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glBindVertexArray(0);
    glDepthMask(GL_TRUE);
}

void TemporalAntialiasing::resize(int width, int height) {
    for (int i = 0; i < 2; ++i) {
        if (tex_[i]) glDeleteTextures(1, &tex_[i]);
        if (fbo_[i]) glDeleteFramebuffers(1, &fbo_[i]);
        tex_[i] = fbo_[i] = 0;
    }
    if (motion_) glDeleteTextures(1, &motion_);
    motion_ = 0;
    w_ = width;
    h_ = height;
    fresh_ = true;
    if (w_ <= 0 || h_ <= 0) return;
    // Both targets also write how much each pixel is to be sharpened, into the one picture that
    // present() reads after the resolve.
    glGenTextures(1, &motion_);
    glBindTexture(GL_TEXTURE_2D, motion_);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_R8, w_, h_);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    const GLenum targets[2] = {GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1};
    for (int i = 0; i < 2; ++i) {
        tex_[i] = renderTexture(GL_RGBA16F, w_, h_, fbo_[i]);
        glBindFramebuffer(GL_FRAMEBUFFER, fbo_[i]);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, GL_TEXTURE_2D, motion_, 0);
        glDrawBuffers(2, targets);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) throw std::runtime_error("temporal antialiasing framebuffer is incomplete");
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

dvec3 TemporalAntialiasing::jitter(uint64_t frame) {
    auto halton = [](uint64_t i, uint64_t base) {
        double f = 1.0, r = 0.0;
        for (; i > 0; i /= base) {
            f /= double(base);
            r += f * double(i % base);
        }
        return r;
    };
    const uint64_t i = frame % 8 + 1;
    return {halton(i, 2) - 0.5, halton(i, 3) - 0.5, 0.0};
}

Mat4 TemporalAntialiasing::applyJitter(const Mat4& viewProj, const dvec3& pixels, int width, int height) {
    // clip.x += jx * clip.w: the picture moves by jx in normalized device coordinates.
    const double jx = 2.0 * pixels.x / std::max(width, 1), jy = 2.0 * pixels.y / std::max(height, 1);
    Mat4 m = viewProj;
    for (int c = 0; c < 4; ++c) {
        m.m[c * 4 + 0] += float(jx * double(viewProj.m[c * 4 + 3]));
        m.m[c * 4 + 1] += float(jy * double(viewProj.m[c * 4 + 3]));
    }
    return m;
}

void TemporalAntialiasing::resolve(GLuint color, GLuint depth, int width, int height, const View& v) {
    if (width != w_ || height != h_) resize(width, height);
    const int previous = current_;
    current_ = 1 - current_;
    screenState();
    glBindFramebuffer(GL_FRAMEBUFFER, fbo_[current_]);
    glViewport(0, 0, w_, h_);
    glUseProgram(program_);
    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D, tex_[previous]);
    setInt(program_, "uHistory", 2);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, depth);
    setInt(program_, "uDepth", 1);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, color);
    setInt(program_, "uCurrent", 0);
    setFloat(program_, "uNearM", v.nearKm * 1000.0);
    glUniform2f(glGetUniformLocation(program_, "uTan"), float(v.tanHalf * v.aspect), float(v.tanHalf));
    setVec3(program_, "uRight", v.camera.right);
    setVec3(program_, "uUp", v.camera.up);
    setVec3(program_, "uFwd", v.camera.fwd);
    float rows[9];
    for (int i = 0; i < 9; ++i) rows[i] = float(v.turn[i]);
    glUniformMatrix3fv(glGetUniformLocation(program_, "uTurn"), 1, GL_TRUE, rows);
    setVec3(program_, "uShiftM", v.shiftM);
    setMat4(program_, "uPrevViewProj", v.previousViewProj);
    setFloat(program_, "uReset", v.reset || fresh_ ? 1.0 : 0.0);
    glUniform2f(glGetUniformLocation(program_, "uJitter"), float(v.jitter.x), float(v.jitter.y));
    glActiveTexture(GL_TEXTURE3);
    glBindTexture(GL_TEXTURE_2D, v.objectMotion);
    setInt(program_, "uObjectMotion", 3);
    setFloat(program_, "uObjectMoves", v.objectMotion ? 1.0 : 0.0);
    glActiveTexture(GL_TEXTURE0);
    fresh_ = false;
    glBindVertexArray(vao_);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glBindVertexArray(0);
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
