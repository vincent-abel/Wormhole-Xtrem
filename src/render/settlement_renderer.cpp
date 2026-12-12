#include "render/settlement_renderer.h"

#include <cmath>
#include <string>

#include "core/hash.h"
#include "render/gl_util.h"

namespace wx {

namespace {

// Lights: points of the ground in the planet's own frame. Each glows as a soft disc a few metres
// across; from further than that it stays a pixel and a half wide and dims, so that a village far
// away is a speck and a city a patch of light.
const char* kLightVs = R"(#version 450 core
layout(location=0) in vec4 aPos;      // km from the planet's centre, in its own frame; w: brightness
layout(location=1) in vec3 aColour;
uniform mat4 uViewProj;
uniform mat3 uSpin;
uniform vec3 uCentre, uSunBody;
uniform float uPpr;
out vec3 vColour;
void main() {
    vec3 up = normalize(aPos.xyz);
    float night = 1.0 - smoothstep(-0.10, 0.06, dot(up, uSunBody));
    vec3 rel = uCentre + uSpin * aPos.xyz;
    float dist = length(rel);
    // Raised a little with the distance, above the coarse ground of the far terrain.
    rel += uSpin * up * (0.003 + dist * 0.0012);
    gl_Position = uViewProj * vec4(rel, 1.0);
    // Close by, the windows and lamps of the buildings take over.
    float b = aPos.w * night * smoothstep(1.0, 2.5, dist) * clamp(3.0 / dist, 0.05, 1.0);
    gl_PointSize = clamp(0.010 / dist * uPpr, 1.5, 5.0);
    vColour = aColour * b;
    if (b <= 0.0) gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
})";
const char* kLightFs = R"(#version 450 core
in vec3 vColour;
out vec4 oCol;
void main() {
    vec2 c = gl_PointCoord * 2.0 - 1.0;
    float f = max(0.0, 1.0 - dot(c, c));
    oCol = vec4(vColour * f * f, 1.0);
})";

// Blocks: a box from the ground to the building's height, and on the older houses a gabled roof
// along their longer side.
const char* kBlockVs = R"(#version 450 core
layout(location=0) in vec3 aPos;      // box: x, z in -1..1, y in 0..1; roof: the same, ridge at y = 1
layout(location=1) in vec3 aNormal;
layout(location=2) in vec4 aBox;      // x, z, half width, half depth (metres)
layout(location=3) in vec4 aInfo;     // height, slot, seed, 0
const int kSlots = 48;
uniform vec3 uOrigin[kSlots], uEast[kSlots], uUp[kSlots], uNorth[kSlots];
uniform mat4 uViewProj;
uniform float uPlanetR, uRoof;        // uRoof: 1 when drawing the roofs
uniform int uEra;
out vec3 vNormal, vRel;
out vec3 vLocal;                      // metres in the building: along x, height, along z
flat out float vSeed, vRoof, vHeight;
void main() {
    int s = int(aInfo.y);
    float h = aInfo.x, hw = aBox.z, hd = aBox.w;
    vec3 p = aPos, n = aNormal;
    float roofH = 0.0;
    if (uRoof > 0.5) {
        bool pitched = uEra <= 2 || (uEra == 3 && h < 16.0);
        roofH = pitched ? min(hw, hd) * (uEra == 1 ? 1.1 : 0.75) : 0.0;
        // The ridge runs along the longer side.
        if (hd > hw) { p = vec3(p.z, p.y, p.x); n = vec3(n.z, n.y, n.x); }
        p.xz *= 1.08;
    }
    vec3 m = vec3(aBox.x + p.x * hw, uRoof > 0.5 ? h + p.y * roofH : mix(-3.0, h, p.y), aBox.y + p.z * hd);
    m.y -= (m.x * m.x + m.z * m.z) / (2.0 * uPlanetR);
    vRel = uOrigin[s] + (uEast[s] * m.x + uUp[s] * m.y + uNorth[s] * m.z) * 0.001;
    vNormal = uEast[s] * n.x + uUp[s] * n.y + uNorth[s] * n.z;
    vLocal = vec3(p.x * hw, m.y, p.z * hd);
    vSeed = aInfo.z;
    vRoof = uRoof;
    vHeight = h;
    gl_Position = uViewProj * vec4(vRel, 1.0);
    if (uRoof > 0.5 && roofH <= 0.0) gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
})";
const char* kBlockFs = R"(#version 450 core
in vec3 vNormal, vRel, vLocal;
flat in float vSeed, vRoof, vHeight;
uniform vec3 uSunDir, uSunColor, uSky;
uniform int uEra, uRuins;
uniform float uNight;
out vec4 oCol;
float hash(vec2 p) { return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453); }
void main() {
    vec3 n = normalize(vNormal);
    float k = fract(vSeed * 7.31);
    vec3 wall, roof;
    if (uEra == 1) { wall = mix(vec3(0.36, 0.27, 0.18), vec3(0.48, 0.38, 0.26), k); roof = mix(vec3(0.52, 0.43, 0.24), vec3(0.62, 0.52, 0.30), k); }
    else if (uEra == 2) { wall = mix(vec3(0.74, 0.68, 0.56), vec3(0.82, 0.78, 0.70), k); roof = k < 0.6 ? vec3(0.56, 0.24, 0.15) : vec3(0.30, 0.31, 0.35); }
    else if (uEra == 3) { wall = mix(vec3(0.46, 0.25, 0.18), vec3(0.55, 0.52, 0.48), step(0.6, k)); roof = vec3(0.24, 0.24, 0.26); }
    else { wall = mix(vec3(0.82, 0.85, 0.90), vec3(0.62, 0.70, 0.78), step(0.7, k)); roof = vec3(0.70, 0.74, 0.80); }
    if (uRuins == 1) { wall *= 0.62; roof *= 0.55; }
    bool top = vRoof > 0.5 || n.y > 0.5;
    // Rows of windows on the walls, a few of them lit at night.
    float glow = 0.0;
    if (!top && uRuins == 0 && uEra >= 2) {
        float along = abs(n.x) > abs(n.z) ? vLocal.z : vLocal.x;
        vec2 cell = vec2(floor(along / 3.6), floor(vLocal.y / 3.4));
        vec2 f = vec2(fract(along / 3.6), fract(vLocal.y / 3.4));
        float pane = step(0.3, f.x) * step(f.x, 0.7) * step(0.35, f.y) * step(f.y, 0.75) * step(1.0, vLocal.y);
        wall *= 1.0 - 0.35 * pane;
        glow = pane * step(hash(cell + vSeed * 13.0), uEra == 2 ? 0.35 : 0.55) * uNight;
    }
    vec3 albedo = top ? roof : wall;
    float grey = dot(uSky, vec3(0.3, 0.5, 0.2));
    vec3 ambient = mix(vec3(grey), uSky, 0.45) * (0.25 + 0.25 * n.y) + 0.02;
    vec3 col = albedo * (max(dot(n, uSunDir), 0.0) * uSunColor + ambient);
    vec3 lamp = uEra == 4 ? vec3(0.75, 0.88, 1.0) : vec3(1.0, 0.68, 0.34);
    col += lamp * glow * 1.4;
    float dist = length(vRel);
    float veil = 1.0 - exp(-max(dist - 0.3, 0.0) / 28.0);
    col = mix(col, uSky * 1.1, veil * 0.8);
    oCol = vec4(col, 1.0);
})";

// The ground of a settlement: beaten earth or paving where it is built, and round it fields in
// parcels of their own colours, cut by hedges, fading out at a ragged edge. Raised a little with the
// distance above the coarse ground of the far terrain; it gives way to the grass close by, whose
// relief it does not follow.
const char* kPatchVs = R"(#version 450 core
layout(location=0) in vec4 aPos;      // slot, x, y, z (metres)
layout(location=1) in vec2 aEdge;     // edge, core
const int kSlots = 48;
uniform vec3 uOrigin[kSlots], uEast[kSlots], uUp[kSlots], uNorth[kSlots];
uniform mat4 uViewProj;
out vec3 vRel;
out vec2 vSite;
out float vEdge;
flat out float vCore;
flat out int vSlot;
void main() {
    int s = int(aPos.x);
    float lift = 0.6 + length(uOrigin[s]) * 1.5;
    vec3 m = vec3(aPos.y, aPos.z + lift, aPos.w);
    vRel = uOrigin[s] + (uEast[s] * m.x + uUp[s] * m.y + uNorth[s] * m.z) * 0.001;
    vSite = m.xz;
    vEdge = aEdge.x;
    vCore = aEdge.y;
    vSlot = s;
    gl_Position = uViewProj * vec4(vRel, 1.0);
})";
const char* kPatchFs = R"(#version 450 core
in vec3 vRel;
in vec2 vSite;
in float vEdge;
flat in float vCore;
flat in int vSlot;
uniform vec3 uSunDir, uSunColor, uSky, uUp0;
uniform int uEra, uFields;
out vec4 oCol;
float hash(vec2 p) { return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453); }
void main() {
    float dist = length(vRel);
    float alpha;
    vec3 ground;
    float core = abs(vCore);
    if (vEdge < core) {
        if (vCore < 0.0) discard;          // drawn in full by the settlement's own renderer
        ground = uEra == 1 ? vec3(0.40, 0.31, 0.21) : uEra == 2 ? vec3(0.50, 0.44, 0.36) : uEra == 3 ? vec3(0.36, 0.35, 0.34) : vec3(0.62, 0.64, 0.68);
        alpha = 0.85 * (1.0 - smoothstep(0.75, 1.0, vEdge / core));
    } else {
        if (uFields == 0) discard;
        // Parcels on a grid turned by the settlement's own angle, each sown with something.
        float turn = float(vSlot) * 1.7;
        vec2 q = mat2(cos(turn), sin(turn), -sin(turn), cos(turn)) * vSite;
        vec2 size = uEra == 1 ? vec2(40.0, 28.0) : vec2(90.0, 45.0);
        vec2 cell = floor(q / size), f = fract(q / size);
        float h = hash(cell + float(vSlot) * 0.37);
        vec3 crop = h < 0.30 ? vec3(0.70, 0.60, 0.30) : h < 0.55 ? vec3(0.30, 0.45, 0.16) : h < 0.75 ? vec3(0.42, 0.31, 0.20) : vec3(0.52, 0.55, 0.26);
        if (uEra == 4) crop = h < 0.5 ? vec3(0.22, 0.42, 0.20) : h < 0.8 ? vec3(0.30, 0.50, 0.24) : vec3(0.12, 0.16, 0.24);
        // Furrows across the parcel, and a hedge or a track round it.
        crop *= 0.9 + 0.1 * sin(q.x * 1.7 + h * 9.0);
        float rim = min(min(f.x, 1.0 - f.x) * size.x, min(f.y, 1.0 - f.y) * size.y);
        crop = mix(vec3(0.16, 0.24, 0.10), crop, smoothstep(0.8, 2.0, rim));
        ground = crop;
        // Some parcels are left to the wild, more of them further out.
        float kept = step(hash(cell * 1.31 + 4.0), 1.05 - (vEdge - core) / (1.0 - core));
        alpha = 0.8 * kept * (1.0 - smoothstep(0.75, 1.0, vEdge + hash(floor(vSite / 60.0)) * 0.15));
    }
    // Close by, the fields give way to the grass and its relief.
    alpha *= smoothstep(0.35, 0.9, dist);
    if (alpha <= 0.0) discard;
    float grey = dot(uSky, vec3(0.3, 0.5, 0.2));
    vec3 col = ground * (max(dot(uUp0, uSunDir), 0.0) * uSunColor + mix(vec3(grey), uSky, 0.45) * 0.5 + 0.02);
    col = mix(col, uSky * 1.1, (1.0 - exp(-max(dist - 0.3, 0.0) / 28.0)) * 0.8);
    oCol = vec4(col, alpha);
})";

struct BlockVertex {
    float p[3], n[3];
};

void face(std::vector<BlockVertex>& out, const float a[3], const float b[3], const float c[3], const float d[3], const float n[3]) {
    for (const float* v : {a, b, c, a, c, d}) out.push_back({{v[0], v[1], v[2]}, {n[0], n[1], n[2]}});
}

std::vector<BlockVertex> boxMesh() {
    std::vector<BlockVertex> v;
    const float c[8][3] = {{-1, 0, -1}, {1, 0, -1}, {1, 0, 1}, {-1, 0, 1}, {-1, 1, -1}, {1, 1, -1}, {1, 1, 1}, {-1, 1, 1}};
    const float px[3] = {1, 0, 0}, nx[3] = {-1, 0, 0}, pz[3] = {0, 0, 1}, nz[3] = {0, 0, -1}, py[3] = {0, 1, 0};
    face(v, c[1], c[2], c[6], c[5], px);
    face(v, c[3], c[0], c[4], c[7], nx);
    face(v, c[2], c[3], c[7], c[6], pz);
    face(v, c[0], c[1], c[5], c[4], nz);
    face(v, c[4], c[5], c[6], c[7], py);
    return v;
}

// A gabled roof: its ridge along x at the top, its two slopes down to z = -1 and z = 1.
std::vector<BlockVertex> roofMesh() {
    std::vector<BlockVertex> v;
    const float a[3] = {-1, 0, -1}, b[3] = {1, 0, -1}, c[3] = {1, 0, 1}, d[3] = {-1, 0, 1}, r0[3] = {-1, 1, 0}, r1[3] = {1, 1, 0};
    const float s = 0.7071f;
    const float south[3] = {0, s, -s}, north[3] = {0, s, s}, east[3] = {1, 0, 0}, west[3] = {-1, 0, 0};
    face(v, a, b, r1, r0, south);
    face(v, c, d, r0, r1, north);
    for (const float* p : {b, c, r1}) v.push_back({{p[0], p[1], p[2]}, {east[0], east[1], east[2]}});
    for (const float* p : {d, a, r0}) v.push_back({{p[0], p[1], p[2]}, {west[0], west[1], west[2]}});
    return v;
}

void meshVao(GLuint& vao, GLuint& vbo, const std::vector<BlockVertex>& mesh, GLuint instances) {
    glGenVertexArrays(1, &vao);
    glGenBuffers(1, &vbo);
    glBindVertexArray(vao);
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(mesh.size() * sizeof(BlockVertex)), mesh.data(), GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(BlockVertex), nullptr);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(BlockVertex), reinterpret_cast<const void*>(3 * sizeof(float)));
    glBindBuffer(GL_ARRAY_BUFFER, instances);
    for (GLuint a = 2; a <= 3; ++a) {
        glEnableVertexAttribArray(a);
        glVertexAttribPointer(a, 4, GL_FLOAT, GL_FALSE, 8 * sizeof(float), reinterpret_cast<const void*>(size_t(a - 2) * 4 * sizeof(float)));
        glVertexAttribDivisor(a, 1);
    }
    glBindVertexArray(0);
}

// How many lights a settlement shows, by its kind.
int lightsOf(const Settlement& s) {
    if (s.gate) return int(std::clamp(s.radiusM * 0.25f, 60.0f, 900.0f));
    static const int kLights[5] = {5, 14, 60, 180, 400};
    return kLights[int(s.kind)];
}

}  // namespace

SettlementRenderer::SettlementRenderer() {
    lightProgram_ = makeProgram("settlement lights", kLightVs, kLightFs);
    blockProgram_ = makeProgram("settlement blocks", kBlockVs, kBlockFs);
    glGenVertexArrays(1, &lightVao_);
    glGenBuffers(1, &lightVbo_);
    glBindVertexArray(lightVao_);
    glBindBuffer(GL_ARRAY_BUFFER, lightVbo_);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 7 * sizeof(float), nullptr);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 7 * sizeof(float), reinterpret_cast<const void*>(4 * sizeof(float)));
    glBindVertexArray(0);

    glGenBuffers(1, &instanceVbo_);
    const std::vector<BlockVertex> box = boxMesh(), roof = roofMesh();
    boxVertices_ = GLsizei(box.size());
    roofVertices_ = GLsizei(roof.size());
    meshVao(blockVao_, boxVbo_, box, instanceVbo_);
    meshVao(roofVao_, roofVbo_, roof, instanceVbo_);

    patchProgram_ = makeProgram("settlement ground", kPatchVs, kPatchFs);
    glGenVertexArrays(1, &patchVao_);
    glGenBuffers(1, &patchVbo_);
    glBindVertexArray(patchVao_);
    glBindBuffer(GL_ARRAY_BUFFER, patchVbo_);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, sizeof(PatchVertex), nullptr);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(PatchVertex), reinterpret_cast<const void*>(4 * sizeof(float)));
    glBindVertexArray(0);
}

SettlementRenderer::~SettlementRenderer() {
    for (GLuint b : {lightVbo_, boxVbo_, roofVbo_, instanceVbo_, patchVbo_}) glDeleteBuffers(1, &b);
    for (GLuint a : {lightVao_, blockVao_, roofVao_, patchVao_}) glDeleteVertexArrays(1, &a);
    glDeleteProgram(patchProgram_);
    glDeleteProgram(lightProgram_);
    glDeleteProgram(blockProgram_);
}

void SettlementRenderer::setLights(uint64_t key, const std::vector<Settlement>& list, double radiusKm, CivilizationEra era, SettlementState state) {
    lightsKey_ = key;
    std::vector<float> data;
    const bool dark = state == SettlementState::Ruins || state == SettlementState::Wild || era == CivilizationEra::None;
    if (!dark) {
        // Fires and lamps in the older eras, sodium and white light in the later ones.
        const float colours[5][3] = {{1, 1, 1}, {1.0f, 0.50f, 0.18f}, {1.0f, 0.62f, 0.28f}, {1.0f, 0.70f, 0.40f}, {0.78f, 0.88f, 1.0f}};
        const float strength[5] = {0, 1.2f, 2.0f, 4.0f, 5.0f};
        const float* rgb = colours[int(era)];
        for (const Settlement& s : list) {
            Rng rng(hashCombine(s.seed, 0x4C494748ull));
            const dvec3 east = normalize(cross(std::fabs(s.dir.y) < 0.99 ? dvec3(0, 1, 0) : dvec3(1, 0, 0), s.dir)), north = cross(s.dir, east);
            const int n = lightsOf(s);
            for (int i = 0; i < n; ++i) {
                // Thicker towards the middle.
                const double r = double(s.radiusM) * 0.9 * std::pow(rng.uniform(), 0.75), a = rng.range(0, 2 * kPi);
                const dvec3 dir = normalize(s.dir + (east * std::cos(a) + north * std::sin(a)) * (r / (radiusKm * 1000.0)));
                const dvec3 p = dir * (radiusKm + s.heightKm + 0.004);
                const float b = strength[int(era)] * float(rng.range(0.5, 1.5));
                const float tint = float(rng.range(0.85, 1.1));
                data.insert(data.end(), {float(p.x), float(p.y), float(p.z), b, rgb[0] * tint, rgb[1], rgb[2] / tint});
            }
        }
    }
    lightCount_ = GLsizei(data.size() / 7);
    glBindBuffer(GL_ARRAY_BUFFER, lightVbo_);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(data.size() * sizeof(float)), data.data(), GL_STATIC_DRAW);
}

void SettlementRenderer::setBlocks(const std::vector<SettlementBlock>& blocks, const std::vector<PatchVertex>& ground, CivilizationEra era, SettlementState state) {
    static_assert(sizeof(PatchVertex) == 6 * sizeof(float));
    patchVertices_ = GLsizei(ground.size());
    glBindBuffer(GL_ARRAY_BUFFER, patchVbo_);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(ground.size() * sizeof(PatchVertex)), ground.data(), GL_DYNAMIC_DRAW);
    era_ = int(era);
    state_ = int(state);
    std::vector<float> data;
    data.reserve(blocks.size() * 8);
    for (const SettlementBlock& b : blocks)
        data.insert(data.end(), {b.x, b.z, b.halfW, b.halfD, b.height, float(b.slot), float(b.seed % 4096) / 4096.0f, 0.0f});
    blockCount_ = GLsizei(blocks.size());
    glBindBuffer(GL_ARRAY_BUFFER, instanceVbo_);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(data.size() * sizeof(float)), data.data(), GL_DYNAMIC_DRAW);
}

void SettlementRenderer::draw(const SettlementView& view) {
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_GREATER);
    glDisable(GL_CULL_FACE);
    const dvec3 sunBody = view.spin.conjugate().rotate(view.sunDir);

    if (!view.slots.empty()) {
        const int n = std::min<int>(int(view.slots.size()), kMaxSlots);
        std::vector<float> origin, east, up, north;
        for (int i = 0; i < n; ++i) {
            const SettlementView::Slot& s = view.slots[size_t(i)];
            for (const auto& [into, v] : {std::pair{&origin, s.originKm}, {&east, s.east}, {&up, s.up}, {&north, s.north}})
                into->insert(into->end(), {float(v.x), float(v.y), float(v.z)});
        }
        auto setSlots = [&](GLuint program) {
            glUniform3fv(glGetUniformLocation(program, "uOrigin"), n, origin.data());
            glUniform3fv(glGetUniformLocation(program, "uEast"), n, east.data());
            glUniform3fv(glGetUniformLocation(program, "uUp"), n, up.data());
            glUniform3fv(glGetUniformLocation(program, "uNorth"), n, north.data());
            setMat4(program, "uViewProj", view.viewProj);
            setFloat(program, "uPlanetR", view.planetRadiusKm * 1000.0);
            setInt(program, "uEra", era_);
            setVec3(program, "uSunDir", view.sunDir);
            glUniform3f(glGetUniformLocation(program, "uSunColor"), view.sunColor[0], view.sunColor[1], view.sunColor[2]);
            glUniform3f(glGetUniformLocation(program, "uSky"), view.skyColor[0], view.skyColor[1], view.skyColor[2]);
        };
        // The ground first, blended over the terrain.
        glDepthMask(GL_FALSE);
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glUseProgram(patchProgram_);
        setSlots(patchProgram_);
        setVec3(patchProgram_, "uUp0", view.slots[0].up);
        setInt(patchProgram_, "uFields", fields_ ? 1 : 0);
        glBindVertexArray(patchVao_);
        glDrawArrays(GL_TRIANGLES, 0, patchVertices_);
        glDisable(GL_BLEND);
        glDepthMask(GL_TRUE);

        glUseProgram(blockProgram_);
        setSlots(blockProgram_);
        setInt(blockProgram_, "uRuins", state_ == int(SettlementState::Ruins) ? 1 : 0);
        // Night where the slots are: the first is the nearest.
        const double sunUp = dot(view.slots[0].up, view.sunDir);
        setFloat(blockProgram_, "uNight", 1.0 - smoothstep(-0.10, 0.12, sunUp));
        setFloat(blockProgram_, "uRoof", 0.0);
        glBindVertexArray(blockVao_);
        glDrawArraysInstanced(GL_TRIANGLES, 0, boxVertices_, blockCount_);
        setFloat(blockProgram_, "uRoof", 1.0);
        glBindVertexArray(roofVao_);
        glDrawArraysInstanced(GL_TRIANGLES, 0, roofVertices_, blockCount_);
    }

    if (lightCount_ > 0) {
        glDepthMask(GL_FALSE);
        glEnable(GL_BLEND);
        glBlendFunc(GL_ONE, GL_ONE);
        glEnable(GL_PROGRAM_POINT_SIZE);
        glUseProgram(lightProgram_);
        setMat4(lightProgram_, "uViewProj", view.viewProj);
        const dvec3 cols[3] = {view.spin.rotate({1, 0, 0}), view.spin.rotate({0, 1, 0}), view.spin.rotate({0, 0, 1})};
        const float spin[9] = {float(cols[0].x), float(cols[0].y), float(cols[0].z), float(cols[1].x), float(cols[1].y), float(cols[1].z),
                               float(cols[2].x), float(cols[2].y), float(cols[2].z)};
        glUniformMatrix3fv(glGetUniformLocation(lightProgram_, "uSpin"), 1, GL_FALSE, spin);
        setVec3(lightProgram_, "uCentre", view.centreKm);
        setVec3(lightProgram_, "uSunBody", sunBody);
        setFloat(lightProgram_, "uPpr", view.pixelsPerRadian);
        glBindVertexArray(lightVao_);
        glDrawArrays(GL_POINTS, 0, lightCount_);
        glDisable(GL_PROGRAM_POINT_SIZE);
        glDisable(GL_BLEND);
        glDepthMask(GL_TRUE);
    }
    glBindVertexArray(0);
    glDisable(GL_DEPTH_TEST);
}

}  // namespace wx
