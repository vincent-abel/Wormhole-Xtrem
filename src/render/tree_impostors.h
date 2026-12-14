// The trees read from files as they are seen from far off: each model drawn once, when it is loaded,
// from a ring of directions round it at a few heights of the eye, into a picture of its colours and one
// of its normals and one of its depth; a far tree is then a single card facing the eye that shows the
// views nearest to the eye's, bent by the wind and lit as the tree itself would be. A forest so stays as
// full to the horizon as near by, for the cost of a card a tree.
#pragma once
#include <epoxy/gl.h>

#include <utility>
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
    // How the trees of a model are drawn.
    struct Look {
        float foliage[3] = {1, 1, 1};   // the world's shade of the leaves
        float heightM = 1;              // the model's height and size (the larger of its height and its
        float sizeM = 1;                // radius) at a scale of 1, as the props measure them
        float shadeFrom = 13;           // in its sizes: past this distance its crown shades itself
        float shadowedM = 0;            // the wild trees cast their shadows on the sun's maps this far round the eye
        float wind[2] = {0, 1};         // where the wind blows, in the site's (x, z)
        float ditherShift[2] = {0, 0};  // the props' dither pattern moved, for the frames to blend it
    };
    // The trees of model `id` given as the props are (8 floats each: x, y, z, heading, scale, seed,
    // sway, and how much of its card is shown, 0 to 1), in the view's metres.
    void draw(int id, const SiteView& view, const std::vector<float>& instances, const Look& look);
    // The far forest, kept on the GPU until it is given again: 16 floats a tree, as the props (but the
    // eighth: the share of the trees it stands for that grow in groves) and then how much higher than
    // its foot the ground is drawn at each level of detail (WildFarProp), the trees of each model together.
    void setFar(const std::vector<float>& instances);
    // Those of model `id` in the runs given (first, count), all cards, shown and set on the ground as
    // drawn by their distance to the eye.
    void drawFar(int id, const SiteView& view, const std::vector<std::pair<int, int>>& runs, const Look& look, const WildFarReach& reach);

private:
    // Sets up the program for model `id`; false if it has no views.
    bool use(int id, const SiteView& view, const Look& look, const WildFarReach* reach);
    struct Baked {
        GLuint colour = 0, normal = 0, near = 0;
        float centre[3] = {0, 0, 0};   // of its bounds
        float radius = 1;              // round that centre, metres
        float height = 1;
        int kind = 0;
    };
    std::vector<Baked> baked_;
    GLuint bakeProgram_ = 0, drawProgram_ = 0, noise_ = 0;
    GLuint quadVao_ = 0, instanceVbo_ = 0;
    GLuint farVao_ = 0, farVbo_ = 0;   // the quad with the far forest's trees
    GLuint fbo_ = 0, depth_ = 0;
};

}  // namespace wx
