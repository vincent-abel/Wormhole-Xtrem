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
#include "render/far_forest.h"
#include "render/site_common.h"

namespace wx {

// A plant, in the view's metres.
struct WildPlant {
    Species species = Species::Grass;
    dvec3 atM;
    float heading = 0, sizeM = 1, seed = 0;
    float shown = 1;        // how much of it is drawn, 0 to 1 (a far tree handing over to the far forest)
};
// A tree of the far forest built from code, kept on the GPU in the metres of a view fixed on the ground
// near the eye (plant.shown: the share of the trees it stands for that grow in groves), and how much
// higher than its foot the ground is drawn at each level of detail (WildFarProp).
struct WildFarPlant {
    WildPlant plant;
    float drawnM[8] = {};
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
    dvec3 movedM;           // how far it went since the last frame, in the view's axes
};

// The sward as it is kept on the GPU: its tufts in the metres of a view fixed on the ground near the
// walker (moved only once he has gone some way from it), a patch at a time.
struct WildTuft {
    float atM[3] = {0, 0, 0};
    float heading = 0;
    float heightM = 0.3f, seed = 0;
    float normalX = 0, normalZ = 0;   // of the ground, in the view's axes (its y follows)
    float dry = 0;                    // 0 green .. 1 turned to straw
};
static_assert(sizeof(WildTuft) == 9 * sizeof(float));
struct WildSwardPatch {
    dvec3 middleM;
    double radiusM = 0;
    int first = 0, count = 0;       // its tufts in the list given to setSward
};

class WildLifeRenderer {
public:
    WildLifeRenderer();
    ~WildLifeRenderer();
    WildLifeRenderer(const WildLifeRenderer&) = delete;
    WildLifeRenderer& operator=(const WildLifeRenderer&) = delete;

    void setLook(const FloraLook& look, uint64_t planetSeed, PlanetType type);
    void drawPlants(const SiteView& view, const std::vector<WildPlant>& plants);
    // The trees of the far forest built from code, kept on the GPU (in the metres of the view
    // drawFarPlants is then given, which must stay within kWildFarAnchorM of where it is fixed) until
    // they are given again; binned in patches round the point they are given in, the nearer ones first.
    void setFarPlants(const std::vector<WildFarPlant>& plants);
    void drawFarPlants(const SiteView& view, const WildFarReach& reach);
    void drawAnimals(const SiteView& view, const std::vector<WildAnimal>& animals);
    // How far the animals of the last drawAnimals (into the picture) moved on it since the frame
    // before, into the motion target of the temporal antialiasing; once.
    void drawAnimalsMotion();
    // The tufts and their patches, in the metres of the view drawSward is then given.
    void setSward(const std::vector<WildTuft>& tufts, std::vector<WildSwardPatch> patches);
    // Drawn over the ground, whose colour each tuft takes from the picture as it stands at its foot
    // (a tuft whose foot something nearer hides is left out): the framebuffer bound must hold the ground already drawn,
    // colour and depth.
    void drawSward(const SiteView& view);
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
    static constexpr int kPlantLods = 3;   // and the far mesh of a tree
    // Sets up the plants' program.
    void usePlants(const SiteView& view, const WildFarReach* reach);
    // The reach of each species' mesh round its foot (0 where it has none), and the far forest's trees
    // of each species binned in patches round the point they are given in, the nearer first.
    std::vector<float> farRadii() const;
    static FarForestBuffer prepareFarPlants(const std::vector<float>& radii, const std::vector<WildFarPlant>& plants);
    void upload(GLuint& vao, GLuint& vbo, GLuint& instances, const std::vector<Vertex>& vertices, int instanceVec4s);

    GLuint plantProgram_ = 0, animalProgram_ = 0, noise_ = 0;
    GLuint plantVao_ = 0, plantVbo_ = 0, plantInstances_ = 0;
    GLuint animalVao_ = 0, animalVbo_ = 0, animalInstances_ = 0;
    GLuint swardProgram_ = 0, swardVao_ = 0, swardVbo_ = 0, swardInstances_ = 0, swardCommands_ = 0;
    Mesh sward_[3];
    std::vector<WildSwardPatch> swardPatches_;
    // A copy of the picture as it stands before the sward is drawn, with its mipmaps.
    GLuint groundFbo_ = 0, groundCopy_ = 0, groundDepth_ = 0;
    int groundW_ = 0, groundH_ = 0;
    Mesh plants_[kSpeciesCount][kPlantLods];
    bool farMesh_[kSpeciesCount] = {};   // a tree with a far mesh of its own
    // The far forest's trees on the GPU, those of each species together, the nearer first.
    GLuint plantFarVao_ = 0, plantFarInstances_ = 0;
    std::vector<FarPatch> farPatches_[kSpeciesCount];
    Mesh animals_[kCreatureCount][kLods];
    FloraLook look_;
    float coat_[kCreatureCount][2][3] = {};   // the two colours of each kind of animal on this world
    int plantsDrawn_ = 0, animalsDrawn_ = 0, tuftsDrawn_ = 0;
    // What the last drawAnimals into the picture drew, for drawAnimalsMotion.
    std::vector<float> motionLists_[kCreatureCount][kLods];
    SiteView motionView_;
    bool motionReady_ = false;
};

}  // namespace wx
