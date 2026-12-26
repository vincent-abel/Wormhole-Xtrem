#include "render/ship_renderer.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

#include "core/paths.h"
#include "image/image_decode.h"
#include "model/gltf.h"
#include "model/tangents.h"
#include "render/gl_util.h"
#include "render/site_common.h"
#include "render/ground_textures.h"
#include "render/pbr_glsl.h"
#include "render/ship_mesh.h"

namespace wx {

namespace {

using shipmesh::Lamp;
using shipmesh::Point;
using shipmesh::ShipVertex;
using shipmesh::kEngineLamp;

// The ship is drawn from its light mesh from kLightAtKm on, from its full one nearer than kLightFromKm,
// and dissolves from one into the other between them.
constexpr double kLightFromKm = 0.24, kLightAtKm = 0.36;

// ---- Shaders ----

const char* kVs = R"(#version 450 core
layout(location=0) in vec3 aPos; layout(location=1) in vec3 aNormal; layout(location=2) in vec3 aCol; layout(location=3) in float aPart;
layout(location=4) in vec4 aExtra;
uniform mat4 uViewProj;
uniform mat3 uShip;        // ship frame -> world axes
uniform vec3 uPosition;    // km, relative to the camera
uniform float uGear, uRamp, uSpin;
uniform vec4 uStairs;      // the hinge of the stairs (x, y), their slope when down, the turn that folds them
uniform vec3 uMoves;       // the sensor's axis (x, z), and how much the folded stairs shorten
uniform vec4 uLegs[4];     // each foot's place (x, z) and how much longer its leg is (metres; negative: shorter)
uniform float uGroundY;    // where the soles are at rest
out vec3 vNormal; out vec3 vRel; out vec3 vCol; out vec3 vModel; out vec3 vModelN; out float vPart; out vec4 vExtra;
void main() {
    vec3 p = aPos, n = aNormal;
    if (aPart > 2.5 && aPart < 3.5) {                                             // a leg swings up about its top
        // Standing, it stretches or sinks into itself to find the ground: what is below its sleeve
        // goes down with the foot, the piston between them lengthens.
        float stretch = 0.0, nearest = 1e9;
        for (int i = 0; i < 4; ++i) {
            vec2 d = p.xz - uLegs[i].xy;
            if (dot(d, d) < nearest) { nearest = dot(d, d); stretch = uLegs[i].z; }
        }
        float top = aExtra.x, sleeve = top - 0.67 * (top - uGroundY), foot = uGroundY + 0.5;
        p.y -= stretch * smoothstep(0.9, 1.0, uGear) * clamp((sleeve - p.y) / max(sleeve - foot, 0.05), 0.0, 1.0);
        float a = (1.0 - uGear) * 1.75 * aExtra.z, c = cos(a), s = sin(a);
        vec2 d = vec2(p.z - aExtra.y, p.y - aExtra.x);
        p.z = aExtra.y + d.x * c - d.y * s;
        p.y = aExtra.x + d.x * s + d.y * c;
        n.zy = vec2(n.z * c - n.y * s, n.z * s + n.y * c);
    }
    if (aPart > 4.5 && aPart < 5.5) {                                             // the sensor turns about its mast
        float c = cos(uSpin), s = sin(uSpin);
        vec2 d = p.xz - uMoves.xy;
        p.xz = uMoves.xy + vec2(d.x * c + d.y * s, -d.x * s + d.y * c);
        n.xz = vec2(n.x * c + n.z * s, -n.x * s + n.z * c);
    }
    if (aPart > 5.5 && aPart < 6.5) {                                             // the stairs turn up into the hull and shorten
        vec2 dir = vec2(cos(uStairs.z), -sin(uStairs.z)), across = vec2(-dir.y, dir.x);
        vec2 d = p.xy - uStairs.xy;
        float along = dot(d, dir) * mix(uMoves.z, 1.0, uRamp), off = dot(d, across);
        float a = (1.0 - uRamp) * uStairs.w, c = cos(a), s = sin(a);
        vec2 dir2 = vec2(dir.x * c - dir.y * s, dir.x * s + dir.y * c);
        p.xy = uStairs.xy + dir2 * along + vec2(-dir2.y, dir2.x) * off;
        n.xy = vec2(n.x * c - n.y * s, n.x * s + n.y * c);
    }
    vModel = p;
    vModelN = n;
    vRel = uShip * (p * 0.001) + uPosition;
    vNormal = uShip * n;
    vCol = aCol;
    vPart = aPart;
    vExtra = aExtra;
    gl_Position = uViewProj * vec4(vRel, 1.0);
})";
// For the sun's shadow maps: only where the ship is.
const char* kDepthFs = R"(#version 450 core
in float vPart;
uniform float uGear, uRamp;
void main() {
    if ((vPart > 2.5 && vPart < 3.5 && uGear < 0.02) || (vPart > 5.5 && vPart < 6.5 && uRamp < 0.02)) discard;
})";
const char* kFsHead = R"(
in vec3 vNormal; in vec3 vRel; in vec3 vCol; in vec3 vModel; in vec3 vModelN; in float vPart; in vec4 vExtra;
uniform mat3 uShip;
uniform vec3 uSunDir, uSunColor, uEngine, uVelDir, uSkyUp, uSkyAbove, uSkyBelow;
uniform float uGear, uRamp, uTime, uHeat, uThrust;
uniform float uOverPicture;    // 1: drawn over the finished picture, tone-mapped here; 0: into the HDR picture
uniform sampler2DArray uAlbedo, uNormalMap;
uniform sampler2D uMarks;      // the hull's number, as the distance to its strokes
uniform vec3 uSiteOrigin;      // km, relative to the camera
uniform mat3 uSiteAxes;        // columns: east, up, north
uniform vec2 uKeep;            // the share of the pixels this mesh draws while the two meshes cross over (0..1, from..to)
out vec4 oCol;
)";
const char* kFsBody = R"(
float hash21(vec2 p) {
    p = fract(p * vec2(123.34, 456.21));
    p += dot(p, p + 45.32);
    return fract(p.x * p.y);
}
float vnoise(vec2 p) {
    vec2 i = floor(p), f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(hash21(i), hash21(i + vec2(1, 0)), f.x), mix(hash21(i + vec2(0, 1)), hash21(i + vec2(1, 1)), f.x), f.y);
}
// A material laid on the model along its three axes: colour (height in alpha) and the bump of its
// normal map, in the model's axes.
void material(float layer, vec3 p, vec3 w, out vec4 colour, out vec3 bump) {
    colour = texture(uAlbedo, vec3(p.zy, layer)) * w.x + texture(uAlbedo, vec3(p.zx, layer)) * w.y + texture(uAlbedo, vec3(p.xy, layer)) * w.z;
    vec2 tx = texture(uNormalMap, vec3(p.zy, layer)).xy * 2.0 - 1.0;
    vec2 ty = texture(uNormalMap, vec3(p.zx, layer)).xy * 2.0 - 1.0;
    vec2 tz = texture(uNormalMap, vec3(p.xy, layer)).xy * 2.0 - 1.0;
    bump = w.x * vec3(0.0, tx.y, tx.x) + w.y * vec3(ty.y, 0.0, ty.x) + w.z * vec3(tz.x, tz.y, 0.0);
}
// 0 below the edge, 1 above, one pixel wide.
float above(float edge, float x) {
    float w = fwidth(x) * 0.7 + 1e-6;
    return smoothstep(edge - w, edge + w, x);
}
float between(float a, float b, float x) { return above(a, x) * (1.0 - above(b, x)); }
// A line of the given half width (metres) where d (metres) is zero, which thins out when it is far.
float stroke(float d, float halfWidth) {
    float w = fwidth(d) + 1e-6;
    return (1.0 - smoothstep(halfWidth, halfWidth + w, abs(d))) * clamp(4.0 * halfWidth / w, 0.0, 1.0);
}
// Plates laid in courses along p.x, each course shifted against its neighbours: the distance to the
// nearest joint (metres) and a number of the plate's own.
vec2 plates(vec2 p, vec2 size) {
    float row = floor(p.y / size.y);
    float x = p.x / size.x + hash21(vec2(row, 7.3));
    float dx = (0.5 - abs(fract(x) - 0.5)) * size.x, dy = (0.5 - abs(fract(p.y / size.y) - 0.5)) * size.y;
    return vec2(min(dx, dy), hash21(vec2(floor(x), row) + 17.0));
}
// Panels of many sizes: a grid of cells of the given size, each split two or three times at random
// places, across its longer side. The distance to the nearest joint (metres), a number of the panel's
// own, and the distance from the fastener nearest its corners.
vec3 panels(vec2 p, vec2 size) {
    vec2 cell = floor(p / size), f = p - cell * size, lo = vec2(0.0), hi = size;
    for (int k = 0; k < 3; ++k) {
        vec2 span = hi - lo;
        if (k == 2 && hash21(cell + lo * 1.7 + 41.0) < 0.4) break;
        float t = mix(0.28, 0.72, hash21(cell + lo * 3.1 + hi * 0.7 + float(k) * 13.7));
        if (span.x > span.y * mix(0.6, 1.4, hash21(cell + float(k) * 5.3))) {
            float cut = lo.x + span.x * t;
            if (f.x < cut) hi.x = cut; else lo.x = cut;
        } else {
            float cut = lo.y + span.y * t;
            if (f.y < cut) hi.y = cut; else lo.y = cut;
        }
    }
    vec2 inner = min(f - lo, hi - f);
    return vec3(min(inner.x, inner.y), hash21(cell * 7.1 + lo * 2.3 + hi * 1.1), length(inner - 0.075));
}
// A rectangle of the given half size with round corners: negative inside, metres.
float roundBox(vec2 p, vec2 size, float r) {
    vec2 q = abs(p) - size + r;
    return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r;
}
// The hull's number written in a rectangle (uv from 0 to 1): 1 on a stroke.
float number(vec2 uv) {
    if (uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0) return 0.0;
    float d = textureLod(uMarks, uv, 0.0).r;
    float w = fwidth(d) * 0.8 + 1e-4;
    return smoothstep(0.5 - w, 0.5 + w, d);
}
// How far (metres, across the glass at q) the line from the eyes to q passes from the strut between
// a and b, all from the eyes.
float strut(vec3 q, vec3 a, vec3 b) {
    vec3 n = normalize(cross(a, b));
    if (dot(cross(a, q), n) >= 0.0 && dot(cross(q, b), n) >= 0.0) return abs(dot(q, n));
    return min(length(cross(q, normalize(a))), length(cross(q, normalize(b))));
}
// The same for a piece of a bubble canopy's member: beyond its ends, only on the side of the eyes
// they are on (the line through the eyes and an end comes out again on the far side of the glass).
float strutPiece(vec3 q, vec3 a, vec3 b) {
    vec3 n = normalize(cross(a, b));
    if (dot(cross(a, q), n) >= 0.0 && dot(cross(q, b), n) >= 0.0) return abs(dot(q, n));
    float da = dot(q, a) > 0.0 ? length(cross(q, normalize(a))) : 1e9, db = dot(q, b) > 0.0 ? length(cross(q, normalize(b))) : 1e9;
    return min(da, db);
}
const vec3 kWhitePaint = vec3(0.70, 0.71, 0.72), kAccentPaint = vec3(0.74, 0.17, 0.02), kGraphite = vec3(0.060, 0.064, 0.072);
const vec3 kGunmetal = vec3(0.115, 0.122, 0.134);
// Yellow and black stripes on the slant, 0.2 m wide, along x.
vec3 hazard(float x) {
    float s = fract(x / 0.4), w = fwidth(x / 0.4) + 1e-4;
    return mix(vec3(0.62, 0.42, 0.02), vec3(0.025), smoothstep(0.5 - w, 0.5 + w, s) * (1.0 - smoothstep(1.0 - w, 1.0, s)) + (1.0 - smoothstep(0.0, w, s)));
}

void main() {
    // Between near and far the full and the light mesh share the pixels, in a fine scattered pattern.
    float dither = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
    if (dither < uKeep.x || dither >= uKeep.y) discard;
    bool gear = vPart > 2.5 && vPart < 3.5, stairs = vPart > 5.5 && vPart < 6.5;
    if ((gear && uGear < 0.02) || (stairs && uRamp < 0.02)) discard;
    vec3 P = vModel, nModel = normalize(vModelN), gn = normalize(vNormal);
    vec3 view = normalize(-vRel);
    vec3 w = pow(abs(nModel), vec3(6.0));
    w /= w.x + w.y + w.z;
    float dist = length(vRel) * 1000.0;                    // metres
    float near = 1.0 - smoothstep(40.0, 220.0, dist);      // small relief fades with the distance
    // How the skin bends here, per metre: positive on an edge that stands out, negative in a hollow.
    vec3 dpx = dFdx(vRel) * 1000.0, dpy = dFdy(vRel) * 1000.0;
    float bend = (dot(dFdx(gn), dpx) + dot(dFdy(gn), dpy)) / max(dot(dpx, dpx) + dot(dpy, dpy), 1e-9);

    bool hull = vPart < 0.5, glass = vPart > 3.5 && vPart < 4.5, dish = vPart > 4.5 && vPart < 5.5, accent = vPart > 10.5 && vPart < 11.5;
    bool lens = vPart > 11.5;
    bool tiles = vPart > 9.5 && vPart < 10.5, bell = vPart > 1.5 && vPart < 2.5, inside = vPart > 0.5 && vPart < 1.5;
    bool bare = (vPart > 7.5 && vPart < 8.5) || gear || stairs, darkPart = vPart > 8.5 && vPart < 9.5;
    bool lamp = (vPart > 6.5 && vPart < 7.5) || (gear && vExtra.w > 0.5);

    vec3 albedo = vCol, glow = vec3(0.0), bump = vec3(0.0);
    float metal = 0.0, rough = 0.5, ao = 1.0, relief = 0.0, coat = 0.0, pane = 0.0, lit = 0.0, doorway = 0.0;
    float grime = vnoise(P.zy * vec2(0.22, 1.4) + P.x) * 0.6 + vnoise(P.zx * vec2(0.9, 2.3)) * 0.4;
    float chips = vnoise(P.zy * 9.0 + P.x * 5.0) * 0.6 + vnoise(P.xz * 23.0 + P.y * 11.0) * 0.4;
    float edge = smoothstep(2.5, 9.0, bend);
    if (hull || glass || dish || accent) {
        // Painted plating: the livery first, then the joints of the plates, the wear and the dirt.
        float zone = glass || dish || accent ? 1.0 : vExtra.w;
        vec3 paint = kWhitePaint;
        float sheen = 0.36;                    // roughness of the paint
        vec2 joint;                            // distance to the nearest joint, number of the plate
        float rivet = 1.0;                     // distance from the nearest fastener
        float lines = 0.0;                     // other joints: doors, hatches, moving surfaces
        // Here the design's livery (ShipModel::plating) paints the plating zone by zone.
)";
// After the livery of the plating: the canopy, the joints, wear and dirt, and every other part.
const char* kFsTail = R"(
        if (accent) paint = kAccentPaint;
        if (glass) {
#ifdef CANOPY_BUBBLE
            // A bubble canopy: glass, and its frames where the eyes see the members of the cockpit's
            // frame (shipmesh::canopyMembers), each a line of points with its half width.
            vec3 q = P - vec3(0.0, COCKPIT_EYE_Y, COCKPIT_EYE_Z);
            float d = 1e9;
            for (int i = 0; i < CANOPY_BUBBLE; ++i) d = min(d, strutPiece(q, kCanopyStrut[2 * i].xyz, kCanopyStrut[2 * i + 1].xyz) - kCanopyStrut[2 * i].w);
            float frame = 1.0 - above(0.0, d);
            pane = 1.0 - frame;
            paint = mix(kWhitePaint, kGraphite * 1.8, GLASS_FRAME_DARK);
            joint = vec2(1.0, 0.5);
            lines = stroke(d, 0.006);
            relief += 0.010 * (1.0 - smoothstep(-0.02, 0.004, d));
#else
            // The canopy: glass, and its frames where the eyes see the cockpit's struts
            // (canopy:: in render/ship_design.h): three pillars on either side, the sills, the bars
            // over and under the windscreen, the roof's bars and the solid roof aft.
            vec3 q = P - vec3(0.0, COCKPIT_EYE_Y, COCKPIT_EYE_Z);
            vec3 side = vec3(q.x < 0.0 ? -1.0 : 1.0, 1.0, 1.0), flip = vec3(-1.0, 1.0, 1.0);
            vec3 fA = FOOT_A * side, hA = HEAD_A * side, fB = FOOT_B * side, hB = HEAD_B * side, fC = FOOT_C * side, hC = HEAD_C * side;
            float d = min(strut(q, fA, hA), min(strut(q, fB, hB), strut(q, fC, hC)));
            d = min(d, min(strut(q, fA, fB), strut(q, fB, fC)));
            d = min(d, min(strut(q, hA, hB), strut(q, hB, hC)));
            d = min(d, min(strut(q, FOOT_A * flip, FOOT_A), strut(q, HEAD_A * flip, HEAD_A)));
            d = min(d, min(strut(q, HEAD_B * flip, HEAD_B), strut(q, HEAD_A * vec3(0.0, 1.0, 1.0), HEAD_B * vec3(0.0, 1.0, 1.0))));
            // Aft of the roof's panes the room has a ceiling: seen from the eyes, the glass over it is solid.
            vec3 onRoof = q * (HEAD_B.y / max(q.y, 1e-3));
            float roof = step(0.05, q.y) * above(HEAD_B.z, onRoof.z) * (1.0 - above(HEAD_B.x, abs(onRoof.x)));
            roof = max(roof, above(HEAD_C.z, q.z));        // and aft of the last pillars, walls
            float frame = max(1.0 - above(0.05, d), roof);
            pane = 1.0 - frame;
            paint = mix(kWhitePaint, kGraphite * 1.8, GLASS_FRAME_DARK);
            joint = vec2(1.0, 0.5);
            lines = stroke(d - 0.05, 0.008) * (1.0 - roof);
            relief += 0.012 * (1.0 - smoothstep(0.03, 0.055, d));
#endif
        }
        // Each plate has its own shade and its own gloss; the joints are fine dark grooves.
        float groove = stroke(joint.x, 0.007) * (glass ? 0.0 : 1.0);
        float cut = max(groove * GROOVE_DEPTH, lines);
        // Fasteners at the corners of some panels; a few panels are newer, or older, than the rest.
        float fastener = (1.0 - smoothstep(0.010, 0.016, rivet)) * step(0.45, fract(joint.y * 7.3)) * near;
        float shade = 0.93 + 0.10 * joint.y + ODD_PANELS * (0.05 * step(joint.y, 0.06) - 0.07 * step(0.92, joint.y));
        albedo = paint * shade * (1.0 - 0.72 * cut) * (1.0 - 0.35 * fastener);
        relief -= 0.0022 * max(1.0 - smoothstep(0.0, 0.02, joint.x), lines);
        relief += 0.0015 * fastener;
        sheen += (joint.y - 0.5) * 0.14;
        // Fine plating and its grain from the generated material, lightly.
        vec4 fine; vec3 fineBump;
        material(0.0, P / 6.0, w, fine, fineBump);
        albedo *= mix(1.0, dot(fine.rgb, vec3(0.333)) / 0.34, WEAR * 0.16);
        bump = fineBump * (WEAR * 0.35) * near;
        // Dirt: streaks down the flanks, soot aft and behind the nacelles' nozzles; as much of it, and
        // of the wear, as the design's WEAR says.
        float streak = vnoise(vec2(P.z * 3.1 + P.x, P.y * 0.35));
        albedo *= 1.0 - WEAR * 0.16 * (1.0 - abs(nModel.y)) * streak;
        albedo *= mix(1.0, 0.90 + 0.14 * grime, WEAR);
        float soot = WEAR * smoothstep(14.6, 17.0, P.z) * (0.45 + 0.55 * vnoise(P.xy * 1.7));
        albedo *= 1.0 - 0.55 * soot;
        // Paint gone from the edges that stand out and along some joints: the metal shows.
        float worn = max(edge * smoothstep(0.50, 0.70, chips), (1.0 - smoothstep(0.0, 0.04, joint.x)) * smoothstep(0.72, 0.82, chips)) * near * WEAR;
        albedo = mix(albedo, vec3(0.46, 0.47, 0.49), worn);
        metal = worn;
        rough = clamp(mix(sheen + 0.22 * grime * grime + 0.3 * soot, 0.30, worn), 0.16, 0.95);
        coat = (1.0 - worn) * (1.0 - soot) * (1.0 - 0.6 * cut) * smoothstep(0.8, 0.45, sheen);
        ao = 1.0 - 0.45 * smoothstep(0.3, 3.0, -bend);
#ifdef HULL_ALLOY
        // Bare alloy instead of paint, brushed along the ship: long fine streaks in its gloss and in
        // the way it faces. The livery says where (alloy, brushed) and what lies in a recess (hollow).
        float around = abs(nModel.y) > 0.7 ? P.x : P.y, fineness = clamp(1.6 - 60.0 * fwidth(around), 0.0, 1.0);
        float brush = (vnoise(vec2(P.z * 1.7, around * 160.0)) - 0.5) * fineness + (vnoise(vec2(P.z * 0.6, around * 22.0)) - 0.5) * 0.35;
        metal = mix(HULL_ALLOY * alloy, 1.0, worn);
        rough = clamp(sheen + 0.10 * brush * brushed + 0.10 * (vnoise(P.zx * 0.55 + P.y) - 0.5), 0.12, 0.95);
        albedo *= 1.0 + 0.07 * brush * brushed;
        bump = vec3(0.012, 0.012, 0.0) * brush * brushed * near;
        ao *= hollow;
        coat = 0.0;
#endif
    } else if (tiles) {
        // Thermal tiles underneath: small dark squares, a few of them newer, under long streaks.
        vec2 q = abs(nModel.y) > 0.5 ? P.xz : (abs(nModel.x) > 0.5 ? P.yz : P.xy);
        q /= 0.34;
        q.x += 0.5 * mod(floor(q.y), 2.0);
        vec2 f = fract(q);
        float gap = min(min(f.x, 1.0 - f.x), min(f.y, 1.0 - f.y)) * 0.34, id = hash21(floor(q));
        albedo = vec3(0.040, 0.042, 0.047) * (0.75 + 0.6 * id);
        if (id > 0.965) albedo = vec3(0.11, 0.11, 0.115);
        albedo *= 1.0 - 0.55 * stroke(gap, 0.004) * near;
        albedo *= 0.75 + 0.5 * vnoise(vec2(P.x * 2.2, P.z * 0.22));
        vec2 panel = plates(vec2(P.z, P.x), vec2(3.6, 1.9));
        albedo = mix(albedo, vec3(0.10), 0.5 * stroke(panel.x, 0.009));
        relief -= 0.002 * (1.0 - smoothstep(0.0, 0.012, gap));
        rough = 0.56 + 0.22 * id;
        float worn = edge * smoothstep(0.45, 0.7, chips) * near;
        albedo = mix(albedo, vec3(0.30, 0.30, 0.32), worn);
        metal = worn;
        ao = 0.9 - 0.4 * smoothstep(0.3, 3.0, -bend);
    } else if (bare) {
        // Bare metal: brushed, darker in its hollows; the pistons are polished.
        vec4 tex; vec3 texBump;
        material(6.0, P / 1.6, w, tex, texBump);
        albedo = vCol * mix(vec3(1.0), tex.rgb / 0.42, 0.5) * (0.85 + 0.25 * vnoise(P.zy * 5.0));
        bump = texBump * 0.4 * near;
        metal = 1.0;
        rough = vCol.g > 0.8 ? 0.14 : 0.30 + 0.2 * vnoise(P.xz * 9.0 + P.y * 4.0);
        ao = 1.0 - 0.4 * smoothstep(0.5, 6.0, -bend);
    } else if (bell) {
        // An engine bell: steel coloured by the heat, straw then blue towards the lip, with the fine
        // ribs of its cooling tubes; at full push its throat glows red.
        float along = vExtra.y;
        vec3 tint = mix(vec3(0.30, 0.22, 0.14), vec3(0.16, 0.17, 0.26), smoothstep(0.25, 0.8, along));
        tint = mix(tint, vec3(0.20, 0.20, 0.21), smoothstep(0.85, 1.0, along));
        albedo = tint * (0.8 + 0.4 * vnoise(vec2(vExtra.x * 40.0, along * 6.0)));
        relief = 0.0025 * cos(vExtra.x * 6.2832 * 72.0) * near * (1.0 - smoothstep(0.15, 0.4, fwidth(vExtra.x * 72.0)));
        metal = 1.0;
        rough = 0.34 + 0.2 * grime;
        glow = vec3(1.0, 0.22, 0.04) * 0.5 * uThrust * uThrust * smoothstep(0.75, -0.1, along) * step(0.001, uEngine.b);
    } else if (darkPart) {
        albedo = vCol * 0.16;
        metal = 0.6;
        rough = 0.6;
        ao = 0.8;
    } else if (lens) {
        // The glass over a sensor: black and glossy.
        albedo = vec3(0.012, 0.016, 0.022);
        rough = 0.08;
        coat = 1.0;
    }
    if (inside) {
        // Inside a bell, cold: steel coloured by the heat it has seen, blue and bronze at the throat,
        // straw further out, plain towards the lip, ribbed by its cooling channels; the plug in the
        // throat the same, its tip straw; the copper injector plate behind it, with rings of injectors.
        float along = clamp(vExtra.y, 0.0, 1.0);
        vec3 tint = mix(vec3(0.15, 0.16, 0.30), vec3(0.34, 0.22, 0.12), smoothstep(0.0, 0.30, along));
        tint = mix(tint, vec3(0.48, 0.38, 0.20), smoothstep(0.30, 0.60, along));
        tint = mix(tint, vec3(0.42, 0.42, 0.44), smoothstep(0.70, 1.0, along));
        float channels = vExtra.x * 120.0;
        float fine = 1.0 - smoothstep(0.15, 0.4, fwidth(channels));
        albedo = tint * BELL_INSIDE_SHADE * (0.80 + 0.35 * vnoise(vec2(vExtra.x * 60.0, along * 9.0))) * (1.0 - 0.30 * fine * smoothstep(0.30, 0.48, abs(fract(channels) - 0.5)));
        relief = 0.0015 * cos(channels * 6.2832) * near * fine;
        metal = 1.0;
        rough = 0.36 + 0.15 * grime;
        if (vExtra.z > 0.5 && vExtra.z < 1.5) {
            albedo = mix(vec3(0.16, 0.15, 0.24), vec3(0.50, 0.40, 0.22), smoothstep(0.25, 0.68, along)) * (0.85 + 0.3 * vnoise(vec2(vExtra.x * 30.0, along * 5.0)));
            relief = 0.0;
        } else if (vExtra.z > 1.5) {
            float rr = vExtra.y, ring = rr / 0.045, f = fract(ring) - 0.5;
            float count = max(6.0, floor(6.2832 * (floor(ring) + 0.5)));        // injectors about as far apart as the rings
            float cellA = fract(vExtra.x * count) - 0.5;
            float d = length(vec2(cellA * 6.2832 * rr / count, f * 0.045));
            float holes = (1.0 - smoothstep(0.009, 0.014, d)) * between(0.29, 0.44, rr) * near;
            albedo = vec3(0.46, 0.26, 0.16) * (0.8 + 0.3 * vnoise(vec2(vExtra.x * 40.0, rr * 30.0))) * (1.0 - 0.85 * holes);
            albedo = mix(albedo, vec3(0.14, 0.13, 0.22), smoothstep(0.30, 0.10, rr));
            relief = -0.002 * holes;
            rough = 0.42;
        }
    }
    if (pane > 0.0) {
        // Glass: dark, smooth, a mirror at a glancing angle.
        albedo = mix(albedo, vec3(0.012, 0.018, 0.024), pane);
        metal *= 1.0 - pane;
        rough = mix(rough, 0.05, pane);
        coat *= 1.0 - pane;
        relief *= 1.0 - pane;
        bump *= 1.0 - pane;
    }

    // The relief, turned into the way the skin faces.
    vec3 n = gn;
    {
        vec3 r1 = cross(dpy, gn), r2 = cross(gn, dpx);
        float det = dot(dpx, r1);
        vec3 slope = (r1 * dFdx(relief) + r2 * dFdy(relief)) / (abs(det) > 1e-10 ? det : 1e-10);
        float steep = length(slope);
        if (steep > 1.2) slope *= 1.2 / steep;
        n = normalize(gn - slope + uShip * (bump - nModel * dot(bump, nModel)) * 0.9);
    }
    // The sun, the light of the surroundings (sky above, ground below, or the faint glow of space),
    // and a little light from behind so that the hull never vanishes against black space. Over a city
    // the towers may stand between the hull and the sun. Near the ground the photographed sky is in
    // the site's axes: the directions are given in them.
    mat3 toSite = transpose(uSiteAxes);
    vec3 nSite = toSite * n, viewSite = toSite * view, upSite = toSite * uSkyUp;
    vec3 sunLight = uSunColor * cityShadow(toSite * (vRel - uSiteOrigin) * 1000.0 + nSite * 0.15);
    // Deep in a bell the sun hardly reaches past its walls, nor the sky (less still in a deep nozzle: BELL_SUN).
    if (inside) {
        sunLight *= BELL_SUN * (0.15 + 0.85 * smoothstep(0.35, 1.0, vExtra.z > 1.5 ? 0.0 : vExtra.y));
        ao *= BELL_SUN;
    }
    vec3 col = pbrLight(albedo, metal, rough, n, view, uSunDir, sunLight);
    col += pbrAmbient(albedo, metal, rough, nSite, viewSite, ao, upSite, uSkyAbove, uSkyBelow);
    col += albedo * (0.03 + 0.07 * max(dot(n, -uSunDir), 0.0)) * ao;
    if (coat > 0.0) {
        // The lacquer over the paint mirrors the sky and the sun, more at a glancing angle.
        float fresnel = 0.04 + 0.96 * pow(1.0 - max(dot(gn, view), 0.0), 5.0);
        vec3 gSite = toSite * gn;
        col += coat * fresnel * ao * pbrSky(reflect(-viewSite, gSite), upSite, uSkyAbove, uSkyBelow, 0.10);
        col += coat * pbrLight(vec3(0.0), 0.0, 0.16, gn, view, uSunDir, sunLight);
    }
    if (pane > 0.0) {
        // Behind a pane: the dim light of the cockpit, or a lit cabin.
        vec3 room = glass ? vec3(0.03, 0.06, 0.08) * (0.4 + 0.6 * smoothstep(0.5, -0.4, P.y - COCKPIT_EYE_Y)) : vec3(1.0, 0.80, 0.55) * 0.35 * lit;
        col += pane * room * (1.0 - 0.5 * pow(1.0 - max(dot(gn, view), 0.0), 3.0));
    }
    if (doorway > 0.0) {
        // The open door: the lit lock behind it.
        float up = clamp((vExtra.y - DOOR_SILL) / (DOOR_HEAD - DOOR_SILL), 0.0, 1.0);
        vec3 lock = vec3(1.0, 0.80, 0.58) * (0.035 + 0.30 * smoothstep(0.55, 1.0, up) * smoothstep(0.5, 0.2, abs(P.z - 0.5 * (DOOR_Z0 + DOOR_Z1))));
        col = mix(col, lock, doorway);
    }
    col += glow;
    // The engines light the stern and what stands behind them.
    col += albedo * uEngine * 0.10 * smoothstep(11.0, 19.0, P.z) * (0.25 + 0.75 * max(nModel.z, 0.0));
    // Air friction: the faces that meet the air glow orange, then white.
    float facing = max(dot(n, uVelDir), 0.0);
    float heat = uHeat * (0.25 + 0.75 * facing * facing) * (0.75 + 0.25 * vnoise(P.zy * 3.0 + uTime * 6.0));
    col += vec3(2.6, 0.9, 0.25) * heat + vec3(1.5, 1.4, 1.2) * max(heat - 0.6, 0.0);
    if (inside) {
        // Inside an engine bell: the gas is brightest at the throat; the wall glows with it.
        float along = clamp(vExtra.y, 0.0, 1.0);
        float flicker = 0.9 + 0.1 * sin(uTime * 41.0 + vExtra.x * 31.0) * sin(uTime * 27.0);
        // There is little light in there: what the sky sends in at the mouth, fainter deep inside.
        col += albedo * (uSkyAbove + uSkyBelow) * BELL_SUN * 0.30 * (0.35 + 0.65 * along);
        if (vExtra.z > 1.5) {
            // The injector plate: a white-blue sheet of fire.
            col += mix(uEngine, vec3(dot(uEngine, vec3(0.45))), 0.5) * 0.9 * flicker;
        } else if (vExtra.z > 0.5) {
            // The plug: white-hot at its tip, blue down its sides.
            float tip = smoothstep(0.25, 0.68, along);
            col += mix(uEngine, vec3(dot(uEngine, vec3(0.45))), 0.4 + 0.5 * tip) * (0.35 + 1.1 * tip) * flicker;
        } else {
            col += uEngine * (0.05 + 0.8 * pow(1.0 - along, 3.0)) * flicker;
            col += vec3(1.0, 0.35, 0.08) * 0.25 * uThrust * along * step(0.001, uEngine.b);
        }
    }
    if (lamp) {
        // Lights: the position lights are steady, the strobes flash twice, the beacons flash in turn,
        // the landing lights burn while the gear is down.
        float mode = gear ? 3.0 : vExtra.x, phase = gear ? 0.0 : vExtra.y, on = 1.0;
        if (mode > 0.5 && mode < 1.5) { float t = fract(uTime / 1.4); on = step(t, 0.05) + step(0.14, t) * step(t, 0.19); }
        else if (mode > 1.5 && mode < 2.5) { float t = fract(uTime / 1.2 + phase); on = smoothstep(0.0, 0.02, t) * (1.0 - smoothstep(0.07, 0.16, t)); }
        else if (mode > 2.5) on = step(0.5, uGear);
        col = vCol * (0.10 + 3.2 * on) + vec3(0.25) * pow(max(dot(n, normalize(view + uSunDir)), 0.0), 40.0);
    }
    if (uOverPicture > 0.5) col = pow(1.0 - exp(-col * 1.15), vec3(1.0 / 2.2));
    oCol = vec4(col, 1.0);
})";

// The flames: each is a box of glowing gas behind a nozzle, drawn as a stack of sheets that face
// the camera, from the far side of the box to the near one. Each sheet adds the light of the gas it
// stands for, and is hidden like anything else by what is in front of it: the hull, or the ground.
const char* kFlameVs = R"(#version 450 core
uniform mat4 uViewProj;
uniform vec3 uCamRight, uCamUp, uCamFwd;
uniform vec4 uRect;        // the part of the view the box takes: tangents of its left, bottom, right and top
uniform vec3 uDepth;       // nearest and farthest sheet (metres along the view), and how many there are
out vec3 vRel;
flat out float vSheet;
void main() {
    int corner = gl_VertexID % 6;
    vec2 q = vec2(corner == 1 || corner == 2 || corner == 4 ? 1.0 : 0.0, corner == 2 || corner == 4 || corner == 5 ? 1.0 : 0.0);
    vSheet = float(gl_InstanceID);
    float d = mix(uDepth.x, uDepth.y, (vSheet + 0.5) / uDepth.z);
    vec2 t = mix(uRect.xy, uRect.zw, q);
    vRel = (uCamRight * t.x + uCamUp * t.y + uCamFwd) * d;
    gl_Position = uViewProj * vec4(vRel * 0.001, 1.0);
})";
const char* kFlameFsHead = R"(#version 450 core
in vec3 vRel;              // metres from the camera
flat in float vSheet;
uniform mat3 uShip;
uniform vec3 uPosition, uCamFwd;
uniform vec3 uDepth;
uniform vec4 uNozzle;      // the mouth (x, y, z) and its radius, metres in the ship's frame
uniform vec2 uBox;         // half the width and the length of the box, in radii
uniform float uTime, uThrust, uAir, uHyper, uPower, uSeed;
uniform float uOverPicture;    // 1: laid over the finished picture; 0: added to the HDR picture
uniform float uHalo;           // how much of the gas's own glow is drawn: less where the picture's bloom spreads it
uniform sampler3D uNoise;
out vec4 oCol;
)";
const char* kGas = R"(// The light sent by the gas at q (radii: z downstream of the mouth).
vec3 gas(vec3 q) {
    float z = q.z, rho = length(q.xy), u = z / uBox.y;
    float fade = 1.0 - smoothstep(0.55, 1.0, u);
    // Billows carried downstream, faster with more push.
    float n1 = texture(uNoise, vec3(q.xy * 0.22, z * 0.09 - uTime * (1.6 + 1.6 * uThrust)) + uSeed).r;
    float n2 = texture(uNoise, vec3(q.xy * 0.60 + 0.3, z * 0.25 - uTime * (4.0 + 4.0 * uThrust)) + uSeed).r;
    float churn = (n1 - 0.5) * 1.4 + (n2 - 0.5) * 0.7;
    // The core: white-hot where it leaves the throat, blue at its edge. It swells and narrows in
    // cells, most in air; where it narrows a bright disc stands, fainter cell after cell, and where
    // it swells its edge shines as a ring. Seen from behind, the discs and rings stacked one behind
    // the other show how far the jet reaches.
    float cell = 1.25 + 0.85 * uThrust;
    float k = z / cell - 0.6, index = floor(k + 0.5), dz = (k - index) * cell;
    float order = mix(0.55, 1.0, uAir) * smoothstep(0.30, 0.85, uThrust);
    float lc = (0.9 + 3.2 * uThrust) * (1.0 + 0.6 * uAir);
    float rc = mix(0.56, 0.44, uAir) * (1.0 + 0.10 * z / (lc + 1.0)) * (1.0 + 0.16 * order * cos(6.2832 * (k + 0.5)));
    float core = exp(-2.2 * rho * rho / (rc * rc)) * exp(-pow(z / lc, 1.5)) * (1.0 - 0.55 * order * (0.5 + 0.5 * cos(6.2832 * (k + 0.5))));
    float disc = order * step(-0.5, index) * exp(-0.30 * max(index, 0.0)) * exp(-dz * dz / 0.035 - rho * rho / (0.28 * rc * rc)) * fade;
    float swell = pow(0.5 - 0.5 * cos(6.2832 * k), 2.0) * step(0.0, k);
    float edge = rho - 1.05 * rc;
    float ring = order * swell * exp(-0.40 * max(index, 0.0)) * exp(-edge * edge / (0.012 + 0.004 * z)) * fade;
    // The hot gas at the mouth itself: a bright disc filling the nozzle's exit.
    float mouth = exp(-z * z / 0.30) * exp(-rho * rho / 0.55) * smoothstep(0.0, 0.25, uThrust + uHyper);
    // Round the core, a sheath of thinner gas that churns: wide in vacuum, close to the jet in air.
    float rs = 0.72 + mix(0.30, 0.07, uAir) * z;
    float sheath = exp(-1.5 * rho * rho / (rs * rs)) / (rs * rs) * exp(-z / (0.40 * uBox.y)) * clamp(1.0 + 1.1 * churn, 0.0, 2.2) * fade;
    // A faint glow round it all, the light the gas throws into the air.
    float halo = exp(-0.5 * rho * rho / (rs * rs + 1.0)) * exp(-z / (0.25 * uBox.y)) * fade;
    vec3 white = vec3(1.0, 0.98, 0.95);
    vec3 blue = mix(vec3(0.30, 0.55, 1.0), vec3(0.62, 0.86, 1.0), uHyper);
    vec3 tail = mix(vec3(0.42, 0.20, 1.0), vec3(1.0, 0.42, 0.14), uAir);
    tail = mix(tail, vec3(0.35, 0.80, 1.0), uHyper);
    vec3 coreCol = mix(white, blue, smoothstep(0.15, 0.95, rho / rc + 0.35 * z / lc));
    vec3 sheathCol = mix(blue, tail, smoothstep(0.08, 0.6, u + 0.12 * churn));
    // Nothing reaches the walls of the box.
    float kept = (1.0 - smoothstep(0.55 * uBox.x, 0.97 * uBox.x, rho)) * (1.0 - smoothstep(0.85, 1.0, u));
    return (coreCol * core * 3.4 + vec3(1.0, 0.92, 0.78) * disc * mix(4.0, 6.0, uAir) + mix(blue, white, 0.25) * ring * 1.1 + white * mouth * 2.0 + sheathCol * sheath * 0.55 +
            sheathCol * halo * 0.04 * uHalo) * kept;
}
)";
const char* kStream = R"(// What calm drives send instead, which burn nothing: at q (radii: z downstream of the mouth) a tube of light as wide as the drive's ring,
// which draws together into a slender beam, slow waves running down it, in a soft blue veil.
vec3 gas(vec3 q) {
    float z = q.z, rho = length(q.xy), u = z / uBox.y, reach = uBox.y * mix(0.34, 0.26, uAir);
    float wave = texture(uNoise, vec3(q.xy * 0.10, z * 0.05 - uTime * 0.7) + uSeed).r - 0.5;
    float pulse = 0.85 + 0.15 * sin(z * 1.5 - uTime * 7.0) + 0.5 * wave;
    float waist = 0.70 * exp(-z / (2.0 + 2.6 * uThrust)), off = rho - waist, thin = 0.011 + 0.010 * z;
    float tube = exp(-off * off / thin) * exp(-z / (0.40 * reach)) * pulse;
    float beam = exp(-rho * rho / (0.030 + 0.012 * z)) * smoothstep(0.4, 3.5, z) * exp(-z / reach) * pulse;
    float veil = exp(-1.6 * rho * rho / (0.75 + 0.05 * z)) * exp(-z / (0.60 * reach));
    float mouth = exp(-z * z / 0.10) * exp(-rho * rho / 0.70);
    vec3 deep = mix(vec3(0.08, 0.32, 1.0), vec3(0.30, 0.75, 1.0), uHyper), pale = vec3(0.62, 0.86, 1.0);
    float kept = (1.0 - smoothstep(0.55 * uBox.x, 0.97 * uBox.x, rho)) * (1.0 - smoothstep(0.55, 1.0, u));
    return (mix(deep, pale, 0.55) * tube * 1.9 + pale * beam * 2.6 + deep * veil * (0.40 + 0.25 * wave) + pale * mouth * 0.7 + deep * 0.03 * uHalo * exp(-0.5 * rho * rho - z / reach)) * kept;
}
)";
const char* kFlameFsMain = R"(void main() {
    float thick = (uDepth.y - uDepth.x) / uDepth.z, depth = dot(vRel, uCamFwd);
    // Each pixel reads the gas a little before or behind its sheet, so that the sheets do not show.
    float grain = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
    vec3 at = vRel * (1.0 + (grain - 0.5) * thick / depth);
    vec3 q = (transpose(uShip) * (at - uPosition * 1000.0) - uNozzle.xyz) / uNozzle.w;
    if (abs(q.x) > uBox.x || abs(q.y) > uBox.x || q.z < 0.0 || q.z > uBox.y) discard;
    float path = thick * length(vRel) / depth / uNozzle.w;
    vec3 light = gas(q) * path * uPower;
    if (uOverPicture < 0.5) {
        // Light added to the scene's, which the tone mapping brightens where it is faint.
        oCol = vec4(light * 0.6, 1.0);
        return;
    }
    vec3 col = 1.0 - exp(-light);
    // The picture keeps 256 levels: a faint sheet is rounded up for some pixels and down for others,
    // in turn from sheet to sheet, so that their sum is right.
    col += (fract(grain + vSheet * 0.6180340) - 0.5) / 255.0;
    oCol = vec4(max(col, 0.0), 1.0);
})";

// The glow round a light: a soft disc that faces the camera, a little nearer than the light.
const char* kLampVs = R"(#version 450 core
layout(location=0) in vec3 aCentre; layout(location=1) in vec3 aColor; layout(location=2) in vec3 aHow;   // size, mode, phase
uniform mat4 uViewProj;
uniform mat3 uShip;
uniform vec3 uPosition, uEngine;
uniform float uTime, uGear, uBurn, uDay;
out vec2 vCorner; out vec3 vColor; out float vSize;
void main() {
    int corner = gl_VertexID % 6;
    vec2 q = vec2(corner == 1 || corner == 2 || corner == 4 ? 1.0 : -1.0, corner == 2 || corner == 4 || corner == 5 ? 1.0 : -1.0);
    float mode = aHow.y, on = 1.0;
    vec3 colour = aColor;
    vec3 c = uShip * (aCentre * 0.001) + uPosition;
    vec3 toEye = normalize(-c);
    if (mode > 0.5 && mode < 1.5) { float t = fract(uTime / 1.4); on = step(t, 0.05) + step(0.14, t) * step(t, 0.19); }
    else if (mode > 1.5 && mode < 2.5) { float t = fract(uTime / 1.2 + aHow.z); on = smoothstep(0.0, 0.02, t) * (1.0 - smoothstep(0.07, 0.16, t)); }
    else if (mode > 2.5 && mode < 3.5) on = step(0.5, uGear);
    else if (mode > 3.5) {
        // An engine's glare, seen best from behind.
        colour = uEngine / max(max(uEngine.r, uEngine.g), max(uEngine.b, 1e-3));
        on = uBurn * 0.6 * smoothstep(0.45, 0.95, dot(toEye, uShip * vec3(0.0, 0.0, 1.0)));
    }
    float dist = length(c) * 1000.0;
    // From far a light stays a point of a pixel or two rather than vanish.
    // By day the glows are smaller and fainter: the sky outshines them.
    float size = max(aHow.x * (1.0 - 0.55 * uDay), dist * 0.0022) * sqrt(on);
    c += toEye * min(0.4 * aHow.x, 0.5 * dist) * 0.001;
    vec3 right = normalize(vec3(uViewProj[0][0], uViewProj[1][0], uViewProj[2][0])), up = normalize(vec3(uViewProj[0][1], uViewProj[1][1], uViewProj[2][1]));
    vCorner = q;
    vSize = size;
    vColor = colour * on * min(1.0, aHow.x / max(dist * 0.0022, 1e-6) + 0.35) * (1.0 - 0.6 * uDay);
    gl_Position = uViewProj * vec4(c + (right * q.x + up * q.y) * size * 0.001, 1.0);
})";
const char* kLampFs = R"(#version 450 core
in vec2 vCorner; in vec3 vColor; in float vSize;
uniform float uOverPicture, uHalo;
out vec4 oCol;
void main() {
    float r2 = dot(vCorner, vCorner);
    if (r2 >= 1.0) discard;
    float core = 0.85 * exp(-r2 * 26.0), halo = 0.22 * exp(-r2 * 4.0) * (1.0 - r2) * (1.0 - r2);
    if (uOverPicture < 0.5) {
        // Into the HDR picture: a hot core that the bloom spreads, and the halo where it does not.
        vec3 col = vColor * (core * 1.6 + halo * 0.25 * uHalo) + vec3(core * core) * 0.6 * max(vColor.r, max(vColor.g, vColor.b));
        oCol = vec4(col, 1.0);
        return;
    }
    float a = core + halo;
    vec3 col = vColor * a + vec3(a * a) * 0.6 * max(vColor.r, max(vColor.g, vColor.b));
    col += (fract(sin(dot(gl_FragCoord.xy, vec2(12.9898, 78.233))) * 43758.5453) - 0.5) / 255.0;
    oCol = vec4(max(col, 0.0), 1.0);
})";

// The hull's number as a picture: in every pixel, how far the nearest stroke of its letters is
// (0.5 on the edge of a stroke, more inside), so that it stays sharp at any size.
GLuint makeMarks() {
    using Stroke = std::vector<Point>;
    // Letters four units wide and six high, drawn with straight strokes.
    const std::vector<std::vector<Stroke>> text = {
        {{{0, 6}, {1, 0}, {2, 4}, {3, 0}, {4, 6}}},                             // W
        {{{0, 6}, {4, 0}}, {{0, 0}, {4, 6}}},                                   // X
        {{{0.8, 3}, {3.2, 3}}},                                                 // -
        {{{0, 6}, {4, 6}, {1.6, 0}}},                                           // 7
        {{{3, 0}, {3, 6}, {0, 2}, {4, 2}}},                                     // 4
        {{{0, 4.8}, {1.2, 6}, {2.8, 6}, {4, 4.8}, {4, 3.6}, {0, 0}, {4, 0}}}};  // 2
    const int width = 384, height = 96;
    const double perUnit = height / 8.4, advance = 5.4, halfStroke = 0.42, range = 0.9;
    const double left = 0.5 * (width / perUnit - (advance * (double(text.size()) - 1) + 4.0));
    std::vector<uint8_t> pixels(size_t(width) * height);
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x) {
            const double px = (x + 0.5) / perUnit - left, py = (y + 0.5) / perUnit - 1.2;
            double nearest = 1e9;
            for (size_t g = 0; g < text.size(); ++g)
                for (const Stroke& stroke : text[g])
                    for (size_t i = 0; i + 1 < stroke.size(); ++i) {
                        const double ax = stroke[i][0] + advance * double(g), ay = stroke[i][1], bx = stroke[i + 1][0] + advance * double(g), by = stroke[i + 1][1];
                        const double t = clampd(((px - ax) * (bx - ax) + (py - ay) * (by - ay)) / ((bx - ax) * (bx - ax) + (by - ay) * (by - ay)), 0.0, 1.0);
                        nearest = std::min(nearest, std::hypot(px - ax - t * (bx - ax), py - ay - t * (by - ay)));
                    }
            pixels[size_t(y) * width + x] = uint8_t(std::lround(255.0 * saturate(0.5 + (halfStroke - nearest) / (2.0 * range))));
        }
    GLuint texture = 0;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, width, height, 0, GL_RED, GL_UNSIGNED_BYTE, pixels.data());
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    return texture;
}

// The measures of the hull that the shader's livery needs, as definitions at the head of its source:
// the design's own, then the pilot's eyes and the canopy's frame: the framed canopy's pillars, and for a
// design with a bubble canopy the lines of its members.
std::string liveryDefinitions(const shipmesh::ShipModel& model, ShipDesign design) {
    std::string out;
    char line[128];
    for (const auto& v : model.livery) {
        std::snprintf(line, sizeof line, "#define %s (%.5f)\n", v.first.c_str(), v.second);
        out += line;
    }
    for (const auto& v : model.vectors) out += "#define " + v.first + " " + v.second + "\n";
    std::snprintf(line, sizeof line, "#define COCKPIT_EYE_Y (%.5f)\n#define COCKPIT_EYE_Z (%.5f)\n", kCockpitEyeY, kCockpitEyeZ);
    out += line;
    const std::pair<const char*, dvec3> points[] = {{"FOOT_A", canopy::footA(1)}, {"HEAD_A", canopy::headA(1)}, {"FOOT_B", canopy::footB(1)},
                                                    {"HEAD_B", canopy::headB(1)}, {"FOOT_C", canopy::footC(1)}, {"HEAD_C", canopy::headC(1)}};
    for (const auto& p : points) {
        std::snprintf(line, sizeof line, "#define %s vec3(%.5f, %.5f, %.5f)\n", p.first, p.second.x, p.second.y, p.second.z);
        out += line;
    }
    const std::vector<shipmesh::CanopyMember> members = shipmesh::canopyMembers(shipMeasures(design));
    if (!members.empty()) {
        // Each piece of a member: its two ends, the first with the half width of the frame painted round it.
        std::string struts;
        int count = 0;
        for (const shipmesh::CanopyMember& member : members)
            for (size_t i = 0; i + 1 < member.points.size(); ++i, ++count) {
                const dvec3 &a = member.points[i], &b = member.points[i + 1];
                std::snprintf(line, sizeof line, "%svec4(%.5f, %.5f, %.5f, %.4f), vec4(%.5f, %.5f, %.5f, 0.0)", count ? ", " : "", a.x, a.y, a.z, 0.5 * member.width, b.x,
                              b.y, b.z);
                struts += line;
            }
        out += "#define CANOPY_BUBBLE " + std::to_string(count) + "\nconst vec4 kCanopyStrut[" + std::to_string(2 * count) + "] = vec4[](" + struts + ");\n";
    }
    return out;
}

// For scripted checks: WORMHOLE_SHIP_ENGINES=THRUST[,AIR[,hyper]] makes the engines of every ship drawn
// burn at that thrust (0 to 1) in that air (0 to 1), even parked, so that the flames can be looked at
// from the ground.
struct EngineTest {
    bool on = false, hyper = false;
    double thrust = 0, air = 0;
};
const EngineTest& engineTest() {
    static const EngineTest test = [] {
        EngineTest t;
        if (const std::string engines = environment("WORMHOLE_SHIP_ENGINES"); !engines.empty()) {
            char word[16] = "";
            const int read = std::sscanf(engines.c_str(), "%lf,%lf,%15s", &t.thrust, &t.air, word);
            t.on = read >= 1;
            t.hyper = read >= 3 && std::string(word) == "hyper";
            t.thrust = saturate(t.thrust);
            t.air = saturate(t.air);
        }
        return t;
    }();
    return test;
}

// ---- GLB PBR Ship Shaders ----

const char* kGlbVs = R"(#version 450 core
layout(location=0) in vec3 aPos;
layout(location=1) in vec3 aNormal;
layout(location=2) in vec4 aTangent;
layout(location=3) in vec2 aUv;
layout(location=4) in vec4 aColor;

uniform mat4 uViewProj;
uniform mat3 uShip;
uniform vec3 uPosition;
uniform float uGear;
uniform float uGroundY;
uniform vec4 uLegs[4];
uniform int uRole;

out vec3 vRel;
out vec3 vModel;
out vec3 vModelN;
out vec3 vN;
out vec4 vT;
out vec2 vUv;
out vec4 vCol;

void main() {
    vec3 p = aPos;
    if (uRole == 7) {
        // Landing gear: adapt foot extension to terrain slope, and retract into belly bays in flight.
        float stretch = 0.0, nearest = 1e9;
        for (int i = 0; i < 4; ++i) {
            vec2 d = p.xz - uLegs[i].xy;
            float d2 = dot(d, d);
            if (d2 < nearest) { nearest = d2; stretch = uLegs[i].z; }
        }
        float lower = clamp((-0.25 - p.y) / max(-0.25 - (uGroundY + 0.35), 0.1), 0.0, 1.0);
        p.y -= stretch * smoothstep(0.9, 1.0, uGear) * lower;
        p.y += (1.0 - uGear) * 2.35;
    }
    vModel = p;
    vModelN = aNormal;
    vRel = uShip * (p * 0.001) + uPosition;
    vN = normalize(uShip * aNormal);
    vT = vec4(normalize(uShip * aTangent.xyz), aTangent.w);
    vUv = aUv;
    vCol = aColor;
    gl_Position = uViewProj * vec4(vRel, 1.0);
})";

const char* kGlbDepthFs = R"(#version 450 core
uniform float uGear;
uniform int uRole;
void main() {
    if (uRole == 7 && uGear < 0.02) discard;
})";

const char* kGlbFsHead = R"(
in vec3 vRel;
in vec3 vModel;
in vec3 vModelN;
in vec3 vN;
in vec4 vT;
in vec2 vUv;
in vec4 vCol;

uniform mat3 uShip;
uniform vec3 uSunDir, uSunColor, uEngine, uVelDir, uSkyUp, uSkyAbove, uSkyBelow;
uniform float uGear, uTime, uHeat, uThrust, uOverPicture;
uniform vec3 uSiteOrigin;
uniform mat3 uSiteAxes;
uniform sampler2D uBaseTex, uMrTex, uNormalTex;
uniform vec4 uBaseColor;
uniform float uMetallic, uRoughness, uNormalScale, uEmissiveStrength, uClearcoat;
uniform vec3 uEmissive;
uniform int uRole;

uniform float uCockpitOpen;
out vec4 oCol;
)";

const char* kGlbFsBody = R"(
void main() {
    if (uRole == 7 && uGear < 0.02) discard;
    // In cockpit view, cut out the exterior canopy ribs & dummy HUD blocks around the pilot's eye
    // so only the detailed interior cockpit GLB frames the windscreen.
    if (uCockpitOpen > 0.5 && abs(vModel.x) < 1.55 && vModel.y > 2.40 && vModel.z > -18.25 && vModel.z < -14.15) discard;

    vec3 gn = normalize(vN);
    vec3 nModel = normalize(vModelN);
    vec3 view = normalize(-vRel);
    mat3 toSite = transpose(uSiteAxes);
    vec3 upSite = toSite * uSkyUp;
    vec3 viewSite = toSite * view;

    // Roles 3/4/5: crisp emissive accent seams (cyan, gold, amber)
    if (uRole == 3 || uRole == 4 || uRole == 5) {
        float ndv = max(dot(view, gn), 0.0);
        float pulse = 0.94 + 0.06 * sin(uTime * 2.6 + vModel.z * 0.35);
        vec3 fallbackCol = uRole == 3 ? vec3(0.18, 0.86, 1.00)
                         : (uRole == 4 ? vec3(1.00, 0.78, 0.28) : vec3(1.00, 0.50, 0.12));
        vec3 baseEmis = length(uEmissive) > 0.02 ? uEmissive : fallbackCol;
        vec3 col = baseEmis * clamp(uEmissiveStrength, 0.9, 1.65) * (0.88 + 0.22 * (1.0 - ndv)) * pulse;
        if (uOverPicture > 0.5) col = pow(1.0 - exp(-col * 1.15), vec3(1.0 / 2.2));
        oCol = vec4(col, 1.0);
        return;
    }

    // Role 6: dynamic engine throat / gravitic core glow
    if (uRole == 6) {
        float ndv = max(dot(view, gn), 0.0);
        float fres = pow(1.0 - ndv, 2.0);
        float flicker = 0.92 + 0.08 * sin(uTime * 31.0 + vModel.x * 7.0) * sin(uTime * 19.0 + vModel.y * 5.0);
        vec3 baseCol = length(uEmissive) > 0.02 ? uEmissive : vec3(0.32, 0.76, 1.00);
        vec3 driveCol = mix(baseCol * 0.75, max(baseCol, uEngine), clamp(uThrust + 0.20, 0.0, 1.0));
        vec3 col = driveCol * (0.85 + 1.45 * uThrust + 0.55 * fres) * flicker;
        if (uOverPicture > 0.5) col = pow(1.0 - exp(-col * 1.15), vec3(1.0 / 2.2));
        oCol = vec4(col, 1.0);
        return;
    }

    // Role 8: navigation light emitter lenses
    if (uRole == 8) {
        vec3 baseEmis = length(uEmissive) > 0.02 ? uEmissive : uBaseColor.rgb;
        vec3 col = baseEmis * 2.2 + vec3(0.25) * pow(max(dot(gn, normalize(view + uSunDir)), 0.0), 36.0);
        if (uOverPicture > 0.5) col = pow(1.0 - exp(-col * 1.15), vec3(1.0 / 2.2));
        oCol = vec4(col, 1.0);
        return;
    }

    // Role 1: dark-tinted reflective spacecraft canopy glass (drawn blended over opaque hull/interior)
    if (uRole == 1) {
        float ndv = max(dot(view, gn), 0.0);
        float fres = 0.14 + 0.86 * pow(1.0 - ndv, 3.2);
        vec3 gSite = toSite * gn;
        vec3 R = reflect(-viewSite, gSite);
        vec3 envRefl = pbrSky(R, upSite, uSkyAbove * 1.85, uSkyBelow * 0.60, 0.03);
        vec3 horiz = (uSkyAbove + vec3(0.18, 0.22, 0.28)) * exp(-abs(dot(R, upSite)) * 9.0) * 0.45;
        vec3 tint = vec3(0.014, 0.028, 0.044);
        vec3 col = mix(tint, envRefl + horiz, fres);
        vec3 sunLight = uSunColor * cityShadow(toSite * (vRel - uSiteOrigin) * 1000.0 + gSite * 0.15);
        col += pbrLight(vec3(0.0), 0.0, 0.032, gn, view, uSunDir, sunLight * 2.1);
        col += pbrLight(vec3(0.0), 0.0, 0.12, gn, view, uSunDir, sunLight * 0.55);
        float alpha = clamp(0.46 + 0.50 * fres, 0.46, 0.96);
        if (uOverPicture > 0.5) col = pow(1.0 - exp(-col * 1.15), vec3(1.0 / 2.2));
        oCol = vec4(col, alpha);
        return;
    }

    // Role 0, 2, 7: Full PBR textured hull / interior / landing gear with COLOR_0 curvature wear & cavity AO
    vec3 T = normalize(vT.xyz - gn * dot(vT.xyz, gn));
    vec3 B = cross(gn, T) * (vT.w < 0.0 ? -1.0 : 1.0);
    vec3 nmap = texture(uNormalTex, vUv).rgb * 2.0 - 1.0;
    float dist = length(vRel) * 1000.0;
    float fade = 1.0 - smoothstep(60.0, 320.0, dist);
    nmap.xy *= uNormalScale * fade;
    vec3 n = normalize(T * nmap.x + B * nmap.y + gn * max(nmap.z, 0.12));

    vec4 baseSample = texture(uBaseTex, vUv);
    vec4 mrSample = texture(uMrTex, vUv);
    float wear = vCol.r;
    float cavAo = vCol.g;
    float tone = vCol.b;

    vec3 albedo = baseSample.rgb * uBaseColor.rgb;
    albedo *= mix(0.88, 1.12, tone);
    albedo *= mix(1.0, 1.14, wear * 0.52);
    albedo *= mix(0.54, 1.0, cavAo);

    float metal = clamp(uMetallic * mrSample.b + wear * 0.14 * (1.0 - uMetallic), 0.0, 1.0);
    float rough = clamp(uRoughness * mrSample.g + 0.06 * (1.0 - cavAo) - 0.06 * wear, 0.08, 0.95);
    float ao = mix(0.62, 1.0, cavAo);

    vec3 nSite = toSite * n;
    vec3 sunLight = uSunColor * cityShadow(toSite * (vRel - uSiteOrigin) * 1000.0 + nSite * 0.15);
    vec3 col = pbrLight(albedo, metal, rough, n, view, uSunDir, sunLight);
    col += pbrAmbient(albedo, metal, rough, nSite, viewSite, ao, upSite, uSkyAbove, uSkyBelow);
    // Subtle space rim-fill so dark basalt/titanium hulls always read crisply in orbit
    col += albedo * (0.035 + 0.075 * max(dot(n, -uSunDir), 0.0)) * ao;

    if (uClearcoat > 0.5) {
        float fres = 0.04 + 0.96 * pow(1.0 - max(dot(gn, view), 0.0), 5.0);
        vec3 gSite = toSite * gn;
        col += 0.72 * fres * ao * pbrSky(reflect(-viewSite, gSite), upSite, uSkyAbove, uSkyBelow, 0.10);
        col += 0.65 * pbrLight(vec3(0.0), 0.0, 0.14, gn, view, uSunDir, sunLight);
    }

    // Stern engine bounce light
    col += albedo * uEngine * 0.10 * smoothstep(11.0, 19.5, vModel.z) * (0.25 + 0.75 * max(nModel.z, 0.0));
    // Reentry air friction heat glow
    float facing = max(dot(n, uVelDir), 0.0);
    float heat = uHeat * (0.25 + 0.75 * facing * facing);
    col += vec3(2.6, 0.9, 0.25) * heat + vec3(1.5, 1.4, 1.2) * max(heat - 0.6, 0.0);

    if (uOverPicture > 0.5) col = pow(1.0 - exp(-col * 1.15), vec3(1.0 / 2.2));
    oCol = vec4(col, 1.0);
})";

struct ShipGlbVertex {
    float px, py, pz;
    float nx, ny, nz;
    float tx, ty, tz, tw;
    float u, v;
    float cr, cg, cb, ca;
};

GLuint makeSolidPixelTex(uint8_t r, uint8_t g, uint8_t b) {
    GLuint t = 0;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    const uint8_t px[4] = {r, g, b, 255};
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    return t;
}

GLuint uploadGlbTexture(const Image& img, bool srgb) {
    GLuint t = 0;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, srgb ? GL_SRGB8_ALPHA8 : GL_RGBA8, img.width, img.height, 0, GL_RGBA, GL_UNSIGNED_BYTE, img.rgba.data());
    glGenerateMipmap(GL_TEXTURE_2D);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    return t;
}

int shipRoleFromName(const std::string& name) {
    if (name.find("ship_canopy_glass") != std::string::npos) return 1;
    if (name.find("ship_canopy_interior") != std::string::npos) return 2;
    if (name.find("ship_seam_cyan") != std::string::npos) return 3;
    if (name.find("ship_seam_gold") != std::string::npos) return 4;
    if (name.find("ship_seam_amber") != std::string::npos) return 5;
    if (name.find("ship_engine_core") != std::string::npos) return 6;
    if (name.find("ship_gear") != std::string::npos) return 7;
    if (name.find("ship_nav_") != std::string::npos) return 8;
    return 0;
}

bool shipClearcoatFromName(const std::string& name) {
    return name.find("ceramic") != std::string::npos || name.find("accent") != std::string::npos;
}

}  // namespace

ShipRenderer::ShipRenderer(const std::string& assetsDirectory) {
    depthProgram_ = makeProgram("ship shadow", kVs, kDepthFs);
    flameProgram_ = makeProgram("ship flames", kFlameVs, (std::string(kFlameFsHead) + kGas + kFlameFsMain).c_str());
    streamProgram_ = makeProgram("ship streams", kFlameVs, (std::string(kFlameFsHead) + kStream + kFlameFsMain).c_str());
    lampProgram_ = makeProgram("ship lamps", kLampVs, kLampFs);
    const std::string glbFs = std::string("#version 450 core\n") + kGlbFsHead + kSunShadowGlsl + kCityShadowGlsl + kPbrGlsl + kGlbFsBody;
    glbProgram_ = makeProgram("ship glb", kGlbVs, glbFs.c_str());
    glbDepthProgram_ = makeProgram("ship glb shadow", kGlbVs, kGlbDepthFs);
    whiteTex_ = makeSolidPixelTex(255, 255, 255);
    flatNormalTex_ = makeSolidPixelTex(128, 128, 255);
    noise_ = makeNoiseTexture3D();
    marks_ = makeMarks();
    glGenVertexArrays(1, &emptyVao_);
    // Every design is built now, so that the player can change from one to another at once.
    for (int d = 0; d < kShipDesignCount; ++d) {
        const ShipDesign design = ShipDesign(d);
        const shipmesh::ShipModel model = shipmesh::buildShipModel(design);
        Look& look = looks_[d];
        const std::string fs = std::string("#version 450 core\n") + liveryDefinitions(model, design) + kFsHead + kSunShadowGlsl + kCityShadowGlsl + kPbrGlsl + model.functions +
                               kFsBody + model.plating + kFsTail;
        look.program = makeProgram(design == ShipDesign::Classic ? "ship (classic)" : design == ShipDesign::Runic ? "ship (runic)" : "ship", kVs, fs.c_str());
        look.stairs[0] = float(model.stairHingeX);
        look.stairs[1] = float(model.stairHingeY);
        look.stairs[2] = float(model.stairAngle);
        look.stairs[3] = float(model.stairStow);
        look.moves[0] = float(model.dishX);
        look.moves[1] = float(model.dishZ);
        look.moves[2] = float(model.stairShort);

        // Both meshes in one buffer: the full one, then the light one.
        std::vector<ShipVertex> verts = model.fine;
        look.count[0] = GLsizei(verts.size());
        look.canopyCount = GLsizei(verts.size() - model.canopyStart);
        look.first[1] = GLint(verts.size());
        look.count[1] = GLsizei(model.light.size());
        verts.insert(verts.end(), model.light.begin(), model.light.end());
        glGenVertexArrays(1, &look.vao);
        glGenBuffers(1, &look.vbo);
        glBindVertexArray(look.vao);
        glBindBuffer(GL_ARRAY_BUFFER, look.vbo);
        glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(verts.size() * sizeof(ShipVertex)), verts.data(), GL_STATIC_DRAW);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(ShipVertex), reinterpret_cast<void*>(offsetof(ShipVertex, px)));
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(ShipVertex), reinterpret_cast<void*>(offsetof(ShipVertex, nx)));
        glEnableVertexAttribArray(2);
        glVertexAttribPointer(2, 3, GL_FLOAT, GL_FALSE, sizeof(ShipVertex), reinterpret_cast<void*>(offsetof(ShipVertex, r)));
        glEnableVertexAttribArray(3);
        glVertexAttribPointer(3, 1, GL_FLOAT, GL_FALSE, sizeof(ShipVertex), reinterpret_cast<void*>(offsetof(ShipVertex, part)));
        glEnableVertexAttribArray(4);
        glVertexAttribPointer(4, 4, GL_FLOAT, GL_FALSE, sizeof(ShipVertex), reinterpret_cast<void*>(offsetof(ShipVertex, extra)));

        // The glows: those of the lights, and one behind each engine.
        std::vector<Lamp> lamps = model.lamps;
        const ShipMeasures& measures = shipMeasures(design);
        for (int e = 0; e < measures.engineCount; ++e) {
            const ShipEngine& en = measures.engines[e];
            lamps.push_back({float(en.x), float(en.y), float(en.z + 0.3 * en.r), 1.0f, 1.0f, 1.0f, float(1.7 * en.r), kEngineLamp, 0.0f});
        }
        std::vector<Lamp> corners;
        for (const Lamp& l : lamps) corners.insert(corners.end(), 6, l);
        look.lampCount = GLsizei(corners.size());
        glGenVertexArrays(1, &look.lampVao);
        glGenBuffers(1, &look.lampVbo);
        glBindVertexArray(look.lampVao);
        glBindBuffer(GL_ARRAY_BUFFER, look.lampVbo);
        glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(corners.size() * sizeof(Lamp)), corners.data(), GL_STATIC_DRAW);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(Lamp), reinterpret_cast<void*>(offsetof(Lamp, x)));
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(Lamp), reinterpret_cast<void*>(offsetof(Lamp, r)));
        glEnableVertexAttribArray(2);
        glVertexAttribPointer(2, 3, GL_FLOAT, GL_FALSE, sizeof(Lamp), reinterpret_cast<void*>(offsetof(Lamp, size)));

        if (!assetsDirectory.empty()) {
            const std::string file = std::string("ship_") + shipDesignId(design) + ".glb";
            loadShipGlb(assetsDirectory + "/models/" + file, file.c_str(), look.glbBatches);
        }
        if (!environment("WORMHOLE_SHIP_STATS").empty())
            std::printf("ship (%s): %d triangles, %d seen from far, %d glows, %zu glb batches\n", shipDesignId(design), int(look.count[0] / 3),
                        int(look.count[1] / 3), int(lamps.size()), look.glbBatches.size());
    }
    glBindVertexArray(0);
}

ShipRenderer::~ShipRenderer() {
    for (Look& look : looks_) {
        for (const GlbBatch& b : look.glbBatches) {
            glDeleteBuffers(1, &b.vbo);
            glDeleteBuffers(1, &b.ibo);
            glDeleteVertexArrays(1, &b.vao);
        }
        glDeleteBuffers(1, &look.vbo);
        glDeleteBuffers(1, &look.lampVbo);
        glDeleteVertexArrays(1, &look.vao);
        glDeleteVertexArrays(1, &look.lampVao);
        glDeleteProgram(look.program);
    }
    for (GLuint t : glbTextures_) glDeleteTextures(1, &t);
    if (whiteTex_) glDeleteTextures(1, &whiteTex_);
    if (flatNormalTex_) glDeleteTextures(1, &flatNormalTex_);
    if (glbProgram_) glDeleteProgram(glbProgram_);
    if (glbDepthProgram_) glDeleteProgram(glbDepthProgram_);
    glDeleteVertexArrays(1, &emptyVao_);
    glDeleteTextures(1, &noise_);
    glDeleteTextures(1, &marks_);
    glDeleteProgram(depthProgram_);
    glDeleteProgram(flameProgram_);
    glDeleteProgram(streamProgram_);
    glDeleteProgram(lampProgram_);
}

bool ShipRenderer::loadShipGlb(const std::string& path, const char* label, std::vector<GlbBatch>& outBatches) {
    model::GltfFile file;
    std::string error;
    std::vector<std::string> warnings;
    if (!model::readGltf(path, file, error, warnings)) return false;

    std::unordered_map<int, GLuint> uploaded;
    auto getTex = [&](int imgIdx, bool srgb, GLuint fallback) -> GLuint {
        if (imgIdx < 0 || size_t(imgIdx) >= file.images.size()) return fallback;
        const int key = imgIdx * 2 + (srgb ? 1 : 0);
        if (auto it = uploaded.find(key); it != uploaded.end()) return it->second;
        Image decoded;
        std::string decErr;
        if (!decodeImage(file.images[size_t(imgIdx)].bytes, file.images[size_t(imgIdx)].mime, decoded, decErr)) {
            uploaded[key] = fallback;
            return fallback;
        }
        const GLuint tex = uploadGlbTexture(decoded, srgb);
        glbTextures_.push_back(tex);
        uploaded[key] = tex;
        return tex;
    };

    std::vector<GlbBatch> batches;
    for (const model::GltfNode& node : file.nodes) {
        if (node.mesh < 0 || size_t(node.mesh) >= file.meshes.size()) continue;
        for (const model::GltfPrimitive& srcPrim : file.meshes[size_t(node.mesh)]) {
            if (srcPrim.pos.empty() || srcPrim.idx.empty()) continue;
            model::GltfPrimitive prim = srcPrim;
            if (prim.tan.empty() && !prim.nrm.empty() && !prim.uv0.empty()) model::generateTangents(prim);
            const size_t nVerts = prim.vertexCount();
            std::vector<ShipGlbVertex> verts(nVerts);
            for (size_t i = 0; i < nVerts; ++i) {
                float p[3], n[3] = {0, 1, 0}, t[3] = {1, 0, 0};
                model::matPoint(node.world, &prim.pos[i * 3], p);
                if (prim.nrm.size() >= (i + 1) * 3) model::matVector(node.world, &prim.nrm[i * 3], n);
                const float nLen = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
                if (nLen > 1e-6f) { n[0] /= nLen; n[1] /= nLen; n[2] /= nLen; }
                float tw = 1.0f;
                if (prim.tan.size() >= (i + 1) * 4) {
                    model::matVector(node.world, &prim.tan[i * 4], t);
                    const float tLen = std::sqrt(t[0] * t[0] + t[1] * t[1] + t[2] * t[2]);
                    if (tLen > 1e-6f) { t[0] /= tLen; t[1] /= tLen; t[2] /= tLen; }
                    tw = prim.tan[i * 4 + 3];
                }
                const float u = prim.uv0.size() >= (i + 1) * 2 ? prim.uv0[i * 2] : 0.0f;
                const float v = prim.uv0.size() >= (i + 1) * 2 ? prim.uv0[i * 2 + 1] : 0.0f;
                float cr = 0.0f, cg = 1.0f, cb = 0.5f, ca = 1.0f;
                if (prim.col.size() >= (i + 1) * 4) {
                    cr = float(prim.col[i * 4 + 0]) / 255.0f;
                    cg = float(prim.col[i * 4 + 1]) / 255.0f;
                    cb = float(prim.col[i * 4 + 2]) / 255.0f;
                    ca = float(prim.col[i * 4 + 3]) / 255.0f;
                }
                verts[i] = {p[0], p[1], p[2], n[0], n[1], n[2], t[0], t[1], t[2], tw, u, v, cr, cg, cb, ca};
            }

            GlbBatch batch;
            batch.indexCount = GLsizei(prim.idx.size());
            batch.baseTex = whiteTex_;
            batch.mrTex = whiteTex_;
            batch.normalTex = flatNormalTex_;
            if (prim.material >= 0 && size_t(prim.material) < file.materials.size()) {
                const model::ModelMaterial& m = file.materials[size_t(prim.material)];
                std::memcpy(batch.baseColor, m.baseColor, sizeof(batch.baseColor));
                batch.metallic = m.metallic;
                batch.roughness = m.roughness;
                batch.normalScale = m.normalScale;
                std::memcpy(batch.emissive, m.emissive, sizeof(batch.emissive));
                batch.emissiveStrength = m.emissiveStrength;
                batch.role = shipRoleFromName(m.name);
                batch.clearcoat = shipClearcoatFromName(m.name);
                if (m.base.present()) batch.baseTex = getTex(m.base.image, true, whiteTex_);
                if (m.metalRough.present()) batch.mrTex = getTex(m.metalRough.image, false, whiteTex_);
                if (m.normal.present()) batch.normalTex = getTex(m.normal.image, false, flatNormalTex_);
            }

            glGenVertexArrays(1, &batch.vao);
            glGenBuffers(1, &batch.vbo);
            glGenBuffers(1, &batch.ibo);
            glBindVertexArray(batch.vao);
            glBindBuffer(GL_ARRAY_BUFFER, batch.vbo);
            glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(verts.size() * sizeof(ShipGlbVertex)), verts.data(), GL_STATIC_DRAW);
            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, batch.ibo);
            glBufferData(GL_ELEMENT_ARRAY_BUFFER, GLsizeiptr(prim.idx.size() * sizeof(uint32_t)), prim.idx.data(), GL_STATIC_DRAW);
            glEnableVertexAttribArray(0);
            glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(ShipGlbVertex), reinterpret_cast<void*>(offsetof(ShipGlbVertex, px)));
            glEnableVertexAttribArray(1);
            glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(ShipGlbVertex), reinterpret_cast<void*>(offsetof(ShipGlbVertex, nx)));
            glEnableVertexAttribArray(2);
            glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, sizeof(ShipGlbVertex), reinterpret_cast<void*>(offsetof(ShipGlbVertex, tx)));
            glEnableVertexAttribArray(3);
            glVertexAttribPointer(3, 2, GL_FLOAT, GL_FALSE, sizeof(ShipGlbVertex), reinterpret_cast<void*>(offsetof(ShipGlbVertex, u)));
            glEnableVertexAttribArray(4);
            glVertexAttribPointer(4, 4, GL_FLOAT, GL_FALSE, sizeof(ShipGlbVertex), reinterpret_cast<void*>(offsetof(ShipGlbVertex, cr)));
            batches.push_back(batch);
        }
    }
    glBindVertexArray(0);
    if (batches.empty()) return false;
    std::fprintf(stderr, "ship: loaded %s (%zu batches)\n", label, batches.size());
    outBatches = std::move(batches);
    return true;
}

void ShipRenderer::drawGlb(const Look& look, const ShipView& view, const float* shipAxes, bool shadow) {
    const GLuint program = shadow ? glbDepthProgram_ : glbProgram_;
    glUseProgram(program);
    setMat4(program, "uViewProj", view.viewProj);
    glUniformMatrix3fv(glGetUniformLocation(program, "uShip"), 1, GL_FALSE, shipAxes);
    setVec3(program, "uPosition", view.positionKm);
    setFloat(program, "uGear", view.gear);
    setFloat(program, "uGroundY", shipmesh::kGroundY);
    {
        const ShipFeet feet = shipFeet(view.design);
        float legs[16] = {};
        for (int i = 0; i < 4; ++i) {
            legs[4 * i + 0] = i < feet.count ? float(feet.foot[i].x) : 1e6f;
            legs[4 * i + 1] = i < feet.count ? float(feet.foot[i].z) : 1e6f;
            legs[4 * i + 2] = i < feet.count ? float(view.legM[i]) : 0.0f;
        }
        glUniform4fv(glGetUniformLocation(program, "uLegs"), 4, legs);
    }

    const double burn = !view.enginesOn ? 0.0 : (view.hyperspace ? 1.0 : 0.06 + 0.94 * view.thrust);
    if (!shadow) {
        setVec3(program, "uSunDir", view.sunDir);
        glUniform3f(glGetUniformLocation(program, "uSunColor"), view.sunColor[0], view.sunColor[1], view.sunColor[2]);
        if (view.hyperspace && view.enginesOn) glUniform3f(glGetUniformLocation(program, "uEngine"), 3.0f, 3.5f, 5.0f);
        else {
            const double push = view.enginesOn ? smoothstep(0.0, 0.25, view.thrust) : 0.0;
            const double idle = view.enginesOn ? 0.02 * (1.0 - push) : 0.0;
            glUniform3f(glGetUniformLocation(program, "uEngine"), float(0.5 * burn * push + 0.9 * idle), float(1.1 * burn * push + 0.35 * idle),
                        float(2.6 * burn * push + 0.10 * idle));
        }
        setFloat(program, "uTime", std::fmod(view.time, 3600.0));
        setFloat(program, "uHeat", view.heat);
        setFloat(program, "uOverPicture", view.overPicture ? 1.0 : 0.0);
        setFloat(program, "uCockpitOpen", view.cockpitOpen ? 1.0 : 0.0);
        setFloat(program, "uThrust", !view.enginesOn ? 0.0 : (view.hyperspace ? 1.0 : view.thrust));
        setVec3(program, "uVelDir", view.velDir);
        setVec3(program, "uSkyUp", view.skyUp);
        glUniform3f(glGetUniformLocation(program, "uSkyAbove"), view.skyAbove[0], view.skyAbove[1], view.skyAbove[2]);
        glUniform3f(glGetUniformLocation(program, "uSkyBelow"), view.skyBelow[0], view.skyBelow[1], view.skyBelow[2]);
        const float site[9] = {float(view.siteEast.x), float(view.siteEast.y), float(view.siteEast.z), float(view.siteUp.x),    float(view.siteUp.y),
                               float(view.siteUp.z),   float(view.siteNorth.x), float(view.siteNorth.y), float(view.siteNorth.z)};
        glUniformMatrix3fv(glGetUniformLocation(program, "uSiteAxes"), 1, GL_FALSE, site);
        setVec3(program, "uSiteOrigin", view.siteOriginKm);
        bindSunShadows(program, view.siteOriginKm, view.siteEast, view.siteUp, view.siteNorth);
        setVec3(program, "uSunSite", dvec3(dot(view.sunDir, view.siteEast), dot(view.sunDir, view.siteUp), dot(view.sunDir, view.siteNorth)));
        setFloat(program, "uCityMap", view.cityHeightTex ? 1.0 : 0.0);
        if (!view.cityHeightTex) setVec3(program, "uSunSite", dvec3(0, 1, 0));
        glActiveTexture(GL_TEXTURE5);
        glBindTexture(GL_TEXTURE_2D, view.cityHeightTex);
        setInt(program, "uCityHeight", 5);
        setInt(program, "uBaseTex", 0);
        setInt(program, "uMrTex", 1);
        setInt(program, "uNormalTex", 2);
    }

    auto drawBatch = [&](const GlbBatch& b) {
        setInt(program, "uRole", b.role);
        if (!shadow) {
            glUniform4fv(glGetUniformLocation(program, "uBaseColor"), 1, b.baseColor);
            setFloat(program, "uMetallic", b.metallic);
            setFloat(program, "uRoughness", b.roughness);
            setFloat(program, "uNormalScale", b.normalScale);
            glUniform3fv(glGetUniformLocation(program, "uEmissive"), 1, b.emissive);
            setFloat(program, "uEmissiveStrength", b.emissiveStrength);
            setFloat(program, "uClearcoat", b.clearcoat ? 1.0 : 0.0);
            glActiveTexture(GL_TEXTURE0);
            glBindTexture(GL_TEXTURE_2D, b.baseTex);
            glActiveTexture(GL_TEXTURE1);
            glBindTexture(GL_TEXTURE_2D, b.mrTex);
            glActiveTexture(GL_TEXTURE2);
            glBindTexture(GL_TEXTURE_2D, b.normalTex);
        }
        glBindVertexArray(b.vao);
        glDrawElements(GL_TRIANGLES, b.indexCount, GL_UNSIGNED_INT, nullptr);
    };

    // Pass 1: all opaque batches (skipping canopy glass and interior when in cockpit view)
    for (const GlbBatch& b : look.glbBatches) {
        if (b.role == 1 && !shadow) continue;
        if (view.cockpitOpen && (b.role == 1 || b.role == 2)) continue;
        if (b.role == 7 && view.gear < 0.02) continue;
        drawBatch(b);
    }
    // Pass 2: semi-transparent reflective canopy glass over interior pilot seat & console
    if (!shadow && !view.cockpitOpen) {
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glDepthMask(GL_FALSE);
        for (const GlbBatch& b : look.glbBatches) {
            if (b.role != 1) continue;
            drawBatch(b);
        }
        glDepthMask(GL_TRUE);
        glDisable(GL_BLEND);
    }
}

void ShipRenderer::draw(const ShipView& shown) {
    ShipView view = shown;
    if (const EngineTest& test = engineTest(); test.on) {
        view.thrust = test.thrust;
        view.air = test.air;
        view.hyperspace = test.hyper;
        view.enginesOn = true;
    }
    const bool shadow = sunShadowState().drawing;
    const Look& look = looks_[int(view.design)];
    // Ship frame axes in world space: x = right, y = up, -z = forward.
    const Basis& b = view.ship;
    const float axes[9] = {float(b.right.x), float(b.right.y), float(b.right.z), float(b.up.x), float(b.up.y), float(b.up.z),
                           float(-b.fwd.x),  float(-b.fwd.y),  float(-b.fwd.z)};
    const double burn = !view.enginesOn ? 0.0 : (view.hyperspace ? 1.0 : 0.06 + 0.94 * view.thrust);

    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_GREATER);
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);

    if (!look.glbBatches.empty()) {
        drawGlb(look, view, axes, shadow);
    } else {
        // Procedural fallback when GLB asset is absent.
        const double far = view.cockpitOpen ? 0.0 : shadow ? 1.0 : smoothstep(kLightFromKm, kLightAtKm, length(view.positionKm));
        const GLuint program = shadow ? depthProgram_ : look.program;
        glUseProgram(program);
        setMat4(program, "uViewProj", view.viewProj);
        glUniformMatrix3fv(glGetUniformLocation(program, "uShip"), 1, GL_FALSE, axes);
        setVec3(program, "uPosition", view.positionKm);
        setFloat(program, "uGear", view.gear);
        setFloat(program, "uRamp", view.ramp);
        setFloat(program, "uSpin", std::fmod(view.time * 0.9, 2.0 * kPi));
        glUniform4fv(glGetUniformLocation(program, "uStairs"), 1, look.stairs);
        glUniform3fv(glGetUniformLocation(program, "uMoves"), 1, look.moves);
        {
            const ShipFeet feet = shipFeet(view.design);
            float legs[16] = {};
            for (int i = 0; i < 4; ++i) {
                legs[4 * i + 0] = i < feet.count ? float(feet.foot[i].x) : 1e6f;
                legs[4 * i + 1] = i < feet.count ? float(feet.foot[i].z) : 1e6f;
                legs[4 * i + 2] = i < feet.count ? float(view.legM[i]) : 0.0f;
            }
            glUniform4fv(glGetUniformLocation(program, "uLegs"), 4, legs);
            setFloat(program, "uGroundY", shipmesh::kGroundY);
        }
        if (!shadow) {
            setVec3(program, "uSunDir", view.sunDir);
            glUniform3f(glGetUniformLocation(program, "uSunColor"), view.sunColor[0], view.sunColor[1], view.sunColor[2]);
            if (view.hyperspace && view.enginesOn) glUniform3f(glGetUniformLocation(program, "uEngine"), 3.0f, 3.5f, 5.0f);
            else {
                // Idling, only a faint warm glow deep in the throat; the blue fire comes with the push.
                const double push = view.enginesOn ? smoothstep(0.0, 0.25, view.thrust) : 0.0;
                const double idle = view.enginesOn ? 0.02 * (1.0 - push) : 0.0;
                glUniform3f(glGetUniformLocation(program, "uEngine"), float(0.5 * burn * push + 0.9 * idle), float(1.1 * burn * push + 0.35 * idle),
                            float(2.6 * burn * push + 0.10 * idle));
            }
            setFloat(program, "uTime", std::fmod(view.time, 3600.0));
            setFloat(program, "uHeat", view.heat);
            setFloat(program, "uOverPicture", view.overPicture ? 1.0 : 0.0);
            setFloat(program, "uThrust", !view.enginesOn ? 0.0 : (view.hyperspace ? 1.0 : view.thrust));
            setVec3(program, "uVelDir", view.velDir);
            setVec3(program, "uSkyUp", view.skyUp);
            glUniform3f(glGetUniformLocation(program, "uSkyAbove"), view.skyAbove[0], view.skyAbove[1], view.skyAbove[2]);
            glUniform3f(glGetUniformLocation(program, "uSkyBelow"), view.skyBelow[0], view.skyBelow[1], view.skyBelow[2]);
            // The city's shadows, when there is one under the ship.
            const float site[9] = {float(view.siteEast.x), float(view.siteEast.y), float(view.siteEast.z), float(view.siteUp.x),    float(view.siteUp.y),
                                   float(view.siteUp.z),   float(view.siteNorth.x), float(view.siteNorth.y), float(view.siteNorth.z)};
            glUniformMatrix3fv(glGetUniformLocation(program, "uSiteAxes"), 1, GL_FALSE, site);
            setVec3(program, "uSiteOrigin", view.siteOriginKm);
            bindSunShadows(program, view.siteOriginKm, view.siteEast, view.siteUp, view.siteNorth);
            setVec3(program, "uSunSite", dvec3(dot(view.sunDir, view.siteEast), dot(view.sunDir, view.siteUp), dot(view.sunDir, view.siteNorth)));
            // Without a city the map is not read, and the sun always reaches the hull.
            setFloat(program, "uCityMap", view.cityHeightTex ? 1.0 : 0.0);
            if (!view.cityHeightTex) setVec3(program, "uSunSite", dvec3(0, 1, 0));
            glActiveTexture(GL_TEXTURE5);
            glBindTexture(GL_TEXTURE_2D, view.cityHeightTex);
            setInt(program, "uCityHeight", 5);
            glActiveTexture(GL_TEXTURE2);
            glBindTexture(GL_TEXTURE_2D, marks_);
            setInt(program, "uMarks", 2);
            const GroundTextures& built = builtTextures();
            glActiveTexture(GL_TEXTURE1);
            glBindTexture(GL_TEXTURE_2D_ARRAY, built.normal);
            setInt(program, "uNormalMap", 1);
            glActiveTexture(GL_TEXTURE0);
            glBindTexture(GL_TEXTURE_2D_ARRAY, built.albedo);
            setInt(program, "uAlbedo", 0);
        }
        glBindVertexArray(look.vao);
        if (far < 1.0) {
            if (!shadow) glUniform2f(glGetUniformLocation(program, "uKeep"), float(far), 1.0f);
            glDrawArrays(GL_TRIANGLES, look.first[0], look.count[0] - (view.cockpitOpen ? look.canopyCount : 0));
        }
        if (far > 0.0) {
            if (!shadow) glUniform2f(glGetUniformLocation(program, "uKeep"), 0.0f, float(far));
            glDrawArrays(GL_TRIANGLES, look.first[1], look.count[1]);
        }
    }
    if (!shadow) {
        // Flames and glows are light, not matter: added to the picture, without hiding anything (over
        // the finished picture, screened so that they never go past white).
        glEnable(GL_BLEND);
        if (view.overPicture) glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_COLOR);
        else glBlendFunc(GL_ONE, GL_ONE);
        glDepthMask(GL_FALSE);
        if (burn > 0.0 && (view.hyperspace || view.thrust > 0.0)) drawFlames(view, axes, burn);
        drawLamps(look, view, axes, burn);
        glDepthMask(GL_TRUE);
        glDisable(GL_BLEND);
    }
    glBindVertexArray(0);
    glDisable(GL_DEPTH_TEST);
}

void ShipRenderer::drawFlames(const ShipView& view, const float* shipAxes, double burn) {
    const ShipMeasures& measures = shipMeasures(view.design);
    const GLuint p = measures.calmDrives ? streamProgram_ : flameProgram_;
    glUseProgram(p);
    setMat4(p, "uViewProj", view.viewProj);
    glUniformMatrix3fv(glGetUniformLocation(p, "uShip"), 1, GL_FALSE, shipAxes);
    setVec3(p, "uPosition", view.positionKm);
    // The camera's axes, read back from the projection: its rows are right, up and forward, scaled.
    const float* m = view.viewProj.m;
    const dvec3 rowX(m[0], m[4], m[8]), rowY(m[1], m[5], m[9]);
    const dvec3 right = normalize(rowX), up = normalize(rowY), fwd = normalize(dvec3(m[3], m[7], m[11]));
    const double edgeX = 1.0 / length(rowX), edgeY = 1.0 / length(rowY);      // tangents of half the view
    setVec3(p, "uCamRight", right);
    setVec3(p, "uCamUp", up);
    setVec3(p, "uCamFwd", fwd);
    const double time = std::fmod(view.time, 3600.0), thrust = view.hyperspace ? 1.0 : view.thrust;
    setFloat(p, "uTime", time);
    setFloat(p, "uThrust", thrust);
    setFloat(p, "uAir", view.air);
    setFloat(p, "uHyper", view.hyperspace ? 1.0 : 0.0);
    setFloat(p, "uOverPicture", view.overPicture ? 1.0 : 0.0);
    setFloat(p, "uHalo", view.overPicture ? 1.0 : 1.0 - 0.8 * saturate(view.bloom));
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_3D, noise_);
    setInt(p, "uNoise", 0);
    glBindVertexArray(emptyVao_);
    // Long enough for the gas to fade, wide enough for its sheath (see kGas: it widens by 0.30
    // radii per radius downstream in vacuum, 0.07 in air).
    const double length = (2.4 + 11.5 * std::pow(thrust, 0.8)) * (view.hyperspace ? 1.6 : 1.0);
    const double wide = 0.6 + 1.6 * (0.72 + lerp(0.30, 0.07, view.air) * 0.6 * length);
    const int sheets = 40;
    for (int e = 0; e < measures.engineCount; ++e) {
        const ShipEngine& n = measures.engines[e];
        const double en[4] = {n.x, n.y, n.z, n.r};
        // What the box takes of the view, and of its depth.
        double lo[3] = {1e30, 1e30, 1e30}, hi[3] = {-1e30, -1e30, -1e30};
        bool behind = false;
        for (int c = 0; c < 8; ++c) {
            const dvec3 model(en[0] + (c & 1 ? wide : -wide) * en[3], en[1] + (c & 2 ? wide : -wide) * en[3], en[2] + (c & 4 ? length * en[3] : 0.0));
            const dvec3 rel = view.positionKm * 1000.0 + view.ship.right * model.x + view.ship.up * model.y - view.ship.fwd * model.z;
            const double depth = dot(rel, fwd);
            lo[2] = std::min(lo[2], depth);
            hi[2] = std::max(hi[2], depth);
            if (depth < 0.5) {
                behind = true;
                continue;
            }
            const double tx = dot(rel, right) / depth, ty = dot(rel, up) / depth;
            lo[0] = std::min(lo[0], tx); hi[0] = std::max(hi[0], tx);
            lo[1] = std::min(lo[1], ty); hi[1] = std::max(hi[1], ty);
        }
        if (hi[2] < 0.5) continue;      // wholly behind the camera
        if (behind) {
            lo[0] = -edgeX; hi[0] = edgeX;
            lo[1] = -edgeY; hi[1] = edgeY;
        }
        lo[0] = std::max(lo[0], -edgeX); hi[0] = std::min(hi[0], edgeX);
        lo[1] = std::max(lo[1], -edgeY); hi[1] = std::min(hi[1], edgeY);
        if (lo[0] >= hi[0] || lo[1] >= hi[1]) continue;      // out of the view
        glUniform4f(glGetUniformLocation(p, "uRect"), float(lo[0]), float(lo[1]), float(hi[0]), float(hi[1]));
        glUniform3f(glGetUniformLocation(p, "uDepth"), float(std::max(lo[2], 0.5)), float(hi[2]), float(sheets));
        glUniform4f(glGetUniformLocation(p, "uNozzle"), float(en[0]), float(en[1]), float(en[2]), float(en[3]));
        glUniform2f(glGetUniformLocation(p, "uBox"), float(wide), float(length));
        // Each flame flickers on its own, a little.
        const double flicker = 0.93 + 0.05 * std::sin(time * 43.0 + double(e) * 1.7) * std::sin(time * 29.0 + double(e)) + 0.02 * std::sin(time * 11.0 + double(e) * 2.3);
        setFloat(p, "uPower", (0.30 + 0.90 * burn) * flicker * (view.hyperspace ? 1.0 : smoothstep(0.0, 0.15, view.thrust)));
        setFloat(p, "uSeed", 0.37 * double(e));
        glDrawArraysInstanced(GL_TRIANGLES, 0, 6, sheets);
    }
}

void ShipRenderer::drawLamps(const Look& look, const ShipView& view, const float* shipAxes, double burn) {
    const GLuint p = lampProgram_;
    glUseProgram(p);
    setMat4(p, "uViewProj", view.viewProj);
    glUniformMatrix3fv(glGetUniformLocation(p, "uShip"), 1, GL_FALSE, shipAxes);
    setVec3(p, "uPosition", view.positionKm);
    setFloat(p, "uTime", std::fmod(view.time, 3600.0));
    setFloat(p, "uGear", view.gear);
    setFloat(p, "uOverPicture", view.overPicture ? 1.0 : 0.0);
    setFloat(p, "uHalo", view.overPicture ? 1.0 : 1.0 - 0.8 * saturate(view.bloom));
    // The engines' glare comes with their push: none while they idle.
    setFloat(p, "uBurn", 0.85 * smoothstep(0.10, 0.70, burn));
    const double sky = std::max(view.skyAbove[0], std::max(view.skyAbove[1], view.skyAbove[2]));
    setFloat(p, "uDay", smoothstep(0.04, 0.35, sky));
    if (view.hyperspace) glUniform3f(glGetUniformLocation(p, "uEngine"), 0.7f, 0.85f, 1.0f);
    else glUniform3f(glGetUniformLocation(p, "uEngine"), 0.35f, 0.55f, 1.0f);
    glBindVertexArray(look.lampVao);
    glDrawArrays(GL_TRIANGLES, 0, look.lampCount);
}

}  // namespace wx
