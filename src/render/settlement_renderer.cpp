#include "render/settlement_renderer.h"

#include <cmath>
#include <string>

#include "core/hash.h"
#include "render/gl_util.h"

namespace wx {

namespace {

// Lights: points of the ground in the planet's own frame. Each glows as a soft disc a few metres
// across; from further than that it stays a pixel and a half wide and dims, so that a village far
// away is a speck and a city a patch of light.
const char* kLightVs = R"(#version 450 core
layout(location=0) in vec4 aPos;      // km from the planet's centre, in its own frame; w: brightness
layout(location=1) in vec3 aColour;
uniform mat4 uViewProj;
uniform mat3 uSpin;
uniform vec3 uCentre, uSunBody;
uniform float uPpr;
out vec3 vColour;
void main() {
    vec3 up = normalize(aPos.xyz);
    float night = 1.0 - smoothstep(-0.10, 0.06, dot(up, uSunBody));
    vec3 rel = uCentre + uSpin * aPos.xyz;
    float dist = length(rel);
    // Raised a little with the distance, above the coarse ground of the far terrain.
    rel += uSpin * up * (0.003 + dist * 0.0012);
    gl_Position = uViewProj * vec4(rel, 1.0);
    // Close by, the windows and lamps of the buildings take over.
    float b = aPos.w * night * smoothstep(0.5, 1.6, dist) * clamp(4.5 / dist, 0.07, 1.0);
    gl_PointSize = clamp(0.012 / dist * uPpr, 2.0, 6.0);
    vColour = aColour * b;
    if (b <= 0.0) gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
})";
const char* kLightFs = R"(#version 450 core
in vec3 vColour;
out vec4 oCol;
void main() {
    vec2 c = gl_PointCoord * 2.0 - 1.0;
    float f = max(0.0, 1.0 - dot(c, c));
    oCol = vec4(vColour * f * f, 1.0);
})";

// The same layout of the ground round a settlement as settlements.cpp works out (fieldParcelAt,
// roadDistanceM), so that what is drawn is where the trees keep off.
const char* kGroundLayoutGlsl = R"(
uint ghash(uint x) { x ^= x >> 16; x *= 0x7feb352du; x ^= x >> 15; x *= 0x846ca68bu; x ^= x >> 16; return x; }
float gunit(uint h) { return float(h >> 8u) * (1.0 / 16777216.0); }
const vec2 kParcel = vec2(74.0, 46.0);
const float kPi = 3.14159265;
vec2 parcelPoint(uint seed, ivec2 c, out uint h) {
    h = ghash(uint(c.x) ^ ghash(uint(c.y) ^ ghash(seed)));
    return (vec2(c) + 0.5 + (vec2(gunit(h), gunit(ghash(h))) - 0.5) * 0.8) * kParcel;
}
// The parcel under a point: its hash, the distance to its edge, its middle, and the point in the
// turned frame of the parcels.
uint parcelAt(uint seed, vec2 p, out float edge, out vec2 centre, out vec2 q) {
    float turn = gunit(ghash(seed ^ 7u)) * kPi;
    float c = cos(turn), s = sin(turn);
    q = vec2(p.x * c + p.y * s, -p.x * s + p.y * c);
    ivec2 g = ivec2(floor(q / kParcel)), best = g;
    float d = 1e30;
    uint id = 0u;
    vec2 a = vec2(0.0);
    for (int i = -1; i <= 1; ++i)
        for (int j = -1; j <= 1; ++j) {
            uint h;
            vec2 pt = parcelPoint(seed, g + ivec2(i, j), h);
            float dd = dot(q - pt, q - pt);
            if (dd < d) { d = dd; a = pt; id = h; best = g + ivec2(i, j); }
        }
    edge = 1e30;
    for (int i = -1; i <= 1; ++i)
        for (int j = -1; j <= 1; ++j) {
            if (i == 0 && j == 0) continue;
            uint h;
            vec2 pt = parcelPoint(seed, best + ivec2(i, j), h);
            vec2 dir = pt - a;
            float len = length(dir);
            if (len < 1e-4) continue;
            edge = min(edge, dot((pt + a) * 0.5 - q, dir / len));
        }
    centre = a;
    return id;
}
bool parcelSown(uint id, vec2 centre, float builtM, float fieldsM) {
    float r = length(centre), out01 = (r - builtM) / max(fieldsM - builtM, 1.0);
    return r > builtM * 0.85 && r < fieldsM * (0.72 + 0.28 * gunit(ghash(id ^ 3u))) && gunit(ghash(id ^ 5u)) < 1.08 - 0.55 * out01;
}
float roadOffset(uint seed, int exit, float t) {
    float phase = gunit(ghash(seed ^ (0x9E37u * uint(exit + 1)))) * 2.0 * kPi;
    return 9.0 * sin(t * (2.0 * kPi / 160.0) + phase) * smoothstep(0.0, 50.0, t);
}
float roadDistance(uint seed, vec4 exits, int count, vec2 p, float reach) {
    float best = 1e9;
    for (int k = 0; k < count; ++k) {
        float c = cos(exits[k]), s = sin(exits[k]);
        float t = p.x * c + p.y * s;
        if (t < 0.0 || t > reach) continue;
        best = min(best, abs(-p.x * s + p.y * c - roadOffset(seed, k, t)));
    }
    return best;
}
)";

// The light of the sky and the veil of the air, as the terrain round them has them.
const char* kFarLightGlsl = R"(
uniform vec3 uSunDir, uSunColor, uSky;
uniform float uAir;
vec3 farLit(vec3 albedo, vec3 n, vec3 up) {
    vec3 ambient = vec3(0.015) + uSky * uAir * 0.20 * (0.65 + 0.35 * max(dot(n, up), 0.0));
    return albedo * (max(dot(n, uSunDir), 0.0) * uSunColor + ambient);
}
vec3 farVeil(vec3 col, float distKm) { return mix(col, uSky * 0.9, (1.0 - exp(-max(distKm - 0.5, 0.0) / 70.0)) * 0.6 * uAir); }
)";

// Blocks: a box from the ground to the building's height, and on the older houses a gabled roof
// along their longer side, turned as the building stands. Far off, where a house would be less than
// a pixel or two, it grows a little, so that a village stays a cluster of roofs and not a haze.
const char* kBlockVs = R"(#version 450 core
layout(location=0) in vec3 aPos;      // box: x, z in -1..1, y in 0..1; roof: the same, ridge at y = 1
layout(location=1) in vec3 aNormal;
layout(location=2) in vec4 aBox;      // x, z, half width, half depth (metres)
layout(location=3) in vec4 aInfo;     // height, slot, seed, yaw
const int kSlots = 64;
uniform vec3 uOrigin[kSlots], uEast[kSlots], uUp[kSlots], uNorth[kSlots];
uniform mat4 uViewProj;
uniform float uPlanetR, uRoof, uPpr;  // uRoof: 1 when drawing the roofs
uniform int uEra;
out vec3 vNormal, vRel, vLocalNormal;
out vec3 vLocal;                      // metres in the building: along x, height, along z
flat out float vSeed, vRoof, vHeight, vGrow;
flat out vec3 vUpS;
void main() {
    int s = int(aInfo.y);
    float h = aInfo.x, hw = aBox.z, hd = aBox.w;
    vec3 centre = uOrigin[s] + (uEast[s] * aBox.x + uNorth[s] * aBox.y) * 0.001;
    float px = length(centre) * 1000.0 / uPpr;          // metres a pixel spans there
    float grow = clamp(1.1 * px / max(min(hw, hd), 0.5), 1.0, 2.5);
    hw *= grow;
    hd *= grow;
    h *= mix(1.0, grow, 0.6);
    vec3 p = aPos, n = aNormal;
    float roofH = 0.0;
    if (uRoof > 0.5) {
        bool pitched = uEra <= 2 || (uEra == 3 && h < 16.0);
        roofH = pitched ? min(hw, hd) * (uEra == 1 ? 1.25 : 0.8) : 0.0;
        // The ridge runs along the longer side.
        if (hd > hw) { p = vec3(p.z, p.y, p.x); n = vec3(n.z, n.y, n.x); }
        p.xz *= 1.1;
    }
    vec3 local = vec3(p.x * hw, uRoof > 0.5 ? h + p.y * roofH : mix(-3.0, h, p.y), p.z * hd);
    vLocalNormal = n;
    float c = cos(aInfo.w), sn = sin(aInfo.w);
    vec3 m = vec3(aBox.x + local.x * c - local.z * sn, local.y, aBox.y + local.x * sn + local.z * c);
    vec3 nm = vec3(n.x * c - n.z * sn, n.y, n.x * sn + n.z * c);
    m.y -= (m.x * m.x + m.z * m.z) / (2.0 * uPlanetR);
    vRel = uOrigin[s] + (uEast[s] * m.x + uUp[s] * m.y + uNorth[s] * m.z) * 0.001;
    vNormal = uEast[s] * nm.x + uUp[s] * nm.y + uNorth[s] * nm.z;
    vLocal = local;
    vSeed = aInfo.z;
    vRoof = uRoof;
    vHeight = h;
    vGrow = grow;
    vUpS = uUp[s];
    gl_Position = uViewProj * vec4(vRel, 1.0);
    if (uRoof > 0.5 && roofH <= 0.0) gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
})";
const char* kBlockFs = R"(
in vec3 vNormal, vRel, vLocal, vLocalNormal;
flat in float vSeed, vRoof, vHeight, vGrow;
flat in vec3 vUpS;
uniform int uEra, uRuins;
uniform float uNight;
out vec4 oCol;
float hash(vec2 p) { return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453); }
void main() {
    vec3 n = normalize(vNormal);
    float k = fract(vSeed * 7.31), k2 = fract(vSeed * 13.7);
    // Colours of what the houses are built of (linear albedo, as the ground's).
    vec3 wall, roof;
    if (uEra == 1) {
        wall = mix(vec3(0.17, 0.12, 0.08), vec3(0.24, 0.18, 0.11), k);
        roof = mix(vec3(0.24, 0.19, 0.10), vec3(0.32, 0.26, 0.13), k2);
    } else if (uEra == 2) {
        wall = mix(vec3(0.40, 0.36, 0.29), vec3(0.55, 0.50, 0.42), k);
        roof = k2 < 0.55 ? mix(vec3(0.30, 0.10, 0.06), vec3(0.38, 0.15, 0.08), k) : k2 < 0.8 ? vec3(0.22, 0.14, 0.09) : vec3(0.10, 0.10, 0.12);
    } else if (uEra == 3) {
        wall = k < 0.6 ? mix(vec3(0.26, 0.11, 0.07), vec3(0.32, 0.15, 0.09), k2) : vec3(0.30, 0.29, 0.27);
        roof = k2 < 0.5 ? vec3(0.08, 0.08, 0.09) : vec3(0.28, 0.12, 0.07);
    } else {
        wall = mix(vec3(0.55, 0.58, 0.62), vec3(0.36, 0.42, 0.48), step(0.7, k));
        roof = mix(vec3(0.26, 0.28, 0.32), vec3(0.42, 0.45, 0.50), k2);
    }
    if (uRuins == 1) { wall *= 0.62; roof *= 0.55; }
    bool top = vRoof > 0.5 || n.y > 0.5 || dot(n, vUpS) > 0.7;
    // Rows of windows on the walls, a share of them lit at night; from afar, where a pane is less
    // than a pixel, their mean glow.
    float glow = 0.0;
    if (!top && uRuins == 0 && uEra >= 2) {
        float along = abs(vLocalNormal.x) > abs(vLocalNormal.z) ? vLocal.z : vLocal.x;
        vec2 cell = vec2(floor(along / 3.6), floor(vLocal.y / 3.4));
        vec2 f = vec2(fract(along / 3.6), fract(vLocal.y / 3.4));
        float pane = step(0.3, f.x) * step(f.x, 0.7) * step(0.35, f.y) * step(f.y, 0.75) * step(1.0, vLocal.y);
        float share = uEra == 2 ? 0.40 : 0.55;
        float fine = pane * step(hash(cell + vSeed * 13.0), share);
        float tiny = smoothstep(0.4, 1.5, fwidth(along) / 3.6);
        wall *= 1.0 - 0.35 * pane * (1.0 - tiny);
        glow = mix(fine, 0.16 * share * 1.8, tiny) * uNight;
    }
    // The walls darker at their foot, where the ground keeps the light off.
    float foot = top ? 1.0 : mix(0.65, 1.0, smoothstep(0.0, 3.0, vLocal.y));
    vec3 albedo = (top ? roof : wall) * foot;
    vec3 col = farLit(albedo, n, vUpS);
    vec3 lamp = uEra == 4 ? vec3(0.75, 0.88, 1.0) : vec3(1.0, 0.62, 0.28);
    col += lamp * glow * 2.4;
    oCol = vec4(farVeil(col, length(vRel)), 1.0);
})";

// The ground of a settlement: gardens, yards and its lanes where it is built, the roads that leave
// it, and round it the parcels of its fields in their crops, with hedges between them. Drawn over the
// terrain a little towards the camera, so that the coarse relief it follows is not hidden by the finer
// one of the terrain; nothing drawn after it is hidden by it.
const char* kPatchVs = R"(#version 450 core
layout(location=0) in vec4 aPos;      // slot, x, y, z (metres)
layout(location=1) in vec2 aEdge;     // edge, core
const int kSlots = 64;
uniform vec3 uOrigin[kSlots], uEast[kSlots], uUp[kSlots], uNorth[kSlots];
uniform mat4 uViewProj;
out vec3 vRel;
out vec2 vSite;
out float vEdge;
flat out float vCore;
flat out int vSlot;
flat out vec3 vUpS;
void main() {
    int s = int(aPos.x);
    vec3 m = vec3(aPos.y, aPos.z + 0.3, aPos.w);
    vRel = uOrigin[s] + (uEast[s] * m.x + uUp[s] * m.y + uNorth[s] * m.z) * 0.001;
    vSite = m.xz;
    vEdge = aEdge.x;
    vCore = aEdge.y;
    vSlot = s;
    vUpS = uUp[s];
    float dist = length(vRel);
    vec3 pulled = vRel * (1.0 - min((0.008 + dist * 0.03) / max(dist, 1e-4), 0.6));
    gl_Position = uViewProj * vec4(pulled, 1.0);
})";
const char* kPatchFs = R"(
in vec3 vRel;
in vec2 vSite;
in float vEdge;
flat in float vCore;
flat in int vSlot;
flat in vec3 vUpS;
const int kSlots = 64;
uniform uvec4 uSlotA[kSlots];   // seed, first lane, lanes, roads
uniform vec4 uSlotB[kSlots];    // built radius, fields radius, road half width, where the fields start
uniform vec4 uExits[kSlots];
uniform samplerBuffer uLanes;   // two texels a lane: (ax, az, bx, bz), (half width)
uniform int uEra, uFields;
uniform float uPpr, uNight;
out vec4 oCol;
float segDist(vec2 p, vec2 a, vec2 b) {
    vec2 d = b - a;
    float t = clamp(dot(p - a, d) / max(dot(d, d), 1e-6), 0.0, 1.0);
    return length(p - a - d * t);
}
float laneDistance(vec2 p) {
    float best = 1e9;
    uint first = uSlotA[vSlot].y, count = min(uSlotA[vSlot].z, 600u);
    for (uint i = 0u; i < count; ++i) {
        vec4 seg = texelFetch(uLanes, int(2u * (first + i)));
        float half_ = texelFetch(uLanes, int(2u * (first + i) + 1u)).x;
        best = min(best, segDist(p, seg.xy, seg.zw) - half_);
    }
    return best;
}
float vhash(vec2 p) { return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453); }
float vnoise(vec2 p) {
    vec2 i = floor(p), f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(vhash(i), vhash(i + vec2(1, 0)), f.x), mix(vhash(i + vec2(0, 1)), vhash(i + vec2(1, 1)), f.x), f.y);
}
vec3 cropColour(float h, int era) {
    if (era == 1) return h < 0.4 ? vec3(0.48, 0.38, 0.17) : h < 0.6 ? vec3(0.30, 0.215, 0.135) : h < 0.82 ? vec3(0.21, 0.33, 0.10) : vec3(0.36, 0.36, 0.17);
    if (era == 4) return h < 0.35 ? vec3(0.12, 0.24, 0.08) : h < 0.65 ? vec3(0.20, 0.33, 0.10) : h < 0.85 ? vec3(0.48, 0.38, 0.12) : vec3(0.36, 0.38, 0.42);
    // Ripe wheat, pale barley, young green, dark fodder, ploughed earth, fallow; rape in flower later on.
    if (h < 0.22) return vec3(0.60, 0.45, 0.13);
    if (h < 0.34) return vec3(0.54, 0.47, 0.25);
    if (h < 0.52) return vec3(0.21, 0.36, 0.10);
    if (h < 0.64) return vec3(0.11, 0.185, 0.065);
    if (h < 0.80) return vec3(0.23, 0.155, 0.095);
    if (era == 3 && h < 0.88) return vec3(0.66, 0.56, 0.05);
    return vec3(0.29, 0.28, 0.13);
}
void main() {
    float dist = length(vRel);
    float px = dist * 1000.0 / uPpr;                    // metres a pixel spans here
    uint seed = uSlotA[vSlot].x;
    float builtM = uSlotB[vSlot].x, fieldsM = uSlotB[vSlot].y, roadHalf = uSlotB[vSlot].z;
    float core = abs(vCore), r = length(vSite);
    float alpha = 0.0;
    vec3 ground = vec3(0.0), glow = vec3(0.0);
    vec3 earth = uEra >= 4 ? vec3(0.36, 0.37, 0.40) : uEra == 3 ? vec3(0.24, 0.235, 0.22) : vec3(0.40, 0.31, 0.20);
    float road = roadDistance(seed, uExits[vSlot], int(uSlotA[vSlot].w), vSite, fieldsM + 60.0);
    float roadCover = 1.0 - smoothstep(max(roadHalf, px * 0.7), max(roadHalf, px * 0.7) + max(0.6, px * 0.5), road);
    float lampLine = 0.0;
    float edge = 0.0;
    vec2 centre = vec2(0.0), q = vec2(0.0);
    uint id = 0u;
    bool sown = false;
    if (uFields == 1 && r > builtM * 0.7) {
        id = parcelAt(seed, vSite, edge, centre, q);
        sown = parcelSown(id, centre, uSlotB[vSlot].w, fieldsM);
    }
    // Whole parcels, so that the fields meet the houses along their hedges and not on a circle.
    bool field = sown && length(centre) > max(builtM, uSlotB[vSlot].w) && r > builtM - 45.0;
    if (r < builtM && !field) {
        // Built ground: gardens and yards, and the lanes between the houses.
        if (vCore < 0.0) {
            // Drawn in full by the settlement's own renderer, all but the roads out to its fields.
            if (roadCover <= 0.0 || r < builtM * 0.8) discard;
            ground = earth;
            alpha = roadCover * smoothstep(builtM * 0.8, builtM * 0.95, r);
        } else {
            float lane = uSlotA[vSlot].z > 0u ? laneDistance(vSite) : road - roadHalf;
            float n = vnoise(vSite / 9.0);
            ground = mix(vec3(0.16, 0.23, 0.09), vec3(0.28, 0.24, 0.16), smoothstep(0.35, 0.75, n));
            if (builtM > 220.0) ground = mix(ground, earth * 0.8, 0.85 * (1.0 - smoothstep(10.0, 26.0, lane + (n - 0.5) * 14.0)));
            float w = max(0.0, px * 0.6 - 1.5);
            float onLane = 1.0 - smoothstep(w, w + max(0.6, px * 0.5), lane);
            ground = mix(ground, earth, max(onLane, roadCover));
            lampLine = (1.0 - smoothstep(0.0, 3.0 + px, lane)) * step(2.0, float(uEra));
            alpha = 0.92 * (1.0 - smoothstep(0.88, 1.0, r / builtM + (n - 0.5) * 0.12));
            alpha = max(alpha, roadCover);
        }
    } else {
        if (uFields == 0) {
            if (roadCover <= 0.0) discard;
            ground = earth;
            alpha = roadCover;
        } else {
            float h = gunit(ghash(id ^ 0x11u));
            vec3 crop = cropColour(h, uEra);
            // Furrows or rows across the parcel, each its own way, and some unevenness of growth.
            float turn = gunit(ghash(id ^ 0x21u)) * kPi;
            float along = dot(q, vec2(cos(turn), sin(turn)));
            float rows = sin(along * 2.1) * (1.0 - smoothstep(0.3, 1.2, px / 1.5));
            crop *= (0.9 + 0.12 * rows) * (0.85 + 0.3 * vnoise(vSite / 23.0 + float(id & 255u)));
            // Hedges between the parcels, a pixel wide at least, with a tree now and then.
            // Their own width near; from afar only the share of the pixel they cover.
            float hw = max(1.1, px * 0.5);
            float hedge = (1.0 - smoothstep(hw, hw + max(0.5, px * 0.5), edge)) * clamp(2.0 / max(px, 0.01), 0.0, 1.0);
            vec3 hedgeCol = vec3(0.06, 0.10, 0.035);
            ground = mix(crop, hedgeCol, hedge);
            float near = length(centre) < fieldsM * 1.02 ? 1.0 : 0.0;
            alpha = sown ? 0.95 : hedge * 0.85 * near * step(builtM, length(centre));
            ground = mix(ground, earth, roadCover);
            alpha = max(alpha, roadCover * (1.0 - smoothstep(fieldsM, fieldsM + 60.0, r)));
            alpha *= 1.0 - smoothstep(0.97, 1.0, vEdge);
        }
    }
    if (alpha <= 0.002) discard;
    vec3 col = farLit(ground, vUpS, vUpS);
    // Lamps along the lanes and roads at night, as a warm line from afar.
    float lamps = max(lampLine, roadCover * (1.0 - smoothstep(builtM * 0.8, builtM * 1.15, r)) * 0.6) * uNight;
    col += (uEra >= 4 ? vec3(0.55, 0.75, 1.0) : vec3(1.0, 0.55, 0.20)) * lamps * (uEra >= 3 ? 0.35 : uEra == 2 ? 0.12 : 0.05);
    oCol = vec4(farVeil(col, dist), alpha);
})";

struct BlockVertex {
    float p[3], n[3];
};

void face(std::vector<BlockVertex>& out, const float a[3], const float b[3], const float c[3], const float d[3], const float n[3]) {
    for (const float* v : {a, b, c, a, c, d}) out.push_back({{v[0], v[1], v[2]}, {n[0], n[1], n[2]}});
}

std::vector<BlockVertex> boxMesh() {
    std::vector<BlockVertex> v;
    const float c[8][3] = {{-1, 0, -1}, {1, 0, -1}, {1, 0, 1}, {-1, 0, 1}, {-1, 1, -1}, {1, 1, -1}, {1, 1, 1}, {-1, 1, 1}};
    const float px[3] = {1, 0, 0}, nx[3] = {-1, 0, 0}, pz[3] = {0, 0, 1}, nz[3] = {0, 0, -1}, py[3] = {0, 1, 0};
    face(v, c[1], c[2], c[6], c[5], px);
    face(v, c[3], c[0], c[4], c[7], nx);
    face(v, c[2], c[3], c[7], c[6], pz);
    face(v, c[0], c[1], c[5], c[4], nz);
    face(v, c[4], c[5], c[6], c[7], py);
    return v;
}

// A gabled roof: its ridge along x at the top, its two slopes down to z = -1 and z = 1.
std::vector<BlockVertex> roofMesh() {
    std::vector<BlockVertex> v;
    const float a[3] = {-1, 0, -1}, b[3] = {1, 0, -1}, c[3] = {1, 0, 1}, d[3] = {-1, 0, 1}, r0[3] = {-1, 1, 0}, r1[3] = {1, 1, 0};
    const float s = 0.7071f;
    const float south[3] = {0, s, -s}, north[3] = {0, s, s}, east[3] = {1, 0, 0}, west[3] = {-1, 0, 0};
    face(v, a, b, r1, r0, south);
    face(v, c, d, r0, r1, north);
    for (const float* p : {b, c, r1}) v.push_back({{p[0], p[1], p[2]}, {east[0], east[1], east[2]}});
    for (const float* p : {d, a, r0}) v.push_back({{p[0], p[1], p[2]}, {west[0], west[1], west[2]}});
    return v;
}

void meshVao(GLuint& vao, GLuint& vbo, const std::vector<BlockVertex>& mesh, GLuint instances) {
    glGenVertexArrays(1, &vao);
    glGenBuffers(1, &vbo);
    glBindVertexArray(vao);
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(mesh.size() * sizeof(BlockVertex)), mesh.data(), GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(BlockVertex), nullptr);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(BlockVertex), reinterpret_cast<const void*>(3 * sizeof(float)));
    glBindBuffer(GL_ARRAY_BUFFER, instances);
    for (GLuint a = 2; a <= 3; ++a) {
        glEnableVertexAttribArray(a);
        glVertexAttribPointer(a, 4, GL_FLOAT, GL_FALSE, 8 * sizeof(float), reinterpret_cast<const void*>(size_t(a - 2) * 4 * sizeof(float)));
        glVertexAttribDivisor(a, 1);
    }
    glBindVertexArray(0);
}

// How many lights a settlement shows, by its kind.
int lightsOf(const Settlement& s) {
    if (s.gate) return int(std::clamp(s.radiusM * 0.25f, 60.0f, 900.0f));
    static const int kLights[5] = {9, 28, 110, 300, 600};
    return kLights[int(s.kind)];
}

}  // namespace

SettlementRenderer::SettlementRenderer() {
    lightProgram_ = makeProgram("settlement lights", kLightVs, kLightFs);
    const std::string head = "#version 450 core\n";
    blockProgram_ = makeProgram("settlement blocks", kBlockVs, (head + kFarLightGlsl + kBlockFs).c_str());
    glGenVertexArrays(1, &lightVao_);
    glGenBuffers(1, &lightVbo_);
    glBindVertexArray(lightVao_);
    glBindBuffer(GL_ARRAY_BUFFER, lightVbo_);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 7 * sizeof(float), nullptr);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 7 * sizeof(float), reinterpret_cast<const void*>(4 * sizeof(float)));
    glBindVertexArray(0);

    glGenBuffers(1, &instanceVbo_);
    const std::vector<BlockVertex> box = boxMesh(), roof = roofMesh();
    boxVertices_ = GLsizei(box.size());
    roofVertices_ = GLsizei(roof.size());
    meshVao(blockVao_, boxVbo_, box, instanceVbo_);
    meshVao(roofVao_, roofVbo_, roof, instanceVbo_);

    patchProgram_ = makeProgram("settlement ground", kPatchVs, (head + kFarLightGlsl + kGroundLayoutGlsl + kPatchFs).c_str());
    glGenBuffers(1, &laneBuffer_);
    glGenTextures(1, &laneTexture_);
    glBindBuffer(GL_TEXTURE_BUFFER, laneBuffer_);
    glBufferData(GL_TEXTURE_BUFFER, 4 * sizeof(float), nullptr, GL_DYNAMIC_DRAW);
    glBindTexture(GL_TEXTURE_BUFFER, laneTexture_);
    glTexBuffer(GL_TEXTURE_BUFFER, GL_RGBA32F, laneBuffer_);
    glBindTexture(GL_TEXTURE_BUFFER, 0);
    glBindBuffer(GL_TEXTURE_BUFFER, 0);
    glGenVertexArrays(1, &patchVao_);
    glGenBuffers(1, &patchVbo_);
    glBindVertexArray(patchVao_);
    glBindBuffer(GL_ARRAY_BUFFER, patchVbo_);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, sizeof(PatchVertex), nullptr);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(PatchVertex), reinterpret_cast<const void*>(4 * sizeof(float)));
    glBindVertexArray(0);
}

SettlementRenderer::~SettlementRenderer() {
    for (GLuint b : {lightVbo_, boxVbo_, roofVbo_, instanceVbo_, patchVbo_, laneBuffer_}) glDeleteBuffers(1, &b);
    glDeleteTextures(1, &laneTexture_);
    for (GLuint a : {lightVao_, blockVao_, roofVao_, patchVao_}) glDeleteVertexArrays(1, &a);
    glDeleteProgram(patchProgram_);
    glDeleteProgram(lightProgram_);
    glDeleteProgram(blockProgram_);
}

void SettlementRenderer::setLights(uint64_t key, const std::vector<Settlement>& list, double radiusKm, CivilizationEra era, SettlementState state) {
    lightsKey_ = key;
    std::vector<float> data;
    const bool dark = state == SettlementState::Ruins || state == SettlementState::Wild || era == CivilizationEra::None;
    if (!dark) {
        // Fires and lamps in the older eras, sodium and white light in the later ones.
        const float colours[5][3] = {{1, 1, 1}, {1.0f, 0.50f, 0.18f}, {1.0f, 0.62f, 0.28f}, {1.0f, 0.70f, 0.40f}, {0.78f, 0.88f, 1.0f}};
        const float strength[5] = {0, 2.2f, 3.8f, 7.0f, 8.5f};
        const float* rgb = colours[int(era)];
        for (const Settlement& s : list) {
            Rng rng(hashCombine(s.seed, 0x4C494748ull));
            const dvec3 east = normalize(cross(std::fabs(s.dir.y) < 0.99 ? dvec3(0, 1, 0) : dvec3(1, 0, 0), s.dir)), north = cross(s.dir, east);
            const int n = lightsOf(s);
            for (int i = 0; i < n; ++i) {
                // Thicker towards the middle.
                const double r = double(s.radiusM) * 0.9 * std::pow(rng.uniform(), 0.75), a = rng.range(0, 2 * kPi);
                const dvec3 dir = normalize(s.dir + (east * std::cos(a) + north * std::sin(a)) * (r / (radiusKm * 1000.0)));
                const dvec3 p = dir * (radiusKm + s.heightKm + 0.004);
                const float b = strength[int(era)] * float(rng.range(0.5, 1.5));
                const float tint = float(rng.range(0.85, 1.1));
                data.insert(data.end(), {float(p.x), float(p.y), float(p.z), b, rgb[0] * tint, rgb[1], rgb[2] / tint});
            }
        }
    }
    lightCount_ = GLsizei(data.size() / 7);
    glBindBuffer(GL_ARRAY_BUFFER, lightVbo_);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(data.size() * sizeof(float)), data.data(), GL_STATIC_DRAW);
}

void SettlementRenderer::setBlocks(const std::vector<SettlementBlock>& blocks, const std::vector<PatchVertex>& ground, const std::vector<SettlementSlotInfo>& slots,
                                   CivilizationEra era, SettlementState state) {
    static_assert(sizeof(PatchVertex) == 6 * sizeof(float));
    patchVertices_ = GLsizei(ground.size());
    glBindBuffer(GL_ARRAY_BUFFER, patchVbo_);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(ground.size() * sizeof(PatchVertex)), ground.data(), GL_DYNAMIC_DRAW);
    era_ = int(era);
    state_ = int(state);
    std::vector<float> data;
    data.reserve(blocks.size() * 8);
    for (const SettlementBlock& b : blocks)
        data.insert(data.end(), {b.x, b.z, b.halfW, b.halfD, b.height, float(b.slot), float(b.seed % 4096) / 4096.0f, b.yaw});
    blockCount_ = GLsizei(blocks.size());
    glBindBuffer(GL_ARRAY_BUFFER, instanceVbo_);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(data.size() * sizeof(float)), data.data(), GL_DYNAMIC_DRAW);

    // What the ground of each slot is laid out from, and the lanes of them all one after the other.
    slotA_.clear();
    slotB_.clear();
    slotExits_.clear();
    std::vector<float> lanes;
    for (const SettlementSlotInfo& s : slots) {
        slotA_.insert(slotA_.end(), {s.seed, uint32_t(lanes.size() / 8), uint32_t(s.lanes.size()), uint32_t(s.exitCount)});
        slotB_.insert(slotB_.end(), {s.builtM, float(fieldsRadiusM(s.kind)), float(roadHalfWidthM(s.kind)), float(fieldsStartM(s.kind))});
        slotExits_.insert(slotExits_.end(), {s.exits[0], s.exits[1], s.exits[2], 0.0f});
        for (const Lane& l : s.lanes) lanes.insert(lanes.end(), {l.ax, l.az, l.bx, l.bz, l.halfWidth, 0.0f, 0.0f, 0.0f});
    }
    if (lanes.empty()) lanes.assign(8, 0.0f);
    glBindBuffer(GL_TEXTURE_BUFFER, laneBuffer_);
    glBufferData(GL_TEXTURE_BUFFER, GLsizeiptr(lanes.size() * sizeof(float)), lanes.data(), GL_DYNAMIC_DRAW);
    glBindBuffer(GL_TEXTURE_BUFFER, 0);
}

void SettlementRenderer::draw(const SettlementView& view) {
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_GREATER);
    glDisable(GL_CULL_FACE);
    const dvec3 sunBody = view.spin.conjugate().rotate(view.sunDir);

    if (!view.slots.empty()) {
        const int n = std::min<int>(int(view.slots.size()), kMaxSlots);
        std::vector<float> origin, east, up, north;
        for (int i = 0; i < n; ++i) {
            const SettlementView::Slot& s = view.slots[size_t(i)];
            for (const auto& [into, v] : {std::pair{&origin, s.originKm}, {&east, s.east}, {&up, s.up}, {&north, s.north}})
                into->insert(into->end(), {float(v.x), float(v.y), float(v.z)});
        }
        // Night where the slots are: the first is the nearest.
        const double night = 1.0 - smoothstep(-0.10, 0.12, dot(view.slots[0].up, view.sunDir));
        auto setSlots = [&](GLuint program) {
            glUniform3fv(glGetUniformLocation(program, "uOrigin"), n, origin.data());
            glUniform3fv(glGetUniformLocation(program, "uEast"), n, east.data());
            glUniform3fv(glGetUniformLocation(program, "uUp"), n, up.data());
            glUniform3fv(glGetUniformLocation(program, "uNorth"), n, north.data());
            setMat4(program, "uViewProj", view.viewProj);
            setFloat(program, "uPlanetR", view.planetRadiusKm * 1000.0);
            setFloat(program, "uPpr", std::max(view.pixelsPerRadian, 1.0));
            setFloat(program, "uNight", night);
            setInt(program, "uEra", era_);
            setVec3(program, "uSunDir", view.sunDir);
            glUniform3f(glGetUniformLocation(program, "uSunColor"), view.sunColor[0], view.sunColor[1], view.sunColor[2]);
            glUniform3f(glGetUniformLocation(program, "uSky"), view.skyColor[0], view.skyColor[1], view.skyColor[2]);
            setFloat(program, "uAir", view.atmosphere ? 1.0 : 0.0);
        };
        // The ground first, blended over the terrain.
        const int slots = std::min<int>(n, int(slotA_.size() / 4));
        if (patchVertices_ > 0 && slots > 0) {
            glDepthMask(GL_FALSE);
            glEnable(GL_BLEND);
            glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
            glUseProgram(patchProgram_);
            setSlots(patchProgram_);
            glUniform4uiv(glGetUniformLocation(patchProgram_, "uSlotA"), slots, slotA_.data());
            glUniform4fv(glGetUniformLocation(patchProgram_, "uSlotB"), slots, slotB_.data());
            glUniform4fv(glGetUniformLocation(patchProgram_, "uExits"), slots, slotExits_.data());
            setInt(patchProgram_, "uFields", fields_ ? 1 : 0);
            glActiveTexture(GL_TEXTURE0);
            glBindTexture(GL_TEXTURE_BUFFER, laneTexture_);
            setInt(patchProgram_, "uLanes", 0);
            glBindVertexArray(patchVao_);
            glDrawArrays(GL_TRIANGLES, 0, patchVertices_);
            glBindTexture(GL_TEXTURE_BUFFER, 0);
            glDisable(GL_BLEND);
            glDepthMask(GL_TRUE);
        }
        if (blockCount_ > 0) {
            glUseProgram(blockProgram_);
            setSlots(blockProgram_);
            setInt(blockProgram_, "uRuins", state_ == int(SettlementState::Ruins) ? 1 : 0);
            setFloat(blockProgram_, "uRoof", 0.0);
            glBindVertexArray(blockVao_);
            glDrawArraysInstanced(GL_TRIANGLES, 0, boxVertices_, blockCount_);
            setFloat(blockProgram_, "uRoof", 1.0);
            glBindVertexArray(roofVao_);
            glDrawArraysInstanced(GL_TRIANGLES, 0, roofVertices_, blockCount_);
        }
    }

    if (lightCount_ > 0) {
        glDepthMask(GL_FALSE);
        glEnable(GL_BLEND);
        glBlendFunc(GL_ONE, GL_ONE);
        glEnable(GL_PROGRAM_POINT_SIZE);
        glUseProgram(lightProgram_);
        setMat4(lightProgram_, "uViewProj", view.viewProj);
        const dvec3 cols[3] = {view.spin.rotate({1, 0, 0}), view.spin.rotate({0, 1, 0}), view.spin.rotate({0, 0, 1})};
        const float spin[9] = {float(cols[0].x), float(cols[0].y), float(cols[0].z), float(cols[1].x), float(cols[1].y), float(cols[1].z),
                               float(cols[2].x), float(cols[2].y), float(cols[2].z)};
        glUniformMatrix3fv(glGetUniformLocation(lightProgram_, "uSpin"), 1, GL_FALSE, spin);
        setVec3(lightProgram_, "uCentre", view.centreKm);
        setVec3(lightProgram_, "uSunBody", sunBody);
        setFloat(lightProgram_, "uPpr", view.pixelsPerRadian);
        glBindVertexArray(lightVao_);
        glDrawArrays(GL_POINTS, 0, lightCount_);
        glDisable(GL_PROGRAM_POINT_SIZE);
        glDisable(GL_BLEND);
        glDepthMask(GL_TRUE);
    }
    glBindVertexArray(0);
    glDisable(GL_DEPTH_TEST);
}

}  // namespace wx
