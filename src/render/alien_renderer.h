// What lives and moves in a settlement of another people (planet/peoples.h): its folk, who walk its
// lanes and stand in small groups as the people of a human town do, but on their own bodies, keeping
// out of each other's way and reacting to the pilot as alien_folk.h has them; and its ships, some
// parked on open ground between the buildings, the others circling over it. The bodies and the ships
// are those of alien_meshes.h.
#pragma once
#include <epoxy/gl.h>

#include <vector>

#include "render/alien_folk.h"
#include "render/alien_meshes.h"
#include "render/site_common.h"

namespace wx {

class AlienRenderer {
public:
    static constexpr double kFolkWithinM = 380.0;   // nobody further from the camera is drawn
    AlienRenderer();
    ~AlienRenderer();
    AlienRenderer(const AlienRenderer&) = delete;
    AlienRenderer& operator=(const AlienRenderer&) = delete;

    void setSite(const Site& site);
    // Whether the site is one of another people's, with folk and ships to draw.
    bool active() const { return active_; }
    // The folk and the ships, or the shadows they throw on the ground (`shadows`).
    void draw(const SiteView& view, bool shadows);
    // How far each point of the folk drawn by the last draw() moved on the screen since the frame
    // before (CrowdRenderer::drawMotion()).
    void drawMotion(const SiteView& view);

    const std::vector<AlienShipPlan>& ships() const { return ships_; }
    // The calls of the folk since the last time, for the sound (alien_folk.h).
    void takeCues(std::vector<FolkCue>& out) { folk_.takeCues(out); }
    People people() const { return site_.people; }

private:
    struct Mesh {
        GLuint vao = 0, vbo = 0, instances = 0;
        GLsizei count = 0;
    };
    void release();
    void upload(Mesh& mesh, const std::vector<AlienVertex>& vertices, int instanceFloats);
    void drawFolk(const SiteView& view, bool shadows);
    void drawShips(const SiteView& view, bool shadows);

    Site site_;
    bool active_ = false;
    People built_ = People::Human;             // whose meshes are on the GPU
    Mesh bodies_[kAlienLods];
    AlienBody body_;                           // for its pivots and its height
    Mesh shipMeshes_[kAlienShipDesigns][kAlienLods];
    float shipCentre_[kAlienShipDesigns] = {0, 0};
    std::vector<AlienShipPlan> ships_;
    GLuint folkProgram_ = 0, shipProgram_ = 0, noise_ = 0;
    AlienFolk folk_;
    double lastTime_ = -1;
    std::vector<float> before_;                // where each of the folk stood the frame before (x, z), or empty
    std::vector<float> rows_[kAlienLods];
};

}  // namespace wx
