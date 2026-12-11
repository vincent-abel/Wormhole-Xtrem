// Streams the galaxy's stars around the ship and draws them as point sprites.
// The brightest level is generated once for the whole galaxy; the three fainter levels are generated
// on worker threads for the cells near the ship and dropped when it moves away.
#pragma once
#include <epoxy/gl.h>
#include <cmath>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "core/jobs.h"
#include "core/math.h"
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

// The star of the current system is drawn at its true size, with no enlargement: its disc is the
// sphere of its radius, and from a world it is as small as it should be (the Sun, half a degree from
// the Earth). What the eye adds is the glare round it, drawn by Starfield::drawGlare.
//
// Half the width of the disc on screen, as a fraction of half the screen's height.
inline double starDiscHalf(double radiusKm, double distKm, double tanHalfFovY) {
    if (distKm <= radiusKm) return 1e9;
    return radiusKm / std::sqrt(distKm * distKm - radiusKm * radiusKm) / tanHalfFovY;
}
// 0 while the disc is a point too small and too bright to show anything, 1 once it is large enough to
// be looked at as through a dark glass: its surface then shows, and the glare gives way to the corona.
inline double starDiscStop(double discHalf) { return smoothstep(0.03, 0.30, discHalf); }
// Brightness of the middle of the disc at those two ends, before the tone curve.
constexpr double kStarPointBrightness = 9.0, kStarDiscBrightness = 1.6;
// Luminance of the colour of a star's disc seen up close (before kStarDiscBrightness), the same for every star.
constexpr double kStarDiscLuminance = 0.62;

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
    // The glare of the star of the current system, tested against the depth buffer. `light` is what the
    // star sends to the ship, 1 being the Sun seen from the Earth; `relativeKm` points from the camera
    // to the star; `discHalf` is the size of its disc (see starDiscHalf), from whose edge the glare starts.
    void drawGlare(const dvec3& relativeKm, double temp, double light, const Mat4& viewProj, double aspect, double discHalf);

    // Brightest visible star within a few pixels of a ray from the ship.
    bool pick(const dvec3& cam, const dvec3& ray, double pixelsPerRadian, double exposure, StarHit& out) const;
    bool nearest(const dvec3& cam, StarHit& out, const StarId* except = nullptr) const;
    bool find(const StarId& id, Star& out) const;

    bool idle() const;
    size_t loadedStars() const { return loadedStars_ + brightCount_; }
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
    GLint offALoc_ = -1, fadeRadiusLoc_ = -1, hideLoc_ = -1;   // uniforms of starProgram_ set for each cell
    GLuint glareProgram_ = 0, glareVao_ = 0;
    GLuint brightVao_ = 0, brightVbo_ = 0, glowVao_ = 0, glowVbo_ = 0;
};

}  // namespace wx
