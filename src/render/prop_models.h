// The trees, shrubs and rocks read from files: the models built by tools/fetch_props.py from Poly
// Haven's CC0 assets (assets/props). Each model has parts (bark, leaves...) with a picture each, and
// the same parts again, coarser, at every level of detail.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace wx {

// One vertex as stored in the file and given to the GPU: position (metres, y up), normal as four
// signed bytes, and u, v as two half floats.
struct PropVertex {
    float x, y, z;
    int8_t n[4];
    uint16_t u, v;
};
static_assert(sizeof(PropVertex) == 20);

struct PropMesh {
    std::vector<PropVertex> vertices;
    std::vector<uint32_t> indices;
};
struct PropPart {
    bool leaf = false;           // cut out by the alpha of its picture, lit from both sides
    std::string picture;         // QOI file next to the model
};
enum class PropKind : uint8_t { Tree, Shrub, Rock };
struct PropModel {
    PropKind kind = PropKind::Tree;
    std::string file, source;
    float lo[3] = {0, 0, 0}, hi[3] = {0, 0, 0};   // bounds, metres
    std::vector<PropPart> parts;
    std::vector<std::vector<PropMesh>> lods;      // [lod][part]
};

// Reads one model file (`.wxm`). False, with the reason, if it is damaged.
bool loadPropModel(const std::string& path, PropModel& out, std::string& error);
// Reads `props.txt` in that directory and every model it lists. False if it is missing.
bool loadPropSet(const std::string& directory, std::vector<PropModel>& out, std::string& error);

}  // namespace wx
