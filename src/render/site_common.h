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
    float shown = 1;          // how much of it is drawn, 0 to 1 (a far tree handing over to the far forest)
};
// A tree of the far forest, kept on the GPU in the metres of a view fixed on the ground near the eye
// (prop.shown: the share of the trees it stands for that grow in groves), and how much higher than its
// foot the ground is drawn at each level of detail of the terrain's mesh (DrawnGround), metres.
struct WildFarProp {
    WildProp prop;
    float drawnM[8] = {};
};
// One of the models of the open ground a far forest tree is told apart by and drawn with (the props of
// PlazaLifeRenderer): its kind, its ground, and its reach in metres.
struct WildFarModel {
    int kind = 0;              // PropKind
    bool arid = false;
    float height = 1, radius = 1;
};
// How the far forest is shown round the eye: it takes over from the trees of the groves and the large
// trees over these distances (metres), by the share of each it stands for, and fades away into the colour
// of the ground towards its edge; `coarsestKm`: the ground under it is drawn at its coarsest level of
// detail beyond this, each finer level from half as far (DrawnGround::coarsestKm).
struct WildFarReach {
    float grove[2] = {340, 410}, large[2] = {760, 880}, edge[2] = {2250, 2910};
    float coarsestKm = 100;
};
// The far forest is handed to the GPU again (in the metres of a view fixed on the ground under the eye)
// at the latest once the eye has gone this far from where it was fixed.
constexpr double kWildFarAnchorM = 150.0;
// The trees and animals of the open ground cast their shadows on the sun's maps this far round the eye.
constexpr double kWildShadowM = 140.0;

// Another player on foot, drawn as a person of the crowd.
struct PilotFigure {
    dvec3 atM;                // the feet, in the site's metres
    double heading = 0;       // radians from north towards east
    double lookPitch = 0;     // radians, up
    double walked = 0;        // metres
    double paceMS = 0;        // how fast they go now
    uint32_t seed = 0;        // tells one from another: the same person for everyone
    // In water: how high its surface is over the feet (metres), how much he swims (0 on his feet .. 1),
    // where he is in his strokes (radians) and how much of them shows (0 treading water .. 1).
    double waterM = 0, swimming = 0, stroke = 0, stroking = 0;
    dvec3 movedM;             // how far he went since the last frame, in the site's metres
};

// How bright the lamps of a city are together from tens of kilometres: still short of white.
inline constexpr double kGateGlow = 0.75;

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
    GateStyle gateStyle = GateStyle::PrismaticArch;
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
    float foliage[3] = {1, 1, 1};            // the world's shade of the leaves of the wild trees and shrubs (flora.h)
    dvec3 shipM;              // where the ship is, in the site's metres, and the way it points
    dvec3 shipDir{0, 0, 1};
    double shipShadow = 0;    // 0 = no shadow of the ship on the ground .. 1 = the ship stands on it
    bool shipHere = false;    // shipM and shipDir are those of the player's ship, at or over this place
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
    int lampPeople = 0;           // and the people who built and light it, as People (peoples.h): its colours from afar
    GLuint lightMapTex = 0;       // the map of another people's pools of light (alienLightMap), or 0
    double lightMapHalfM = 0;
    int lightMapSize = 0;
    double afar = 0;              // 1 from so far that its houses are seen as one patch, its lamps as one pool of light
    double cityKm = 1;            // the radius of the city
    double pixelM = 0;            // metres a pixel spans a kilometre away; 0: its details are never run together
    double steady = 0;            // 1 when the picture is blended over the frames (temporal antialiasing): the
                                  // houses can be left apart until they are smaller, they no longer seethe
    SitePortrait portrait;
    std::vector<PilotFigure> pilots;
};

// The colour of the air, for the haze and the shadows of what stands on the ground: pale and light by
// day, warm where the sun is low or just below the horizon, a faint cool light at night. `sunUp` is the
// cosine of the sun's height at the place. It mirrors the sky of the planet renderer's shaders.
inline void airHazeColor(PlanetType type, bool atmosphere, double sunUp, float out[3]) {
    if (!atmosphere) {
        out[0] = out[1] = out[2] = 0.03f;
        return;
    }
    const float air[3] = {type == PlanetType::Desert ? 0.85f : 0.35f, type == PlanetType::Desert ? 0.62f : 0.55f,
                          type == PlanetType::Desert ? 0.45f : 1.0f};
    const float pale[3] = {0.60f, 0.74f, 0.95f};
    const float warm[3] = {0.95f, 0.40f, 0.16f};
    const float glow[3] = {0.018f, 0.028f, 0.050f};
    const double day = smoothstep(-0.10, 0.35, sunUp);
    const double tw = smoothstep(-0.45, -0.12, sunUp) * (1.0 - smoothstep(0.02, 0.28, sunUp));
    const double night = 1.0 - smoothstep(-0.35, -0.10, sunUp);
    for (int i = 0; i < 3; ++i) out[i] = float((air[i] * 0.58 + pale[i] * 0.42) * day + warm[i] * tw * 0.28 + glow[i] * night);
}

// Half the side of the square of ground that the map of the city's heights covers, in metres.
constexpr double kCityMapHalfM = 3900.0;   // room for the largest city (site.h)

// The far forest, kept on the GPU (WildFarProp, WildFarReach): how much of a tree of it is shown, and
// how much higher than its foot the ground under it is drawn, from its distance to the eye.
inline const char* const kFarForestGlsl = R"(
uniform float uFar;            // 1 while the far forest is drawn
uniform vec4 uFarHandOver;     // where it takes over from the trees of the groves (x to y) and the large ones (z to w), metres
uniform vec2 uFarEdge;         // and where it fades away at its edge
uniform float uFarCoarsestKm;  // the ground is drawn at its coarsest beyond this, each finer level from half as far
// By the share of the trees it stands for that grow in groves.
float farShown(float distM, float groves) {
    return mix(smoothstep(uFarHandOver.z, uFarHandOver.w, distM), smoothstep(uFarHandOver.x, uFarHandOver.y, distM), groves) *
           (1.0 - smoothstep(uFarEdge.x, uFarEdge.y, distM));
}
float drawnAt(vec4 d0, vec4 d1, int k) { return k < 4 ? d0[max(k, 0)] : (k < 8 ? d1[k - 4] : 0.0); }
// Where one level of the ground gives way to the next, the two are blended (as the roads do).
float farLift(vec4 d0, vec4 d1, float distM) {
    float level = log2(uFarCoarsestKm / max(distM * 0.001, 1e-3)), change = floor(level + 0.5), past = level - change;
    return mix(drawnAt(d0, d1, int(change)), drawnAt(d0, d1, int(change) + 1), smoothstep(-0.3, 0.3, past));
}
)";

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
uniform vec3 uGroundAfar;     // the mean of its streets, yards and gardens, as they are seen near by
uniform vec3 uGroundGarden;   // the gardens among them: a little lighter and greener than the trodden earth
uniform vec3 uCountry;        // the grass outside the city
uniform float uAfar, uPixelM, uSteady;
uniform mat3 uToPlan;        // from a pixel to the ground of the site: its place there over the radius of the city
uniform float uCityKm;
uniform sampler3D uNoise;
// The pools of light of another people's lights added up (alienLightMap), over a square of
// 2 uLightMapHalf metres round the centre; uLightMapHalf is 0 when there is none.
layout(binding = 13) uniform sampler2D uLightMap;
uniform float uLightMapHalf;
uniform float uLightMapTexel;
// Their light round a point of the site (metres): at the level of detail given, or as the pixel asks (lod < 0).
vec3 lightMapAt(vec2 m, float lod) {
    if (uLightMapHalf <= 0.0) return vec3(0.0);
    vec2 uv = m / (2.0 * uLightMapHalf) + 0.5;
    if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) return vec3(0.0);
    return lod < 0.0 ? texture(uLightMap, uv).rgb : textureLod(uLightMap, uv, lod).rgb;
}
// The light of the air round a surface, one look everywhere near the ground: cool from the sky above
// and warm from the ground that bounces it back below, so that a shaded side and a shadowed floor read
// as open air and not as grey. `uSky` is the colour of the air at the hour.
vec3 skyAbove() { return uSky * 0.62 + 0.008; }
vec3 skyBelow() { return vec3(0.34, 0.24, 0.15) * (dot(uSky, vec3(0.3, 0.5, 0.2)) * 1.05 + 0.02); }
// The light of the air on a face of normal n, `open` the share of the sky it sees (less inside a crown
// or at the foot of a trunk).
vec3 skyAmbient(vec3 n, float open) { return mix(skyBelow(), skyAbove(), 0.5 + 0.5 * dot(n, uAxesUp)) * open; }
#define CITY_HEIGHTS
// The city's buildings as a map of roof heights over the ground (metres).
uniform sampler2D uCityHeight;
uniform float uCityMap;        // 1 when the map holds a city, 0 otherwise
uniform float uCityTop = 330.0;   // metres: nothing on the map of the roofs is higher
float cityHeightAt(vec2 xz, float lod) { return textureLod(uCityHeight, xz / 7800.0 + 0.5, lod).r; }
// Sunlight, and the light of the sky and of the ground round it, so that walls in the shade keep their
// own colour. The sun is warm and dim while it is low and gone a little below the horizon; at night the
// moon opposite it keeps the shapes readable.
vec3 lit(vec3 albedo, vec3 n) {
    float sunUp = dot(uAxesUp, uSunDir);
    float lowSun = smoothstep(-0.02, 0.30, sunUp);
    vec3 sun = uSunColor * mix(vec3(1.0, 0.45, 0.20), vec3(1.0), lowSun) * smoothstep(-0.055, 0.02, sunUp) * mix(0.40, 1.0, lowSun);
    vec3 moon = uNight * vec3(0.022, 0.032, 0.055) * (0.35 + 0.65 * max(dot(n, -uSunDir), 0.0));
    return albedo * (max(dot(n, uSunDir), 0.0) * sun + skyAmbient(n, 1.0) + moon + 0.02);
}
// Noise stretched to use the whole range from 0 to 1.
float rich(vec3 p) { return clamp((texture(uNoise, p).r - 0.5) * 2.6 + 0.5, 0.0, 1.0); }
// 1 where a pattern of that size is still larger than a pixel, 0 where it would only shimmer.
float visible(float size, float coord) { return 1.0 - smoothstep(0.25, 0.7, fwidth(coord) / size); }
// The colour that the roofs, the streets and the gardens of the city have together round a place of its
// plan (over its radius), where a pixel spans `px` metres: from the map of its roofs, so that the close
// blocks of its middle, its towers and its thinning outskirts stay apart from each other.
vec3 cityMass(vec2 plan, float px, float quarter) {
    float r = length(plan), built = 0.5, tall = 0.0, within = 1.0;
    if (uCityMap > 0.5) {
        float lod = clamp(log2(max(px, 1.0) / 3.8) + 1.0, 4.0, 9.0);
        vec2 m = plan * uCityKm * 1000.0;
        float h = cityHeightAt(m, lod) / max(uCityTop, 1.0), near = cityHeightAt(m, lod + 1.5) / max(uCityTop, 1.0);
        built = h / (h + 0.022);
        tall = smoothstep(0.03, 0.22, mix(h, near, 0.5));
        // It does not end along a line: where few houses stand round a place, whole patches of it are
        // as green as the country outside, the more the nearer the edge.
        float about = cityHeightAt(m, 8.2) / max(uCityTop, 1.0), torn = rich(vec3(plan * 3.7, 0.23)) * 0.6 + rich(vec3(plan * 11.0, 0.59)) * 0.4;
        within = smoothstep(-0.16, 0.16, about / (about + 0.022) * 1.9 - 0.16 - torn);
    }
    vec3 open = mix(uRoofsAfar * vec3(1.65, 1.50, 1.22), uRoofsAfar * vec3(0.62, 0.74, 0.36), smoothstep(0.35, 0.85, r + 0.5 * (quarter - 0.5)));
    vec3 tone = mix(open, uRoofsAfar, clamp(built * 1.5, 0.0, 1.0));
    tone *= mix(vec3(1.0), vec3(0.36, 0.43, 0.52), tall);       // shade between the towers
    // Its quarters are not all of one kind, and its avenues part them as long as there is room for them.
    vec2 net = plan * uCityKm / 0.55, across = abs(fract(net) - 0.5), wide = max(fwidth(net), vec2(0.05));
    vec2 avenues = (1.0 - smoothstep(wide * 0.4, wide * 1.1, across)) * min(0.06 / wide, vec2(1.0)) * (1.0 - smoothstep(0.2, 0.5, fwidth(net)));
    tone *= 1.0 + 0.16 * built * max(avenues.x, avenues.y);
    tone *= 0.50 + 1.0 * clamp((quarter - 0.5) * 2.2 + 0.5, 0.0, 1.0);
    // The more air lies between, the stronger its own contrasts, or it would be one pale stain.
    vec3 mean = uRoofsAfar * 1.05;
    return mix(uCountry, mean * pow(max(tone, vec3(0.001)) / mean, vec3(mix(1.0, 1.9, smoothstep(25.0, 85.0, px)))), within);
}
// The same for the ground between its houses: its streets, yards and gardens in their own mean colour,
// darker the closer and higher the roofs round them, whose shade they lie in, so that from afar they
// part the houses as they do near by instead of taking the colour of the roofs.
vec3 groundMass(vec2 plan, float px) {
    float within = 1.0, shade = 0.0;
    if (uCityMap > 0.5) {
        float lod = clamp(log2(max(px, 1.0) / 3.8) + 1.0, 1.5, 9.0);
        vec2 m = plan * uCityKm * 1000.0;
        float h = max(cityHeightAt(m, lod), 0.85 * cityHeightAt(m, lod + 1.5));
        shade = smoothstep(0.2, 6.0, h);
        float about = cityHeightAt(m, 8.2) / max(uCityTop, 1.0), torn = rich(vec3(plan * 3.7, 0.23)) * 0.6 + rich(vec3(plan * 11.0, 0.59)) * 0.4;
        within = smoothstep(-0.16, 0.16, about / (about + 0.022) * 1.9 - 0.16 - torn);
    }
    // Its own mottle of yards and gardens, each in its own share of trodden earth and green, so that the
    // gaps read as ground between the houses and not as one wash of their roofs' colour. The mottle is of
    // the size of its blocks and lanes, not of the city: at the size of the city the whole town would
    // take one value and read as one wash again.
    vec2 metres = plan * uCityKm * 1000.0;
    float yards = rich(vec3(metres / 46.0, 0.61)) * 0.6 + rich(vec3(metres / 140.0, 0.29)) * 0.4;
    vec3 ground = mix(uGroundAfar * vec3(0.66, 0.62, 0.52), uGroundGarden, smoothstep(0.30, 0.70, yards));
    // The lanes between the blocks, as darker trodden ground while they are wider than a pixel.
    vec2 block = abs(fract(metres / 64.0) - 0.5) * 64.0;
    float lane = 1.0 - smoothstep(3.0, 8.0, min(block.x, block.y));
    lane *= visible(0.16, metres.x / 64.0) * visible(0.16, metres.y / 64.0);
    ground = mix(ground, uGroundAfar * vec3(0.45, 0.42, 0.36), lane);
    return mix(uCountry, ground * (1.0 - 0.5 * shade), within);
}
// What lies outside the city's blocks keeps its own colour there: 1 for a fragment of open country.
float openCountry = 0.0;
// 1 for a fragment of the ground between the houses (groundMass), 0 for what stands on it.
float cityGround = 0.0;
// Metres of the ground a pixel spans along its longest side, where a shader knows it (0: as far as the
// distance alone says): seen low over a city, a pixel stretches over several of them away from the eye.
float footprintM = 0.0;
// Aerial perspective: past the first hundred metres the air veils what is far, so the farthest towers
// fade into the colour of the sky at the horizon.
vec3 haze(vec3 col, float distKm) {
    float veil = 1.0 - exp(-max(distKm - 0.12, 0.0) / (uHazeKm > 0.0 ? uHazeKm : 2.6));
    // From where its houses and streets are only a few pixels wide, one pixel would be a roof and the
    // next a street, and all of them would change as the camera moves. There it takes by degrees the
    // colour that they have together round each place, and its lamps and windows add up to one light;
    // already in part where a pixel spans a few metres, or the edges of the houses would seethe.
    vec3 lights = vec3(0.0);
    float stretched = uPixelM > 0.0 ? footprintM : 0.0, px = max(distKm * uPixelM, 0.5 * stretched);
    // Blended over the frames, a pixel holds the average of what it spans: they are left apart further.
    float together = mix(max(smoothstep(mix(2.2, 5.0, uSteady), mix(13.0, 22.0, uSteady), px), smoothstep(mix(4.0, 7.0, uSteady), mix(14.0, 22.0, uSteady), stretched)), uAfar, uNight) * (1.0 - openCountry);
    if (together > 0.0 || uAfar > 0.0) {
        vec3 at = uToPlan * vec3(gl_FragCoord.xy, 1.0);
        // At a grazing angle the ground passes through the projection of the eye and at.z goes to zero:
        // there the plan is not a place of the site but a wash of noise, and no mass of it may be read.
        vec2 plan = at.xy / (abs(at.z) < 1e-5 ? (at.z < 0.0 ? -1e-5 : 1e-5) : at.z);
        float quarter = textureLod(uNoise, vec3(plan * 0.9, 0.37), 0.0).r * 0.6 + textureLod(uNoise, vec3(plan * 2.6, 0.71), 0.0).r * 0.4;
        vec3 mass = cityGround > 0.5 ? groundMass(plan, px) : cityMass(plan, px, quarter);
        col = mix(col, lit(mass, uAxesUp), 0.94 * together);
        // Bright in the middle and dim towards its edge, some quarters more than others; what stands out
        // is the net of its avenues, as long as it is wider than a pixel.
        vec2 net = plan * uCityKm / 0.55, across = abs(fract(net) - 0.5), wide = max(fwidth(net), vec2(0.05));
        vec2 lamps = (1.0 - smoothstep(wide * 0.5, wide * 1.2, across)) * (1.0 - smoothstep(0.25, 0.6, fwidth(net)));
        float share = 0.75 + 0.55 * max(lamps.x, lamps.y);
        if (uLightMapHalf > 0.0) {
            // Another people's lights where they stand: the mean of their pools round the pixel, the
            // brighter the further, for a lamp outshines the pool it throws.
            float lod = max(log2(max(px, 0.01) / uLightMapTexel), 0.0);
            lights = uLightsAfar * uNight * lightMapAt(plan * uCityKm * 1000.0, lod) * mix(1.0, 7.0, smoothstep(0.0, 5.0, lod));
        } else {
            lights = uLightsAfar * uNight * (0.12 + exp(-3.0 * dot(plan, plan))) * (0.35 + 1.1 * quarter) * share;
        }
        col *= 1.0 - 0.5 * uAfar * uNight;       // its own lamps are in that light
    }
    return mix(col, uSky * (1.0 - uNight) * 1.1, veil) + lights;
}
// What is built and stands up from the ground, kilometres away, takes a little of the colour of the
// air even where the air is clear (haze() alone hardly veils it then): the far houses of a city stand
// out lighter against the dark of their own mass, as they do seen across the country.
vec3 airAfar(vec3 col, float distKm) {
    float veil = (1.0 - exp(-max(distKm - 1.0, 0.0) / 30.0)) * (1.0 - uNight);
    return mix(col, mix(vec3(dot(uSky, vec3(0.3, 0.5, 0.2))), uSky, 0.45) * 0.75, veil);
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
)";
// The shadows of a city, for any shader that knows where its fragment is in the site's metres: the
// site's own programs, and the ship.
inline const char* const kCityShadowGlsl = R"(
#ifndef CITY_HEIGHTS
// The city's buildings as a map of roof heights over the ground (metres), to cast their shadows.
uniform sampler2D uCityHeight;
uniform float uCityMap;        // 1 when the map holds a city, 0 otherwise
uniform float uCityTop = 330.0;   // metres: nothing on the map of the roofs is higher
float cityHeightAt(vec2 xz, float lod) { return textureLod(uCityHeight, xz / 7800.0 + 0.5, lod).r; }
#endif
uniform vec3 uSunSite;         // direction of the sun in the site's axes (x east, y up, z north)
// Share of the sunlight that reaches a point given in the site's metres: 0 in the shadow of a building,
// 1 in the open, with a soft edge that widens with the distance to what casts the shadow.
// Near the camera the sun's shadow maps answer (kSunShadowGlsl); beyond them, the map of roof heights.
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

// 1 on the lawn of a snow world, 0 on a green or a sandy one: the town's own ground is trodden and
// dirty under the snow of the country, and not the white of it (see uGroundAfar and uGroundGarden).
inline double siteSnowLawn(const float* lawn) {
    const dvec3 c(lawn[0], lawn[1], lawn[2]);
    return smoothstep(0.42, 0.60, dot(c, dvec3(0.30, 0.59, 0.11))) * smoothstep(-0.03, 0.05, c.z - c.x);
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
    static const dvec3 kRoofs[5] = {{0.60, 0.55, 0.50}, {0.30, 0.24, 0.14}, {0.27, 0.165, 0.12}, {0.25, 0.225, 0.205}, {0.295, 0.305, 0.325}};
    static const dvec3 kPatch[5] = {{0.60, 0.55, 0.50}, {0.46, 0.38, 0.24}, {0.58, 0.41, 0.30}, {0.56, 0.51, 0.45}, {0.62, 0.64, 0.67}};
    // From further and further it takes the paler colour of its patch, which stands out through the mist.
    const double out = smoothstep(35.0, 120.0, length(view.originKm));
    dvec3 roofs = kRoofs[std::clamp(view.era, 0, 4)], patch = kPatch[std::clamp(view.era, 0, 4)];
    if (alienPeople(People(view.lampPeople))) {
        // Another people's roofs together: the Oomri's tinted shells, the Vessik's dark crystal, the
        // Taluun's clay, tiles and gardens.
        static const dvec3 kAlienRoofs[4] = {{0, 0, 0}, {0.44, 0.37, 0.31}, {0.19, 0.16, 0.29}, {0.40, 0.26, 0.16}};
        roofs = kAlienRoofs[std::clamp(view.lampPeople, 1, 3)];
        patch = roofs * 1.6;
    }
    setVec3(prog, "uRoofsAfar", (roofs * (1.0 - out) + patch * out) * (view.lampEra == 0 && !alienPeople(People(view.lampPeople)) ? 0.7 : 1.0));
    setVec3(prog, "uCountry", dvec3(view.lawn[0], view.lawn[1], view.lawn[2]) * 1.15);
    // Its streets and yards with the gardens among them: worn earth and cobbles, then stone setts, then
    // the paving of the last era kept dark, so that its towers stand out against it; about half of the
    // older ones is grass.
    static const dvec3 kGround[5] = {{0.30, 0.27, 0.20}, {0.30, 0.25, 0.17}, {0.27, 0.26, 0.20}, {0.25, 0.245, 0.235}, {0.24, 0.25, 0.28}};
    const dvec3 lawn(view.lawn[0], view.lawn[1], view.lawn[2]);
    const double green = view.era <= 2 ? 0.40 : view.era == 3 ? 0.25 : 0.30;
    // On a snow world the country is the white of the snow; the town's own ground is trodden under it,
    // a grey of beaten snow and earth, and its gardens a little lighter than that, never the white.
    const double snow = siteSnowLawn(view.lawn);
    const dvec3 worn = kGround[std::clamp(view.era, 0, 4)] * (1.0 - green) + lawn * (1.3 * green);
    setVec3(prog, "uGroundAfar", worn * (1.0 - snow) + dvec3(0.34, 0.35, 0.38) * snow);
    setVec3(prog, "uGroundGarden", (worn * 0.55 + lawn * 1.15 * 0.45) * (1.0 - snow) + dvec3(0.50, 0.51, 0.54) * snow);
    setFloat(prog, "uAfar", view.afar);
    setFloat(prog, "uPixelM", view.pixelM);
    setFloat(prog, "uSteady", view.steady);
    if (view.afar > 0.0 || view.pixelM > 0.0) {
        // The window's x, y and 1 as linear functions of a point of its ground, and back.
        GLint port[4];
        glGetIntegerv(GL_VIEWPORT, port);
        const float* m = view.viewProj.m;
        auto row = [&](int r) { return dvec3(double(m[r]), double(m[4 + r]), double(m[8 + r])); };
        const double cityKm = std::max(view.cityKm, 0.05);
        const dvec3 w = row(3), x = (row(0) + w) * (0.5 * port[2]) + w * double(port[0]), y = (row(1) + w) * (0.5 * port[3]) + w * double(port[1]);
        const dvec3 e = view.east * cityKm, n = view.north * cityKm, o = view.originKm;
        const dvec3 a(dot(x, e), dot(y, e), dot(w, e)), b(dot(x, n), dot(y, n), dot(w, n)), c(dot(x, o), dot(y, o), dot(w, o));
        const dvec3 r0 = cross(b, c), r1 = cross(c, a), r2 = cross(a, b);        // the inverse but for a factor, which the division drops
        const double k = 1.0 / std::max(length(r0) + length(r1) + length(r2), 1e-30);
        const float back[9] = {float(r0.x * k), float(r1.x * k), float(r2.x * k), float(r0.y * k), float(r1.y * k), float(r2.y * k),
                               float(r0.z * k), float(r1.z * k), float(r2.z * k)};
        glUniformMatrix3fv(glGetUniformLocation(prog, "uToPlan"), 1, GL_FALSE, back);
        setFloat(prog, "uCityKm", cityKm);
    }
    // As bright as the middle of the pool of its patch (SettlementRenderer), which it stands in.
    static const dvec3 kLamp[5] = {{0, 0, 0}, dvec3(1.0, 0.45, 0.15) * 0.14, dvec3(1.0, 0.56, 0.23) * 0.34, dvec3(1.0, 0.66, 0.34) * 0.70, dvec3(0.85, 0.90, 1.0) * 0.85};
    dvec3 afarLamp = kLamp[std::clamp(view.lampEra, 0, 4)];
    if (view.lampEra > 0 && alienPeople(People(view.lampPeople))) {
        const float* own = peopleLook(People(view.lampPeople)).light;
        afarLamp = dvec3(own[0], own[1], own[2]) * std::max(length(afarLamp) / std::sqrt(1.0 + 0.66 * 0.66 + 0.34 * 0.34), 0.45);
    }
    // With a map of another people's lights, their own colours come from the map.
    if (view.lightMapTex) afarLamp = dvec3(1.0, 1.0, 1.0);
    setVec3(prog, "uLightsAfar", afarLamp * (kGateGlow * view.afar));
    setFloat(prog, "uLightMapHalf", view.lightMapTex ? view.lightMapHalfM : 0.0);
    setFloat(prog, "uLightMapTexel", view.lightMapTex ? 2.0 * view.lightMapHalfM / std::max(view.lightMapSize, 1) : 1.0);
    glActiveTexture(GL_TEXTURE13);
    glBindTexture(GL_TEXTURE_2D, view.lightMapTex);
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

// Sets the uniforms of kFarForestGlsl: the far forest's reach, or none (uFar 0) when it is not drawn.
inline void setFarReach(GLuint prog, const WildFarReach* reach) {
    setFloat(prog, "uFar", reach ? 1.0 : 0.0);
    if (!reach) return;
    glUniform4f(glGetUniformLocation(prog, "uFarHandOver"), reach->grove[0], reach->grove[1], reach->large[0], reach->large[1]);
    glUniform2f(glGetUniformLocation(prog, "uFarEdge"), reach->edge[0], reach->edge[1]);
    setFloat(prog, "uFarCoarsestKm", reach->coarsestKm);
}

}  // namespace wx
