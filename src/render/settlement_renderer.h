// The settlements of a planet as they are seen from afar, in three ways that dissolve into each other:
// - the nearer ones as their houses (blocks with roofs, in their own colours and turned as they stand
//   along their lanes, with their shadows), their lanes and the patchwork of their fields, joined by
//   the roads across the country. Those drawn in full by a SiteRenderer keep their fields here;
// - all the others as a patch of tinted ground, fields and roofs, seen by day as far as low orbit;
// - and all of them as lights at night, from the ground to orbit.
#pragma once
#include <epoxy/gl.h>

#include <cstdint>
#include <functional>
#include <unordered_map>
#include <vector>

#include "core/math.h"
#include "planet/civilization.h"
#include "planet/settlements.h"
#include "planet/site.h"
#include "planet/terrain.h"

namespace wx {

// A building of a settlement, in its own metres.
struct SettlementBlock {
    float x = 0, z = 0, halfW = 1, halfD = 1, height = 1;
    float spire = 0;     // height of the pointed roof of a church tower above `height`; 0: an ordinary roof
    uint32_t seed = 0;
    float yaw = 0;       // as Building::yaw
    bool model = false;  // its place draws it from a model, darker than the plain houses
};

// A point of the ground round a settlement: its built area and the fields round it, following the
// relief, in its metres (y up from the levelled ground, the planet's curve included).
struct PatchVertex {
    float x = 0, y = 0, z = 0;
    float fertile = 1;   // how well crops grow there: 0 on bare rock .. 1
};

// What a settlement near the camera is drawn from.
struct SettlementPlace {
    uint32_t seed = 0;                // groundSeed()
    SettlementKind kind = SettlementKind::Village;
    float builtM = 100;               // radius of its built ground
    float exits[kMaxExits] = {0, 0, 0, 0};
    int exitCount = 0, joined = 0;
    float soil[3] = {0.2f, 0.22f, 0.12f};   // colour of the natural ground there
    static constexpr int kLaneMapSize = 256;
    std::vector<float> laneMap;             // distance to the edge of the nearest lane, over a square
    float laneHalfM = 0;                    // of this half side; none: 0
    float gridM = 0, gridFromM = 0;         // the blocks of a city's streets, and the radius they start at
    // Makes laneMap (builtM already set).
    void mapLanes(const std::vector<Lane>& lanes);
    std::vector<SettlementBlock> blocks;
    // The lights of another people's streets (alienLights), in its metres: at night from afar it is
    // seen by them, where they stand and in their own colours, instead of by scattered points.
    struct Light {
        float x = 0, z = 0, rgb[3] = {1, 1, 1};
    };
    std::vector<Light> lights;
    std::vector<PatchVertex> ground;
    std::vector<uint32_t> groundIndices;    // triangles
};

// A road across the country as a ribbon: two vertices for each of its points.
struct RoadVertex {
    float x = 0, y = 0, z = 0;        // km from its anchor, in the planet's own frame
    float side = 1;                   // -1 or 1
    float ax = 0, ay = 0, az = 0;     // unit vector across it
    float halfM = 2;                  // half its width
    float alongM = 0;
    float dry = 1;                    // 0 under the sea
    float drawnM[8] = {};             // how much higher the ground is drawn there at each level of detail (DrawnGround)
};
struct RoadRibbon {
    dvec3 anchorKm;                   // from the planet's centre, in its own frame
    double coarsestKm = 100;          // the distance of the first of these levels
    std::vector<RoadVertex> vertices;
};
RoadRibbon roadRibbon(const RoadPath& path, const Terrain& land);

// Somebody too far from the camera to be drawn as a figure.
struct FarWalker {
    float x = 0, y = 0, z = 0;        // the feet, km from the camera
    float seed = 0;
};

struct SettlementView {
    Mat4 viewProj;               // of the system's frame, relative to the camera
    dvec3 centreKm;              // the planet's centre, relative to the camera
    Quat spin;                   // from the planet's own frame to the system's
    dvec3 sunDir;                // towards the sun, in the system's frame
    double pixelsPerRadian = 1000;
    double planetRadiusKm = 6000;
    float sunColor[3] = {1, 1, 1};
    float skyColor[3] = {0.3f, 0.45f, 0.7f};   // the colour of the air (black without air)
    bool atmosphere = true;
    double time = 0;             // seconds, moves the clouds
    uint64_t cloudSeed = 0;      // the planet's seed
    bool clouds = false;
    CivilizationEra era = CivilizationEra::Medieval;
    bool ruins = false;
    // The places are drawn as houses and fields up to this distance from the camera, where the patches
    // of tinted ground have taken over; the gate city, drawn by its own renderer, up to the other.
    double farKm = 50, gateFarKm = 75;
    // The settlements near the camera: the levelled ground at the centre of each (relative to the
    // camera, km), its axes, and how much of it its own renderer draws this frame (0..1).
    struct Place {
        int id = 0;
        dvec3 originKm, east, up, north;
        double full = 0;
    };
    std::vector<Place> places;
    std::vector<FarWalker> walkers;
    dvec3 walkersUp{0, 1, 0};
};

class SettlementRenderer {
public:
    SettlementRenderer();
    ~SettlementRenderer();
    SettlementRenderer(const SettlementRenderer&) = delete;
    SettlementRenderer& operator=(const SettlementRenderer&) = delete;

    // Every settlement of a planet (in its own frame) as a patch and as lights, of the era and state
    // of its civilization and in the colours of its people; kept until another `key` is given.
    void setPlanet(uint64_t key, const std::vector<Settlement>& list, double radiusKm, CivilizationEra era, SettlementState state,
                   People people = People::Human);
    uint64_t planetKey() const { return planetKey_; }
    // Whether the settlements are ringed with fields (not on ice, nor in ruins).
    void setFields(bool fields) { fields_ = fields; }
    // The settlements near the camera and the roads between them, each under an id of the caller's.
    void addPlace(int id, const SettlementPlace& place);
    void addRoad(int id, const RoadRibbon& road);
    // The scattered points of the settlement `id` of the planet put where its lights are, at most as
    // many as it had, giving out as much light together: from afar it is seen as it is near.
    void setFarLights(int id, const std::vector<SettlementPlace::Light>& lights);
    bool hasPlace(int id) const { return places_.count(id) > 0; }
    bool hasRoad(int id) const { return roads_.count(id) > 0; }
    // Drops those the functions answer false for.
    void keep(const std::function<bool(int)>& place, const std::function<bool(int)>& road);
    // Expects the scene's depth buffer bound: the planet hides what is behind it.
    void draw(const SettlementView& view);

private:
    struct Place {
        GLuint blockVao = 0, roofVao = 0, shellVao = 0, instances = 0;
        GLuint patchVao = 0, patchVbo = 0, patchIbo = 0;
        GLuint laneMap = 0;
        GLsizei blocks = 0, indices = 0;
        uint32_t layout[4] = {0, 0, 0, 0};       // as the shader's uLayout
        float sizes[4] = {0, 0, 0, 0}, exits[4] = {0, 0, 0, 0}, soil[3] = {0, 0, 0}, trackEnd = 0;
        float laneHalf = 0, grid[2] = {0, 0};
        float reachKm = 1;
        GLuint lightVao = 0, lightVbo = 0;       // its own lights as points, when it has them
        GLsizei lights = 0;
    };
    // Where each settlement of the planet is, and its scattered points in lightVbo_.
    struct Anchor {
        dvec3 dir;
        double heightKm = 0;
        GLint first = 0;
        GLsizei count = 0;
        float brightness = 0;     // the mean of one of them
    };
    struct Road {
        GLuint vao = 0, vbo = 0;
        GLsizei vertices = 0;
        dvec3 anchorKm;
        double coarsestKm = 100;
    };
    void release(Place& p);
    void release(Road& r);
    // Those lights gathered into at most `most` points (alienGlows), as the buffer of lights holds them.
    std::vector<float> lightPoints(const Anchor& a, const std::vector<SettlementPlace::Light>& lights, size_t most) const;
    void setCommon(GLuint program, const SettlementView& view) const;

    GLuint lightProgram_ = 0, blockProgram_ = 0, patchProgram_ = 0, roadProgram_ = 0, farProgram_ = 0, folkProgram_ = 0, glowProgram_ = 0;
    GLuint noise_ = 0;
    GLuint lightVao_ = 0, lightVbo_ = 0, farVao_ = 0, farVbo_ = 0, folkVao_ = 0, folkVbo_ = 0;
    GLsizei lightCount_ = 0, farCount_ = 0;
    uint64_t planetKey_ = 0;
    GLuint boxVbo_ = 0, roofVbo_ = 0, shellVbo_ = 0;
    GLsizei boxVertices_ = 0, roofVertices_ = 0, shellVertices_ = 0;
    std::unordered_map<int, Place> places_;
    std::vector<Anchor> anchors_;
    double radiusKm_ = 1;
    std::unordered_map<int, Road> roads_;
    int era_ = 0, state_ = 0;
    People people_ = People::Human;
    bool fields_ = true;
};

}  // namespace wx
