#include "render/build_renderer.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "build/prefabs.h"
#include "render/gl_util.h"
#include "render/ground_textures.h"
#include "render/pbr_glsl.h"
#include "render/site_common.h"

namespace wx::build {

namespace {

const char* kBuildVs = R"(
layout(location=0) in vec3 aPos;
layout(location=1) in vec3 aNormal;
layout(location=2) in vec4 aBox;    // cx, cz, halfW, halfD
layout(location=3) in vec4 aSpan;   // bottom, top, cosYaw, sinYaw
layout(location=4) in vec4 aStyle;  // material, flags, ghostMode, 0
layout(location=5) in vec4 aTint;   // r, g, b, a

out vec3 vRel;
out vec3 vLocal;
out vec3 vN;
out vec2 vFace;
out vec2 vInset;
flat out vec4 vStyle;
flat out vec4 vTint;

void main() {
    float lx = aPos.x * aBox.z;
    float lz = aPos.z * aBox.w;
    float ly = mix(aSpan.x, aSpan.y, aPos.y);
    float c = aSpan.z, s = aSpan.w;
    vec3 local = vec3(aBox.x + lx * c - lz * s, ly, aBox.y + lx * s + lz * c);
    vRel = placed(local);
    vLocal = local;
    vN = normalize(vec3(aNormal.x * c - aNormal.z * s, aNormal.y, aNormal.x * s + aNormal.z * c));
    bool alongZ = abs(aNormal.x) > 0.5;
    float spanH = max(0.05, aSpan.y - aSpan.x);
    vFace = abs(aNormal.y) > 0.5 ? vec2(lx, lz) : vec2(alongZ ? lz : lx, ly - aSpan.x);
    vInset = abs(aNormal.y) > 0.5
        ? vec2(aBox.z - abs(lx), aBox.w - abs(lz))
        : vec2((alongZ ? aBox.w - abs(lz) : aBox.z - abs(lx)), min(ly - aSpan.x, aSpan.y - ly));
    vStyle = aStyle;
    vTint = aTint;
    gl_Position = uViewProj * vec4(vRel, 1.0);
}
)";

const char* kBuildFs = R"(
in vec3 vRel;
in vec3 vLocal;
in vec3 vN;
in vec2 vFace;
in vec2 vInset;
flat in vec4 vStyle;
flat in vec4 vTint;

uniform sampler2DArray uAlbedo, uNormalMap;
uniform mat3 uAxesF;
uniform float uTiles[9];

out vec4 oCol;

vec3 skyAbove() { return mix(vec3(dot(uSky, vec3(0.3, 0.5, 0.2))), uSky, 0.5) * 0.42 + 0.004; }
vec3 skyBelow() { return vec3(0.24, 0.22, 0.19) * (dot(uSky, vec3(0.3, 0.5, 0.2)) * 0.85 + 0.01); }

void main() {
    vec3 N = normalize(vN);
    vec3 V = normalize(vRel * uAxesF);
    vec3 toEye = -V;
    float ghost = vStyle.z;

    if (ghost > 0.5) {
        float fres = 0.25 + 0.75 * pow(1.0 - max(dot(toEye, N), 0.0), 2.5);
        vec3 base = ghost < 1.5 ? vec3(0.20, 0.92, 0.46) : vec3(0.96, 0.24, 0.20);
        float edge = 1.0 - smoothstep(0.0, 0.14, min(vInset.x, vInset.y));
        oCol = vec4(base * (0.7 + 0.6 * edge), clamp(0.32 + 0.35 * fres + 0.2 * edge, 0.0, 0.85));
        return;
    }

    int matIdx = clamp(int(vStyle.x + 0.5), 0, 8);
    int flags = int(vStyle.y + 0.5);
    bool isGlass = (flags & 1) != 0;
    bool isEmissive = (flags & 2) != 0;
    bool isChamfer = (flags & 4) != 0;

    if (isGlass) {
        float fres = 0.08 + 0.92 * pow(1.0 - max(dot(toEye, N), 0.0), 4.0);
        vec3 refl = pbrSky(reflect(V, N), vec3(0.0, 1.0, 0.0), skyAbove() * 1.4, skyBelow(), 0.05);
        vec3 glassCol = mix(vec3(0.06, 0.12, 0.16), refl, fres);
        glassCol += pbrLight(vec3(0.0), 0.0, 0.05, N, toEye, uSunSite, uSunColor * cityShadow(vLocal + N * 0.5));
        oCol = vec4(haze(glassCol, length(vRel)), 1.0);
        return;
    }

    if (isEmissive) {
        float pulse = 0.88 + 0.12 * sin(uTime * 3.0);
        vec3 glow = vec3(0.30, 0.82, 1.0) * vTint.rgb * 2.2 * pulse;
        oCol = vec4(haze(glow, length(vRel)), 1.0);
        return;
    }

    float tile = uTiles[matIdx];
    vec2 uv = vFace / tile;
    vec4 tex = texture(uAlbedo, vec3(uv, float(matIdx)));
    vec2 bmp = texture(uNormalMap, vec3(uv, float(matIdx))).xy * 2.0 - 1.0;

    float dist = length(vRel) * 1000.0;
    float fade = 1.0 - smoothstep(60.0, 350.0, dist);
    bmp *= fade * 0.75;

    vec3 T = abs(N.y) > 0.5 ? vec3(1.0, 0.0, 0.0) : normalize(cross(vec3(0.0, 1.0, 0.0), N));
    vec3 B = cross(N, T);
    vec3 n = normalize(N + T * bmp.x + B * bmp.y);

    vec3 albedo = tex.rgb * vTint.rgb * 1.25;
    if (isChamfer) {
        float rim = 1.0 - smoothstep(0.0, 0.10, min(vInset.x, vInset.y));
        albedo *= 1.0 - 0.18 * rim * fade;
    }
    float metal = (matIdx == 0 || matIdx == 6) ? 0.55 : 0.0;
    float rough = (matIdx == 0 || matIdx == 6) ? 0.36 : 0.68;
    float sun = cityShadow(vLocal + N * 0.8);
    float ao = cityOcclusion(vLocal + N * 0.4);
    vec3 col = pbrLight(albedo, metal, rough, n, toEye, uSunSite, uSunColor * sun)
             + pbrAmbient(albedo, metal, rough, n, toEye, ao, vec3(0.0, 1.0, 0.0), skyAbove(), skyBelow());
    oCol = vec4(haze(col, length(vRel)), 1.0);
}
)";

constexpr GLsizei kFloatsPerInstance = 16;

}  // namespace

BuildRenderer::BuildRenderer() {
    const std::string fs = std::string(kPbrGlsl) + kBuildFs;
    program_ = siteProgram("build_structures", kBuildVs, fs.c_str());
    noise_ = makeNoiseTexture3D();

    std::vector<float> cube;
    dvec3 p[8];
    for (int i = 0; i < 8; ++i) p[i] = {i & 1 ? 1.0 : -1.0, i & 2 ? 1.0 : 0.0, i & 4 ? 1.0 : -1.0};
    const int faces[6][4] = {{0, 1, 3, 2}, {4, 5, 7, 6}, {0, 1, 5, 4}, {2, 3, 7, 6}, {0, 2, 6, 4}, {1, 3, 7, 5}};
    const dvec3 normals[6] = {{0, 0, -1}, {0, 0, 1}, {0, -1, 0}, {0, 1, 0}, {-1, 0, 0}, {1, 0, 0}};
    for (int f = 0; f < 6; ++f) {
        for (int i : {0, 1, 2, 0, 2, 3}) {
            const dvec3& q = p[faces[f][i]];
            cube.insert(cube.end(), {float(q.x), float(q.y), float(q.z), float(normals[f].x), float(normals[f].y), float(normals[f].z)});
        }
    }

    glGenVertexArrays(1, &vao_);
    glGenBuffers(1, &cubeVbo_);
    glGenBuffers(1, &instanceVbo_);
    glBindVertexArray(vao_);
    glBindBuffer(GL_ARRAY_BUFFER, cubeVbo_);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(cube.size() * sizeof(float)), cube.data(), GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 6 * sizeof(float), nullptr);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 6 * sizeof(float), reinterpret_cast<void*>(3 * sizeof(float)));

    glBindBuffer(GL_ARRAY_BUFFER, instanceVbo_);
    for (GLuint i = 0; i < 4; ++i) {
        glEnableVertexAttribArray(2 + i);
        glVertexAttribPointer(2 + i, 4, GL_FLOAT, GL_FALSE, kFloatsPerInstance * sizeof(float),
                              reinterpret_cast<void*>(size_t(i) * 4 * sizeof(float)));
        glVertexAttribDivisor(2 + i, 1);
    }
    glBindVertexArray(0);
}

BuildRenderer::~BuildRenderer() {
    if (cubeVbo_) glDeleteBuffers(1, &cubeVbo_);
    if (instanceVbo_) glDeleteBuffers(1, &instanceVbo_);
    if (vao_) glDeleteVertexArrays(1, &vao_);
    if (program_) glDeleteProgram(program_);
    if (noise_) glDeleteTextures(1, &noise_);
}

void BuildRenderer::appendBoxes(const std::vector<WorldBox>& boxes, float ghostMode, std::vector<float>& out) {
    for (const WorldBox& b : boxes) {
        const float r = float((b.colorRgba >> 24) & 0xFFu) / 255.0f;
        const float g = float((b.colorRgba >> 16) & 0xFFu) / 255.0f;
        const float bl = float((b.colorRgba >> 8) & 0xFFu) / 255.0f;
        const float a = float(b.colorRgba & 0xFFu) / 255.0f;
        out.insert(out.end(), {
            float(b.cx), float(b.cz), float(b.halfW), float(b.halfD),
            float(b.bottom), float(b.top), float(b.cosYaw), float(b.sinYaw),
            float(b.material), float(b.flags), ghostMode, 0.0f,
            r, g, bl, a,
        });
    }
}

void BuildRenderer::setStructures(const std::vector<StructureRecord>& structures) {
    staticData_.clear();
    staticCount_ = 0;
    for (const StructureRecord& s : structures) {
        const std::vector<WorldBox> boxes = structureBoxes(s);
        appendBoxes(boxes, 0.0f, staticData_);
        staticCount_ += GLsizei(boxes.size());
    }
}

void BuildRenderer::draw(const BuildView& view, const PlacementPreview* ghost) {
    std::vector<float> ghostData;
    GLsizei ghostCount = 0;
    if (ghost) {
        const std::vector<WorldBox> gBoxes = structureBoxes(ghost->candidate);
        appendBoxes(gBoxes, ghost->valid ? 1.0f : 2.0f, ghostData);
        ghostCount = GLsizei(gBoxes.size());
    }
    if (staticCount_ == 0 && ghostCount == 0) return;

    SiteView sv;
    sv.originKm = view.originKm;
    sv.east = view.east;
    sv.up = view.up;
    sv.north = view.north;
    sv.viewProj = view.viewProj;
    sv.sunDir = view.sunDir;
    std::memcpy(sv.sunColor, view.sunColor, sizeof(sv.sunColor));
    std::memcpy(sv.skyColor, view.skyColor, sizeof(sv.skyColor));
    sv.time = view.time;
    sv.cityHeightTex = view.cityHeightTex;

    setSiteCommon(program_, sv, noise_);
    const float axes[9] = {float(view.east.x), float(view.east.y), float(view.east.z), float(view.up.x), float(view.up.y),
                           float(view.up.z), float(view.north.x), float(view.north.y), float(view.north.z)};
    glUniformMatrix3fv(glGetUniformLocation(program_, "uAxesF"), 1, GL_FALSE, axes);
    glUniform1fv(glGetUniformLocation(program_, "uTiles"), kBuiltLayers, kBuiltTileM);

    const GroundTextures& tex = builtTextures();
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D_ARRAY, tex.albedo);
    setInt(program_, "uAlbedo", 1);
    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D_ARRAY, tex.normal);
    setInt(program_, "uNormalMap", 2);

    glBindVertexArray(vao_);
    glBindBuffer(GL_ARRAY_BUFFER, instanceVbo_);

    if (staticCount_ > 0) {
        glDisable(GL_BLEND);
        glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(staticData_.size() * sizeof(float)), staticData_.data(), GL_DYNAMIC_DRAW);
        glDrawArraysInstanced(GL_TRIANGLES, 0, 36, staticCount_);
    }
    if (ghostCount > 0) {
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glDepthMask(GL_FALSE);
        glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(ghostData.size() * sizeof(float)), ghostData.data(), GL_DYNAMIC_DRAW);
        glDrawArraysInstanced(GL_TRIANGLES, 0, 36, ghostCount);
        glDepthMask(GL_TRUE);
        glDisable(GL_BLEND);
    }
    glBindVertexArray(0);
}

}  // namespace wx::build
