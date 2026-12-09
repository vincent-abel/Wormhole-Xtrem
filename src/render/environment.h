// The light of the surroundings near the ground of a world, from a photographed sky (assets/sky, written
// by tools/fetch_sky.py): metal, glass and water mirror it, sharper or more blurred with their
// roughness, and every surface takes from it the light of the sky round it (nine spherical harmonics).
// The picture is turned about the vertical so that its sun stands where the world's sun does, and its
// brightness follows the simple sky of each shader: it brings the shapes and colours of a real sky, not
// its exposure. Without the files the shaders keep their simple sky.
//
// The shaders read it through kPbrGlsl (render/pbr_glsl.h): a uniform block at binding
// kEnvironmentBlockBinding and a picture on texture unit kEnvironmentTextureUnit, bound once a frame.
#pragma once
#include <epoxy/gl.h>

#include <string>

#include "core/math.h"

namespace wx {

constexpr int kEnvironmentBlockBinding = 6;
constexpr int kEnvironmentTextureUnit = 15;

class Environment {
public:
    explicit Environment(const std::string& assetsDirectory);
    ~Environment();
    Environment(const Environment&) = delete;
    Environment& operator=(const Environment&) = delete;

    bool loaded() const { return sky_[0].texture != 0; }
    // Binds the sky for this frame. `sunSite` is the sun's direction in the frame of the site the shaders
    // work in (x east, y up, z north); `night` 0 by day .. 1 at night picks the night sky; `strength` 0
    // turns the photographed sky off (in space).
    void bind(const dvec3& sunSite, double night, double strength);

private:
    struct Sky {
        GLuint texture = 0;
        float sh[9][3] = {};     // irradiance / pi, ready for the shader's polynomial
        float upperLuma = 1.0f;  // mean brightness of the upper half
        double sunAzimuth = 0.0; // of the picture's sun, atan2(z, x)
        int levels = 1;
    };
    bool load(const std::string& path, Sky& sky);
    Sky sky_[2];                 // day, night
    GLuint block_ = 0, blank_ = 0;
};

}  // namespace wx
