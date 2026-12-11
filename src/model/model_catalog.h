// The models and prefabs found under <assets>/models: every glTF file read, its objects turned into
// models (by the naming rules of model/names.h), its pf_ empties and the .wxprefab files into prefabs,
// and an implicit prefab for every model. Pure C++20 (wx_core): pictures stay encoded, nothing touches
// the GPU. Loading never fails as a whole; what is skipped is said in `warnings`.
//
// Model space is the glTF file's space with x turned over (x -> -x), so that it has the handedness of
// a site (x east, y up, z north): a model whose front faces Blender's -Y (glTF +Z) faces north, and
// its right side, for someone looking at its front, is to the west.
#pragma once
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "model/gltf.h"
#include "model/prefab_text.h"

namespace wx::model {

// A piece of a model that is drawn or not as a whole: the model itself (part 0), an opt_ or a one_
// child, or a level of detail of one of them (or of a plain child that has coarser versions beside it).
// The versions of one part share its name, kind, group and scope.
struct ModelPart {
    std::string name;
    int parent = -1;          // the part it stands in, always an earlier one: left out with it. -1: none
    std::string scope;        // the names of the parts it stands in, the model itself left out: "tower/roof-flat"
    PartKind kind = PartKind::Always;
    std::string group;
    uint16_t chancePermille = 500;
    uint8_t weight = 1;
    std::vector<int> prims;   // indices into Model::prims
    int lod = 0;
};
// Triangles of one material, in model space.
struct ModelPrim {
    std::vector<float> pos, nrm, tan /* xyzw, may be empty */, uv0, uv1;
    std::vector<uint8_t> col;
    std::vector<uint32_t> idx;
    int material = -1;        // index into ModelCatalog::materials, -1 = default
};
struct Model {
    std::string name, family, variant, file;
    bool ofPrefab = false;                  // a mesh of a pf_ empty, named "<prefab>/<mesh>": only that prefab shows it
    float lo[3]{0, 0, 0}, hi[3]{0, 0, 0};   // of what is drawn at full detail
    std::vector<ModelPrim> prims;
    std::vector<ModelPart> parts;
    std::vector<Box> colliders;             // from col_ children
    std::vector<Box> autoColliders;         // autoColliders(*this), kept
    std::vector<Socket> sockets;
    int lodCount = 1;
    float lodFromM[2]{500.0f, 1500.0f};     // where levels 1 and 2 begin, from the edge of the model
    size_t vertexCount() const;
};

struct ModelCatalog {
    std::vector<Model> models;                  // sorted by name
    std::vector<ModelMaterial> materials;       // their image and sampler indices are catalogue-wide
    std::vector<GltfImage> images;
    std::vector<GltfSampler> samplers;
    std::vector<Prefab> prefabs;                // sorted by name
    std::vector<std::string> warnings;
    // Of everything that decides which models stand where, with which parts and which solid boxes: the
    // names, parts, triangle counts, sizes, boxes and sockets of the models, and the prefabs. Not of the
    // exact shapes, the materials and the pictures, which change the looks only.
    uint64_t fingerprint = 0;

    const Model* find(std::string_view name) const;
    int modelIndex(std::string_view name) const;               // -1 when absent
    std::vector<int> family(std::string_view family) const;    // model indices, sorted by name
    const Prefab* prefab(std::string_view name) const;
    int prefabIndex(std::string_view name) const;              // -1 when absent
    // The models a prefab reference may take: the one it names when that is a variant or the reference
    // is exact, else every model of the family it names. Empty when there is none.
    std::vector<int> candidates(const PrefabRef& ref) const;
    bool empty() const { return prefabs.empty(); }
};

// Reads every .glb, .gltf and .wxprefab under modelsDir (any depth, links followed, folders starting
// with '.' or '_' skipped), after the extra files (given on the command line), whose models win over
// those of the same name in the folder. A missing folder gives an empty catalogue without a word.
ModelCatalog loadModelCatalog(const std::string& modelsDir, const std::vector<std::string>& extraFiles = {});
// Turns a read file's objects into models and prefabs, appended to `into` (materials, pictures and
// samplers too). `origin` names the file in messages. Call finishCatalog once every file is in.
void buildModels(const GltfFile& file, const std::string& origin, ModelCatalog& into, std::vector<std::string>& warnings);
// Sorts, adds the implicit prefabs, places nested prefabs among the parts of those that hold them, drops
// the prefabs that cannot be built, takes the fingerprint.
void finishCatalog(ModelCatalog& cat);
// Eight equal bands of the model's height; in each, a box from the model's foot up to the band's top, round
// the triangles of that band that are neither see-through (BLEND) nor only light (emissive with a black
// base), grown by 0.1 m and kept within the model's bounds. Empty bands give no box.
// When the model is really open below (a person can walk or a ship fly under a bridge, an arch, a deep
// canopy), the bands are divided into several boxes that leave that way free, and what hangs over it
// gets raised ones. (auto_colliders.cpp)
std::vector<Box> autoColliders(const Model& m, const std::vector<ModelMaterial>& materials);

// One line per model and prefab, for the checker and the log.
std::string describeCatalog(const ModelCatalog& cat, bool details);

}  // namespace wx::model
