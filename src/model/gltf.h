// A reader of glTF 2.0 files (.glb, or .gltf with its .bin and pictures), as Blender's exporter writes
// them: meshes, the node tree with its transforms baked to world matrices, PBR materials and the
// pictures they use (kept encoded). Pure C++20 (wx_core): it neither decodes pictures nor touches the GPU.
// No exception leaves it; a file it cannot use is refused with a message, and what it skips inside a
// file it can use is said in `warnings`.
#pragma once
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "model/material.h"

namespace wx::model {

struct GltfSampler {
    int magFilter = 9729, minFilter = 9987, wrapS = 10497, wrapT = 10497;   // GL_LINEAR, GL_LINEAR_MIPMAP_LINEAR, GL_REPEAT
};
struct GltfImage {
    std::string mime;
    std::vector<uint8_t> bytes;   // still encoded (PNG or JPEG)
    std::string name;
    uint64_t digest = 0;          // of the bytes, once in a catalogue: tells the same picture of several files
};
// One drawable piece of a mesh, in the mesh's own space; triangles only.
struct GltfPrimitive {
    std::vector<float> pos, nrm, tan /* xyzw */, uv0, uv1;
    std::vector<uint8_t> col;      // RGBA8 (linear), from COLOR_0; empty when absent
    std::vector<uint32_t> idx;
    int material = -1;
    size_t vertexCount() const { return pos.size() / 3; }
};
struct GltfNode {
    std::string name;              // as written in the file
    int parent = -1;
    float local[16];               // column-major, as glTF
    float world[16];               // parent's world times local
    int mesh = -1;
    bool camera = false, light = false;
    std::vector<int> children;
};
struct GltfFile {
    std::vector<GltfNode> nodes;
    std::vector<std::vector<GltfPrimitive>> meshes;
    std::vector<ModelMaterial> materials;
    std::vector<GltfImage> images;
    std::vector<GltfSampler> samplers;
    std::vector<int> roots;        // the nodes of the scene, in order
    std::string generator;
};

constexpr size_t kGltfMaxVertices = size_t(4) << 20;   // per file, a mesh used by several objects counted for each
constexpr size_t kGltfMaxIndices = kGltfMaxVertices * 6;
constexpr int kGltfMaxDepth = 256;                     // objects inside one another

bool readGltf(const std::string& utf8Path, GltfFile& out, std::string& error, std::vector<std::string>& warnings);
// A .glb (or the JSON of a .gltf whose buffers are all data: URIs) held in memory.
bool readGltfMemory(std::span<const uint8_t> bytes, GltfFile& out, std::string& error, std::vector<std::string>& warnings);

// 4x4 column-major helpers shared by the model code.
void matIdentity(float m[16]);
void matMultiply(const float a[16], const float b[16], float out[16]);   // out = a * b
bool matInvert(const float m[16], float out[16]);
float matDet3(const float m[16]);
void matPoint(const float m[16], const float p[3], float out[3]);
void matVector(const float m[16], const float v[3], float out[3]);

}  // namespace wx::model
