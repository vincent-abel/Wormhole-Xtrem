// Coarser versions of the big models, made when they are read, for the models that bring none of their
// own: far away a slate, a glazing bar or a brick arch is less than a pixel, and drawing its hundred
// triangles costs as much as near. Pure C++20 (wx_core).
#pragma once
#include "model/model_catalog.h"

namespace wx::model {

// Models with fewer triangles than this keep only their full detail.
constexpr size_t kCoarserFromTriangles = 20000;
// The cell, in metres, into which the points of a mesh are gathered for each coarser level: about a
// pixel where that level begins (draw_list.h).
constexpr float kCoarserCellM[2] = {0.25f, 0.8f};
// Where those levels begin, from the edge of the model: nearer than for levels drawn by hand, since a
// cell there is still under a few pixels.
constexpr float kCoarserFromM[2] = {150.0f, 450.0f};

// The triangles of `p` with its points gathered by cells of `cellM` metres, and by the way they face, so
// that walls meeting at a corner stay apart. A gathered point stands at the mean of its points and keeps
// the texture coordinates of the one nearest that mean. Triangles that fold to a line, and the second of
// two alike, are dropped.
ModelPrim coarserPrim(const ModelPrim& p, float cellM);

// Adds a level 1 and a level 2 to each part of a big model that has no coarser version of its own and
// loses at least a quarter of its triangles in it, from kCoarserFromM. Models that bring levels of
// their own are left alone.
void addCoarserLevels(Model& m);

}  // namespace wx::model
