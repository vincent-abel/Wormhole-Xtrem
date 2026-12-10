// What a renderer of models has to draw, worked out without any graphics: the placed instances taken
// apart into (primitive, instance) pairs, then, for a view, those that show (inside the frustum, larger
// than a fraction of a pixel), at the level of detail of their distance, gathered into batches of one
// primitive each. The see-through primitives come apart, the farthest first. Pure C++20 (wx_core).
#pragma once
#include <cstdint>
#include <span>
#include <vector>

#include "core/math.h"
#include "model/site_dressing.h"

namespace wx::model {

// One instance of a prefab where it stands, in the metres of a site or of a parcel.
struct ModelInstance {
    std::vector<Placed> placed;
    float xform[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};   // prefab space -> site metres (3x4, row-major)
    uint32_t tint = 0xFFFFFFFFu;   // RGBA8, over the tint each placed model has
    int builtLayer = -1;           // the material the player chose, for built_ materials; -1: none
};
ModelInstance instanceOf(const DressedBuilding& d);

// What the shaders read for each instance: model space -> site metres, then the tint (linear) and the
// built material.
struct InstanceRecord {
    float row[3][4];
    float tint[3];
    float builtLayer;
};
static_assert(sizeof(InstanceRecord) == 64);

// A view in the site's metres.
struct DrawView {
    double clip[4][4];      // site metres -> clip space, by rows
    dvec3 camera;           // the eye, site metres
    bool shadow = false;    // drawing a map of shadows: one level of detail coarser
};
// From a renderer's own terms: km relative to the camera, and the site's axes.
DrawView makeDrawView(const Mat4& viewProj, const dvec3& originKm, const dvec3& east, const dvec3& up, const dvec3& north, bool shadow);

struct Batch {
    int prim = 0;                   // catalogue-wide primitive (DrawList::primIndex)
    uint32_t first = 0, count = 0;  // into DrawSet::records
};
struct DrawSet {
    std::vector<InstanceRecord> records;
    std::vector<Batch> batches;
};

constexpr double kLodDistanceM[2] = {500.0, 1500.0};   // where the second and the third level of detail begin
constexpr double kSmallestRadians = 4.0e-4;            // half a pixel: smaller than that is not drawn

class DrawList {
public:
    explicit DrawList(const ModelCatalog& catalog);   // which must outlive the list

    void setInstances(std::span<const ModelInstance> instances);
    bool empty() const { return items_.empty(); }
    bool hasBlended() const { return hasBlended_; }

    // Opaque and cut-out primitives, one batch per primitive, in the order of the catalogue.
    void solid(const DrawView& view, DrawSet& out) const;
    // See-through ones, the farthest instance first, one batch each.
    void blended(const DrawView& view, DrawSet& out) const;

    // Primitives are numbered through the whole catalogue, model after model.
    int primIndex(int model, int prim) const { return firstPrim_[size_t(model)] + prim; }
    int primCount() const { return firstPrim_.back(); }

private:
    struct Item {
        InstanceRecord record;
        dvec3 centre;
        double radius = 0;
        std::vector<int> solid[3], blended[3];   // catalogue-wide primitives per level of detail
    };
    // The level of detail an item shows at, or -1 when it does not show.
    int lodIn(const Item& item, const DrawView& view) const;

    const ModelCatalog& catalog_;
    std::vector<int> firstPrim_;   // per model, and the total at the end
    std::vector<Item> items_;
    bool hasBlended_ = false;
};

// The parts drawn at a level of detail: of each kept part, the coarsest version that is not coarser
// than asked.
std::vector<int> partsAtLod(const Model& m, const std::vector<int>& kept, int lod);

}  // namespace wx::model
