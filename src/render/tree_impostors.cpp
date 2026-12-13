#include "render/tree_impostors.h"

#include <algorithm>
#include <cmath>
#include <string>

#include "render/gl_util.h"
#include "render/shadow_map.h"

namespace wx {

namespace {

constexpr int kAround = 12;   // views round the tree
constexpr int kHeights = 4;   // heights of the eye
constexpr int kTile = 128;    // pixels a side of a view
// The height of the eye of each row of views, radians over the tree's horizon.
constexpr float kRowHeights[kHeights] = {0.07f, 0.42f, 0.84f, 1.36f};

// The views are drawn with the eye far along `uDir` (model axes), looking back at the middle of the
// bounds, without perspective: the picture's x along uRight, y along uUp, the nearer the less deep.
const char* kBakeVs = R"(#version 450 core
layout(location=0) in vec3 aPos; layout(location=1) in vec4 aNormal; layout(location=2) in vec2 aUv;
uniform vec3 uRight, uUp, uDir, uCentre;
uniform float uRadius, uHeight;
out vec3 vNormal; out vec2 vUv; out float vUp;
void main() {
    vec3 q = aPos - uCentre;
    vNormal = aNormal.xyz;
    vUv = aUv;
    vUp = clamp(aPos.y / uHeight, 0.0, 1.0);
    gl_Position = vec4(dot(q, uRight) / uRadius, dot(q, uUp) / uRadius, 0.5 - 0.5 * dot(q, uDir) / uRadius, 1.0);
})";
// Its colours (as the picture gives them, before the world's shade of the leaves) and its normals (in
// the model's axes), with how open to the sky it is there and whether it is a leaf.
const char* kBakeFs = R"(#version 450 core
in vec3 vNormal; in vec2 vUv; in float vUp;
uniform sampler2D uPicture;
uniform vec3 uDir;
uniform float uLeaf, uKind;
layout(location=0) out vec4 oColour;
layout(location=1) out vec4 oNormal;
void main() {
    vec4 tex = texture(uPicture, vUv);
    if (uLeaf > 0.5 && tex.a * (1.0 + 0.28 * max(textureQueryLod(uPicture, vUv).x, 0.0)) < 0.5) discard;
    vec3 n = normalize(vNormal);
    if (!gl_FrontFacing) n = -n;
    if (uLeaf > 0.5 && dot(n, uDir) < 0.0) n = -n;   // a leaf is lit on the side that is seen
    float open = uKind < 0.5 ? mix(0.45, 1.0, vUp) : mix(0.55, 1.0, vUp);
    oColour = vec4(tex.rgb, 1.0);
    oNormal = vec4(n * 0.5 + 0.5, 0.5 * open + 0.5 * uLeaf);
})";

// A far tree: a card at the middle of its bounds facing the eye, showing the view nearest the eye's
// direction (about halfway between two views, each pixel takes one or the other by a dither, which the
// temporal anti-aliasing blends).
const char* kDrawVs = R"(
layout(location=0) in vec2 aCorner;   // -1 .. 1
layout(location=1) in vec4 aWhere;    // x, height, z, heading
layout(location=2) in vec4 aLook;     // scale, seed, sway, how far it has turned into its card
uniform vec3 uCentre;                 // of the model's bounds, metres
uniform float uRadius;
uniform vec4 uRows;                   // the heights of the eye of the rows of views
out vec3 vLocal; out vec3 vRel; out vec2 vCorner;
flat out float vAround, vRow, vRowT, vHeading, vTurned;
void main() {
    float s = aLook.x, c = cos(aWhere.w), sn = sin(aWhere.w);
    vec3 m = uCentre * s;
    vec3 centre = vec3(aWhere.x + m.x * c + m.z * sn, aWhere.y + m.y, aWhere.z - m.x * sn + m.z * c);
    vec3 toEye = normalize(transpose(uAxes) * -placed(centre));
    vec3 own = vec3(toEye.x * c - toEye.z * sn, toEye.y, toEye.x * sn + toEye.z * c);   // in the model's axes
    vAround = mod(atan(own.x, own.z) / 6.2831853 * KAROUND, KAROUND);
    float up = asin(clamp(own.y, -1.0, 1.0));
    vRow = 0.0;
    vRowT = 0.0;
    for (int i = 0; i < 3; ++i)
        if (up > uRows[i]) { vRow = float(i); vRowT = clamp((up - uRows[i]) / (uRows[i + 1] - uRows[i]), 0.0, 1.0); }
    vec3 right = cross(vec3(0.0, 1.0, 0.0), toEye);
    right = length(right) > 1e-4 ? normalize(right) : vec3(c, 0.0, -sn);
    vec3 cardUp = cross(toEye, right);
    vec3 local = centre + (right * aCorner.x + cardUp * aCorner.y) * (uRadius * s);
    vLocal = local;
    vRel = placed(local);
    vCorner = aCorner;
    vHeading = aWhere.w;
    vTurned = aLook.w;
    gl_Position = uViewProj * vec4(vRel, 1.0);
})";
const char* kDrawFs = R"(
in vec3 vLocal; in vec3 vRel; in vec2 vCorner;
flat in float vAround, vRow, vRowT, vHeading, vTurned;
uniform sampler2D uColour, uNormal;
uniform vec3 uFoliage;
out vec4 oCol;
float dither(vec2 at) { return fract(52.9829189 * fract(dot(at, vec2(0.06711056, 0.00583715)))); }
void main() {
    // Shown where the mesh it takes over from is not (see the props' shader).
    if (dither(gl_FragCoord.xy + 17.0) >= vTurned) discard;
    float pick = dither(gl_FragCoord.xy + vec2(5.0, 11.0));
    float column = mod(floor(vAround) + (fract(vAround) > mix(0.45, 0.55, pick) ? 1.0 : 0.0), KAROUND);
    float row = min(vRow + (vRowT > mix(0.45, 0.55, fract(pick * 7.13)) ? 1.0 : 0.0), KHEIGHTS - 1.0);
    vec2 inTile = clamp(vCorner * 0.5 + 0.5, vec2(1.0 / KTILE), vec2(1.0 - 1.0 / KTILE));
    vec2 uv = (vec2(column, row) + inTile) / vec2(KAROUND, KHEIGHTS);
    vec4 colour = texture(uColour, uv);
    // Cut out as the leaves are: sharpened to a pixel, the threshold dithered.
    float a = colour.a * (1.0 + 0.2 * max(textureQueryLod(uColour, uv).x, 0.0));
    a = (a - 0.5) / max(fwidth(a), 1e-4) + 0.5;
    if (a < 0.3 + 0.4 * dither(gl_FragCoord.xy)) discard;
    vec4 stored = texture(uNormal, uv);
    float k = 1.0 / max(colour.a, 1e-3);
    vec3 albedo = colour.rgb * k;
    vec3 nm = normalize(stored.rgb * k * 2.0 - 1.0);
    float flags = stored.a * k;
    float leaf = step(0.62, flags), open = clamp((flags - 0.5 * leaf) * 2.0, 0.3, 1.0);
    float c = cos(vHeading), s = sin(vHeading);
    vec3 n = normalize(uAxes * vec3(nm.x * c + nm.z * s, nm.y, -nm.x * s + nm.z * c));
    vec3 view = normalize(-vRel);
    float sun = cityShadow(vLocal);
    albedo *= mix(vec3(1.0), uFoliage, leaf);
    float grey = dot(uSky, vec3(0.3, 0.5, 0.2));
    float upward = 0.5 + 0.5 * dot(n, uAxesUp);
    vec3 ambient = (mix(vec3(grey), uSky, 0.45) * (0.22 + 0.30 * upward) + vec3(0.10, 0.09, 0.08) * grey * (1.0 - upward)) * open;
    float facing = dot(n, uSunDir);
    // The crown shades itself, the more towards its foot (the mesh near by takes that from the sun's
    // shadow maps).
    vec3 direct = uSunColor * sun * mix(max(facing, 0.0), max(facing * 0.75 + 0.25, 0.0), leaf) * mix(0.45, 1.0, open);
    vec3 col = albedo * (direct + ambient + 0.02);
    col += leaf * albedo * vec3(0.9, 1.0, 0.6) * uSunColor * sun * max(-facing, 0.0) * 0.55 * pow(max(dot(-view, uSunDir), 0.0), 2.0);
    col += uSunColor * sun * pow(max(dot(n, normalize(uSunDir + view)), 0.0), 40.0) * mix(0.03, 0.06, leaf);
    oCol = vec4(haze(col, length(vRel)), 1.0);
})";

std::string withSizes(const char* src) {
    return "#define KAROUND " + std::to_string(kAround) + ".0\n#define KHEIGHTS " + std::to_string(kHeights) + ".0\n#define KTILE " + std::to_string(kTile) +
           ".0\n" + src;
}

dvec3 viewDirection(int around, int height) {
    const double a = (around + 0.0) / kAround * 2.0 * kPi, e = kRowHeights[height];
    return {std::cos(e) * std::sin(a), std::sin(e), std::cos(e) * std::cos(a)};
}

}  // namespace

TreeImpostors::TreeImpostors() {
    bakeProgram_ = makeProgram("tree impostor bake", kBakeVs, kBakeFs);
    const std::string vs = std::string("#version 450 core\n") + kSitePlacementGlsl + withSizes(kDrawVs);
    const std::string fs = std::string("#version 450 core\n") + kSitePlacementGlsl + kSiteLightingGlsl + kSunShadowGlsl + kCityShadowGlsl + withSizes(kDrawFs);
    drawProgram_ = makeProgram("tree impostors", vs.c_str(), fs.c_str());
    noise_ = makeNoiseTexture3D();
    const float corners[8] = {-1, -1, 1, -1, -1, 1, 1, 1};
    GLuint vbo = 0;
    glGenVertexArrays(1, &quadVao_);
    glGenBuffers(1, &vbo);
    glGenBuffers(1, &instanceVbo_);
    glBindVertexArray(quadVao_);
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof corners, corners, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, nullptr);
    glBindBuffer(GL_ARRAY_BUFFER, instanceVbo_);
    for (GLuint i = 0; i < 2; ++i) {
        glEnableVertexAttribArray(1 + i);
        glVertexAttribPointer(1 + i, 4, GL_FLOAT, GL_FALSE, 8 * sizeof(float), reinterpret_cast<void*>(size_t(i) * 4 * sizeof(float)));
        glVertexAttribDivisor(1 + i, 1);
    }
    glBindVertexArray(0);
    glDeleteBuffers(1, &vbo);   // kept alive by the vertex array
}

TreeImpostors::~TreeImpostors() {
    for (Baked& b : baked_) {
        glDeleteTextures(1, &b.colour);
        glDeleteTextures(1, &b.normal);
    }
    glDeleteFramebuffers(1, &fbo_);
    glDeleteRenderbuffers(1, &depth_);
    glDeleteBuffers(1, &instanceVbo_);
    glDeleteVertexArrays(1, &quadVao_);
    glDeleteTextures(1, &noise_);
    glDeleteProgram(bakeProgram_);
    glDeleteProgram(drawProgram_);
}

int TreeImpostors::bake(GLuint vao, GLuint instances, const std::vector<Part>& parts, const float lo[3], const float hi[3], int kind) {
    Baked b;
    b.kind = kind;
    for (int i = 0; i < 3; ++i) b.centre[i] = 0.5f * (lo[i] + hi[i]);
    b.height = std::max(hi[1] - std::min(lo[1], 0.0f), 0.1f);
    const float hx = 0.5f * (hi[0] - lo[0]), hy = 0.5f * (hi[1] - lo[1]), hz = 0.5f * (hi[2] - lo[2]);
    b.radius = std::max(std::sqrt(hx * hx + hy * hy + hz * hz), 0.1f);
    const int w = kAround * kTile, h = kHeights * kTile;
    const int levels = 1 + int(std::log2(double(kTile)));
    auto picture = [&](GLenum format) {
        GLuint t = 0;
        glGenTextures(1, &t);
        glBindTexture(GL_TEXTURE_2D, t);
        glTexStorage2D(GL_TEXTURE_2D, levels, format, w, h);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        return t;
    };
    b.colour = picture(GL_SRGB8_ALPHA8);
    b.normal = picture(GL_RGBA8);
    if (!fbo_) {
        glGenFramebuffers(1, &fbo_);
        glGenRenderbuffers(1, &depth_);
        glBindRenderbuffer(GL_RENDERBUFFER, depth_);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, w, h);
    }
    // What is changed here is put back afterwards.
    GLint framebuffer = 0, readFramebuffer = 0, viewport[4] = {0, 0, 0, 0}, depthFunc = GL_LESS, program = 0;
    GLboolean depthMask = GL_TRUE;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &framebuffer);
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &readFramebuffer);
    glGetIntegerv(GL_VIEWPORT, viewport);
    glGetIntegerv(GL_DEPTH_FUNC, &depthFunc);
    glGetIntegerv(GL_CURRENT_PROGRAM, &program);
    glGetBooleanv(GL_DEPTH_WRITEMASK, &depthMask);
    const GLboolean depthTest = glIsEnabled(GL_DEPTH_TEST), blend = glIsEnabled(GL_BLEND), cull = glIsEnabled(GL_CULL_FACE),
                    scissor = glIsEnabled(GL_SCISSOR_TEST), srgb = glIsEnabled(GL_FRAMEBUFFER_SRGB);

    glBindFramebuffer(GL_FRAMEBUFFER, fbo_);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, b.colour, 0);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, GL_TEXTURE_2D, b.normal, 0);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, depth_);
    const GLenum targets[2] = {GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1};
    glDrawBuffers(2, targets);
    glEnable(GL_FRAMEBUFFER_SRGB);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    glDisable(GL_SCISSOR_TEST);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    glDepthMask(GL_TRUE);
    glViewport(0, 0, w, h);
    const float clearColour[4] = {0, 0, 0, 0};
    glClearBufferfv(GL_COLOR, 0, clearColour);
    glClearBufferfv(GL_COLOR, 1, clearColour);
    const float far = 1.0f;
    glClearBufferfv(GL_DEPTH, 0, &far);

    glUseProgram(bakeProgram_);
    glUniform3f(glGetUniformLocation(bakeProgram_, "uCentre"), b.centre[0], b.centre[1], b.centre[2]);
    setFloat(bakeProgram_, "uRadius", b.radius);
    setFloat(bakeProgram_, "uHeight", b.height);
    setFloat(bakeProgram_, "uKind", float(kind));
    setInt(bakeProgram_, "uPicture", 0);
    const float one[8] = {0, 0, 0, 0, 1, 0, 0, 0};
    glBindBuffer(GL_ARRAY_BUFFER, instances);
    glBufferData(GL_ARRAY_BUFFER, sizeof one, one, GL_STREAM_DRAW);
    glBindVertexArray(vao);
    glActiveTexture(GL_TEXTURE0);
    for (int row = 0; row < kHeights; ++row)
        for (int column = 0; column < kAround; ++column) {
            const dvec3 dir = viewDirection(column, row);
            const dvec3 right = normalize(cross(dvec3(0, 1, 0), dir)), up = cross(dir, right);
            setVec3(bakeProgram_, "uDir", dir);
            setVec3(bakeProgram_, "uRight", right);
            setVec3(bakeProgram_, "uUp", up);
            glViewport(column * kTile, row * kTile, kTile, kTile);
            for (const Part& p : parts) {
                if (p.count == 0) continue;
                setFloat(bakeProgram_, "uLeaf", p.leaf ? 1.0 : 0.0);
                glBindTexture(GL_TEXTURE_2D, p.picture);
                glDrawElementsInstancedBaseVertexBaseInstance(GL_TRIANGLES, p.count, GL_UNSIGNED_INT, reinterpret_cast<void*>(p.firstIndex * 4), 1, p.baseVertex, 0);
            }
        }
    glBindVertexArray(0);
    for (GLuint t : {b.colour, b.normal}) {
        glBindTexture(GL_TEXTURE_2D, t);
        glGenerateMipmap(GL_TEXTURE_2D);
    }
    glBindTexture(GL_TEXTURE_2D, 0);

    const GLenum single = GL_COLOR_ATTACHMENT0;
    glDrawBuffers(1, &single);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, GLuint(framebuffer));
    glBindFramebuffer(GL_READ_FRAMEBUFFER, GLuint(readFramebuffer));
    glViewport(viewport[0], viewport[1], viewport[2], viewport[3]);
    glDepthFunc(GLenum(depthFunc));
    glDepthMask(depthMask);
    if (!depthTest) glDisable(GL_DEPTH_TEST);
    if (blend) glEnable(GL_BLEND);
    if (cull) glEnable(GL_CULL_FACE);
    if (scissor) glEnable(GL_SCISSOR_TEST);
    if (!srgb) glDisable(GL_FRAMEBUFFER_SRGB);
    glUseProgram(GLuint(program));
    baked_.push_back(b);
    return int(baked_.size()) - 1;
}

void TreeImpostors::draw(int id, const SiteView& view, const std::vector<float>& instances, const float foliage[3]) {
    if (id < 0 || id >= int(baked_.size()) || instances.empty()) return;
    const Baked& b = baked_[size_t(id)];
    setSiteCommon(drawProgram_, view, noise_);
    glUniform3f(glGetUniformLocation(drawProgram_, "uCentre"), b.centre[0], b.centre[1], b.centre[2]);
    setFloat(drawProgram_, "uRadius", b.radius);
    glUniform4f(glGetUniformLocation(drawProgram_, "uRows"), kRowHeights[0], kRowHeights[1], kRowHeights[2], kRowHeights[3]);
    glUniform3f(glGetUniformLocation(drawProgram_, "uFoliage"), foliage[0], foliage[1], foliage[2]);
    setInt(drawProgram_, "uColour", 1);
    setInt(drawProgram_, "uNormal", 2);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, b.colour);
    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D, b.normal);
    glBindBuffer(GL_ARRAY_BUFFER, instanceVbo_);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(instances.size() * sizeof(float)), instances.data(), GL_STREAM_DRAW);
    glBindVertexArray(quadVao_);
    glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, GLsizei(instances.size() / 8));
    glBindVertexArray(0);
    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D, 0);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, 0);
    glActiveTexture(GL_TEXTURE0);
}

}  // namespace wx
