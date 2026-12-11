#include "render/model_gpu.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <unordered_map>

#include "core/hash.h"
#include "model/draw_list.h"
#include "render/gl_util.h"
#include "render/ground_textures.h"
#include "render/model_glsl.h"
#include "render/pbr_glsl.h"
#include "render/site_common.h"

namespace wx {

namespace {

using model::AlphaMode;
using model::ModelMaterial;
using model::TexRef;

struct Vertex {
    float pos[3];
    uint32_t normal, tangent;   // 10 bits a component, signed; the tangent's w is its handedness
    float uv0[2], uv1[2];
    uint8_t colour[4];
};
static_assert(sizeof(Vertex) == 40);

uint32_t packed(const float* v, int w) {
    auto ten = [](float x) { return uint32_t(int(std::lround(std::clamp(x, -1.0f, 1.0f) * 511.0f)) & 0x3FF); };
    return ten(v[0]) | ten(v[1]) << 10 | ten(v[2]) << 20 | uint32_t(w & 3) << 30;
}

// As kModelMaterialGlsl declares it.
struct GpuMaterial {
    float base[4], emissive[4], surface[4], coat[4], place[5][4], turn[4], info[4];
};
static_assert(sizeof(GpuMaterial) == 11 * 16);

std::array<const TexRef*, kModelTextures> picturesOf(const ModelMaterial& m) {
    return {&m.base, &m.metalRough, &m.normal, &m.occlusion, &m.emissiveTex};
}

uint64_t bytesKey(const std::vector<uint8_t>& bytes) {
    uint64_t h = bytes.size();
    size_t i = 0;
    for (; i + 8 <= bytes.size(); i += 8) {
        uint64_t word = 0;
        for (int k = 0; k < 8; ++k) word |= uint64_t(bytes[i + size_t(k)]) << (8 * k);
        h = hashCombine(h, word);
    }
    for (; i < bytes.size(); ++i) h = hashCombine(h, uint64_t(bytes[i]));
    return h;
}

// Half the size, each pixel the mean of the four it stands for.
Image halved(const Image& from) {
    Image to;
    to.width = std::max(1, from.width / 2);
    to.height = std::max(1, from.height / 2);
    to.rgba.resize(size_t(to.width) * size_t(to.height) * 4);
    for (int y = 0; y < to.height; ++y)
        for (int x = 0; x < to.width; ++x) {
            const int x0 = std::min(2 * x, from.width - 1), x1 = std::min(2 * x + 1, from.width - 1);
            const int y0 = std::min(2 * y, from.height - 1), y1 = std::min(2 * y + 1, from.height - 1);
            auto at = [&](int px, int py, int k) { return int(from.rgba[(size_t(py) * size_t(from.width) + size_t(px)) * 4 + size_t(k)]); };
            for (int k = 0; k < 4; ++k)
                to.rgba[(size_t(y) * size_t(to.width) + size_t(x)) * 4 + size_t(k)] = uint8_t((at(x0, y0, k) + at(x1, y0, k) + at(x0, y1, k) + at(x1, y1, k) + 2) / 4);
        }
    return to;
}

GLuint onePixel(uint8_t r, uint8_t g, uint8_t b) {
    GLuint t = 0;
    const uint8_t rgba[4] = {r, g, b, 255};
    glCreateTextures(GL_TEXTURE_2D, 1, &t);
    glTextureStorage2D(t, 1, GL_RGBA8, 1, 1);
    glTextureSubImage2D(t, 0, 0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    return t;
}

}  // namespace

ModelGpu::ModelGpu(const model::ModelCatalog& catalog, int maxTextureSide) : catalog_(catalog) {
    const std::string vs = std::string("#version 450 core\n") + kSitePlacementGlsl + kModelVs;
    const std::string fs = std::string("#version 450 core\n") + kSiteLightingGlsl + kSunShadowGlsl + kCityShadowGlsl + kPbrGlsl + kBuiltMaterialGlsl +
                           kModelMaterialGlsl + kModelFs;
    const std::string depthFs = std::string("#version 450 core\n") + kModelMaterialGlsl + kModelDepthFs;
    program_ = makeProgram("models", vs.c_str(), fs.c_str());
    depthProgram_ = makeProgram("model shadows", vs.c_str(), depthFs.c_str());
    noise_ = makeNoiseTexture3D();
    white_ = onePixel(255, 255, 255);
    flat_ = onePixel(128, 128, 255);
    uploadGeometry();
    uploadMaterials();
    startDecoding(maxTextureSide);
}

ModelGpu::~ModelGpu() {
    stop_ = true;
    decoders_.reset();
    for (const Picture& p : pictures_) glDeleteTextures(1, &p.texture);
    for (const auto& [key, sampler] : samplers_) glDeleteSamplers(1, &sampler);
    for (GLuint t : {white_, flat_, noise_}) glDeleteTextures(1, &t);
    for (GLuint b : {vbo_, ibo_, materials_}) glDeleteBuffers(1, &b);
    for (GLuint p : {program_, depthProgram_}) glDeleteProgram(p);
}

void ModelGpu::uploadGeometry() {
    std::vector<Vertex> vertices;
    std::vector<uint32_t> indices;
    const int fallback = int(catalog_.materials.size());     // glTF's default material, after the others
    for (const model::Model& m : catalog_.models)
        for (const model::ModelPrim& p : m.prims) {
            Prim out;
            out.firstIndex = GLuint(indices.size());
            out.count = GLsizei(p.idx.size());
            out.baseVertex = GLint(vertices.size());
            out.material = p.material >= 0 ? p.material : fallback;
            out.masked = p.material >= 0 && catalog_.materials[size_t(p.material)].alpha == AlphaMode::Mask;
            prims_.push_back(out);
            indices.insert(indices.end(), p.idx.begin(), p.idx.end());
            const size_t n = p.pos.size() / 3;
            for (size_t i = 0; i < n; ++i) {
                Vertex v{};
                std::copy_n(&p.pos[i * 3], 3, v.pos);
                v.normal = packed(&p.nrm[i * 3], 0);
                if (p.tan.size() == n * 4) v.tangent = packed(&p.tan[i * 4], p.tan[i * 4 + 3] < 0 ? -1 : 1);
                if (p.uv0.size() == n * 2) std::copy_n(&p.uv0[i * 2], 2, v.uv0);
                if (p.uv1.size() == n * 2) std::copy_n(&p.uv1[i * 2], 2, v.uv1);
                if (p.col.size() == n * 4) std::copy_n(&p.col[i * 4], 4, v.colour);
                else std::fill_n(v.colour, 4, uint8_t(255));
                vertices.push_back(v);
            }
        }
    glCreateBuffers(1, &vbo_);
    glCreateBuffers(1, &ibo_);
    glNamedBufferData(vbo_, GLsizeiptr(vertices.size() * sizeof(Vertex)), vertices.data(), GL_STATIC_DRAW);
    glNamedBufferData(ibo_, GLsizeiptr(indices.size() * sizeof(uint32_t)), indices.data(), GL_STATIC_DRAW);
}

void ModelGpu::uploadMaterials() {
    std::vector<GpuMaterial> out;
    std::unordered_map<uint64_t, int> sourceOf;       // by the bytes of the picture
    std::vector<int> imageSource(catalog_.images.size(), -1);
    auto samplerFor = [&](const TexRef& t) {
        const model::GltfSampler s = t.sampler >= 0 && size_t(t.sampler) < catalog_.samplers.size() ? catalog_.samplers[size_t(t.sampler)] : model::GltfSampler{};
        const uint64_t key = uint64_t(s.magFilter) << 48 | uint64_t(s.minFilter) << 32 | uint64_t(s.wrapS) << 16 | uint64_t(s.wrapT);
        for (const auto& [k, sampler] : samplers_)
            if (k == key) return sampler;
        GLuint sampler = 0;
        glCreateSamplers(1, &sampler);
        glSamplerParameteri(sampler, GL_TEXTURE_MAG_FILTER, s.magFilter);
        glSamplerParameteri(sampler, GL_TEXTURE_MIN_FILTER, s.minFilter);
        glSamplerParameteri(sampler, GL_TEXTURE_WRAP_S, s.wrapS);
        glSamplerParameteri(sampler, GL_TEXTURE_WRAP_T, s.wrapT);
        if (s.magFilter == GL_LINEAR) {
            GLfloat most = 1.0f;
            glGetFloatv(GL_MAX_TEXTURE_MAX_ANISOTROPY, &most);
            glSamplerParameterf(sampler, GL_TEXTURE_MAX_ANISOTROPY, std::min(most, 8.0f));
        }
        samplers_.emplace_back(key, sampler);
        return sampler;
    };
    auto pictureFor = [&](int image, bool srgb) {
        int& source = imageSource[size_t(image)];
        if (source < 0) {
            const std::vector<uint8_t>& bytes = catalog_.images[size_t(image)].bytes;
            const auto [it, fresh] = sourceOf.try_emplace(bytesKey(bytes), int(sources_.size()));
            if (!fresh && catalog_.images[size_t(sources_[size_t(it->second)].image)].bytes == bytes) source = it->second;
            else {
                source = int(sources_.size());
                sources_.emplace_back().image = image;
            }
        }
        for (int p : sources_[size_t(source)].pictures)
            if (pictures_[size_t(p)].srgb == srgb) return p;
        const int picture = int(pictures_.size());
        pictures_.push_back({source, srgb, 0});
        sources_[size_t(source)].pictures.push_back(picture);
        return picture;
    };
    std::vector<ModelMaterial> all = catalog_.materials;
    all.emplace_back();
    for (const ModelMaterial& m : all) {
        GpuMaterial g{};
        std::copy_n(m.baseColor, 4, g.base);
        for (int k = 0; k < 3; ++k) g.emissive[k] = m.emissive[k] * m.emissiveStrength;
        g.emissive[3] = m.alphaCutoff;
        const float surface[4] = {m.metallic, m.roughness, m.normalScale, m.occlusionStrength};
        const float coat[4] = {m.clearcoat, m.clearcoatRoughness, m.tint ? 1.0f : 0.0f, m.built ? 1.0f : 0.0f};
        std::copy_n(surface, 4, g.surface);
        std::copy_n(coat, 4, g.coat);
        int present = 0, second = 0;
        const auto pictures = picturesOf(m);
        for (int i = 0; i < kModelTextures; ++i) {
            const TexRef& t = *pictures[size_t(i)];
            Slot slot;
            if (t.present() && size_t(t.image) < catalog_.images.size()) {
                slot.picture = pictureFor(t.image, i == 0 || i == 4);
                slot.sampler = samplerFor(t);
                present |= 1 << i;
                if (t.uvSet == 1) second |= 1 << i;
            }
            slots_.push_back(slot);
            const float place[4] = {t.offset[0], t.offset[1], t.scale[0], t.scale[1]};
            std::copy_n(place, 4, g.place[i]);
            (i < 4 ? g.turn[i] : g.info[0]) = t.rotation;
        }
        g.info[1] = float(present | (model::hasNightRooms(m) ? 1 << kModelTextures : 0));
        g.info[2] = float(second);
        g.info[3] = m.alpha == AlphaMode::Mask ? 1.0f : (m.alpha == AlphaMode::Blend ? 2.0f : 0.0f);
        out.push_back(g);
    }
    glCreateBuffers(1, &materials_);
    glNamedBufferData(materials_, GLsizeiptr(out.size() * sizeof(GpuMaterial)), out.data(), GL_STATIC_DRAW);
}

void ModelGpu::startDecoding(int maxTextureSide) {
    waiting_ = int(sources_.size());
    if (sources_.empty()) return;
    const int side = std::max(maxTextureSide, 1);
    decoders_ = std::make_unique<JobSystem>(std::clamp(std::thread::hardware_concurrency(), 2u, 5u) - 1);
    for (size_t i = 0; i < sources_.size(); ++i)
        decoders_->submit([this, i, side] {
            if (stop_) return;
            Source& s = sources_[i];
            const model::GltfImage& from = catalog_.images[size_t(s.image)];
            if (decodeImage(from.bytes, from.mime, s.decoded, s.error)) {
                while (std::max(s.decoded.width, s.decoded.height) > side) s.decoded = halved(s.decoded);
            } else if (s.error.empty()) {
                s.error = "cannot be decoded";
            }
            std::lock_guard<std::mutex> lock(mutex_);
            done_.push_back(int(i));
        });
}

void ModelGpu::upload(Source& source) {
    const Image& image = source.decoded;
    const GLsizei levels = GLsizei(std::floor(std::log2(double(std::max(image.width, image.height))))) + 1;
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    for (int p : source.pictures) {
        Picture& picture = pictures_[size_t(p)];
        GLuint t = 0;
        glCreateTextures(GL_TEXTURE_2D, 1, &t);
        glTextureStorage2D(t, levels, picture.srgb ? GL_SRGB8_ALPHA8 : GL_RGBA8, image.width, image.height);
        glTextureSubImage2D(t, 0, 0, 0, image.width, image.height, GL_RGBA, GL_UNSIGNED_BYTE, image.rgba.data());
        glGenerateTextureMipmap(t);
        picture.texture = t;
        textureBytes_ += size_t(image.width) * size_t(image.height) * 16 / 3;
    }
}

void ModelGpu::pump() {
    if (waiting_ == 0) return;
    // About one picture of 2048 x 2048 a frame, so that the frames stay smooth while they come in.
    constexpr size_t kBytesPerFrame = size_t(16) << 20;
    for (size_t sent = 0; sent < kBytesPerFrame;) {
        int next = -1;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (done_.empty()) break;
            next = done_.back();
            done_.pop_back();
        }
        Source& s = sources_[size_t(next)];
        if (s.error.empty()) {
            upload(s);
            sent += s.decoded.rgba.size() * s.pictures.size();
        } else {
            std::fprintf(stderr, "models: picture '%s': %s; its materials keep their plain colours\n", catalog_.images[size_t(s.image)].name.c_str(), s.error.c_str());
        }
        s.decoded = Image();
        --waiting_;
    }
    if (waiting_ == 0) decoders_.reset();
}

void ModelGpu::setUpVertexArray(GLuint vao, GLuint vertexBuffer, GLuint indexBuffer, GLuint instanceBuffer) {
    glVertexArrayVertexBuffer(vao, 0, vertexBuffer, 0, sizeof(Vertex));
    glVertexArrayVertexBuffer(vao, 1, instanceBuffer, 0, sizeof(model::InstanceRecord));
    glVertexArrayElementBuffer(vao, indexBuffer);
    glVertexArrayBindingDivisor(vao, 1, 1);
    auto attribute = [&](GLuint location, GLint size, GLenum type, GLboolean normalized, size_t offset, GLuint binding) {
        glEnableVertexArrayAttrib(vao, location);
        glVertexArrayAttribFormat(vao, location, size, type, normalized, GLuint(offset));
        glVertexArrayAttribBinding(vao, location, binding);
    };
    attribute(0, 3, GL_FLOAT, GL_FALSE, offsetof(Vertex, pos), 0);
    attribute(1, 4, GL_INT_2_10_10_10_REV, GL_TRUE, offsetof(Vertex, normal), 0);
    attribute(2, 4, GL_INT_2_10_10_10_REV, GL_TRUE, offsetof(Vertex, tangent), 0);
    attribute(3, 2, GL_FLOAT, GL_FALSE, offsetof(Vertex, uv0), 0);
    attribute(4, 4, GL_UNSIGNED_BYTE, GL_TRUE, offsetof(Vertex, colour), 0);
    for (GLuint i = 0; i < 4; ++i) attribute(5 + i, 4, GL_FLOAT, GL_FALSE, size_t(i) * 16, 1);
    attribute(9, 2, GL_FLOAT, GL_FALSE, offsetof(Vertex, uv1), 0);
}

void ModelGpu::bindMaterials() const { glBindBufferBase(GL_SHADER_STORAGE_BUFFER, kModelMaterialBinding, materials_); }

void ModelGpu::bindPictures(int material) const {
    for (int i = 0; i < kModelTextures; ++i) {
        const Slot& slot = slots_[size_t(material) * kModelTextures + size_t(i)];
        const GLuint texture = slot.picture >= 0 ? pictures_[size_t(slot.picture)].texture : 0;
        glBindTextureUnit(kModelTextureUnit + GLuint(i), texture ? texture : (i == 2 ? flat_ : white_));
        glBindSampler(kModelTextureUnit + GLuint(i), slot.sampler);
    }
}

void ModelGpu::unbindPictures() {
    for (GLuint i = 0; i < GLuint(kModelTextures); ++i) {
        glBindTextureUnit(kModelTextureUnit + i, 0);
        glBindSampler(kModelTextureUnit + i, 0);
    }
}

}  // namespace wx
