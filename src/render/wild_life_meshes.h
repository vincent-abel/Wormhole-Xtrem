// The meshes of the plants and the animals built from code (WildLifeRenderer), with no graphics
// dependency. A plant stands on y = 0 and is about 1 high (a clump of the ground cover about 1 across);
// an animal faces +z, stands on y = 0 and is about 1 long. Every vertex says which part it belongs to
// and what the shaders need to bend or animate it.
#pragma once
#include <vector>

#include "planet/fauna.h"
#include "planet/flora.h"

namespace wx {

struct WildVertex {
    float px, py, pz, nx, ny, nz;
    float part, a, b, c;
};

// Parts of a plant: what colours it and how it is cut out (see the plant shader).
enum PlantPart {
    kPlantBark = 0, kPlantLeaves = 1, kPlantNeedles = 2, kPlantFrond = 3, kPlantBlade = 4, kPlantPetals = 5, kPlantFlesh = 6,
    kPlantAlien = 7, kPlantGlow = 8, kPlantCrystal = 9, kPlantCattail = 10, kPlantAlienBlade = 11, kPlantDryBlade = 12,
    kPlantAlienFrond = 13
};
// Parts of an animal (see the animal shader).
enum AnimalPart { kAnimalBody = 0, kAnimalLeg = 1, kAnimalHead = 2, kAnimalWing = 3, kAnimalTail = 4, kAnimalFish = 5, kAnimalGlow = 6 };

// Triangles, three vertices each. `lod` 0 is the finest, 1 coarser, 2 the far one of a tree (a few dozen
// triangles; the other plants have none and give their coarser one). `radius`: the reach of the mesh
// round its foot.
std::vector<WildVertex> plantMesh(Species species, int lod, float& radius);
std::vector<WildVertex> animalMesh(Creature kind, int lod, float& radius);
// The plants that stand in the far forest, and have a far mesh of their own.
bool plantHasFarMesh(Species species);
// A tuft of the sward (sward.h): blades over a disc a little wider than its cell, in metres across and
// 1 high (the renderer scales the height). Fewer, wider blades at each coarser level (0 to kSwardLods - 1).
constexpr int kSwardLods = 3;
std::vector<WildVertex> swardMesh(int lod);

}  // namespace wx
