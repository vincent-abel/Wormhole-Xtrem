// The human figure of the crowd: a smooth, jointed body built from code, in four variants (two men,
// two women, with different hair and clothes) and four levels of detail. Each vertex follows one or
// two bones of a small skeleton, so joints bend without a seam.
#pragma once
#include <cstdint>
#include <vector>

#include "core/math.h"

namespace wx {

// The skeleton. A bone turns about its joint; kFigureJoints gives the joints of the standing figure,
// in metres, for a person 1.75 m tall who faces +z, with +x on the right hand. The bones named L are
// on the +x side.
enum FigureBone : int {
    kPelvis, kChest, kHead, kUpperArmL, kUpperArmR, kForearmL, kForearmR, kThighL, kThighR, kShinL, kShinR, kFootL, kFootR, kFigureBones
};
extern const dvec3 kFigureJoints[kFigureBones];
// Ends of the limbs that are not joints of their own.
extern const dvec3 kFigureWristL, kFigureHeadCentre;
constexpr double kFigureThighM = 0.42, kFigureShinM = 0.415, kFigureAnkleM = 0.085, kFigureHipHalfM = 0.092;

// What a vertex is made of; the shader colours and lights each differently.
// kHair is the hair on the scalp, in layers (u: 0 for the layer next to the skin .. 1 for the outermost);
// kHairFall is hair that hangs or is tied (u along the strands, v across them plus the number of the
// layer); kEye is an eyeball (u: angle from where it looks, radians; v: round it, 0..1).
enum FigureMaterial : int { kSkin, kTop, kLegwear, kShoe, kHair, kFace, kUpperSleeve, kForearmSleeve, kSkirt, kEye, kHairFall };

struct FigureVertex {
    float px, py, pz;        // standing pose, metres
    float nx, ny, nz;
    float boneA, boneB;      // the two bones followed
    float weight;            // share of boneB, 0..1
    float material;
    float shade;             // 0..1: how open to the sky the place is (armpits and the like are darker)
    float u, v;              // along and round the part, in metres, for the weave of the cloth
};
struct FigureMesh {
    std::vector<FigureVertex> vertices;
    std::vector<uint32_t> indices;
};

constexpr int kFigureVariants = 4;   // 0 man in shirt, 1 man in coat, 2 woman with long hair, 3 woman in dress
// Levels of detail, 0 for the nearest: 0 is for a face looked at from close (modelled eyelids, eyeballs,
// ears, nostrils, hair in five layers); 1 has the same body with a lighter head; 2 and 3 are for the
// distance.
constexpr int kFigureLods = 4;
FigureMesh buildFigure(int variant, int lod);

}  // namespace wx
