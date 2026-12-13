// Draws the plants of the open ground that are built from code (conifers, palms, cacti, grass, flowers,
// reeds, ferns and the strange species of some worlds) and the animals (herds, birds, fish and the
// creatures of strange worlds), each kind as one instanced mesh per level of detail, in the colours the
// world gives them (flora.h). The rest of the wild cover (the trees, shrubs and rocks read from files) is
// drawn by PlazaLifeRenderer.
#pragma once
#include <epoxy/gl.h>

#include <vector>

#include "planet/fauna.h"
#include "planet/flora.h"
#include "render/site_common.h"

namespace wx {

// A plant, in the view's metres.
struct WildPlant {
    Species species = Species::Grass;
    dvec3 atM;
    float heading = 0, sizeM = 1, seed = 0;
};
// An animal, in the view's metres.
struct WildAnimal {
    Creature kind = Creature::Grazer;
    dvec3 atM;
    float heading = 0;      // radians from north towards east
    float pitch = 0;        // radians, nose up
    float sizeM = 1, seed = 0, gait = 0, pace = 0, graze = 0, alarm = 0;
    float belowM = 0;       // a fish: how deep under the water it swims
    float shown = 1;        // a fish: how much of it shows (0 where the water is too shallow)
};

// A tuft of the sward, in the view's metres.
struct WildTuft {
    dvec3 atM;
    float normal[3] = {0, 1, 0};   // of the ground, in the view's axes
    float rgb[3] = {0, 0, 0};      // the colour of the ground there
    float heightM = 0.3f, dry = 0, heading = 0, seed = 0;
};

class WildLifeRenderer {
public:
    WildLifeRenderer();
    ~WildLifeRenderer();
    WildLifeRenderer(const WildLifeRenderer&) = delete;
    WildLifeRenderer& operator=(const WildLifeRenderer&) = delete;

    void setLook(const FloraLook& look, uint64_t planetSeed, PlanetType type);
    void drawPlants(const SiteView& view, const std::vector<WildPlant>& plants);
    void drawAnimals(const SiteView& view, const std::vector<WildAnimal>& animals);
    void drawSward(const SiteView& view, const std::vector<WildTuft>& tufts);
    // What the last calls drew, for the frame statistics.
    int plantsDrawn() const { return plantsDrawn_; }
    int animalsDrawn() const { return animalsDrawn_; }
    int tuftsDrawn() const { return tuftsDrawn_; }

    struct Vertex {
        float px, py, pz, nx, ny, nz, part, a, b, c;
    };

private:
    struct Mesh {
        GLint first = 0;
        GLsizei count = 0;
        float radius = 1;     // of the mesh at a scale of 1
    };
    static constexpr int kLods = 2;
    void upload(GLuint& vao, GLuint& vbo, GLuint& instances, const std::vector<Vertex>& vertices, int instanceVec4s);

    GLuint plantProgram_ = 0, animalProgram_ = 0, noise_ = 0;
    GLuint plantVao_ = 0, plantVbo_ = 0, plantInstances_ = 0;
    GLuint animalVao_ = 0, animalVbo_ = 0, animalInstances_ = 0;
    GLuint swardProgram_ = 0, swardVao_ = 0, swardVbo_ = 0, swardInstances_ = 0;
    Mesh sward_[3];
    Mesh plants_[kSpeciesCount][kLods];
    Mesh animals_[kCreatureCount][kLods];
    FloraLook look_;
    float coat_[kCreatureCount][2][3] = {};   // the two colours of each kind of animal on this world
    int plantsDrawn_ = 0, animalsDrawn_ = 0, tuftsDrawn_ = 0;
};

}  // namespace wx
