#pragma once

#include <array>
#include <epoxy/gl.h>
#include <vector>

#include "world/arch_shape.h"

namespace wx {

struct ArchVertex {
    float px = 0.0f, py = 0.0f, pz = 0.0f;
    float nx = 0.0f, ny = 1.0f, nz = 0.0f;
};

// Generates pure CPU triangle data (unindexed, 6 floats per vertex) for a shape.
// All vertices fit strictly within x in [-1, 1], y in [0, 1], z in [-1, 1].
std::vector<ArchVertex> generateArchMesh(ArchShape shape);

// Owns one immutable vertex VBO per ArchShape. Renderers bind their own VAOs
// and pair `attachVertexBuffer(shape)` with their per-instance VBOs.
class ArchMeshLibrary {
public:
    ~ArchMeshLibrary();

    void init();
    void destroy();

    bool ready() const { return initialized_; }

    // Binds the vertex buffer for `shape` and sets vertex attributes 0 (pos) and 1 (normal)
    // on the currently bound VAO.
    void attachVertexBuffer(ArchShape shape) const;
    GLsizei vertexCount(ArchShape shape) const;

private:
    bool initialized_ = false;
    std::array<GLuint, kArchShapeCount> vbos_{};
    std::array<GLsizei, kArchShapeCount> counts_{};
};

}  // namespace wx
