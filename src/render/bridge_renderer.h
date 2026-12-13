// Draws the bridges of a planet's roads near the camera, from close by to some kilometres off, where the
// road's own line carries on over the river in their place.
#pragma once
#include <epoxy/gl.h>

#include <cstdint>
#include <unordered_map>
#include <vector>

#include "planet/bridges.h"
#include "planet/civilization.h"
#include "render/bridge_mesh.h"
#include "render/settlement_renderer.h"
#include "render/water_lights.h"

namespace wx {

class BridgeRenderer {
public:
    BridgeRenderer();
    ~BridgeRenderer();
    BridgeRenderer(const BridgeRenderer&) = delete;
    BridgeRenderer& operator=(const BridgeRenderer&) = delete;

    // The bridges to draw from now on, each by its index on its planet (`key`), built when first wanted.
    void setBridges(uint64_t key, const std::vector<Bridge>& all, const std::vector<int>& near, double radiusKm, CivilizationEra era, bool ruins);
    bool empty() const { return meshes_.empty(); }
    // The frame of the bridge nearest to the camera, to fit the sun's shadows in, if one is near enough to
    // cast one that can be seen.
    const Bridge::Frame* casting(const SettlementView& view) const;
    // Expects the scene's depth buffer bound. While the sun's shadow maps are drawn, only what casts.
    void draw(const SettlementView& view);
    // The lamps of the bridges near enough for their reflections in the river to be seen, at night.
    void waterLights(const SettlementView& view, std::vector<WaterLight>& out) const;

private:
    struct Mesh {
        GLuint vao = 0, vbo = 0;
        GLsizei vertices = 0;
        Bridge::Frame frame;
        Bridge bridge;
        BridgeLamps lamps;
    };
    void release(Mesh& m);
    GLuint program_ = 0, noise_ = 0;
    uint64_t key_ = 0;
    std::unordered_map<int, Mesh> meshes_;
};

}  // namespace wx
