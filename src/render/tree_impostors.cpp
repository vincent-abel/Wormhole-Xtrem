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
constexpr int kCardRows = 4;  // rows a card is cut in

// The views are drawn with the eye far along `uDir` (model axes), looking back at the middle of the
// bounds, without perspective: the picture's x along uRight, y along uUp, the nearer the less deep.
const char* kBakeVs = R"(#version 450 core
layout(location=0) in vec3 aPos; layout(location=1) in vec4 aNormal; layout(location=2) in vec2 aUv;
uniform vec3 uRight, uUp, uDir, uCentre;
uniform float uRadius, uHeight;
out vec3 vNormal; out vec2 vUv; out float vUp, vNear;
void main() {
    vec3 q = aPos - uCentre;
    vNormal = aNormal.xyz;
    vUv = aUv;
    vUp = clamp(aPos.y / uHeight, 0.0, 1.0);
    vNear = 0.5 + 0.5 * dot(q, uDir) / uRadius;
    gl_Position = vec4(dot(q, uRight) / uRadius, dot(q, uUp) / uRadius, 0.5 - 0.5 * dot(q, uDir) / uRadius, 1.0);
})";
// Its colours (as the picture gives them, before the world's shade of the leaves), its normals (in the
// model's axes) with how open to the sky it is there and whether it is a leaf, and how far before or
// behind the middle of the bounds it is (0 a radius behind, 1 a radius before).
const char* kBakeFs = R"(#version 450 core
in vec3 vNormal; in vec2 vUv; in float vUp, vNear;
uniform sampler2D uPicture;
uniform vec3 uDir;
uniform float uLeaf, uKind;
layout(location=0) out vec4 oColour;
layout(location=1) out vec4 oNormal;
layout(location=2) out vec4 oNear;
void main() {
    vec4 tex = texture(uPicture, vUv);
    if (uLeaf > 0.5 && tex.a * (1.0 + 0.32 * max(textureQueryLod(uPicture, vUv).x, 0.0)) < 0.38) discard;
    vec3 n = normalize(vNormal);
    // The site's axes (east, up, north) are turned the other way round from the views', so what faces the
    // eye here is wound the other way from the picture of the site: a face seen from the front here is
    // seen from the back there, and its normal is turned as the props' shader turns it.
    if (gl_FrontFacing) n = -n;
    if (uLeaf > 0.5 && dot(n, uDir) < 0.0) n = -n;   // a leaf is lit on the side that is seen
    float open = uKind < 0.5 ? mix(0.42, 1.0, pow(vUp, 0.8)) : mix(0.55, 1.0, vUp);
    oColour = vec4(tex.rgb, 1.0);
    oNormal = vec4(n * 0.5 + 0.5, 0.5 * open + 0.5 * uLeaf);
    oNear = vec4(clamp(vNear, 0.0, 1.0), 0.0, 0.0, 1.0);
})";

// A far tree: a card at the middle of its bounds facing the eye, showing the views nearest the eye's
// direction blended by how near each is. It bends in the wind as the tree's mesh does (more towards its
// top, so the card is cut in rows), and each pixel is lit and shadowed where the leaf or the bark it
// shows stands in the tree, as the mesh would be.
const char* kDrawVs = R"(
layout(location=0) in vec2 aCorner;   // -1 .. 1
layout(location=1) in vec4 aWhere;    // x, height, z, heading
layout(location=2) in vec4 aLook;     // scale, seed, sway, how much of the card is shown (the far forest: its share of groves)
layout(location=3) in vec4 aDrawn0;   // the far forest: how much higher than its foot the ground is drawn,
layout(location=4) in vec4 aDrawn1;   // at each level of detail (metres)
uniform vec3 uCentre;                 // of the model's bounds, metres
uniform float uRadius, uHeight, uTime;
uniform vec4 uRows;                   // the heights of the eye of the rows of views
uniform vec2 uWind;                   // where the wind blows, in the site's (x, z)
out vec3 vLocal; out vec3 vRel; out vec2 vCorner; out float vUp;
flat out float vAround, vRow, vRowT, vHeading, vTurned, vScale, vSeed, vElev;
flat out vec3 vToEye;
void main() {
    vec4 where = aWhere;
    float turned = aLook.w;
    if (uFar > 0.5) {
        // A tree of the far forest: as much of it as its distance asks for, on the ground as it is drawn there.
        float distM = length(placed(aWhere.xyz)) * 1000.0;
        turned = farShown(distM, aLook.w);
        where.y += farLift(aDrawn0, aDrawn1, distM);
        if (turned <= 0.0) {
            gl_Position = vec4(2.0, 2.0, 2.0, 1.0);   // out of sight: nothing is drawn
            return;
        }
    }
    float s = aLook.x, c = cos(where.w), sn = sin(where.w);
    float t = uTime, seed = aLook.y;
    vec3 m = uCentre * s;
    vec3 centre = vec3(where.x + m.x * c + m.z * sn, where.y + m.y, where.z - m.x * sn + m.z * c);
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
    // Subtle per-tree organic crown fullness & aspect variation, plus top-down canopy broadening from
    // elevated flight altitudes so distant forests read as cohesive wooded groves rather than dots.
    float topDown = smoothstep(0.28, 1.15, up);
    float wVar = (0.90 + 0.28 * fract(seed * 19.7)) * (1.0 + 0.24 * topDown);
    float hVar = (0.92 + 0.20 * fract(seed * 37.3)) * (1.0 + 0.12 * topDown);
    vec3 local = centre + (right * (aCorner.x * wVar) + cardUp * (aCorner.y * hVar)) * (uRadius * s);
    // The wind, as on the mesh (the props' shader): a steady push with gusts, and a slow swaying.
    float gust = 0.6 + 0.4 * sin(t * 0.31 + where.x * 0.02 + seed * 3.0) * sin(t * 0.17 + where.z * 0.03);
    float h = clamp((local.y - where.y) / (uHeight * s), 0.0, 1.0);
    float sway = aLook.z * uHeight * s * 0.014 * h * h * gust * (0.75 + 0.25 * sin(t * 1.3 + seed * 9.0));
    local.xz += uWind * sway + vec2(-uWind.y, uWind.x) * sway * 0.3 * sin(t * 0.9 + seed * 5.0);
    vLocal = local;
    vRel = placed(local);
    vCorner = aCorner;
    vUp = h;
    vHeading = where.w;
    vTurned = turned;
    vScale = s;
    vSeed = seed;
    vElev = up;
    vToEye = toEye;
    gl_Position = uViewProj * vec4(vRel, 1.0);
})";
const char* kDrawFs = R"(
in vec3 vLocal; in vec3 vRel; in vec2 vCorner; in float vUp;
flat in float vAround, vRow, vRowT, vHeading, vTurned, vScale, vSeed, vElev;
flat in vec3 vToEye;
uniform sampler2D uColour, uNormal, uNear;
uniform vec3 uFoliage;
uniform float uRadius, uSize;
uniform float uShadeFrom;             // in the tree's sizes: past this the crown shades itself (see below)
uniform float uShadowedM;             // the wild trees cast their shadows on the sun's maps this far round the eye
uniform vec2 uDitherShift;            // moves the dither from one frame to the next, when the frames are blended
out vec4 oCol;
float dither(vec2 at) { return fract(52.9829189 * fract(dot(at, vec2(0.06711056, 0.00583715)))); }
vec4 colour = vec4(0.0), stored = vec4(0.0);
float before = 0.0;
void take(float column, float row, vec2 inTile, float w) {
    vec2 uv = (vec2(column, row) + inTile) / vec2(KAROUND, KHEIGHTS);
    colour += texture(uColour, uv) * w;
    stored += texture(uNormal, uv) * w;
    before += texture(uNear, uv).r * w;
}
void main() {
    vec2 at = gl_FragCoord.xy + uDitherShift;
    // Shown where the mesh it takes over from is not (see the props' shader).
    if (dither(at + 17.0) >= vTurned) discard;
    vec2 inTile = clamp(vCorner * 0.5 + 0.5, vec2(1.0 / KTILE), vec2(1.0 - 1.0 / KTILE));
    // The (premultiplied) views on either side of the eye's direction, and of its height, blended.
    float c0 = floor(vAround), c1 = mod(c0 + 1.0, KAROUND), wc = fract(vAround);
    float r1 = min(vRow + 1.0, KHEIGHTS - 1.0), wr = vRowT;
    if ((1.0 - wc) * (1.0 - wr) > 0.002) take(c0, vRow, inTile, (1.0 - wc) * (1.0 - wr));
    if (wc * (1.0 - wr) > 0.002) take(c1, vRow, inTile, wc * (1.0 - wr));
    if ((1.0 - wc) * wr > 0.002) take(c0, r1, inTile, (1.0 - wc) * wr);
    if (wc * wr > 0.002) take(c1, r1, inTile, wc * wr);
    // Preserve full, organic layered canopy silhouettes at distance and high viewing angles instead of
    // letting mipmap alpha erosion reduce distant trees to skinny matchstick pins.
    vec2 uv0 = (vec2(c0, vRow) + inTile) / vec2(KAROUND, KHEIGHTS);
    float lod = max(textureQueryLod(uColour, uv0).x, 0.0), loose = smoothstep(0.9, 2.8, lod);
    float distKm = length(vRel), d = distKm * 1000.0;
    float farCrown = max(smoothstep(0.7, 2.4, lod), smoothstep(0.32, 1.05, vElev) * smoothstep(60.0, 220.0, d));
    // Multi-lobed asymmetrical organic crown envelope for far/elevated views.
    float ang = atan(vCorner.y - 0.12, vCorner.x);
    float lobe = 0.78 + 0.17 * sin(ang * 3.0 + vSeed * 19.0) + 0.11 * cos(ang * 5.0 - vSeed * 31.0);
    float crownNoise = rich(vec3(vCorner * 2.6 + vec2(vSeed * 11.3, vSeed * 7.1), vHeading * 0.35));
    vec2 cq = (vCorner - vec2((fract(vSeed * 23.1) - 0.5) * 0.14, 0.14)) / (vec2(0.62, 0.58) * lobe);
    float lobeMask = (1.0 - smoothstep(0.50, 1.02, length(cq) - 0.24 * (crownNoise - 0.5))) * smoothstep(-0.46, -0.08, vCorner.y);
    float cov = clamp(colour.a * (1.0 + 0.42 * min(lod, 4.0)), 0.0, 1.0);
    float filledCov = max(cov, lobeMask * farCrown * 0.88);
    float a = filledCov;
    a = (a - 0.46) / max(fwidth(a), 1e-4) + 0.5;
    float threshold = dither(at);
    if (mix(a, filledCov, loose) < mix(0.28 + 0.44 * threshold, 0.22 + 0.50 * threshold, loose)) discard;
    float bakedWeight = smoothstep(0.06, 0.26, colour.a);
    float k = 1.0 / max(colour.a, 1e-3);
    vec3 bakedAlbedo = colour.rgb * k;
    vec3 nm = colour.a > 0.04 ? normalize(stored.rgb * k * 2.0 - 1.0) : vec3(0.0, 1.0, 0.0);
    float flags = colour.a > 0.04 ? stored.a * k : 0.85;
    // Smooth leaf classification prevents distant mipmaps from snapping to untinted gray/tan bark.
    float leaf = smoothstep(0.40, 0.68, flags);
    leaf = max(leaf, farCrown * smoothstep(-0.40, -0.05, vCorner.y) * 0.88);
    float open = clamp((flags - 0.5 * step(0.62, flags)) * 2.0, 0.35, 1.0);
    open = mix(open, clamp(0.48 + 0.52 * (vCorner.y * 0.5 + 0.5) + 0.15 * (crownNoise - 0.5), 0.38, 1.0), (1.0 - bakedWeight) * 0.85);
    float c = cos(vHeading), s = sin(vHeading);
    vec3 n = normalize(uAxes * vec3(nm.x * c + nm.z * s, nm.y, -nm.x * s + nm.z * c));
    vec3 view = normalize(-vRel);
    // Lit on the side that is seen, as the mesh's shader turns it: its back faces and its leaves alike
    // are turned towards the eye, so that a low sun lights the card as it lights the mesh.
    if (dot(n, view) < 0.0) n = -n;
    // Blend towards a soft domed canopy normal at distance for sculptural top-down hemisphere lighting.
    vec3 domeN = normalize(uAxesUp * 0.84 + uAxes * vec3(vCorner.x * 0.40, 0.25, -vCorner.y * 0.16));
    vec3 litN = normalize(mix(n, domeN, max(0.42 * farCrown, 1.0 - bakedWeight)));
    // Where that leaf stands: before or behind the card, along the way to the eye. Read on the sun's
    // maps there, the crown shades itself as the mesh's does.
    vec3 inTree = vLocal + vToEye * (before * k * 2.0 - 1.0) * uRadius * vScale;
    float sun = cityShadow(inTree);
    // Sample the tree's own coarse mipmap so organic crown lobes match the model's exact foliage albedo.
    vec4 crownAvg = textureLod(uColour, (vec2(c0, vRow) + vec2(0.5, 0.56)) / vec2(KAROUND, KHEIGHTS), 4.5);
    vec3 synthLeaf = (crownAvg.a > 0.05 ? crownAvg.rgb / crownAvg.a : vec3(0.20, 0.28, 0.16)) * (0.82 + 0.36 * crownNoise);
    vec3 albedo = mix(synthLeaf, bakedAlbedo, bakedWeight);
    albedo *= mix(vec3(1.0), uFoliage, leaf);
    // Subtle per-tree hue & value variety so wooded groves look lush and organic, never uniform dots.
    vec3 treeTint = mix(vec3(0.84, 0.96, 0.86), vec3(1.12, 1.06, 0.84), fract(vSeed * 13.7));
    albedo *= mix(vec3(1.0), treeTint, leaf);
    // Crisp trunk-to-ground contact AO near the foot on near/mid impostors.
    float groundAO = mix(mix(0.32, 1.0, smoothstep(0.0, 0.16, vUp)), 1.0, farCrown);
    open *= groundAO;
    vec3 ambient = skyAmbient(litN, open);
    // Moonlight + nocturnal hemisphere fill (multiplied by albedo) so night forests read as wooded groves, not black or glowing dots.
    vec3 moon = uNight * vec3(0.026, 0.038, 0.060) * (0.50 + 0.50 * max(dot(litN, -uSunDir), 0.0)) * mix(0.70, 1.0, open);
    float facing = dot(litN, uSunDir);
    // Where the maps hold no shadow of the trees, and the mesh is long gone, the crown shades itself the
    // more towards its foot and its inside, by how open it is there.
    float mapped = uSunShadowReach.w > 0.5 ? 1.0 - smoothstep(0.85 * uShadowedM, uShadowedM, d) : 0.0;
    float shade = smoothstep(uShadeFrom, 2.0 * uShadeFrom, d / (uSize * vScale)) * (1.0 - mapped);
    vec3 direct = uSunColor * sun * mix(max(facing, 0.0), max(facing * 0.72 + 0.28, 0.0), leaf) * mix(1.0, mix(0.62, 1.0, open), shade) * mix(0.55, 1.0, groundAO);
    vec3 col = albedo * (direct + ambient + moon + 0.024);
    // Backlit leaf translucency + subtle sunlit crown scatter.
    float backLit = pow(max(dot(-view, uSunDir), 0.0), 2.5) * (0.35 + 0.65 * max(-facing, 0.0));
    col += leaf * albedo * vec3(0.88, 1.0, 0.55) * uSunColor * sun * (0.52 * backLit + 0.14 * max(facing, 0.0) * open);
    col += uSunColor * sun * pow(max(dot(litN, normalize(uSunDir + view)), 0.0), 36.0) * mix(0.03, 0.06, leaf);
    // Match terrain aerial-perspective haze seamlessly into the horizon distance.
    oCol = vec4(haze(col, distKm), 1.0);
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
    const std::string vs = std::string("#version 450 core\n") + kSitePlacementGlsl + kFarForestGlsl + withSizes(kDrawVs);
    const std::string fs = std::string("#version 450 core\n") + kSitePlacementGlsl + kSiteLightingGlsl + kSunShadowGlsl + kCityShadowGlsl + withSizes(kDrawFs);
    drawProgram_ = makeProgram("tree impostors", vs.c_str(), fs.c_str());
    noise_ = makeNoiseTexture3D();
    // The card in rows, so that it bends in the wind as a tree does: more towards its top.
    float corners[4 * kCardRows + 4];
    for (int r = 0; r <= kCardRows; ++r) {
        const float y = -1.0f + 2.0f * float(r) / kCardRows;
        corners[4 * r] = -1;
        corners[4 * r + 1] = y;
        corners[4 * r + 2] = 1;
        corners[4 * r + 3] = y;
    }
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
    // The same quad, with the far forest's trees.
    glGenVertexArrays(1, &farVao_);
    glGenBuffers(1, &farVbo_);
    glBindVertexArray(farVao_);
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, nullptr);
    glBindBuffer(GL_ARRAY_BUFFER, farVbo_);
    for (GLuint i = 0; i < 4; ++i) {
        glEnableVertexAttribArray(1 + i);
        glVertexAttribPointer(1 + i, 4, GL_FLOAT, GL_FALSE, 16 * sizeof(float), reinterpret_cast<void*>(size_t(i) * 4 * sizeof(float)));
        glVertexAttribDivisor(1 + i, 1);
    }
    glBindVertexArray(0);
    glDeleteBuffers(1, &vbo);   // kept alive by the vertex arrays
}

TreeImpostors::~TreeImpostors() {
    for (Baked& b : baked_) {
        glDeleteTextures(1, &b.colour);
        glDeleteTextures(1, &b.normal);
        glDeleteTextures(1, &b.near);
    }
    glDeleteFramebuffers(1, &fbo_);
    glDeleteRenderbuffers(1, &depth_);
    glDeleteBuffers(1, &instanceVbo_);
    glDeleteVertexArrays(1, &quadVao_);
    glDeleteBuffers(1, &farVbo_);
    glDeleteVertexArrays(1, &farVao_);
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
    b.near = picture(GL_R8);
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
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT2, GL_TEXTURE_2D, b.near, 0);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, depth_);
    const GLenum targets[3] = {GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1, GL_COLOR_ATTACHMENT2};
    glDrawBuffers(3, targets);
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
    glClearBufferfv(GL_COLOR, 2, clearColour);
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
    for (GLuint t : {b.colour, b.normal, b.near}) {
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

bool TreeImpostors::use(int id, const SiteView& view, const Look& look, const WildFarReach* reach) {
    if (id < 0 || id >= int(baked_.size())) return false;
    const Baked& b = baked_[size_t(id)];
    setSiteCommon(drawProgram_, view, noise_);
    setFarReach(drawProgram_, reach);
    glUniform3f(glGetUniformLocation(drawProgram_, "uCentre"), b.centre[0], b.centre[1], b.centre[2]);
    setFloat(drawProgram_, "uRadius", b.radius);
    setFloat(drawProgram_, "uHeight", look.heightM);
    setFloat(drawProgram_, "uSize", look.sizeM);
    setFloat(drawProgram_, "uShadeFrom", look.shadeFrom);
    setFloat(drawProgram_, "uShadowedM", look.shadowedM);
    glUniform2f(glGetUniformLocation(drawProgram_, "uWind"), look.wind[0], look.wind[1]);
    glUniform2f(glGetUniformLocation(drawProgram_, "uDitherShift"), look.ditherShift[0], look.ditherShift[1]);
    glUniform4f(glGetUniformLocation(drawProgram_, "uRows"), kRowHeights[0], kRowHeights[1], kRowHeights[2], kRowHeights[3]);
    glUniform3f(glGetUniformLocation(drawProgram_, "uFoliage"), look.foliage[0], look.foliage[1], look.foliage[2]);
    setInt(drawProgram_, "uColour", 1);
    setInt(drawProgram_, "uNormal", 2);
    setInt(drawProgram_, "uNear", 3);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, b.colour);
    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D, b.normal);
    glActiveTexture(GL_TEXTURE3);
    glBindTexture(GL_TEXTURE_2D, b.near);
    return true;
}

namespace {
void unbindViews() {
    glBindVertexArray(0);
    for (GLenum unit : {GL_TEXTURE3, GL_TEXTURE2, GL_TEXTURE1}) {
        glActiveTexture(unit);
        glBindTexture(GL_TEXTURE_2D, 0);
    }
    glActiveTexture(GL_TEXTURE0);
}
}  // namespace

void TreeImpostors::draw(int id, const SiteView& view, const std::vector<float>& instances, const Look& look) {
    if (instances.empty() || !use(id, view, look, nullptr)) return;
    glBindBuffer(GL_ARRAY_BUFFER, instanceVbo_);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(instances.size() * sizeof(float)), instances.data(), GL_STREAM_DRAW);
    glBindVertexArray(quadVao_);
    glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 2 * (kCardRows + 1), GLsizei(instances.size() / 8));
    unbindViews();
}

void TreeImpostors::setFar(const std::vector<float>& instances) {
    glBindBuffer(GL_ARRAY_BUFFER, farVbo_);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(instances.size() * sizeof(float)), instances.empty() ? nullptr : instances.data(), GL_STATIC_DRAW);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
}

void TreeImpostors::drawFar(int id, const SiteView& view, const std::vector<std::pair<int, int>>& runs, const Look& look, const WildFarReach& reach) {
    if (runs.empty() || !use(id, view, look, &reach)) return;
    glBindVertexArray(farVao_);
    for (const auto& [first, count] : runs) glDrawArraysInstancedBaseInstance(GL_TRIANGLE_STRIP, 0, 2 * (kCardRows + 1), count, GLuint(first));
    unbindViews();
}

}  // namespace wx
