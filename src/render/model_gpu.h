// What the models put on the graphics card, once for everyone who draws them: the geometry of the whole
// catalogue in one vertex and one index buffer, the materials in one buffer, the pictures as textures,
// and the programs. The pictures are decoded on other threads and uploaded a few per frame (pump);
// until a picture is there, a plain one stands in for it. One that cannot be decoded is said once on
// stderr, and its material keeps its factors.
//
// The catalogue must outlive it. Needs a current OpenGL context, for its destruction too.
#pragma once
#include <epoxy/gl.h>

#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "core/jobs.h"
#include "image/image_decode.h"
#include "model/model_catalog.h"

namespace wx {

constexpr GLuint kModelMaterialBinding = 7;   // shader storage block of the materials
constexpr GLuint kModelTextureUnit = 7;       // the first of the units of a material's pictures
constexpr int kModelTextures = 5;             // base colour, metal and roughness, normal, occlusion, emission

class ModelGpu {
public:
    // Pictures larger than `maxTextureSide` are halved until they fit.
    ModelGpu(const model::ModelCatalog& catalog, int maxTextureSide);
    ~ModelGpu();
    ModelGpu(const ModelGpu&) = delete;
    ModelGpu& operator=(const ModelGpu&) = delete;

    const model::ModelCatalog& catalog() const { return catalog_; }
    // Uploads some of the pictures decoded since the last call. Call once a frame.
    void pump();
    // Every picture is on the card, or known to be unreadable.
    bool ready() const { return waiting_ == 0; }
    size_t textureBytes() const { return textureBytes_; }

    struct Prim {
        GLuint firstIndex = 0;
        GLsizei count = 0;
        GLint baseVertex = 0;
        int material = 0;       // into the materials' buffer
        bool masked = false;    // cut out by its alpha
    };
    // By the numbering of model::DrawList.
    const Prim& prim(int index) const { return prims_[size_t(index)]; }

    GLuint vertexBuffer() const { return vbo_; }
    GLuint indexBuffer() const { return ibo_; }
    GLuint program() const { return program_; }
    GLuint depthProgram() const { return depthProgram_; }
    GLuint noise() const { return noise_; }
    static void setUpVertexArray(GLuint vao, GLuint vertexBuffer, GLuint indexBuffer, GLuint instanceBuffer);
    void bindMaterials() const;             // the buffer of all of them
    void bindPictures(int material) const;  // the pictures of one, on the units from kModelTextureUnit
    static void unbindPictures();           // leaves those units as they were found

private:
    struct Picture {                // one per different picture of the catalogue and way of reading it
        int source = 0;             // into sources_
        bool srgb = false;
        GLuint texture = 0;         // 0 until it is uploaded
    };
    struct Source {                 // the bytes of a picture: the same in two files are decoded once
        int image = 0;              // into the catalogue's images
        std::vector<int> pictures;
        Image decoded;
        std::string error;
    };
    struct Slot {
        int picture = -1;
        GLuint sampler = 0;
    };
    void uploadGeometry();
    void uploadMaterials();
    void startDecoding(int maxTextureSide);
    void upload(Source& source);

    const model::ModelCatalog& catalog_;
    std::vector<Prim> prims_;
    GLuint vbo_ = 0, ibo_ = 0, materials_ = 0, program_ = 0, depthProgram_ = 0, noise_ = 0;
    GLuint white_ = 0, flat_ = 0;                        // stand in for a picture, and for a normal map
    std::vector<Slot> slots_;                            // kModelTextures per material
    std::vector<std::pair<uint64_t, GLuint>> samplers_;  // by their settings
    std::vector<Picture> pictures_;
    std::vector<Source> sources_;
    int waiting_ = 0;               // sources not uploaded yet
    size_t textureBytes_ = 0;
    std::mutex mutex_;              // guards done_
    std::vector<int> done_;         // decoded, to be uploaded
    std::atomic<bool> stop_{false};
    std::unique_ptr<JobSystem> decoders_;   // last: its threads end before what they write to
};

}  // namespace wx
