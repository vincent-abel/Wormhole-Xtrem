// What the renderers of a gate site share: the view they are given, the GLSL that places a point of
// the site and lights it, and a few helpers to build their programs and meshes.
#pragma once
#include <epoxy/gl.h>

#include <cmath>
#include <initializer_list>
#include <string>
#include <vector>

#include "core/math.h"
#include "planet/site.h"
#include "render/gl_util.h"
#include "render/shadow_map.h"

namespace wx {

// The `portrait` scene: four figures stand in a row at a place of the site, facing the
// way given (radians from north towards east), for a close look at them.
struct SitePortrait {
    bool on = false;
    double x = 0, z = 0, heading = 0;
    int first = 0;            // which kind of figure is the first of the row
};

// A rock or a plant of the open ground, in a view of its own (see WildCover).
struct WildProp {
    int kind = 0;             // PropKind
    bool arid = false;        // a plant of dry ground
    dvec3 atM;                // its foot, in the view's metres (exact: the ground's curve is in it)
    float heading = 0, sizeM = 1, seed = 0;
};

// Another player on foot, drawn as a person of the crowd.
struct PilotFigure {
    dvec3 atM;                // the feet, in the site's metres
    double heading = 0;       // radians from north towards east
    double lookPitch = 0;     // radians, up
    double walked = 0;        // metres
    double paceMS = 0;        // how fast they go now
    uint32_t seed = 0;        // tells one from another: the same person for everyone
};

struct SiteView {
    dvec3 originKm;           // the ground at the gate, relative to the camera
    dvec3 east, up, north;    // the site's axes in world space
    Mat4 viewProj;
    dvec3 sunDir;
    float sunColor[3];
    float skyColor[3];        // colour of the air, for ambient light and haze (black without air)
    // Distance over which the air veils what is far (km): short round a gate city, longer over the
    // open country of a settlement, as the terrain round it is veiled.
    float hazeKm = 2.6f;
    double time;
    double gateOpen;          // 0 closed .. 1 open
    int locks;                // lamps lit on the ring, 0..7
    dvec3 cameraM;            // camera position in the site's own metres (x east, y up, z north)
    double planetRadiusM = 6.0e6;   // so the paving follows the curve of the ground
    double dial = 0;          // 1 while the gate is dialling
    double lockFlash = 0;     // 1 when a lamp has just locked, fading to 0
    double wakeFlash = 0;     // the same, while a gate just lit wakes
    // How much of the site is drawn: less than 1 while it takes over from its far blocks, or gives way
    // to them, pixel by pixel.
    double fade = 1;
    double power = 1;         // 0: a dormant gate, without a light
    int dialled[kGateLength] = {-1, -1, -1, -1, -1, -1, -1};   // signs to light on the ring
    float lawn[3] = {0.16f, 0.30f, 0.10f};   // colour of the planted lots
    dvec3 shipM;              // where the ship is, in the site's metres, and the way it points
    dvec3 shipDir{0, 0, 1};
    double shipShadow = 0;    // 0 = no shadow of the ship on the ground .. 1 = the ship stands on it
    // The gate's machinery and its open surface.
    double bandTurn = 0;      // how far the band of signs has turned, in turns, clockwise seen from the south
    float lockMove[kGateLength] = {0, 0, 0, 0, 0, 0, 0};       // each lock: 0 released .. 1 clamped on its sign
    int keys[kGateLength] = {-1, -1, -1, -1, -1, -1, -1};      // console keys pressed so far
    double dome = 0;          // glow of the console's dome: 0 idle .. 1 the gate is open
    double gateAge = 1e9;     // seconds since the surface formed; small values play the eruption
    double gateClosing = 0;   // 0 open .. 1 the surface has just vanished
    double rippleAge = 1e9;   // seconds since something crossed the surface
    float rippleAt[2] = {0, 0};   // where, in metres from the centre of the ring (east, up)
    // Filled by SiteRenderer::draw before it calls the other renderers: the map of the city's roof
    // heights (0 when there is no city), which cityShadow() and cityOcclusion() read.
    unsigned cityHeightTex = 0;
    float cityTopM = 330;         // nothing on that map is higher
    int era = 0;                  // its civilization, as CivilizationEra
    int lampEra = 0;              // the civilization that lights it; 0 for none, as in ruins
    double afar = 0;              // 1 from so far that its houses are seen as one patch, its lamps as one pool of light
    SitePortrait portrait;
    std::vector<PilotFigure> pilots;
};

// Half the side of the square of ground that the map of the city's heights covers, in metres.
constexpr double kCityMapHalfM = 3900.0;   // room for the largest city (site.h)

// Every program places a point given in the site's metres the same way.
inline const char* const kSitePlacementGlsl = R"(
uniform mat4 uViewProj;
uniform mat3 uAxes;        // columns: east, up, north
uniform vec3 uOrigin;      // km, relative to the camera
vec3 placed(vec3 metres) { return uOrigin + uAxes * (metres * 0.001); }
)";
inline const char* const kSiteLightingGlsl = R"(
uniform vec3 uSunDir, uSunColor, uSky, uAxesUp;
uniform float uNight;      // 0 by day .. 1 at night
uniform float uTime;
uniform float uHazeKm;
uniform vec3 uLightsAfar, uRoofsAfar;
uniform float uAfar;
uniform sampler3D uNoise;
// Sunlight, the light of the sky (stronger on what faces up) and a little warm light thrown back by
// the ground, so that walls in the shade keep their own colour.
vec3 lit(vec3 albedo, vec3 n) {
    float grey = dot(uSky, vec3(0.3, 0.5, 0.2));
    float upward = 0.5 + 0.5 * dot(n, uAxesUp);
    vec3 ambient = mix(vec3(grey), uSky, 0.45) * (0.22 + 0.30 * upward) + vec3(0.10, 0.09, 0.08) * grey * (1.0 - upward);
    return albedo * (max(dot(n, uSunDir), 0.0) * uSunColor + ambient + 0.02);
}
// Noise stretched to use the whole range from 0 to 1.
float rich(vec3 p) { return clamp((texture(uNoise, p).r - 0.5) * 2.6 + 0.5, 0.0, 1.0); }
// Aerial perspective: past the first hundred metres the air veils what is far, so the farthest towers
// fade into the colour of the sky at the horizon.
vec3 haze(vec3 col, float distKm) {
    float veil = 1.0 - exp(-max(distKm - 0.12, 0.0) / (uHazeKm > 0.0 ? uHazeKm : 2.6));
    // From tens of kilometres its houses and streets are less than a pixel: it takes the colour of their
    // mass, as its patch of ground has it, and its lamps and windows add up to one light.
    if (uAfar > 0.0) col = mix(col, lit(uRoofsAfar, uAxesUp), 0.8 * uAfar);
    return mix(col, uSky * (1.0 - uNight) * 1.1, veil) + uLightsAfar * uNight;
}
float hash(vec2 p) { return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453); }
// Leaves out the pixels that the site's far blocks still hold (the same pattern as theirs).
uniform float uDissolve;
void dissolve() {
    if (uDissolve <= 0.0) return;
    const int kBayer[16] = int[16](0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5);
    ivec2 p = ivec2(gl_FragCoord.xy) & 3;
    if ((float(kBayer[p.y * 4 + p.x]) + 0.5) / 16.0 >= 1.0 - uDissolve) discard;
}
// 1 inside a line of the given half width around d = 0, with an edge one pixel wide.
float line(float d, float halfWidth) {
    float w = fwidth(d) + 1e-5;
    return 1.0 - smoothstep(halfWidth, halfWidth + w, abs(d));
}
// 1 where a pattern of that size is still larger than a pixel, 0 where it would only shimmer.
float visible(float size, float coord) { return 1.0 - smoothstep(0.25, 0.7, fwidth(coord) / size); }

)";
// The shadows of a city, for any shader that knows where its fragment is in the site's metres: the
// site's own programs, and the ship.
inline const char* const kCityShadowGlsl = R"(
// The city's buildings as a map of roof heights over the ground (metres), to cast their shadows.
uniform sampler2D uCityHeight;
uniform vec3 uSunSite;         // direction of the sun in the site's axes (x east, y up, z north)
uniform float uCityMap;        // 1 when the map holds a city, 0 otherwise
float cityHeightAt(vec2 xz, float lod) { return textureLod(uCityHeight, xz / 7800.0 + 0.5, lod).r; }
// Share of the sunlight that reaches a point given in the site's metres: 0 in the shadow of a building,
// 1 in the open, with a soft edge that widens with the distance to what casts the shadow.
// Near the camera the sun's shadow maps answer (kSunShadowGlsl); beyond them, the map of roof heights.
uniform float uCityTop = 330.0;   // metres: nothing on the map of the roofs is higher
float cityShadowFar(vec3 p);
float cityShadow(vec3 p) {
    if (uSunSite.y <= 0.02) return 0.0;
    float fade;
    float mapped = sunShadowAt(uShadowOrigin + uShadowAxes * (p * 0.001), fade);
    if (mapped >= 0.0) return fade > 0.0 ? mix(mapped, cityShadowFar(p), fade) : mapped;
    return cityShadowFar(p);
}
float cityShadowFar(vec3 p) {
    if (uCityMap < 0.5 || uSunSite.y <= 0.02) return uSunSite.y <= 0.02 ? 0.0 : 1.0;
    float light = 1.0, t = 2.5;
    for (int i = 0; i < 30; ++i) {
        vec3 q = p + uSunSite * t;
        if (q.y > uCityTop + t * 0.09) break;      // from here on no roof can dim it
        float over = q.y - cityHeightAt(q.xz, 0.0);
        light = min(light, 0.5 + 6.0 * over / t);
        if (light <= 0.0) return 0.0;
        t *= 1.19;
    }
    return clamp(light, 0.0, 1.0);
}
// How open the sky is over a point: 1 in the open, less at the foot of tall buildings.
float cityOcclusion(vec3 p) {
    if (uCityMap < 0.5) return 1.0;
    float around = max(cityHeightAt(p.xz, 2.25), cityHeightAt(p.xz, 3.75)) - p.y;
    return 1.0 - 0.5 * clamp(around / 60.0, 0.0, 1.0);
}
)";

// A program whose vertex shader starts with the placement code and whose fragment shader starts with
// the lighting code.
inline GLuint siteProgram(const char* name, const char* vs, const char* fs) {
    const std::string v = std::string("#version 450 core\n") + kSitePlacementGlsl + vs;
    const std::string f = std::string("#version 450 core\n") + kSiteLightingGlsl + kSunShadowGlsl + kCityShadowGlsl + fs;
    return makeProgram(name, v.c_str(), f.c_str());
}

// A vertex array for a mesh of {position, normal, part} drawn many times, each time with floats of
// its own, split into the attributes after the mesh's three.
template <typename Vertex>
void instancedMesh(const std::vector<Vertex>& mesh, GLuint& vao, GLuint& meshVbo, GLuint& instanceVbo, std::initializer_list<int> sizes) {
    glGenVertexArrays(1, &vao);
    glGenBuffers(1, &meshVbo);
    glGenBuffers(1, &instanceVbo);
    glBindVertexArray(vao);
    glBindBuffer(GL_ARRAY_BUFFER, meshVbo);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(mesh.size() * sizeof(Vertex)), mesh.data(), GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex), nullptr);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex), reinterpret_cast<void*>(3 * sizeof(float)));
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 1, GL_FLOAT, GL_FALSE, sizeof(Vertex), reinterpret_cast<void*>(6 * sizeof(float)));
    int total = 0;
    for (int size : sizes) total += size;
    glBindBuffer(GL_ARRAY_BUFFER, instanceVbo);
    int offset = 0;
    GLuint location = 3;
    for (int size : sizes) {
        glEnableVertexAttribArray(location);
        glVertexAttribPointer(location, size, GL_FLOAT, GL_FALSE, GLsizei(total * sizeof(float)), reinterpret_cast<void*>(offset * sizeof(float)));
        glVertexAttribDivisor(location, 1);
        offset += size;
        ++location;
    }
}

// Selects a site program and sets the uniforms the placement and lighting code need.
inline void setSiteCommon(GLuint prog, const SiteView& view, GLuint noise) {
    glUseProgram(prog);
    setMat4(prog, "uViewProj", view.viewProj);
    const float axes[9] = {float(view.east.x), float(view.east.y), float(view.east.z), float(view.up.x),    float(view.up.y),
                           float(view.up.z),   float(view.north.x), float(view.north.y), float(view.north.z)};
    glUniformMatrix3fv(glGetUniformLocation(prog, "uAxes"), 1, GL_FALSE, axes);
    setVec3(prog, "uOrigin", view.originKm);
    setVec3(prog, "uSunDir", view.sunDir);
    glUniform3f(glGetUniformLocation(prog, "uSunColor"), view.sunColor[0], view.sunColor[1], view.sunColor[2]);
    glUniform3f(glGetUniformLocation(prog, "uSky"), view.skyColor[0], view.skyColor[1], view.skyColor[2]);
    setVec3(prog, "uAxesUp", view.up);
    setFloat(prog, "uNight", 1.0 - smoothstep(-0.10, 0.18, dot(view.up, view.sunDir)));
    setFloat(prog, "uTime", std::fmod(view.time, 3600.0));
    setFloat(prog, "uHazeKm", view.hazeKm);
    static const dvec3 kRoofs[5] = {{0.60, 0.55, 0.50}, {0.46, 0.38, 0.24}, {0.58, 0.41, 0.30}, {0.56, 0.51, 0.45}, {0.62, 0.64, 0.67}};
    setVec3(prog, "uRoofsAfar", kRoofs[std::clamp(view.era, 0, 4)] * (view.lampEra == 0 ? 0.7 : 1.0));
    setFloat(prog, "uAfar", view.afar);
    // As bright as the middle of the pool of its patch (SettlementRenderer), which it stands in.
    static const dvec3 kLamp[5] = {{0, 0, 0}, dvec3(1.0, 0.45, 0.15) * 0.14, dvec3(1.0, 0.56, 0.23) * 0.34, dvec3(1.0, 0.66, 0.34) * 0.70, dvec3(0.85, 0.90, 1.0) * 0.85};
    setVec3(prog, "uLightsAfar", kLamp[std::clamp(view.lampEra, 0, 4)] * (3.5 * view.afar));
    setFloat(prog, "uDissolve", 1.0 - view.fade);
    setFloat(prog, "uCityTop", view.cityTopM);
    setVec3(prog, "uSunSite", dvec3(dot(view.sunDir, view.east), dot(view.sunDir, view.up), dot(view.sunDir, view.north)));
    // While the sun's shadow maps are drawn nothing is lit, so nothing reads the shadows.
    setFloat(prog, "uCityMap", view.cityHeightTex && !sunShadowState().drawing ? 1.0 : 0.0);
    bindSunShadows(prog, view.originKm, view.east, view.up, view.north);
    glActiveTexture(GL_TEXTURE5);
    glBindTexture(GL_TEXTURE_2D, view.cityHeightTex);
    setInt(prog, "uCityHeight", 5);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_3D, noise);
    setInt(prog, "uNoise", 0);
}

}  // namespace wx
