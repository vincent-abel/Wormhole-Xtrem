// The sun's shadows near the camera: a few depth maps seen from the sun ("cascades"), each covering a
// wider slice of the view than the one before, drawn every frame from whatever stands on the ground
// (buildings, the gate, people, props, the parked ship) and read by every program that lights the site.
//
// Everything is placed relative to the camera, as the rest of the renderer does: the maps are fitted in
// the frame of the site (or of the parcel) the camera stands on, in metres, and their matrices take a
// point given in km relative to the camera.
#pragma once
#include <epoxy/gl.h>

#include "core/math.h"

namespace wx {

constexpr int kSunCascades = 3;

// What the programs of the site need to read the maps this frame. Kept in one place, so that every
// program that sets the site's common uniforms reads them without its renderer knowing.
struct SunShadowState {
    bool on = false;          // the maps hold this frame's shadows
    bool drawing = false;     // the maps are being drawn: only what casts a shadow is drawn, nothing reads them
    GLuint map = 0;           // depth array texture, one layer per cascade
    GLuint blank = 0;         // one texel of depth per cascade, read while the maps are off (a shadow sampler
                              // may not be given no texture, nor one of colours)
    Mat4 lookup[kSunCascades];      // km relative to the camera -> texture coordinates and depth
    float reachKm[kSunCascades] = {0, 0, 0};   // far edge of each cascade, distance from the camera
    float texelM[kSunCascades] = {1, 1, 1};    // metres one texel of each cascade covers, for the soft edge
};
inline SunShadowState& sunShadowState() {
    static SunShadowState state;
    return state;
}

// GLSL for fragment shaders: the share of sunlight a point receives according to the maps.
inline const char* const kSunShadowGlsl = R"(
uniform sampler2DArrayShadow uSunShadow;
uniform mat4 uSunShadowMat[3];
uniform vec4 uSunShadowReach;    // xyz: far edge of each cascade, km from the camera; w: 1 when the maps are in use
uniform vec3 uShadowOrigin;      // the frame the program's own metres are given in: origin (km, from the camera)
uniform mat3 uShadowAxes;        // and axes (columns: east, up, north)
uniform float uShadowTexelM[3];   // metres one texel of each cascade covers
// A 4 x 4 box of bilinear comparisons, turned a little from one pixel to the next and spread over as
// many texels as the distance of the point asks: a shadow near is crisp, one far is soft as its
// penumbra, and no edge stands in steps of whole texels.
float sunShadowCascade(int i, vec3 rel, float distM) {
    vec3 s = (uSunShadowMat[i] * vec4(rel, 1.0)).xyz;
    vec2 texel = 1.0 / vec2(textureSize(uSunShadow, 0).xy);
    float spread = clamp((0.12 + 0.007 * distM) / max(uShadowTexelM[i], 1e-4), 1.0, 9.0);
    float turn = float(i) * 1.7 + fract(sin(dot(gl_FragCoord.xy, vec2(12.9898, 78.233))) * 4375.5453) * 6.28318;
    vec2 ax = vec2(cos(turn), sin(turn)), ay = vec2(-ax.y, ax.x);
    float sum = 0.0;
    for (int y = 0; y < 4; ++y)
        for (int x = 0; x < 4; ++x) {
            vec2 o = (vec2(x, y) - 1.5) * (spread / 1.5);
            sum += texture(uSunShadow, vec4(s.xy + (ax * o.x + ay * o.y) * texel, float(i), s.z));
        }
    return sum * (1.0 / 16.0);
}
// The share of sunlight at a point given in km relative to the camera, or -1 beyond the maps.
// `fade` tells how far the point is into the outer edge of the last map (0 inside, 1 at its edge).
float sunShadowAt(vec3 rel, out float fade) {
    fade = 1.0;
    if (uSunShadowReach.w < 0.5) return -1.0;
    float d = length(rel);
    if (d >= uSunShadowReach.z) return -1.0;
    int i = d < uSunShadowReach.x ? 0 : (d < uSunShadowReach.y ? 1 : 2);
    float edge = i == 0 ? uSunShadowReach.x : (i == 1 ? uSunShadowReach.y : uSunShadowReach.z);
    float blend = smoothstep(0.82 * edge, edge, d);
    float distM = d * 1000.0;
    float s = sunShadowCascade(i, rel, distM);
    if (i < 2 && blend > 0.0) s = mix(s, sunShadowCascade(i + 1, rel, distM), blend);
    fade = i == 2 ? blend : 0.0;
    return s;
}
)";

// Sets the uniforms of kSunShadowGlsl on the program in use. `originKm` and the axes give the frame the
// program's metres are in (any frame will do for a program that only reads the maps through it).
void bindSunShadows(GLuint program, const dvec3& originKm, const dvec3& east, const dvec3& up, const dvec3& north);

class SunShadowMaps {
public:
    explicit SunShadowMaps(int size);
    ~SunShadowMaps();
    SunShadowMaps(const SunShadowMaps&) = delete;
    SunShadowMaps& operator=(const SunShadowMaps&) = delete;

    // Where the camera is and what it sees, and the ground frame the maps are fitted in.
    struct Fit {
        dvec3 originKm;               // the frame's origin, relative to the camera
        dvec3 east, up, north;        // its axes
        dvec3 sunDir;                 // towards the sun
        Basis camera;
        double fovY = 1.0, aspect = 1.0;
    };
    // Fits the cascades to the view. Returns false when no shadow is needed (the sun is down, or the
    // camera is too high for any shadow to show); the state is then off.
    bool fit(const Fit& fit);
    int size() const { return size_; }
    // The view-projection that draws cascade `i` from the sun, for points in km relative to the camera.
    const Mat4& caster(int i) const { return caster_[i]; }
    // Binds the framebuffer of cascade `i`, cleared, with the state for drawing depth only.
    void begin(int i);
    // Ends the drawing of the maps and makes them readable; the caller binds its own framebuffer again.
    void end();
    // Turns the maps off for this frame.
    void off();
    size_t bytes() const { return size_t(size_) * size_t(size_) * 4u * kSunCascades; }

private:
    int size_;
    GLuint map_ = 0, fbo_ = 0, blank_ = 0;
    Mat4 caster_[kSunCascades];
    Mat4 lookup_[kSunCascades];
    float reachKm_[kSunCascades] = {0, 0, 0};
    float texelM_[kSunCascades] = {1, 1, 1};
};

}  // namespace wx
