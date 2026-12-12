#include "render/model_renderer.h"

#include "render/ground_textures.h"

namespace wx {

ModelRenderer::ModelRenderer(std::shared_ptr<ModelGpu> gpu) : gpu_(std::move(gpu)), list_(gpu_->catalog()) {
    glCreateVertexArrays(1, &vao_);
    glCreateBuffers(1, &instances_);
    ModelGpu::setUpVertexArray(vao_, gpu_->vertexBuffer(), gpu_->indexBuffer(), instances_);
}

ModelRenderer::~ModelRenderer() {
    glDeleteVertexArrays(1, &vao_);
    glDeleteBuffers(1, &instances_);
}

model::DrawView ModelRenderer::viewOf(const SiteView& view) const {
    return model::makeDrawView(view.viewProj, view.originKm, view.east, view.up, view.north, sunShadowState().drawing);
}

GLuint ModelRenderer::begin(const SiteView& view, int ghost, bool depthOnly) {
    const GLuint program = depthOnly ? gpu_->depthProgram() : gpu_->program();
    if (depthOnly) {
        glUseProgram(program);
        setMat4(program, "uViewProj", view.viewProj);
        setVec3(program, "uOrigin", view.originKm);
    } else {
        setSiteCommon(program, view, gpu_->noise());
        const GroundTextures& built = builtTextures();
        glBindTextureUnit(1, built.albedo);
        glBindTextureUnit(2, built.normal);
        setInt(program, "uAlbedo", 1);
        setInt(program, "uNormalMap", 2);
        setBuiltMaterialUniforms(program);
        glUniform1fv(glGetUniformLocation(program, "uTiles"), 9, kBuiltTileM);
        setInt(program, "uGhost", ghost);
    }
    const float axes[9] = {float(view.east.x), float(view.east.y), float(view.east.z), float(view.up.x), float(view.up.y),
                           float(view.up.z), float(view.north.x), float(view.north.y), float(view.north.z)};
    glUniformMatrix3fv(glGetUniformLocation(program, "uAxes"), 1, GL_FALSE, axes);
    glUniformMatrix3fv(glGetUniformLocation(program, "uAxesF"), 1, GL_FALSE, axes);
    gpu_->bindMaterials();
    glBindVertexArray(vao_);
    glNamedBufferData(instances_, GLsizeiptr(set_.records.size() * sizeof(model::InstanceRecord)), set_.records.data(), GL_STREAM_DRAW);
    return program;
}

void ModelRenderer::submit(GLuint program, bool depthOnly) {
    const GLint material = glGetUniformLocation(program, "uMaterial");
    int bound = -1;
    for (const model::Batch& b : set_.batches) {
        const ModelGpu::Prim& p = gpu_->prim(b.prim);
        if (p.material != bound) {
            bound = p.material;
            glUniform1i(material, bound);
            if (!depthOnly || p.masked) gpu_->bindPictures(bound);
        }
        glDrawElementsInstancedBaseVertexBaseInstance(GL_TRIANGLES, p.count, GL_UNSIGNED_INT, reinterpret_cast<const void*>(size_t(p.firstIndex) * sizeof(uint32_t)),
                                                      GLsizei(b.count), p.baseVertex, b.first);
    }
}

void ModelRenderer::end() {
    ModelGpu::unbindPictures();
    glBindVertexArray(0);
    glActiveTexture(GL_TEXTURE0);
}

void ModelRenderer::draw(const SiteView& view) {
    if (list_.empty()) return;
    list_.solid(viewOf(view), set_);
    if (set_.batches.empty()) return;
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_GREATER);
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    const bool shadow = sunShadowState().drawing;
    if (!shadow && view.fade >= 1.0) {
        // The depth alone first: the houses of a town hide each other many times over, and only what
        // shows is worth lighting.
        glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
        submit(begin(view, 0, true), true);
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        glDepthMask(GL_FALSE);
        glDepthFunc(GL_GEQUAL);
        submit(begin(view, 0, false), false);
        glDepthMask(GL_TRUE);
        glDepthFunc(GL_GREATER);
    } else {
        submit(begin(view, 0, shadow), shadow);
    }
    end();
}

void ModelRenderer::drawBlended(const SiteView& view) {
    if (!list_.hasBlended() || sunShadowState().drawing) return;
    list_.blended(viewOf(view), set_);
    if (set_.batches.empty()) return;
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_GREATER);
    glDepthMask(GL_FALSE);
    glDisable(GL_CULL_FACE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    submit(begin(view, 0, false), false);
    end();
    glDisable(GL_BLEND);
    glDepthMask(GL_TRUE);
}

void ModelRenderer::drawGhost(const SiteView& view, bool valid) {
    if (list_.empty() || sunShadowState().drawing) return;
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_GREATER);
    glDepthMask(GL_FALSE);
    glDisable(GL_CULL_FACE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    const model::DrawView at = viewOf(view);
    list_.solid(at, set_);
    submit(begin(view, valid ? 1 : 2, false), false);
    list_.blended(at, set_);
    submit(begin(view, valid ? 1 : 2, false), false);
    end();
    glDisable(GL_BLEND);
    glDepthMask(GL_TRUE);
}

}  // namespace wx
