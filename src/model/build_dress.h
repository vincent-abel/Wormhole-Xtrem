// Construction pieces drawn from models: when the catalogue holds prefabs with "use build <piece>", a
// placed structure (and its ghost) may be drawn from one of them instead of its boxes. The boxes still
// collide. The choice depends only on where and how the piece stands, so the ghost and the placed piece
// look the same, for every player with the same models.
#pragma once
#include <cstdint>

#include "model/model_catalog.h"
#include "world/types.h"

namespace wx::model {

// The seed of a structure's looks: its parcel, piece, place (half metres; centimetres up) and turn (in
// steps of 15 degrees). Not its id, owner, colour or material.
uint64_t structureSeed(const StructureRecord& s);
// The catalogue prefab that dresses a piece with this seed, or -1 (draw its boxes).
int buildPrefabFor(const ModelCatalog& cat, uint16_t prefabId, uint64_t seed);

}  // namespace wx::model
