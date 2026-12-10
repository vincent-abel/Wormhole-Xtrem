// The names of the objects in a model file carry what the author means (docs/models.md): the family
// and variant of a model, optional and one-of children, colliders, sockets, levels of detail, prefabs
// and their references. Pure C++20 (wx_core).
#pragma once
#include <cstdint>
#include <string>
#include <string_view>

namespace wx::model {

// Lower case ASCII, spaces to '_', only [a-z0-9_-] kept, Blender's ".001" duplicate suffix dropped.
std::string normName(std::string_view name);
// Whether normName drops more than Blender's suffix from it: two such names may become the same one.
bool losesCharacters(std::string_view name);
// FNV-1a 64 of normName(name): the same on every machine, used for every deterministic choice.
uint64_t nameHash(std::string_view name);
// "house-a" is variant "a" of family "house"; "scifi_tower_hd" is a family of one (variant "").
void splitVariant(std::string_view normalised, std::string& family, std::string& variant);

enum class PartKind : uint8_t { Always, Optional, OneOf };

// What an object's name says, prefixes taken from the left ("opt_ref_antenna_p30": an optional
// reference to "antenna", kept 30% of the time). An object without a name, or whose name has no usable
// character, is a plain one with an empty base.
struct NameTag {
    enum class Role : uint8_t { Plain, Collider, Socket, Prefab, Ref, Ignored };
    Role role = Role::Plain;
    PartKind kind = PartKind::Always;
    std::string group;                // of a one-of
    uint16_t chancePermille = 1000;   // of an optional (500 when not given)
    uint8_t weight = 1;               // of a one-of member, 1..16
    int lod = 0;                      // 1 or 2 for "<base>_lod1", "<base>_lod2"
    std::string base;                 // the name with every prefix and suffix taken off
};
NameTag parseNameTag(std::string_view normalised);

// A model whose name holds an era word ("scifi_tower_hd", "medieval-house-b") is a building of that
// era's cities without any prefab file: the era (1 prehistoric, 2 medieval, 3 industrial, 4 scifi), or
// 0. Whether it really goes on a lot is then decided by its size (the fit and height windows of the
// implicit prefab), so a lamp post named after an era is simply never chosen.
int implicitCityEra(std::string_view normalised);

}  // namespace wx::model
