#include "render/build_renderer.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "build/prefabs.h"
#include "model/build_dress.h"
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
out vec3 vNormPos;
out vec2 vFace;
out vec2 vInset;
flat out vec4 vStyle;
flat out vec4 vTint;

void main() {
    float lx = aPos.x * aBox.z;
    float lz = aPos.z * aBox.w;
    float ly = mix(aSpan.x, aSpan.y, aPos.y);
    float spanH = max(0.05, aSpan.y - aSpan.x);
    float c = aSpan.z, s = aSpan.w;
    vec3 local = vec3(aBox.x + lx * c - lz * s, ly, aBox.y + lx * s + lz * c);
    vRel = placed(local);
    vLocal = local;
    vec3 nScaled = vec3(aNormal.x / max(aBox.z, 0.05), aNormal.y / spanH, aNormal.z / max(aBox.w, 0.05));
    vN = normalize(vec3(nScaled.x * c - nScaled.z * s, nScaled.y, nScaled.x * s + nScaled.z * c));
    vNormPos = aPos;
    bool alongZ = abs(aNormal.x) > abs(aNormal.z);
    vFace = abs(aNormal.y) > 0.6 ? vec2(lx, lz) : vec2(alongZ ? lz : lx, ly - aSpan.x);
    vInset = abs(aNormal.y) > 0.6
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
in vec3 vNormPos;
in vec2 vFace;
in vec2 vInset;
flat in vec4 vStyle;
flat in vec4 vTint;

uniform mat3 uAxesF;
uniform float uTiles[9];

out vec4 oCol;

vec3 skyAbove() { return mix(vec3(dot(uSky, vec3(0.3, 0.5, 0.2))), uSky, 0.5) * 0.48 + 0.006; }
vec3 skyBelow() { return vec3(0.24, 0.22, 0.19) * (dot(uSky, vec3(0.3, 0.5, 0.2)) * 0.85 + 0.012); }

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
    bool isFoliage = (flags & 8) != 0;
    bool isMarkings = (flags & 16) != 0;

    if (isEmissive) {
        float pulse = 0.90 + 0.10 * sin(uTime * 3.0 + vLocal.x * 0.2);
        vec3 glow = vTint.rgb * mix(1.4, 2.5, uNight) * pulse;
        oCol = vec4(haze(glow, length(vRel)), 1.0);
        return;
    }

    if (isGlass) {
        float fres = 0.12 + 0.88 * pow(1.0 - max(dot(toEye, N), 0.0), 3.6);
        vec3 refl = pbrSky(reflect(V, N), vec3(0.0, 1.0, 0.0), skyAbove() * 1.45, skyBelow(), 0.06);
        vec3 tintGlass = mix(vec3(0.14, 0.34, 0.52), vTint.rgb * 0.55, 0.45);
        vec3 glassCol = mix(tintGlass * (0.35 + 0.65 * max(dot(N, uSunSite), 0.0)), refl, fres);
        float warmGlow = uNight * (0.55 + 0.45 * sin(vLocal.x * 1.7 + vLocal.y * 2.3));
        glassCol += vec3(0.95, 0.72, 0.36) * warmGlow * 0.45;
        glassCol += pbrLight(vec3(0.0), 0.0, 0.06, N, toEye, uSunSite, uSunColor * cityShadow(vLocal + N * 0.5));
        oCol = vec4(haze(glassCol, length(vRel)), 1.0);
        return;
    }

    if (isFoliage) {
        float leafN = texture(uNoise, vLocal * 0.45).r;
        float fineN = texture(uNoise, vLocal * 1.9).r;
        vec3 leafCol = vTint.rgb * mix(0.68, 1.24, leafN * 0.7 + fineN * 0.3);
        vec3 nLeaf = normalize(N + vec3(leafN - 0.5, fineN - 0.5, leafN - 0.5) * 0.35);
        float sun = cityShadow(vLocal + nLeaf * 0.6);
        float ao = cityOcclusion(vLocal + nLeaf * 0.4);
        float wrap = clamp((dot(nLeaf, uSunSite) + 0.45) / 1.45, 0.0, 1.0);
        vec3 col = leafCol * (uSunColor * sun * wrap * 1.15)
                 + pbrAmbient(leafCol, 0.0, 0.85, nLeaf, toEye, ao, vec3(0.0, 1.0, 0.0), skyAbove(), skyBelow());
        oCol = vec4(haze(col, length(vRel)), 1.0);
        return;
    }

    float tile = uTiles[matIdx];
    vec2 uv = vFace / tile;
    vec4 tex = builtColour(float(matIdx), uv);
    vec2 bmp = builtBump(float(matIdx), uv);

    float dist = length(vRel) * 1000.0;
    float fade = 1.0 - smoothstep(60.0, 350.0, dist);
    bmp *= fade * 0.72;

    vec3 upRef = abs(N.y) > 0.92 ? vec3(0.0, 0.0, 1.0) : vec3(0.0, 1.0, 0.0);
    vec3 T = normalize(cross(upRef, N));
    vec3 B = cross(N, T);
    vec3 n = normalize(N + T * bmp.x + B * bmp.y);

    float texLum = clamp(dot(tex.rgb, vec3(0.30, 0.59, 0.11)), 0.04, 1.0);
    vec3 texBalanced = mix(vec3(0.88), clamp(tex.rgb / max(texLum, 0.12) * 0.78, 0.0, 1.25), 0.38) * (0.78 + 0.28 * texLum);
    vec3 albedo = builtPhoto(float(matIdx)) ? builtPhotoAlbedo(float(matIdx), tex.rgb, vTint.rgb) : texBalanced * vTint.rgb;

    if (isMarkings && N.y > 0.65) {
        vec2 p = vNormPos.xz;
        float r = length(p);
        float ring = smoothstep(0.035, 0.015, abs(r - 0.64));
        float outerRing = smoothstep(0.025, 0.010, abs(r - 0.84));
        float hBarL = step(abs(p.x + 0.18), 0.045) * step(abs(p.y), 0.30);
        float hBarR = step(abs(p.x - 0.18), 0.045) * step(abs(p.y), 0.30);
        float hCross = step(abs(p.y), 0.045) * step(abs(p.x), 0.18);
        float hMask = clamp(hBarL + hBarR + hCross, 0.0, 1.0);
        albedo = mix(albedo, vec3(0.92, 0.74, 0.24), ring * 0.9);
        albedo = mix(albedo, vec3(0.85, 0.88, 0.92), outerRing * 0.75);
        albedo = mix(albedo, vec3(0.94, 0.96, 0.98), hMask * 0.92);
    }

    if (isChamfer) {
        float rim = 1.0 - smoothstep(0.0, 0.08, min(vInset.x, vInset.y));
        albedo *= 1.0 - 0.10 * rim * fade;
    }

    float metal = (matIdx == 0 || matIdx == 6) ? 0.42 : 0.05;
    float rough = builtRough(float(matIdx), tex, (matIdx == 0 || matIdx == 6) ? 0.34 : 0.62);
    float sun = cityShadow(vLocal + N * 0.8);
    float ao = cityOcclusion(vLocal + N * 0.4);
    vec3 col = pbrLight(albedo, metal, rough, n, toEye, uSunSite, uSunColor * sun)
             + pbrAmbient(albedo, metal, rough, n, toEye, ao, vec3(0.0, 1.0, 0.0), skyAbove(), skyBelow());
    oCol = vec4(haze(col, length(vRel)), 1.0);
}
)";

constexpr GLsizei kFloatsPerInstance = 16;

void bindInstanceAttribsAtOffset(GLuint instanceVbo, GLsizei baseInstance) {
    glBindBuffer(GL_ARRAY_BUFFER, instanceVbo);
    const size_t baseBytes = size_t(baseInstance) * kFloatsPerInstance * sizeof(float);
    for (GLuint i = 0; i < 4; ++i) {
        glEnableVertexAttribArray(2 + i);
        glVertexAttribPointer(2 + i, 4, GL_FLOAT, GL_FALSE, kFloatsPerInstance * sizeof(float),
                              reinterpret_cast<const void*>(baseBytes + size_t(i) * 4 * sizeof(float)));
        glVertexAttribDivisor(2 + i, 1);
    }
}

}  // namespace

BuildRenderer::BuildRenderer(const std::shared_ptr<ModelGpu>& models) : gpu_(models) {
    if (gpu_) {
        models_ = std::make_unique<ModelRenderer>(gpu_);
        ghostModel_ = std::make_unique<ModelRenderer>(gpu_);
    }
    const std::string fs = std::string(kPbrGlsl) + kBuiltMaterialGlsl + kBuildFs;
    program_ = siteProgram("build_structures", kBuildVs, fs.c_str());
    noise_ = makeNoiseTexture3D();
    meshes_.init();

    glGenVertexArrays(kArchShapeCount, vaos_.data());
    glGenBuffers(1, &instanceVbo_);

    for (int s = 0; s < kArchShapeCount; ++s) {
        glBindVertexArray(vaos_[size_t(s)]);
        meshes_.attachVertexBuffer(static_cast<ArchShape>(s));
        bindInstanceAttribsAtOffset(instanceVbo_, 0);
    }
    glBindVertexArray(0);
}

BuildRenderer::~BuildRenderer() {
    if (instanceVbo_) glDeleteBuffers(1, &instanceVbo_);
    glDeleteVertexArrays(kArchShapeCount, vaos_.data());
    meshes_.destroy();
    if (program_) glDeleteProgram(program_);
    if (noise_) glDeleteTextures(1, &noise_);
}

void BuildRenderer::packBuckets(const std::array<std::vector<WorldBox>, kArchShapeCount>& buckets,
                                float ghostMode,
                                std::vector<float>& out,
                                std::array<GLsizei, kArchShapeCount>& offsets,
                                std::array<GLsizei, kArchShapeCount>& counts) {
    out.clear();
    GLsizei running = 0;
    for (int s = 0; s < kArchShapeCount; ++s) {
        offsets[size_t(s)] = running;
        counts[size_t(s)] = GLsizei(buckets[size_t(s)].size());
        running += counts[size_t(s)];
        for (const WorldBox& b : buckets[size_t(s)]) {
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
}

void BuildRenderer::setStructures(const std::vector<StructureRecord>& structures) {
    std::array<std::vector<WorldBox>, kArchShapeCount> buckets;
    staticTotal_ = 0;
    std::vector<model::ModelInstance> dressed;
    for (const StructureRecord& s : structures) {
        if (model::ModelInstance instance; gpu_ && model::dressStructure(gpu_->catalog(), s, instance)) {
            dressed.push_back(std::move(instance));
            continue;
        }
        for (const WorldBox& wb : structureBoxes(s)) {
            const int idx = std::clamp(int(wb.shape), 0, kArchShapeCount - 1);
            buckets[size_t(idx)].push_back(wb);
            ++staticTotal_;
        }
    }
    packBuckets(buckets, 0.0f, staticData_, staticOffsets_, staticCounts_);
    if (models_) models_->setInstances(dressed);
}

void BuildRenderer::draw(const BuildView& view, const PlacementPreview* ghost) {
    std::array<std::vector<WorldBox>, kArchShapeCount> gBuckets;
    std::vector<float> ghostData;
    std::array<GLsizei, kArchShapeCount> gOffsets{};
    std::array<GLsizei, kArchShapeCount> gCounts{};
    GLsizei ghostTotal = 0;
    bool ghostDressed = false;
    if (model::ModelInstance instance; ghost && gpu_ && model::dressStructure(gpu_->catalog(), ghost->candidate, instance)) {
        ghostModel_->setInstances({&instance, 1});
        ghostDressed = true;
    } else if (ghost) {
        for (const WorldBox& wb : structureBoxes(ghost->candidate)) {
            const int idx = std::clamp(int(wb.shape), 0, kArchShapeCount - 1);
            gBuckets[size_t(idx)].push_back(wb);
            ++ghostTotal;
        }
        if (ghostTotal > 0) packBuckets(gBuckets, ghost->valid ? 1.0f : 2.0f, ghostData, gOffsets, gCounts);
    }
    const bool dressed = models_ && !models_->empty();
    if (staticTotal_ == 0 && ghostTotal == 0 && !dressed && !ghostDressed) return;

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

    if (dressed) models_->draw(sv);
    setSiteCommon(program_, sv, noise_);
    const float axes[9] = {float(view.east.x), float(view.east.y), float(view.east.z), float(view.up.x), float(view.up.y),
                           float(view.up.z), float(view.north.x), float(view.north.y), float(view.north.z)};
    glUniformMatrix3fv(glGetUniformLocation(program_, "uAxesF"), 1, GL_FALSE, axes);
    glUniform1fv(glGetUniformLocation(program_, "uTiles"), 9, kBuiltTileM);

    const GroundTextures& tex = builtTextures();
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D_ARRAY, tex.albedo);
    setInt(program_, "uAlbedo", 1);
    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D_ARRAY, tex.normal);
    setInt(program_, "uNormalMap", 2);
    setBuiltMaterialUniforms(program_);

    auto drawBuckets = [&](const std::vector<float>& data,
                           const std::array<GLsizei, kArchShapeCount>& offsets,
                           const std::array<GLsizei, kArchShapeCount>& counts) {
        glBindBuffer(GL_ARRAY_BUFFER, instanceVbo_);
        glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(data.size() * sizeof(float)), data.data(), GL_DYNAMIC_DRAW);
        for (int s = 0; s < kArchShapeCount; ++s) {
            if (counts[size_t(s)] == 0) continue;
            glBindVertexArray(vaos_[size_t(s)]);
            bindInstanceAttribsAtOffset(instanceVbo_, offsets[size_t(s)]);
            glDrawArraysInstanced(GL_TRIANGLES, 0, meshes_.vertexCount(static_cast<ArchShape>(s)), counts[size_t(s)]);
        }
    };

    if (staticTotal_ > 0) {
        glDisable(GL_BLEND);
        drawBuckets(staticData_, staticOffsets_, staticCounts_);
    }
    // The ghost's boxes right after the placed ones, with the program and the textures set above: the
    // passes of the models bind their own.
    if (ghostTotal > 0) {
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glDepthMask(GL_FALSE);
        drawBuckets(ghostData, gOffsets, gCounts);
        glDepthMask(GL_TRUE);
        glDisable(GL_BLEND);
    }
    if (dressed) models_->drawBlended(sv);
    if (ghostDressed) ghostModel_->drawGhost(sv, ghost->valid);
    glBindVertexArray(0);
}

}  // namespace wx::build
