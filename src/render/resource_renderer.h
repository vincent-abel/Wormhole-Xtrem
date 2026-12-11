// What lies on the ground for a pilot to take: glowing crystals (energy cores), ore-veined rocks
// (deposits) and heaps of metal (debris). Built-in shapes, lit like what stands near them.
#pragma once
#include <epoxy/gl.h>

#include <vector>

#include "core/math.h"
#include "render/site_common.h"
#include "world/resources.h"

namespace wx {

// One of them, in the metres and the axes of the view's frame (x east, y up, z north).
struct ResourceItem {
    ResourceKind kind = ResourceKind::Core;
    dvec3 atM;                 // the ground under it
    dvec3 normal{0, 1, 0};     // of that ground
    double sizeM = 0.5;        // radius on the ground
    double left = 1;           // share of it not yet mined
    uint32_t look = 0;         // its turn and shape
};

class ResourceRenderer {
public:
    ResourceRenderer();
    ~ResourceRenderer();
    ResourceRenderer(const ResourceRenderer&) = delete;
    ResourceRenderer& operator=(const ResourceRenderer&) = delete;

    // `paintShadows`: nothing else puts their shadows on the ground (outside a gate site the ground
    // does not read the sun's shadow maps), so a soft one is painted under each.
    void draw(const SiteView& view, const std::vector<ResourceItem>& items, bool paintShadows);

private:
    struct Mesh {
        GLuint vao = 0, vbo = 0;
        std::vector<GLsizei> pieces;     // vertices up to the end of each piece, from the ground up
    };
    static constexpr int kShapes = 3;    // of each kind
    const Mesh& meshOf(const ResourceItem& item) const { return meshes_[int(item.kind)][item.look % kShapes]; }
    void drawOverlays(const SiteView& view, const std::vector<ResourceItem>& items, bool paintShadows, bool onGround);

    Mesh meshes_[3][kShapes];
    GLuint program_ = 0, overlay_ = 0, emptyVao_ = 0, noise_ = 0;
};

}  // namespace wx
