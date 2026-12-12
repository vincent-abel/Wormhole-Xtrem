// The settlements of a planet as they are seen from afar: their lights at night, from the ground to
// orbit, and the buildings of the nearer ones as plain blocks with their roofs. The one the ship is
// at is drawn in full by a SiteRenderer instead.
#pragma once
#include <epoxy/gl.h>

#include <cstdint>
#include <vector>

#include "core/math.h"
#include "planet/civilization.h"
#include "planet/settlements.h"

namespace wx {

// A building of a settlement near the camera, in the metres of its slot (see SettlementView).
struct SettlementBlock {
    int slot = 0;
    float x = 0, z = 0, halfW = 1, halfD = 1, height = 1;
    uint32_t seed = 0;
};

// A point of the ground round a settlement: its built area and the fields round it, following the
// relief, in the metres of its slot (y up from the levelled ground, the planet's curve included).
struct PatchVertex {
    float slot = 0;
    float x = 0, y = 0, z = 0;
    float edge = 0;      // distance from the centre over the radius of the fields, 0..1
    float core = 0;      // the radius of the built area over that of the fields; negative: none drawn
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
    // The frames the blocks are placed in, one per settlement near the camera: the levelled ground
    // at its centre (relative to the camera, km) and its axes.
    struct Slot {
        dvec3 originKm, east, up, north;
    };
    std::vector<Slot> slots;
};

class SettlementRenderer {
public:
    static constexpr int kMaxSlots = 48;
    SettlementRenderer();
    ~SettlementRenderer();
    SettlementRenderer(const SettlementRenderer&) = delete;
    SettlementRenderer& operator=(const SettlementRenderer&) = delete;

    // The lights of every settlement of a planet (in its own frame), of the era and state of its
    // people; kept until another `key` is given.
    void setLights(uint64_t key, const std::vector<Settlement>& list, double radiusKm, CivilizationEra era, SettlementState state);
    uint64_t lightsKey() const { return lightsKey_; }
    // The blocks to draw, the ground round them (triangles), and the era they are built in (it gives
    // their colours).
    void setBlocks(const std::vector<SettlementBlock>& blocks, const std::vector<PatchVertex>& ground, CivilizationEra era, SettlementState state);
    // Whether the settlements are ringed with fields (not on ice, nor in ruins).
    void setFields(bool fields) { fields_ = fields; }
    // Expects the scene's depth buffer bound: the planet hides what is behind it.
    void draw(const SettlementView& view);

private:
    GLuint lightProgram_ = 0, blockProgram_ = 0;
    GLuint lightVao_ = 0, lightVbo_ = 0;
    GLsizei lightCount_ = 0;
    uint64_t lightsKey_ = 0;
    GLuint blockVao_ = 0, roofVao_ = 0, boxVbo_ = 0, roofVbo_ = 0, instanceVbo_ = 0;
    GLsizei boxVertices_ = 0, roofVertices_ = 0, blockCount_ = 0;
    GLuint patchProgram_ = 0, patchVao_ = 0, patchVbo_ = 0;
    GLsizei patchVertices_ = 0;
    int era_ = 0, state_ = 0;
    bool fields_ = true;
};

}  // namespace wx
