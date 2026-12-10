// A model's material as glTF 2.0 defines it (metallic-roughness PBR), with the extensions the game reads.
#pragma once
#include <cstdint>
#include <string>

namespace wx::model {

// A texture as a material uses it: which picture, sampled how, through which UV set and transform
// (KHR_texture_transform). image and sampler are indices into the file's (or the catalogue's) lists.
struct TexRef {
    int image = -1;
    int sampler = -1;
    int uvSet = 0;
    float offset[2]{0, 0}, scale[2]{1, 1}, rotation = 0;
    bool present() const { return image >= 0; }
};

enum class AlphaMode : uint8_t { Opaque, Mask, Blend };

struct ModelMaterial {
    std::string name;
    float baseColor[4]{1, 1, 1, 1};
    float metallic = 1, roughness = 1;
    float emissive[3]{0, 0, 0};
    float emissiveStrength = 1;           // KHR_materials_emissive_strength
    float normalScale = 1, occlusionStrength = 1;
    AlphaMode alpha = AlphaMode::Opaque;
    float alphaCutoff = 0.5f;
    bool doubleSided = false;
    float clearcoat = 0, clearcoatRoughness = 0;   // KHR_materials_clearcoat (factors only)
    bool tint = false;                    // named tint_*: baseColor times the instance's tint
    bool built = false;                   // named built_*: takes the material the player chose
    TexRef base, metalRough, normal, occlusion, emissiveTex;
};

}  // namespace wx::model
