// Prefabs: how models are put together and where they go (a city building of some eras, a
// construction piece, or only the preview). They come from .wxprefab text files (format below and in
// docs/models.md), from pf_ empties in Blender files, and implicitly from every model.
//
//   wxprefab 1
//   prefab <name>
//     use city <era>...        prehistoric medieval industrial scifi
//     use build <id|slug>      a construction piece
//     use preview
//     fit footprint|none
//     scale <min> <max>
//     height <relMin> <relMax>
//     height-m <min> <max>
//     share <0..1000>
//     weight <1..16>
//     mirror x|none
//     facing gate|fixed
//     part <model>[-<variant>] [at x y z] [yaw deg] [scale s] [mirror] [optional <permille>] [group <g> [weight w]]
//     tint #rrggbb ...
//     collide auto | collide <cx> <cz> <bottom> <top> <halfW> <halfD>
//     socket <name> <x> <y> <z> [yaw deg]
//   end
//
// The construction catalogue (data/prefabs/build.wxprefab) also uses: id, name, category, size,
// material, emissive and box lines. Pure C++20 (wx_core).
#pragma once
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "build/prefabs.h"
#include "model/names.h"

namespace wx::model {

// An axis-aligned box standing from `bottom` to `top`, in a model's or the site's metres.
struct Box {
    float cx = 0, cz = 0, bottom = 0, top = 0, halfW = 0, halfD = 0;
};
// A named place on a model: position and turn about +Y (radians, 0 = facing +Z).
struct Socket {
    std::string name;
    float x = 0, y = 0, z = 0, yaw = 0;
};

enum class Use : uint8_t { Preview, City, Build };

struct PrefabRef {
    std::string model;          // "family" (any of its variants, chosen per instance) or "family-variant"
    float at[3]{0, 0, 0};
    float yaw = 0;              // radians about +Y
    float scale = 1;
    bool mirrorX = false;
    PartKind kind = PartKind::Always;
    std::string group;
    uint16_t chancePermille = 1000;
    uint8_t weight = 1;
};

// What a construction catalogue entry says besides its boxes (build:: PrefabDesc fields).
struct BuildEntry {
    bool present = false;
    std::string name, category;
    float halfW = 1, halfD = 1, height = 1;
    uint8_t material = 1;
    bool emissive = false;
};

struct Prefab {
    std::string name;
    Use use = Use::Preview;
    uint8_t eraMask = 0;          // bit (1 << CivilizationEra)
    int buildId = -1;
    std::string buildSlug;
    bool fitFootprint = true;
    float scaleMin = 0.8f, scaleMax = 1.25f;
    float hRelMin = 0.6f, hRelMax = 1.6f;
    float hAbsMin = 0, hAbsMax = 1e9f;
    uint16_t sharePermille = 250;
    uint8_t weight = 1;
    bool mirror = false;
    bool facingGate = true;
    bool collideAuto = true;
    std::vector<PrefabRef> refs;
    std::vector<uint32_t> tints;              // RGBA8 palette (0xRRGGBBAA)
    std::vector<Box> colliders;               // explicit, prefab metres
    std::vector<Socket> sockets;
    std::vector<build::LocalBox> boxes;       // construction catalogue only
    BuildEntry build;                         // construction catalogue only
    std::string origin;                       // "file:line" or the model file
    bool implicit = false;
};

// Parses a .wxprefab text. Never fails as a whole: a bad line is skipped with a warning
// ("<origin>:<line>: ..."), a bad prefab is dropped, a file of another major version is skipped.
bool parsePrefabText(std::string_view text, const std::string& origin, std::vector<Prefab>& out, std::vector<std::string>& warnings);
// The prefab written back as .wxprefab text (canonical: the same prefab always gives the same text).
std::string formatPrefab(const Prefab& p);

const char* archShapeName(ArchShape s);

}  // namespace wx::model
