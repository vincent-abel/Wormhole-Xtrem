// The shaders of the models (render/model_gpu.h): glTF's metallic-roughness materials under the light of
// the site, the same light as the buildings': the sun with its shadows, the sky mirrored and round it.
#pragma once

namespace wx {

// The materials, for the vertex and fragment shaders; laid out as ModelGpu::uploadMaterials writes them.
inline const char* const kModelMaterialGlsl = R"(
struct ModelMaterial {
    vec4 base;
    vec4 emissive;        // rgb times its strength; w: alpha cutoff
    vec4 surface;         // metallic, roughness, normal scale, occlusion strength
    vec4 coat;            // clearcoat, its roughness; z: 1 tinted; w: 1 takes the built material
    vec4 place[5];        // per picture: offset, scale
    vec4 turn;            // rotations of the first four
    vec4 info;            // rotation of the fifth; y: bits, pictures present, then 32 for glazing with rooms lit at night; z: bits, pictures on the second UVs; w: 0 opaque, 1 cut out, 2 see-through
};
layout(std430, binding = 7) readonly buffer ModelMaterials { ModelMaterial uMaterials[]; };
uniform int uMaterial;
layout(binding = 7) uniform sampler2D uBaseTex;
layout(binding = 8) uniform sampler2D uMetalRoughTex;
layout(binding = 9) uniform sampler2D uNormalTex;
layout(binding = 10) uniform sampler2D uOcclusionTex;
layout(binding = 11) uniform sampler2D uEmissiveTex;
bool hasRooms(ModelMaterial m) { return (int(m.info.y) & 32) != 0; }
bool hasPicture(ModelMaterial m, int i) { return (int(m.info.y) >> i & 1) != 0; }
// Where a picture is read: KHR_texture_transform (scale, then turn, then offset).
vec2 pictureUv(ModelMaterial m, int i, vec2 uv0, vec2 uv1) {
    vec2 uv = ((int(m.info.z) >> i & 1) != 0 ? uv1 : uv0) * m.place[i].zw;
    float r = i < 4 ? m.turn[i] : m.info.x;
    if (r != 0.0) uv = vec2(cos(r) * uv.x + sin(r) * uv.y, cos(r) * uv.y - sin(r) * uv.x);
    return uv + m.place[i].xy;
}
)";

inline const char* const kModelVs = R"(
layout(location=0) in vec3 aPos;
layout(location=1) in vec4 aNormal;
layout(location=2) in vec4 aTangent;    // w: handedness
layout(location=3) in vec2 aUv0;
layout(location=4) in vec4 aColour;
layout(location=5) in vec4 aRow0;       // model space -> site metres
layout(location=6) in vec4 aRow1;
layout(location=7) in vec4 aRow2;
layout(location=8) in vec4 aLook;       // tint, built material (negative: none)
layout(location=9) in vec2 aUv1;
out vec3 vRel;
out vec3 vLocal;
out vec3 vN;
out vec4 vT;
out vec3 vObj;                          // in the model's axes but at its true size, and the normal there
out vec3 vObjN;
out vec3 vOwn;                          // in the model's own metres, whatever its scale
out vec2 vUv0;
out vec2 vUv1;
out vec4 vColour;
flat out vec4 vLook;
flat out float vMirrored;
flat out float vSeed;                   // 0..1, its own for each place on the site
invariant gl_Position;                  // the depth is laid down first by another program (ModelRenderer::draw)
void main() {
    vec4 p = vec4(aPos, 1.0);
    vLocal = vec3(dot(aRow0, p), dot(aRow1, p), dot(aRow2, p));
    mat3 turn = transpose(mat3(aRow0.xyz, aRow1.xyz, aRow2.xyz));
    float hand = determinant(turn) < 0.0 ? -1.0 : 1.0;
    vN = normalize(turn * aNormal.xyz);
    vT = vec4(turn * aTangent.xyz, aTangent.w * hand);
    vObj = aPos * length(turn[0]);
    vObjN = aNormal.xyz;
    vOwn = aPos;
    vSeed = fract(sin(dot(floor(vec2(aRow0.w, aRow2.w) + 0.5), vec2(12.9898, 78.233))) * 4375.5453);
    vUv0 = aUv0;
    vUv1 = aUv1;
    vColour = aColour;
    vLook = aLook;
    vMirrored = hand;
    vRel = placed(vLocal);
    gl_Position = uViewProj * vec4(vRel, 1.0);
})";

// Into the maps of the sun's shadows: the depth alone, with the holes of what is cut out.
inline const char* const kModelDepthFs = R"(
in vec2 vUv0;
in vec2 vUv1;
in vec4 vColour;
void main() {
    ModelMaterial m = uMaterials[uMaterial];
    if (m.info.w > 0.5) {
        float a = m.base.a * vColour.a;
        if (hasPicture(m, 0)) a *= texture(uBaseTex, pictureUv(m, 0, vUv0, vUv1)).a;
        if (a < m.emissive.w) discard;
    }
})";

inline const char* const kModelFs = R"(
in vec3 vRel;
in vec3 vLocal;
in vec3 vN;
in vec4 vT;
in vec3 vObj;
in vec3 vObjN;
in vec3 vOwn;
in vec2 vUv0;
in vec2 vUv1;
in vec4 vColour;
flat in vec4 vLook;
flat in float vMirrored;
flat in float vSeed;
uniform mat3 uAxesF;
uniform float uTiles[9];
uniform int uGhost;             // 0: the model; 1 or 2: a piece being placed, where it can or cannot stand
out vec4 oCol;

vec3 skyAbove() { return mix(vec3(dot(uSky, vec3(0.3, 0.5, 0.2))), uSky, 0.5) * 0.46 + 0.006; }
vec3 skyBelow() { return vec3(0.24, 0.22, 0.19) * (dot(uSky, vec3(0.3, 0.5, 0.2)) * 0.85 + 0.012); }
vec3 modelLight(vec3 albedo, float metal, float rough, vec3 n, vec3 toEye, float ao, vec3 sun) {
    return pbrLight(albedo, metal, rough, n, toEye, uSunSite, sun)
         + pbrAmbient(albedo, metal, rough, n, toEye, ao, vec3(0.0, 1.0, 0.0), skyAbove(), skyBelow());
}

// The lights of the rooms behind glazing, as behind the windows of the city's own towers: about half of
// the rooms are lit at night, each in its own warm or cool tone. A room is 3 m wide and 3.5 m high.
const vec2 kRoomM = vec2(3.0, 3.5);
const float kRoomsLit = 0.55;
vec3 roomLight(vec2 cell, float key) {
    float chance = hash(cell + key);
    if (chance <= 1.0 - kRoomsLit * uNight) return vec3(0.0);
    float tone = hash(cell * 1.7 + key * 0.37), bright = hash(cell * 2.3 + key * 0.71);
    vec3 lamp = tone > 0.72 ? vec3(0.45, 0.85, 1.0) : (tone > 0.30 ? vec3(1.0, 0.90, 0.74) : vec3(1.0, 0.74, 0.46));
    return lamp * (0.45 + 1.25 * bright * bright);
}
// `at`: the place on the wall in rooms; `wide`: how many rooms a pixel covers. The edges of the rooms are
// as soft as a pixel, and where rooms are smaller than that their mean stands for them: nothing shimmers.
vec3 roomLights(vec2 at, vec2 wide, float key) {
    const vec3 kMean = vec3(0.846, 0.838, 0.725) * 0.867;
    float far = smoothstep(0.4, 1.2, max(wide.x, wide.y));
    vec3 mean = kMean * kRoomsLit * uNight;
    if (far >= 1.0) return mean;
    vec2 p = at - 0.5, cell = floor(p);
    vec2 w = clamp((p - cell - 0.5) / max(wide, vec2(1e-4)) + 0.5, 0.0, 1.0);
    vec3 low = mix(roomLight(cell, key), roomLight(cell + vec2(1.0, 0.0), key), w.x);
    vec3 high = mix(roomLight(cell + vec2(0.0, 1.0), key), roomLight(cell + vec2(1.0, 1.0), key), w.x);
    return mix(mix(low, high, w.y), mean, far);
}

void main() {
    dissolve();
    ModelMaterial m = uMaterials[uMaterial];
    // The room behind this point, on the side of the model that the face looks to.
    vec2 room = vec2(abs(vObjN.x) > abs(vObjN.z) ? vOwn.z : vOwn.x, vOwn.y) / kRoomM;
    vec2 roomWide = fwidth(room);
    vec3 toEye = -normalize(vRel * uAxesF);
    // Seen from behind, a face is lit as its other side. (A site's axes, east, up and north, turn the
    // other way round from the world's: what is clockwise on the screen is the front.)
    bool front = gl_FrontFacing == (vMirrored < 0.0);
    vec3 N = normalize(vN);
    if (!front) N = -N;

    if (uGhost > 0) {
        float fres = 0.25 + 0.75 * pow(1.0 - max(dot(toEye, N), 0.0), 2.5);
        vec3 tone = uGhost == 1 ? vec3(0.20, 0.92, 0.46) : vec3(0.96, 0.24, 0.20);
        oCol = vec4(tone * (0.7 + 0.5 * max(N.y, 0.0)), clamp(0.32 + 0.35 * fres, 0.0, 0.85));
        return;
    }

    vec4 base = m.base * vColour;
    if (hasPicture(m, 0)) base *= texture(uBaseTex, pictureUv(m, 0, vUv0, vUv1));
    if (m.info.w > 0.5 && m.info.w < 1.5 && base.a < m.emissive.w) discard;
    float metal = m.surface.x, rough = m.surface.y;
    if (hasPicture(m, 1)) {
        vec4 mr = texture(uMetalRoughTex, pictureUv(m, 1, vUv0, vUv1));
        metal *= mr.b;
        rough *= mr.g;
    }
    vec3 n = N;
    if (hasPicture(m, 2) && dot(vT.xyz, vT.xyz) > 0.0) {
        vec3 s = texture(uNormalTex, pictureUv(m, 2, vUv0, vUv1)).xyz * 2.0 - 1.0;
        float side = front ? 1.0 : -1.0;
        vec3 outward = N * side;
        vec3 T = normalize(vT.xyz - outward * dot(outward, vT.xyz));
        vec3 B = cross(outward, T) * vT.w;
        n = normalize(T * s.x * m.surface.z + B * s.y * m.surface.z + outward * s.z) * side;
    }
    float ao = 1.0;
    if (hasPicture(m, 3)) ao = mix(1.0, texture(uOcclusionTex, pictureUv(m, 3, vUv0, vUv1)).r, m.surface.w);

    vec3 albedo = base.rgb;
    if (m.coat.z > 0.5) albedo *= vLook.rgb;
    if (m.coat.w > 0.5 && vLook.w > -0.5) {
        // The material the player chose, laid flat on the side of the model the face looks to.
        float layer = min(vLook.w, 8.0);
        vec3 side = abs(vObjN);
        vec2 at = side.y > max(side.x, side.z) ? vObj.xz : (side.x > side.z ? vObj.zy : vObj.xy);
        vec4 c = builtColour(layer, at / uTiles[int(layer)]);
        float lum = clamp(dot(c.rgb, vec3(0.30, 0.59, 0.11)), 0.04, 1.0);
        vec3 even = mix(vec3(0.88), clamp(c.rgb / max(lum, 0.12) * 0.78, 0.0, 1.25), 0.38) * (0.78 + 0.28 * lum);
        albedo = builtPhoto(layer) ? builtPhotoAlbedo(layer, c.rgb, vLook.rgb) : even * vLook.rgb;
        bool plate = layer < 0.5 || abs(layer - 6.0) < 0.5;
        metal = plate ? 0.42 : 0.05;
        rough = builtRough(layer, c, plate ? 0.34 : 0.62);
    }
    metal = clamp(metal, 0.0, 1.0);
    rough = clamp(rough, 0.04, 1.0);

    // A little off the wall, so that it does not lie in its own shadow: the sun's maps need less of
    // that than the coarse map of the roofs, whose boxes are wider than the model.
    float away = length(vRel) * 1000.0;
    vec3 off = vLocal + N * (mix(0.25, 2.2, smoothstep(60.0, 600.0, away)) + 4.0 * smoothstep(800.0, 4000.0, away));
    float shade = cityShadow(off);
    // Kilometres away a house is a few pixels: the dark of its beams and tiles, averaged by the
    // pictures' smaller levels, its creases and the shadows the coarse map of the roofs casts on whole
    // walls would make a dark smudge of it. There the air lights it from every side and its shade
    // opens; but what tells its shape stays: the sun on one side of it and not the other (its plain
    // faces, not the bumps of its pictures, which would only shimmer), its roof lit by the sky and
    // stronger in colour than its walls, and the dark low between the houses, at the foot of the walls.
    float far = smoothstep(800.0, 4000.0, away);
    n = normalize(mix(n, N, far));
    ao = mix(ao, 1.0, 0.85 * far);
    float between = cityOcclusion(vLocal + N * 6.0);
    ao *= mix(between, between * between * mix(0.62, 1.0, smoothstep(0.0, 9.0, vLocal.y)), far);
    shade = mix(shade, (0.55 + 0.45 * shade) * smoothstep(-0.05, 0.03, uSunSite.y), far);     // but not from under the horizon
    float roofness = smoothstep(0.25, 0.6, N.y), lum = dot(albedo, vec3(0.30, 0.59, 0.11));
    vec3 lifted = min(albedo * mix(1.25, 1.55, roofness) + 0.015, vec3(0.85));
    lifted = mix(vec3(dot(lifted, vec3(0.30, 0.59, 0.11))), lifted, mix(1.0, 1.3, roofness));
    albedo = mix(albedo, max(lifted, vec3(0.0)), far * (1.0 - 0.7 * smoothstep(0.3, 0.65, lum)));
    vec3 sun = uSunColor * shade;

    vec3 col = modelLight(albedo, metal, rough, n, toEye, ao, sun);
    col += albedo * (1.0 - metal) * skyAbove() * (far * mix(0.12, 0.42, roofness) * ao);
    float alpha = 1.0;
    if (m.info.w > 1.5) {
        // Glass: what it mirrors stays whole however clear it is, and hides what is behind it.
        alpha = clamp(base.a, 0.0, 1.0);
        vec3 mirrored = modelLight(vec3(0.0), 0.0, rough, n, toEye, ao, sun);
        float f = 0.04 + 0.96 * pow(1.0 - max(dot(n, toEye), 0.0), 5.0);
        col = mix(mirrored, col, alpha);
        alpha = mix(alpha, 1.0, f * (1.0 - rough));
    }
    if (m.coat.x > 0.0) {
        // A clear lacquer over it, smooth where the layer below is not: it takes its share of the light first.
        float coatRough = clamp(m.coat.y, 0.04, 1.0);
        // Smooth, it is taken for coated glazing, and mirrors the sky as much as the towers of the scifi cities do.
        float glazing = 1.0 - smoothstep(0.08, 0.25, coatRough);
        float f = m.coat.x * (mix(0.04, 0.46, glazing) + mix(0.96, 0.54, glazing) * pow(1.0 - max(dot(N, toEye), 0.0), mix(5.0, 3.6, glazing)));
        // Kilometres away the panes of a tower mirror the pale sky over the whole of its face, and the
        // far quarters of a city would wash out into it: less of it there, the walls keep their tone.
        f *= 1.0 - 0.65 * far;
        vec3 gloss = pbrLight(vec3(0.0), 0.0, coatRough, N, toEye, uSunSite, sun) * m.coat.x
                   + pbrSky(reflect(-toEye, N), vec3(0.0, 1.0, 0.0), mix(skyAbove(), uSky, glazing), skyBelow(), coatRough) * f * ao;
        col = col * (1.0 - f) + gloss;
        if (uNight > 0.0 && hasRooms(m) && abs(normalize(vObjN).y) < 0.7) {
            // Through the panes only: the frames and the edges of the floors are rougher in the model's picture.
            // Without such a picture, the rooms are kept apart by a floor and a wall of their own.
            float pane = 1.0 - smoothstep(0.06, 0.26, rough);
            if (!hasPicture(m, 1)) {
                vec2 edge = min(fract(room), 1.0 - fract(room)) * kRoomM, soft = roomWide * kRoomM + 0.02;
                vec2 open = smoothstep(vec2(0.06, 0.35) - soft, vec2(0.06, 0.35) + soft, edge);
                pane = mix(open.x * open.y, 0.77, smoothstep(0.3, 0.9, max(roomWide.x, roomWide.y)));
            }
            float side = abs(vObjN.x) > abs(vObjN.z) ? (vObjN.x > 0.0 ? 1.0 : 2.0) : (vObjN.z > 0.0 ? 3.0 : 4.0);
            col += roomLights(room, roomWide, floor(vSeed * 997.0) + side * 17.0) * pane * glazing * 0.34 * (1.0 - f);
        }
    }
    vec3 glow = m.emissive.rgb;
    if (hasPicture(m, 4)) glow *= texture(uEmissiveTex, pictureUv(m, 4, vUv0, vUv1)).rgb;
    col += glow * mix(1.0, 1.6, uNight);      // as the lamps of the city, stronger to eyes used to the dark

    float distKm = length(vRel);
    col = airAfar(col, distKm);
    // Premultiplied: the veil of the air over the part of the picture it covers.
    oCol = vec4(haze(col, distKm) - haze(vec3(0.0), distKm) * (1.0 - alpha), alpha);
})";

}  // namespace wx
