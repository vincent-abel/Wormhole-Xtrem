// The trees read from files as they are seen from far off: each model drawn once, when it is loaded,
// from a ring of directions round it at a few heights of the eye, into a picture of its colours and one
// of its normals; a far tree is then a single card facing the eye that shows the view nearest to the
// eye's, lit as the tree itself would be. A forest so stays as full to the horizon as near by, for the
// cost of a card a tree.
#pragma once
#include <epoxy/gl.h>

#include <vector>

#include "render/site_common.h"

namespace wx {

class TreeImpostors {
public:
    // One part of a model to draw: its triangles in the element buffer of the model's vertex array, its
    // picture, and whether its leaves are cut out of their cards.
    struct Part {
        GLsizei count = 0;
        size_t firstIndex = 0;
        GLint baseVertex = 0;
        GLuint picture = 0;
        bool leaf = false;
    };

    TreeImpostors();
    ~TreeImpostors();
    TreeImpostors(const TreeImpostors&) = delete;
    TreeImpostors& operator=(const TreeImpostors&) = delete;

    // Draws the views of a model whose vertex array is `vao` (its instance buffer `instances` is
    // overwritten), within the bounds `lo`..`hi` (metres, y up, standing on y = 0) and `kind` (PropKind).
    // Returns its number for draw().
    int bake(GLuint vao, GLuint instances, const std::vector<Part>& parts, const float lo[3], const float hi[3], int kind);
    // The trees of model `id` given as the props are (8 floats each: x, y, z, heading, scale, seed,
    // sway, and how far it has turned from the mesh into its card, 0 to 1), in the view's metres.
    void draw(int id, const SiteView& view, const std::vector<float>& instances, const float foliage[3]);

private:
    struct Baked {
        GLuint colour = 0, normal = 0;
        float centre[3] = {0, 0, 0};   // of its bounds
        float radius = 1;              // round that centre, metres
        float height = 1;
        int kind = 0;
    };
    std::vector<Baked> baked_;
    GLuint bakeProgram_ = 0, drawProgram_ = 0, noise_ = 0;
    GLuint quadVao_ = 0, instanceVbo_ = 0;
    GLuint fbo_ = 0, depth_ = 0;
};

}  // namespace wx
