// What moves in a city: the people who walk its streets and plaza or stand there, the aircars that
// fly over them, and the small life of the plaza. All of it throws shadows on the ground.
#pragma once
#include <epoxy/gl.h>

#include <array>
#include <memory>
#include <string>
#include <vector>

#include "model/site_dressing.h"
#include "render/figure_mesh.h"
#include "render/site_common.h"

namespace wx {

class AlienRenderer;
struct FolkCue;
class TrafficRenderer;
class PlazaLifeRenderer;

class CrowdRenderer {
public:
    static constexpr double kFiguresWithinM = 430.0;   // nobody further from the camera is drawn
    // People are the figures read from `assetsDirectory`/figures when they are there, else the figures
    // built from code.
    explicit CrowdRenderer(const std::string& assetsDirectory);
    ~CrowdRenderer();
    CrowdRenderer(const CrowdRenderer&) = delete;
    CrowdRenderer& operator=(const CrowdRenderer&) = delete;

    // `dressing`: the buildings drawn from models, for the aircars that land on roofs.
    void setSite(const Site& site, const model::SiteDressing& dressing = {});
    // Expects the depth test set up by the caller (see SiteRenderer::draw).
    void draw(const SiteView& view);
    // The people of `view.pilots` alone, away from any city. Their rows of the bone texture are their
    // own: what draw() left for drawMotion() and the next shadow maps stays.
    void drawPilots(const SiteView& view);
    void drawWild(const SiteView& view, const std::vector<WildProp>& things);
    // The far forest's trees, binned and kept on the GPU until they are given again (PlazaLifeRenderer).
    std::vector<WildFarModel> wildFarModels() const;
    void setWildFar(const std::vector<WildFarProp>& trees);
    void drawWildFar(const SiteView& view, const WildFarReach& reach);
    // Into the framebuffer bound (two channels, with the scene's depth), how far each point of the
    // walking people drawn by the last draw() (and the pilots by drawPilots()) moved on the screen since
    // the frame before, in normalized device coordinates: the temporal antialiasing follows them back by
    // it. Nothing if they have not been drawn since the last call.
    void drawMotion();
    // The calls of the folk of another people since the last time (alien_folk.h).
    void takeFolkCues(std::vector<FolkCue>& out);

private:
    struct FigureBuffers {
        GLuint vao = 0, vbo = 0, ibo = 0;
        GLsizei count = 0;
    };
    struct Group {
        int row0 = 0, count = 0;
    };
    void addFigure(const FigureMesh lods[kFigureLods], bool woman);
    void updatePeople(const SiteView& view, bool crowd);
    template <typename Casters>
    void drawFlatShadows(const SiteView& view, const Casters& casters);
    // `shadows`: flattened on the ground; `coarse`: a simpler mesh, for the sun's shadow maps.
    void drawPeople(const SiteView& view, bool shadows, bool coarse = false);
    void drawPilotsMotion();

    Site site_;
    GLuint peopleProgram_ = 0, screenProgram_ = 0, noise_ = 0, boneTexture_ = 0, emptyVao_ = 0;
    GLint row0Loc_ = -1, variantLoc_ = -1, lodLoc_ = -1;   // uniforms of peopleProgram_ set for each group
    // One entry per kind of figure: the cast read from files, or the four variants built from code.
    std::vector<std::array<FigureBuffers, kFigureLods>> figures_;
    std::vector<std::array<Group, kFigureLods>> groups_;
    std::vector<bool> women_;
    std::vector<bool> darkHair_;        // of the figures read from files: the hair is never fair
    std::vector<double> ages_;          // of the figures read from files: 0 young .. 1 old
    std::array<float, 48 * 4> dyes_{};  // what each small picture does with the wearer's colours
    bool cast_ = false;                 // the figures come from files and carry pictures
    GLuint skins_ = 0, cloths_ = 0;     // the pictures: an array of large ones and an array of small ones
    std::vector<float> rows_;
    int peopleDrawn_ = 0;
    double peopleTime_ = -1;            // the time the walkers were last placed at
    SiteView motionView_;               // the view of the last draw(), for drawMotion()
    bool motionReady_ = false;
    int rowBase_ = 0;                   // the first row of the bone texture updatePeople() writes
    // The pilots drawn by drawPilots() this frame, each in a row of its own, for drawMotion().
    struct PilotDraw {
        SiteView view;
        std::vector<std::array<Group, kFigureLods>> groups;
    };
    std::vector<PilotDraw> pilotDraws_;
    std::unique_ptr<TrafficRenderer> traffic_;
    std::unique_ptr<AlienRenderer> aliens_;   // the folk and the ships of another people, in place of humans and aircars
    std::unique_ptr<PlazaLifeRenderer> life_;
};

}  // namespace wx
