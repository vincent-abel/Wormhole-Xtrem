// The small life of a city's plaza and avenue: flags that fly in the wind, fountains with their jets,
// trees whose leaves stir (on worlds where things grow), and a flight of birds overhead.
#pragma once
#include <epoxy/gl.h>

#include <memory>
#include <string>
#include <vector>

#include "render/far_forest.h"
#include "render/site_common.h"

namespace wx {
class TreeImpostors;
}

namespace wx {

class PlazaLifeRenderer {
public:
    // `assets` is the game's directory of files (findAssetsDirectory); the trees, shrubs and rocks are
    // read from its `props` directory when they are there, else the trees are built from code.
    explicit PlazaLifeRenderer(const std::string& assets = "");
    ~PlazaLifeRenderer();
    PlazaLifeRenderer(const PlazaLifeRenderer&) = delete;
    PlazaLifeRenderer& operator=(const PlazaLifeRenderer&) = delete;

    void setSite(const Site& site);
    // The solid things, or the shadows they throw on the ground.
    void draw(const SiteView& view, bool shadows);
    // The water in the air, blended over the rest.
    void drawBlended(const SiteView& view);
    // Rocks and plants of the open ground, each where it is given.
    void drawWild(const SiteView& view, const std::vector<WildProp>& things);
    // The trees of the far forest, kept on the GPU (in the metres of the view drawWildFar is then given)
    // until they are given again; drawn as cards. prepareWildFar bins them round the point they are given
    // in (WildFarModel, as wildFarModels() tells of the models); setWildFar hands the buffer over on the
    // GL thread.
    std::vector<WildFarModel> wildFarModels() const;
    static FarForestBuffer prepareWildFar(const std::vector<WildFarModel>& models, const std::vector<WildFarProp>& trees);
    void setWildFar(FarForestBuffer&& trees);
    void drawWildFar(const SiteView& view, const WildFarReach& reach);

private:
    struct Model {
        GLuint vao = 0, vbo = 0, instanceVbo = 0;
        GLsizei count = 0;
    };
    enum { kFlag, kFountain, kTree, kBird, kModels };
    void drawModel(const Model& model, const std::vector<float>& instances);

    // The models read from files, each drawn instanced at the level of detail its distance asks for.
    struct PropDraw {
        int lod = 0, part = 0;
        GLsizei count = 0;
        size_t firstIndex = 0;
        GLint baseVertex = 0;
    };
    struct Prop {
        int kind = 0;                    // PropKind
        bool arid = false;               // a plant of dry ground (its file says so)
        float height = 1, radius = 1;    // of the model as stored, metres
        GLuint vao = 0, vbo = 0, ebo = 0, instanceVbo = 0;
        std::vector<PropDraw> draws;
        std::vector<GLuint> pictures;    // per part
        std::vector<bool> leaf;          // per part
        int lods = 1;
        float lo[3] = {0, 0, 0}, hi[3] = {0, 0, 0};   // bounds of the model, metres
        int impostor = -1;               // its far views (a tree of the open ground), once drawn
        std::vector<float> instances;    // 8 floats each: x, y, z, heading, scale, seed, sway, and how far it has turned into its far card
        std::vector<float> wild;         // the same, for the open ground (but the last: how much of it is drawn)
    };
    // The model a thing of the open ground is drawn with (of `models`, as props_), or -1.
    static int wildModel(const std::vector<WildFarModel>& models, const WildProp& t);
    void loadProps(const std::string& assets);
    void placeProps(const Site& site);
    void drawProps(const SiteView& view, bool shadows, bool wild = false);
    // The far views of the trees (their programs are made with the props), drawn once trees of the
    // open ground are: one tree a frame, for drawing them all at once held that frame up. Until its
    // views are drawn a tree stays a mesh.
    void bakeNextImpostor();
    std::unique_ptr<TreeImpostors> impostors_;
    size_t impostorsBaked_ = 0;          // props_ before this one have their far views, if they are trees
    std::vector<float> far_;             // the far trees of one model, as the props
    std::vector<std::vector<FarPatch>> farPatches_;   // the far forest's trees of each model, on the GPU (TreeImpostors::setFar)
    float ditherShift_[2] = {0, 0};      // as it was last moved
    unsigned wildFrames_ = 0;            // frames of the open ground drawn, to move the dither from one to the next
    std::vector<Prop> props_;
    std::vector<GLuint> propPictures_;
    GLuint propProgram_ = 0;
    Model planter_;

    Site site_;
    bool city_ = false;
    GLuint program_ = 0, sprayProgram_ = 0, noise_ = 0, sprayVao_ = 0;
    Model models_[kModels];
    std::vector<float> flags_, fountains_, trees_;
};

}  // namespace wx
