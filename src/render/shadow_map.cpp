#include "render/shadow_map.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

#include "render/gl_util.h"

namespace wx {
namespace {

// Far edges of the cascades, in metres from the camera along the view.
constexpr double kSplitM[kSunCascades + 1] = {0.0, 32.0, 150.0, 720.0};
// No shadow map above this height over the ground: the cascades would only show roofs from far.
constexpr double kHighestM = 2500.0;

double dot3(const dvec3& a, const dvec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

// A matrix from its rows, each taking a point in km relative to the camera.
Mat4 fromRows(const double rows[4][4]) {
    Mat4 m;
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c) m.m[c * 4 + r] = float(rows[r][c]);
    return m;
}

}  // namespace

void bindSunShadows(GLuint program, const dvec3& originKm, const dvec3& east, const dvec3& up, const dvec3& north) {
    const SunShadowState& s = sunShadowState();
    const bool on = s.on && !s.drawing;
    glActiveTexture(GL_TEXTURE6);
    glBindTexture(GL_TEXTURE_2D_ARRAY, on ? s.map : s.blank);
    setInt(program, "uSunShadow", 6);
    glActiveTexture(GL_TEXTURE0);
    glUniformMatrix4fv(glGetUniformLocation(program, "uSunShadowMat"), kSunCascades, GL_FALSE, &s.lookup[0].m[0]);
    glUniform4f(glGetUniformLocation(program, "uSunShadowReach"), s.reachKm[0], s.reachKm[1], s.reachKm[2], on ? 1.0f : 0.0f);
    setVec3(program, "uShadowOrigin", originKm);
    const float axes[9] = {float(east.x), float(east.y), float(east.z), float(up.x),    float(up.y),
                           float(up.z),   float(north.x), float(north.y), float(north.z)};
    glUniformMatrix3fv(glGetUniformLocation(program, "uShadowAxes"), 1, GL_FALSE, axes);
    glUniform1fv(glGetUniformLocation(program, "uShadowTexelM"), kSunCascades, s.texelM);
}

SunShadowMaps::SunShadowMaps(int size) : size_(size) {
    glGenTextures(1, &map_);
    glBindTexture(GL_TEXTURE_2D_ARRAY, map_);
    glTexStorage3D(GL_TEXTURE_2D_ARRAY, 1, GL_DEPTH_COMPONENT32F, size_, size_, kSunCascades);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_BORDER);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_BORDER);
    const float border[4] = {0, 0, 0, 0};       // beyond a map: as far from the sun as can be, so in the light
    glTexParameterfv(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_BORDER_COLOR, border);
    // Depth grows towards the sun (the renderer's depth test is GL_GREATER): lit where the point is at
    // least as near the sun as what the map holds.
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_COMPARE_FUNC, GL_GEQUAL);
    glBindTexture(GL_TEXTURE_2D_ARRAY, 0);
    glGenFramebuffers(1, &fbo_);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo_);
    glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, map_, 0, 0);
    glDrawBuffer(GL_NONE);
    glReadBuffer(GL_NONE);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) throw std::runtime_error("shadow framebuffer is incomplete");
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    sunShadowState().map = map_;
    glGenTextures(1, &blank_);
    glBindTexture(GL_TEXTURE_2D_ARRAY, blank_);
    glTexStorage3D(GL_TEXTURE_2D_ARRAY, 1, GL_DEPTH_COMPONENT32F, 1, 1, kSunCascades);
    const float nearest[kSunCascades] = {};
    glTexSubImage3D(GL_TEXTURE_2D_ARRAY, 0, 0, 0, 0, 1, 1, kSunCascades, GL_DEPTH_COMPONENT, GL_FLOAT, nearest);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_COMPARE_FUNC, GL_GEQUAL);
    glBindTexture(GL_TEXTURE_2D_ARRAY, 0);
    sunShadowState().blank = blank_;
}

SunShadowMaps::~SunShadowMaps() {
    off();
    sunShadowState().map = sunShadowState().blank = 0;
    glDeleteFramebuffers(1, &fbo_);
    glDeleteTextures(1, &map_);
    glDeleteTextures(1, &blank_);
}

void SunShadowMaps::off() {
    sunShadowState().on = false;
    sunShadowState().drawing = false;
}

bool SunShadowMaps::fit(const Fit& f) {
    off();
    auto local = [&](const dvec3& v) { return dvec3(dot3(v, f.east), dot3(v, f.up), dot3(v, f.north)); };
    const dvec3 sun = normalize(local(f.sunDir));
    const dvec3 cam = local(f.originKm) * -1000.0;       // the camera, in the frame's metres
    if (sun.y < 0.03 || cam.y > kHighestM) return false;
    const dvec3 fwd = normalize(local(f.camera.fwd));
    // The sun's axes in the frame.
    const dvec3 lz = sun;
    const dvec3 lx = normalize(cross(std::abs(lz.y) < 0.99 ? dvec3(0, 1, 0) : dvec3(0, 0, 1), lz));
    const dvec3 ly = cross(lz, lx);
    // And in the world, for the matrices that take points relative to the camera.
    auto world = [&](const dvec3& v) { return f.east * v.x + f.up * v.y + f.north * v.z; };
    const dvec3 wx = world(lx), wy = world(ly), wz = world(lz);
    const double tanHalf = std::tan(0.5 * f.fovY);
    const double k2 = tanHalf * tanHalf * (1.0 + f.aspect * f.aspect);
    for (int i = 0; i < kSunCascades; ++i) {
        // The smallest sphere round this slice of the view: it does not change as the camera turns, so
        // neither does the size of a texel.
        const double n = kSplitM[i], fa = kSplitM[i + 1];
        const double c = std::min(fa, 0.5 * (n + fa) * (1.0 + k2));
        const double r = std::ceil(std::sqrt((fa - c) * (fa - c) + fa * fa * k2));
        const double texel = 2.0 * r / size_;
        texelM_[i] = float(texel);
        // Its centre moves on the ground by whole texels, so that the edges of shadows stand still.
        const dvec3 centre = cam + fwd * c;
        const double u = std::floor(dot3(centre, lx) / texel) * texel, v = std::floor(dot3(centre, ly) / texel) * texel;
        const dvec3 snapped = lx * u + ly * v + lz * dot3(centre, lz);
        // Depth: from r behind the centre to 2r in front of it, towards the sun; what lies beyond is
        // clamped (GL_DEPTH_CLAMP) and still casts its shadow.
        const double depth = 3.0 * r;
        const dvec3 o = f.originKm * 1000.0;           // km -> the frame's metres: p = 1000 A^T (rel - origin)
        const double rows[4][4] = {
            {wx.x * 1000.0 / r, wx.y * 1000.0 / r, wx.z * 1000.0 / r, (-dot3(o, wx) - dot3(snapped, lx)) / r},
            {wy.x * 1000.0 / r, wy.y * 1000.0 / r, wy.z * 1000.0 / r, (-dot3(o, wy) - dot3(snapped, ly)) / r},
            {wz.x * 1000.0 / depth, wz.y * 1000.0 / depth, wz.z * 1000.0 / depth, (-dot3(o, wz) - dot3(snapped, lz) + r) / depth},
            {0, 0, 0, 1}};
        caster_[i] = fromRows(rows);
        // Reading: texture coordinates, and the depth moved a little towards the sun against acne.
        const double bias = (1.2 * texel + 0.02) / depth;
        const double look[4][4] = {
            {0.5 * rows[0][0], 0.5 * rows[0][1], 0.5 * rows[0][2], 0.5 * rows[0][3] + 0.5},
            {0.5 * rows[1][0], 0.5 * rows[1][1], 0.5 * rows[1][2], 0.5 * rows[1][3] + 0.5},
            {rows[2][0], rows[2][1], rows[2][2], rows[2][3] + bias},
            {0, 0, 0, 1}};
        lookup_[i] = fromRows(look);
        reachKm_[i] = float(fa / 1000.0);
    }
    return true;
}

void SunShadowMaps::begin(int i) {
    SunShadowState& s = sunShadowState();
    s.on = false;
    s.drawing = true;
    glBindFramebuffer(GL_FRAMEBUFFER, fbo_);
    glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, map_, 0, i);
    glViewport(0, 0, size_, size_);
    glDepthMask(GL_TRUE);
    glClear(GL_DEPTH_BUFFER_BIT);
    glEnable(GL_DEPTH_CLAMP);
    // Depth grows towards the sun: what is written is pushed a little away from it, more on slopes.
    glEnable(GL_POLYGON_OFFSET_FILL);
    glPolygonOffset(-1.5f, -2.0f);
}

void SunShadowMaps::end() {
    glDisable(GL_DEPTH_CLAMP);
    glDisable(GL_POLYGON_OFFSET_FILL);
    glPolygonOffset(0.0f, 0.0f);
    SunShadowState& s = sunShadowState();
    s.drawing = false;
    s.on = true;
    s.map = map_;
    for (int i = 0; i < kSunCascades; ++i) {
        s.lookup[i] = lookup_[i];
        s.reachKm[i] = reachKm_[i];
        s.texelM[i] = texelM_[i];
    }
}

}  // namespace wx
