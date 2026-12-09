#include "render/arch_meshes.h"

namespace wx {

ArchMeshLibrary::~ArchMeshLibrary() {
    destroy();
}

void ArchMeshLibrary::init() {
    if (initialized_) return;
    glGenBuffers(kArchShapeCount, vbos_.data());
    for (int s = 0; s < kArchShapeCount; ++s) {
        const std::vector<ArchVertex> verts = generateArchMesh(static_cast<ArchShape>(s));
        counts_[size_t(s)] = GLsizei(verts.size());
        glBindBuffer(GL_ARRAY_BUFFER, vbos_[size_t(s)]);
        glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(verts.size() * sizeof(ArchVertex)), verts.data(), GL_STATIC_DRAW);
    }
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    initialized_ = true;
}

void ArchMeshLibrary::destroy() {
    if (!initialized_) return;
    glDeleteBuffers(kArchShapeCount, vbos_.data());
    vbos_.fill(0);
    counts_.fill(0);
    initialized_ = false;
}

void ArchMeshLibrary::attachVertexBuffer(ArchShape shape) const {
    const size_t idx = size_t(shape);
    glBindBuffer(GL_ARRAY_BUFFER, vbos_[idx]);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(ArchVertex), reinterpret_cast<const void*>(0));
    glVertexAttribDivisor(0, 0);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(ArchVertex),
                          reinterpret_cast<const void*>(3 * sizeof(float)));
    glVertexAttribDivisor(1, 0);
}

GLsizei ArchMeshLibrary::vertexCount(ArchShape shape) const {
    return counts_[size_t(shape)];
}

}  // namespace wx
