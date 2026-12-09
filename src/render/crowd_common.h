// Shared by the renderers of what moves on a site (people, aircars, the life of the plaza): the GLSL
// that lays a point on the curved ground and throws its shadow there, and the way shadows are drawn.
//
// Shadows are real projections: every caster is drawn a second time, flattened on the ground along
// the sun's rays. So that shadows which overlap do not darken twice, they are not blended one by one:
// the flattened shapes only mark the pixels they cover in the alpha channel of the picture, then one
// pass over the screen darkens the marked pixels.
#pragma once
#include <epoxy/gl.h>

#include "render/site_common.h"

namespace wx {

// For vertex shaders, after the placement code. `castShadow` leaves a point alone, or, while shadows are
// drawn, moves it to where its shadow falls.
inline const char* const kCastGlsl = R"(
uniform float uCast;        // 1 while the shadows are drawn
uniform vec3 uSunSite;      // towards the sun, in the site's axes (east, up, north)
uniform float uPlanetR;     // metres
float groundY(vec2 xz) { return -dot(xz, xz) / (2.0 * uPlanetR); }
vec3 castShadow(vec3 local) {
    if (uCast < 0.5) return local;
    float height = max(local.y - groundY(local.xz), 0.0);
    vec2 xz = local.xz - uSunSite.xz * (height / max(uSunSite.y, 0.10));
    return vec3(xz.x, groundY(xz) + 0.075, xz.y);
}
)";

// Sets the uniforms of kCastGlsl.
inline void setCast(GLuint prog, const SiteView& view, bool shadows) {
    setFloat(prog, "uCast", shadows ? 1.0 : 0.0);
    setVec3(prog, "uSunSite", dvec3(dot(view.sunDir, view.east), dot(view.sunDir, view.up), dot(view.sunDir, view.north)));
    setFloat(prog, "uPlanetR", view.planetRadiusM);
}

// How dark a shadow is: 1 leaves the ground as it is. No shadow at night, a faint one at dusk.
inline double shadowLight(const SiteView& view) {
    const double sun = dot(view.sunDir, view.up);
    return 1.0 - 0.52 * smoothstep(0.03, 0.22, sun);
}

}  // namespace wx
