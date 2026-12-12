// Draws placed models (model::ModelInstance) in the axes of a site or of a parcel, lit and shadowed as
// the buildings round them. What there is to draw in a view is worked out by model::DrawList; the
// geometry, the materials and the pictures come from the ModelGpu that every ModelRenderer shares.
#pragma once
#include <epoxy/gl.h>

#include <memory>
#include <span>

#include "model/draw_list.h"
#include "render/model_gpu.h"
#include "render/site_common.h"

namespace wx {

class ModelRenderer {
public:
    explicit ModelRenderer(std::shared_ptr<ModelGpu> gpu);
    ~ModelRenderer();
    ModelRenderer(const ModelRenderer&) = delete;
    ModelRenderer& operator=(const ModelRenderer&) = delete;

    void setInstances(std::span<const model::ModelInstance> instances) { list_.setInstances(instances); }
    bool empty() const { return list_.empty(); }

    // What is opaque or cut out; into the maps of the sun's shadows, its depth alone.
    void draw(const SiteView& view);
    // What is see-through, over what is already drawn. Casts no shadow.
    void drawBlended(const SiteView& view);
    // All of it as the ghost of a piece being placed: green where it can stand, red where it cannot.
    void drawGhost(const SiteView& view, bool valid);

private:
    GLuint begin(const SiteView& view, int ghost, bool depthOnly);
    void submit(GLuint program, bool depthOnly);
    void end();
    model::DrawView viewOf(const SiteView& view) const;

    std::shared_ptr<ModelGpu> gpu_;
    model::DrawList list_;
    model::DrawSet set_;            // kept from frame to frame for its memory
    GLuint vao_ = 0, instances_ = 0;
};

}  // namespace wx
