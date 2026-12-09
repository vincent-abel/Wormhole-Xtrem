// The small life of a city's plaza and avenue: flags that fly in the wind, fountains with their jets,
// trees whose leaves stir (on worlds where things grow), and a flight of birds overhead.
#pragma once
#include <epoxy/gl.h>

#include <vector>

#include "render/site_common.h"

namespace wx {

class PlazaLifeRenderer {
public:
    PlazaLifeRenderer();
    ~PlazaLifeRenderer();
    PlazaLifeRenderer(const PlazaLifeRenderer&) = delete;
    PlazaLifeRenderer& operator=(const PlazaLifeRenderer&) = delete;

    void setSite(const Site& site);
    // The solid things, or the shadows they throw on the ground.
    void draw(const SiteView& view, bool shadows);
    // The water in the air, blended over the rest.
    void drawBlended(const SiteView& view);

private:
    struct Model {
        GLuint vao = 0, vbo = 0, instanceVbo = 0;
        GLsizei count = 0;
    };
    enum { kFlag, kFountain, kTree, kBird, kModels };
    void drawModel(const Model& model, const std::vector<float>& instances);

    Site site_;
    bool city_ = false;
    GLuint program_ = 0, sprayProgram_ = 0, noise_ = 0, sprayVao_ = 0;
    Model models_[kModels];
    std::vector<float> flags_, fountains_, trees_;
};

}  // namespace wx
