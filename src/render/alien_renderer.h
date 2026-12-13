// What lives and moves in a settlement of another people (planet/peoples.h): its folk, who walk its
// lanes and stand in small groups as the people of a human town do, but on their own bodies, and who
// stop, turn and look at the pilot who comes near; and its ships, some parked on open ground between
// the buildings, the others circling over it. The bodies and the ships are those of alien_meshes.h.
#pragma once
#include <epoxy/gl.h>

#include <vector>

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

    const std::vector<AlienShipPlan>& ships() const { return ships_; }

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
    // Each walker's own clock, which slows while it looks at the pilot, and how much it does.
    std::vector<double> clock_, attention_;
    double lastTime_ = -1;
    std::vector<float> rows_[kAlienLods];
};

}  // namespace wx
