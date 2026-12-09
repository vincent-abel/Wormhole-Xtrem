// Streams the galaxy's stars around the ship and draws them as point sprites.
// The brightest level is generated once for the whole galaxy; the three fainter levels are generated
// on worker threads for the cells near the ship and dropped when it moves away.
#pragma once
#include <epoxy/gl.h>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "core/jobs.h"
#include "galaxy/galaxy.h"

namespace wx {

// Everything of a galaxy that is generated once for the whole galaxy: its brightest stars, the glow of
// its unresolved stars and its nebulae. Built on worker threads, without touching the graphics card.
struct StarVertex {
    float x, y, z, lum;
    uint8_t r, g, b, a;
};
struct GlowVertex {
    float x, y, z, radius, brightness;
    uint8_t r, g, b, a;
};
struct GalaxyData {
    std::shared_ptr<const Galaxy> galaxy;
    std::unordered_map<CellKey, std::vector<Star>, CellKeyHash> bright;
    std::vector<StarVertex> brightVertices;
    std::vector<GlowVertex> glowVertices;
    std::vector<Nebula> nebulae;
};
// Blocking; uses every core. Safe to call from any thread.
std::shared_ptr<const GalaxyData> buildGalaxyData(std::shared_ptr<const Galaxy> galaxy);

struct StarHit {
    StarId id;
    Star star;
    dvec3 pos;          // galactic position, light-years
    double distance;    // light-years from the ship
    double pixels = 0;  // distance from the cursor on screen (set by pick)
};

class Starfield {
public:
    Starfield(std::shared_ptr<const GalaxyData> data, JobSystem& jobs);
    ~Starfield();
    Starfield(const Starfield&) = delete;
    Starfield& operator=(const Starfield&) = delete;

    // Requests the cells around the ship, uploads the finished ones and drops the far ones.
    void update(const dvec3& cam);
    // `pixelsPerRadian` is the screen height divided by the vertical field of view.
    // `glowGain` scales the light of the galaxy's body (1 = as seen from outside).
    void draw(const dvec3& cam, const Mat4& viewProj, double exposure, double pixelsPerRadian, const StarId* hidden, double glowGain = 1.0);
    // Draws the glare of one star at a position given in km relative to the camera (the star of the
    // current system). Tested against the depth buffer.
    // The glare of the star of the current system. `light` is what it sends to the ship, 1 being the
    // Sun seen from the Earth; `relativeKm` points from the camera to the star.
    void drawGlare(const dvec3& relativeKm, double temp, double light, const Mat4& viewProj, double aspect);
    void drawSingle(const dvec3& relativeKm, double lum, double temp, const Mat4& viewProj, double exposure);

    // Brightest visible star within a few pixels of a ray from the ship.
    bool pick(const dvec3& cam, const dvec3& ray, double pixelsPerRadian, double exposure, StarHit& out) const;
    bool nearest(const dvec3& cam, StarHit& out) const;
    bool find(const StarId& id, Star& out) const;

    bool idle() const;
    size_t loadedStars() const { return loadedStars_ + brightCount_; }
    size_t brightStars() const { return brightCount_; }
    const Galaxy& galaxy() const { return *data_->galaxy; }
    const std::vector<Nebula>& nebulae() const { return data_->nebulae; }

private:
    struct Cell {
        std::vector<Star> stars;
        GLuint vao = 0, vbo = 0;
    };
    struct Shared {
        std::mutex mutex;
        std::vector<std::pair<CellKey, std::vector<Star>>> done;
    };
    using CellMap = std::unordered_map<CellKey, Cell, CellKeyHash>;

    const std::vector<Star>* cellStars(const CellKey& key) const;
    static void releaseCell(Cell& cell);

    std::shared_ptr<const GalaxyData> data_;
    JobSystem& jobs_;
    std::shared_ptr<Shared> shared_ = std::make_shared<Shared>();
    CellMap cells_;
    std::unordered_set<CellKey, CellKeyHash> pending_;
    std::vector<std::vector<CellKey>> offsets_;   // per level, nearest first
    size_t loadedStars_ = 0, brightCount_ = 0, glowCount_ = 0;
    GLuint starProgram_ = 0, glowProgram_ = 0;
    GLuint glareProgram_ = 0, glareVao_ = 0;
    GLuint brightVao_ = 0, brightVbo_ = 0, glowVao_ = 0, glowVbo_ = 0, singleVao_ = 0, singleVbo_ = 0;
};

}  // namespace wx
