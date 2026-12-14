#include "render/crowd_renderer.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <future>
#include <string>
#include <utility>

#include "core/disk_cache.h"
#include "core/frame_trace.h"
#include "core/hash.h"
#include "render/crowd_common.h"
#include "render/ship_design.h"
#include "render/figure_assets.h"
#include "render/figure_pose.h"
#include "render/alien_renderer.h"
#include "render/plaza_life_renderer.h"
#include "render/traffic_renderer.h"

namespace wx {

namespace {

// People are drawn with a face for a close look within the first distance, in full within the second,
// simplified up to the third, as a few hundred triangles up to the fourth, and not at all beyond.
constexpr double kLodM[kFigureLods] = {4.5, 24.0, 90.0, CrowdRenderer::kFiguresWithinM};
constexpr int kMaxPeople = 1024;
constexpr int kPilotRows = 16;     // past the people of the site: the pilots drawn away from it (drawPilots)
// The ground a ship on the plaza takes, with room to walk round it: half its width and half its length,
// for the wider of its designs (render/ship_design.h).
constexpr double kShipHalfWidthM = std::max({kModernShip.halfWidth, kClassicShip.halfWidth, kRunicShip.halfWidth}) + 2.8, kShipHalfLengthM = kShipHalfLength + 3.6;
// One row of the bone texture per person: three texels per bone, six texels of looks, then how far he
// moved since the last frame (for the temporal antialiasing, drawMotion()).
constexpr int kLookTexel = kFigureBones * 3, kMotionTexel = kLookTexel + 6, kRowTexels = kLookTexel + 7;

const char* kPeopleVs = R"(
layout(location=0) in vec3 aPos; layout(location=1) in vec3 aNormal;
layout(location=2) in vec4 aBone;    // bone A, bone B, share of B, material
layout(location=3) in vec3 aExtra;   // shade, along the part, round the part
uniform sampler2D uBones;            // one row per person
uniform int uRow0;
uniform vec3 uJoints[13];
out vec3 vRel; out vec3 vNormal; out vec3 vBody; out vec3 vExtra;
out vec2 vMotion;                    // how far the point moved on the screen since the last frame, in NDC
flat out int vMaterial; flat out vec4 vTop; flat out vec4 vLegs; flat out vec4 vHair; flat out vec4 vLook; flat out vec4 vFace;
vec4 texel(int index) { return texelFetch(uBones, ivec2(index, uRow0 + gl_InstanceID), 0); }
void carry(int bone, vec3 p, vec3 n, out vec3 q, out vec3 m) {
    vec4 a = texel(bone * 3), b = texel(bone * 3 + 1), c = texel(bone * 3 + 2);
    q = vec3(dot(a.xyz, p) + a.w, dot(b.xyz, p) + b.w, dot(c.xyz, p) + c.w);
    m = vec3(dot(a.xyz, n), dot(b.xyz, n), dot(c.xyz, n));
}
void main() {
    int boneA = int(aBone.x + 0.5), boneB = int(aBone.y + 0.5);
    vec4 spot = texel(39), look = texel(40);
    // Build: a heavier person is deeper in the trunk and thicker in the limbs.
    vec3 p = aPos;
    if (boneA <= 1) p.xz *= vec2(1.0 + 0.45 * (look.y - 1.0), look.y);
    else if (boneA >= 3 && boneA <= 10) p.xz = uJoints[boneA].xz + (p.xz - uJoints[boneA].xz) * (1.0 + 0.7 * (look.y - 1.0));
    vec3 pa, pb, na, nb;
    carry(boneA, p, aNormal, pa, na);
    carry(boneB, p, aNormal, pb, nb);
    p = mix(pa, pb, aBone.z) * look.x;
    vec3 n = normalize(mix(na, nb, aBone.z));
    float c = cos(spot.w), s = sin(spot.w);
    vec3 local = vec3(spot.x + p.x * c + p.z * s, spot.y + p.y, spot.z - p.x * s + p.z * c);
    vRel = placed(castShadow(local));
    vec4 now = uViewProj * vec4(vRel, 1.0), before = uViewProj * vec4(placed(castShadow(local - texel(45).xyz)), 1.0);
    vMotion = now.xy / now.w - before.xy / max(before.w, 1e-6);
    vNormal = uAxes * vec3(n.x * c + n.z * s, n.y, -n.x * s + n.z * c);
    vBody = aPos;
    vExtra = aExtra;
    vMaterial = int(aBone.w + 0.5);
    vTop = texel(41);
    vLegs = texel(42);
    vHair = texel(43);
    vFace = texel(44);
    vLook = look;
    gl_Position = uViewProj * vec4(vRel, 1.0);
})";

const char* kPeopleFs = R"(
in vec3 vRel; in vec3 vNormal; in vec3 vBody; in vec3 vExtra;
in vec2 vMotion;
uniform int uMotion;                       // 1: only the motion on the screen is drawn (drawMotion())
flat in int vMaterial; flat in vec4 vTop; flat in vec4 vLegs; flat in vec4 vHair; flat in vec4 vLook; flat in vec4 vFace;
uniform float uCast, uShadowLight;
uniform int uVariant, uLod;
uniform sampler2DArray uSkins, uCloths;    // the pictures of the figures read from files
uniform vec4 uDye[48];                     // per small picture: the colour that is replaced, and how (0 no, 1 cloth, 2 hair)
out vec4 oCol;
const vec3 kHeadCentre = vec3(0.0, 1.640, 0.012);
// Turns a normal by the slope of a height field given in metres (folds, weave, locks of hair).
vec3 bumped(vec3 n, float height) {
    vec3 p = vRel * 1000.0;
    vec3 dp1 = dFdx(p), dp2 = dFdy(p);
    float dh1 = dFdx(height), dh2 = dFdy(height);
    vec3 r1 = cross(dp2, n), r2 = cross(n, dp1);
    float det = dot(dp1, r1);
    vec3 grad = sign(det) * (dh1 * r1 + dh2 * r2);
    // On the slivers where two parts of a figure meet (the jaw over the neck) the derivatives vanish
    // or overflow, and the bent normal would be 0/0: the plain normal is kept there.
    vec3 bent = abs(det) * n - grad;
    float len2 = dot(bent, bent);
    return len2 > 1e-30 && len2 < 1e30 ? bent * inversesqrt(len2) : n;
}
// A soft bump at a place of the face (see figure_mesh.cpp for the places), and the same on both sides.
float spot(vec2 p, vec2 c, vec2 s) { vec2 e = (p - c) / s; return exp(-0.5 * dot(e, e)); }
float spots(vec2 p, vec2 c, vec2 s) { return spot(vec2(abs(p.x), p.y), c, s); }
// The way a quantity grows along the surface, in world axes.
vec3 uphill(vec3 n, float f) {
    vec3 p = vRel * 1000.0;
    vec3 dp1 = dFdx(p), dp2 = dFdy(p);
    vec3 r1 = cross(dp2, n), r2 = cross(n, dp1);
    vec3 g = (dFdx(f) * r1 + dFdy(f) * r2) * sign(dot(dp1, r1));
    return dot(g, g) > 1e-24 ? normalize(g) : vec3(0.0);
}
// How far inside the hairline a direction of the head is (negative: bare skin). The line is high on
// the forehead, higher still at the temples, comes down in front of the ear, passes over it and goes
// down to the nape. `recede` raises it in front, `fringe` brings it down to the brows.
float hairEdge(vec3 d, float recede, float fringe, float sideburn) {
    float a = abs(atan(d.x, d.z));
    float front = 0.59 + 0.15 * recede - 0.34 * fringe * (1.0 - smoothstep(0.45, 0.80, a));
    float edge = mix(front, front + 0.02 + 0.12 * recede, smoothstep(0.30, 0.80, a));
    edge = mix(edge, 0.16, smoothstep(0.85, 1.08, a));
    edge = mix(edge, sideburn, smoothstep(1.08, 1.26, a));
    edge = mix(edge, 0.30, smoothstep(1.30, 1.50, a));
    edge = mix(edge, 0.12, smoothstep(1.75, 2.05, a));
    edge = mix(edge, -0.42, smoothstep(2.05, 2.65, a));
    return d.y - edge;
}
// Where a strand lies on the scalp: `s` names the strand and `l` runs along it from its root. Hair
// leaves the crown in all directions; in front of it, where it is combed, it leaves a parting to the
// sides instead (`combed` tells how much).
void hairFlow(vec3 d, vec3 pole, float comb, float partPhi, out float s, out float l, out float theta, out float combed, out float from) {
    vec3 ahead = normalize(vec3(0.0, 0.35, 1.0) - pole * dot(vec3(0.0, 0.35, 1.0), pole));
    vec3 side = cross(pole, ahead);
    theta = acos(clamp(dot(d, pole), -1.0, 1.0));
    float phi = atan(dot(d, side), dot(d, ahead));
    from = phi - partPhi;
    combed = comb * (1.0 - smoothstep(1.2, 2.3, abs(from))) * smoothstep(0.05, 0.35, theta);
    s = mix(phi, theta * 1.6 + 5.0 * step(0.0, from), combed);
    l = mix(theta, abs(from), combed);
}
// Strands: streaks of the noise drawn out along their length, 0..1.
float strands(float s, float l, float which) {
    return rich(vec3(s * 2.6, l * 0.35, which)) * 0.62 + rich(vec3(s * 8.3, l * 0.9, which + 0.37)) * 0.38;
}
void main() {
    if (uCast > 0.5) { oCol = vec4(0.0, 0.0, 0.0, uShadowLight); return; }
    if (uMotion == 1) { oCol = vec4(vMotion, 0.0, 1.0); return; }
    vec3 n = normalize(vNormal);
    vec3 view = normalize(-vRel);
    if (dot(n, view) < 0.0) n = -n;          // both sides of a sheet are lit as seen
    // In the shadow of a building, of someone else, or of one's own arm.
    float sunFade;
    float sunShare = sunShadowAt(vRel + n * 0.00005, sunFade);
    vec3 sunColor = uSunColor * (sunShare < 0.0 ? 1.0 : mix(sunShare, 1.0, sunFade));
    float dist = length(vRel) * 1000.0;
    float near = 1.0 - smoothstep(6.0, 30.0, dist);          // fine detail only shows from near
    vec3 skin = mix(vec3(0.30, 0.19, 0.13), vec3(0.87, 0.67, 0.56), vLook.z);
    skin = mix(skin, vec3(0.78, 0.60, 0.42), 0.35 * (1.0 - abs(vLook.z * 2.0 - 1.0)));
    vec3 albedo = skin;
    float gloss = 0.12, shine = 24.0, wrap = 0.0;
    bool woman = uVariant >= 2;
    float age = vFace.x, cut = vFace.y, groomed = vFace.z;
    float close = 1.0 - smoothstep(2.5, 9.0, dist);            // what only shows from very near
    // Hair: its colour, greying with age; its cut; and how it lies on the head.
    vec3 hairColour = vHair.rgb;
    float grey = smoothstep(0.62, 0.98, age);
    float recede = woman ? 0.0 : smoothstep(0.40, 0.95, age) * (0.4 + 0.6 * step(0.5, cut));
    float bald = woman ? 0.0 : smoothstep(0.70, 0.95, age) * step(0.55, cut);
    float crop = woman ? 0.0 : step(cut, 0.22);
    float fringe = !woman ? 0.0 : (uVariant == 2 ? step(0.30, cut) * step(cut, 0.50) + step(0.80, cut) : step(0.60, cut));
    float sideburn = woman ? 0.02 : -0.10 - 0.12 * step(0.6, groomed);
    vec3 pole = uVariant == 3 ? normalize(vec3(0.0, 0.42, -0.90)) : normalize(vec3(0.0, 0.90, -0.42));
    float comb = uVariant == 3 ? 0.0 : (woman ? 1.0 : (cut > 0.22 && cut < 0.62 ? 1.0 : 0.0));
    float partPhi = woman ? (cut < 0.5 ? 0.0 : 0.55) : (groomed < 0.5 ? -0.60 : 0.60);
    bool hair = false, eye = false;
    vec3 strandWay = vec3(0.0);                                // along the strands, in world axes
    float strandShift = 0.0;
    float height = 0.0;                                       // of folds and the like, metres
    bool coat = uVariant == 1, dress = uVariant == 3;
    int material = vMaterial;
    // A short-sleeved shirt bares the forearm and the lower half of the upper arm.
    bool shortSleeves = vLook.w > 0.5 && !coat;
    if (material == 6) material = shortSleeves && vExtra.y > 0.21 ? 0 : 1;
    if (material == 7) material = shortSleeves ? 0 : 1;
    // A figure read from a file: its colour comes from a picture, skin from the large ones.
    bool pictured = material >= 16, picturedSkin = material >= 64;
    if (pictured) {
        vec4 t = picturedSkin ? texture(uSkins, vec3(vExtra.yz, float(material - 64))) : texture(uCloths, vec3(vExtra.yz, float(material - 16)));
        // Edges of hair are soft: the cut is scattered from pixel to pixel instead of one hard line.
        float scatter = fract(sin(dot(gl_FragCoord.xy, vec2(12.9898, 78.233))) * 43758.5453);
        if (t.a < mix(0.42, 0.14 + 0.62 * scatter, close)) discard;
        albedo = t.rgb;
        wrap = picturedSkin ? 0.35 : 0.10;
        gloss = picturedSkin ? 0.10 : 0.05;
        if (picturedSkin) {
            height = (rich(vBody * 420.0) - 0.5) * 0.00008 * close;
            albedo *= 0.90 + 0.16 * fract(vTop.w * 5.0);            // no two people are quite as tanned
        } else {
            vec4 dye = uDye[min(material - 16, 47)];
            float light = dot(t.rgb, vec3(0.3, 0.5, 0.2)) / max(dot(dye.rgb, vec3(0.3, 0.5, 0.2)), 0.004);
            if (dye.a > 1.5) {
                // Hair and brows in the person's own colour, greying strand by strand with age.
                float greying = smoothstep(0.62, 0.98, vFace.x);
                vec3 own = mix(pow(vHair.rgb, vec3(1.7)), vec3(0.40, 0.40, 0.38), clamp(greying * (0.6 + 0.8 * rich(vBody * 90.0)), 0.0, 1.0));
                albedo = own * min(light, 2.2);
                gloss = 0.10; shine = 30.0;
            } else if (dye.a > 0.5) {
                // Dyed cloth: what has the hue of the cloth takes the person's colour, as light or dark as it was.
                vec3 hue = t.rgb / (t.r + t.g + t.b + 1e-4), cloth = dye.rgb / (dye.r + dye.g + dye.b + 1e-4);
                float same = 1.0 - smoothstep(0.06, 0.13, length(hue - cloth));
                albedo = mix(albedo, pow(vTop.rgb, vec3(1.7)) * min(light, 2.5), same);
            }
        }
    }
    if (material == 0 || material == 5) {
        wrap = 0.35;
        gloss = 0.10;
        // Skin is not one colour: mottled, with pores that catch the light from close.
        albedo *= 0.90 + 0.14 * rich(vBody * 23.0) + 0.05 * (rich(vBody * 140.0) - 0.5) * close;
        height = (rich(vBody * 420.0) - 0.5) * 0.00010 * close;
        if (material == 5) {
            // The face. Directions from the centre of the head, as the mesh was built.
            vec3 d = normalize(vBody - kHeadCentre);
            if (d.z > 0.0) {
                float side = d.x > 0.0 ? 1.0 : -1.0;
                float front = smoothstep(0.2, 0.62, d.z);
                // The opening of the eye: an almond, `m` is 1 on its edge (as in the mesh).
                vec2 e = (d.xy - vec2(side * 0.335, 0.068)) / vec2(0.165, 0.066);
                float span = max(1.0 - e.x * e.x, 0.0);
                float lid = e.y > 0.0 ? pow(span, 0.75) : 0.72 * pow(span, 0.9);
                float m = abs(e.y) / max(lid, 1e-3);
                float inEye = step(abs(e.x), 1.0) * (1.0 - smoothstep(0.90, 1.04, m));
                // Blood under the skin: cheeks, nose and chin are redder, the forehead paler.
                float flush = 0.55 * spots(d.xy, vec2(0.47, -0.22), vec2(0.20, 0.17)) + 0.35 * spot(d.xy, vec2(0.0, -0.25), vec2(0.10, 0.10))
                            + 0.20 * spot(d.xy, vec2(0.0, -0.78), vec2(0.16, 0.10));
                albedo = mix(albedo, albedo * vec3(1.10, 0.84, 0.82), front * flush * (woman ? 1.0 : 0.7));
                albedo *= 1.0 + 0.05 * front * spot(d.xy, vec2(0.0, 0.40), vec2(0.40, 0.16));
                // Freckles, on some of the fair ones.
                if (vFace.w > 0.72 && vLook.z > 0.45) {
                    float dots = smoothstep(0.70, 0.78, rich(vBody * 61.0)) * (spots(d.xy, vec2(0.36, -0.14), vec2(0.26, 0.14)) + spot(d.xy, vec2(0.0, -0.12), vec2(0.12, 0.12)));
                    albedo = mix(albedo, albedo * vec3(0.72, 0.55, 0.42), 0.55 * dots * front * (1.0 - smoothstep(4.0, 12.0, dist)));
                }
                // Where the light does not get: the hollows of the eyes, under the nose, the corners of
                // the mouth, under the lower lip.
                float hollow = 0.26 * spots(d.xy, vec2(0.335, 0.085), vec2(0.17, 0.095)) + 0.16 * spots(d.xy, vec2(0.20, 0.03), vec2(0.06, 0.07))
                             + 0.30 * spot(d.xy, vec2(0.0, -0.365), vec2(0.13, 0.028)) + 0.60 * spots(d.xy, vec2(0.060, -0.338), vec2(0.032, 0.020))
                             + 0.20 * spot(d.xy, vec2(0.0, -0.640), vec2(0.15, 0.040)) + 0.18 * spots(d.xy, vec2(0.240, -0.505), vec2(0.03, 0.03));
                // Age: bags under the eyes, the folds from the nose to the corners of the mouth, lines on
                // the forehead and at the corners of the eyes.
                float old = smoothstep(0.45, 0.95, age);
                hollow += (0.06 + 0.16 * old) * spots(d.xy, vec2(0.33, -0.035), vec2(0.13, 0.030));
                vec2 foldA = vec2(0.135, -0.290), foldB = vec2(0.275, -0.540), q = vec2(abs(d.x), d.y);
                float along = clamp(dot(q - foldA, foldB - foldA) / dot(foldB - foldA, foldB - foldA), 0.0, 1.0);
                float fold = exp(-pow(length(q - mix(foldA, foldB, along)) / 0.022, 2.0));
                hollow += (0.05 + 0.20 * old) * fold;
                float lines = old * close * (0.5 + 0.5 * sin(d.y * 95.0 + rich(vec3(d.x * 2.0, 0.3, vLook.z)) * 5.0)) * spot(d.xy, vec2(0.0, 0.40), vec2(0.34, 0.10));
                lines += old * close * (0.5 + 0.5 * sin((d.y - 0.07) * 150.0 / (1.0 + 2.0 * (abs(d.x) - 0.50)))) * spots(d.xy, vec2(0.545, 0.070), vec2(0.045, 0.06));
                hollow += 0.10 * lines;
                height -= 0.00022 * lines + 0.0004 * fold * old;
                albedo *= 1.0 - min(hollow, 0.8) * front;
                // Brows: short hairs that lean outwards, thicker on men, thinning towards the temple.
                vec2 bq = vec2((abs(d.x) - 0.335) / 0.205, 0.0);
                float arch = 0.192 + 0.030 * (1.0 - bq.x * bq.x) - 0.018 * smoothstep(0.2, 1.0, bq.x);
                bq.y = (d.y - arch) / ((woman ? 0.017 : 0.026) * (1.0 - 0.45 * smoothstep(0.0, 1.0, bq.x)));
                float browHairs = 0.55 + 0.45 * rich(vec3((d.x * side - d.y * 0.5) * 9.0, (d.y + d.x * side * 0.6) * 55.0, vLook.z));
                float brow = (1.0 - smoothstep(0.85, 1.05, abs(bq.x))) * (1.0 - smoothstep(0.45, 1.05, abs(bq.y))) * mix(1.0, browHairs, close);
                albedo = mix(albedo, mix(hairColour, vec3(0.45), 0.6 * grey) * 0.75, brow * 0.9 * front);
                // Lips: their own colour, darker where they meet, creased across; painted on some women.
                float lx = d.x / 0.245;
                float wide = max(1.0 - lx * lx, 0.0);
                float upper = -0.503 + (0.046 - 0.010 * exp(-pow(d.x / 0.030, 2.0))) * pow(wide, 0.55);
                float lower = -0.503 - 0.060 * pow(wide, 0.75);
                float lips = step(abs(lx), 1.0) * smoothstep(lower - 0.006, lower + 0.006, d.y) * (1.0 - smoothstep(upper - 0.006, upper + 0.006, d.y));
                float painted = woman ? smoothstep(0.45, 0.60, groomed) : 0.0;
                vec3 paint = mix(vec3(0.62, 0.10, 0.14), vec3(0.75, 0.32, 0.36), fract(vTop.w * 7.0));
                vec3 lipColour = mix(mix(skin, vec3(0.62, 0.28, 0.27), 0.55), paint, 0.85 * painted);
                albedo = mix(albedo, lipColour, lips * 0.92);
                albedo *= 1.0 - 0.60 * lips * exp(-pow((d.y + 0.503) / 0.0075, 2.0));
                albedo *= 1.0 - 0.45 * step(abs(lx), 0.98) * exp(-pow((d.y + 0.503) / 0.0045, 2.0)) * front;
                height += lips * (rich(vec3(d.x * 26.0, d.y * 3.0, 0.4)) - 0.5) * 0.00030 * close;
                gloss = mix(gloss, 0.45 + 0.35 * painted, lips);
                shine = mix(shine, 70.0, lips);
                // A man's beard: none, the shadow of a day, or a short full beard, with a moustache.
                if (!woman && groomed > 0.35) {
                    float jaw = smoothstep(-0.26, -0.46, d.y) * (1.0 - 0.75 * spot(d.xy, vec2(0.0, -0.63), vec2(0.10, 0.05))) + 0.9 * spot(d.xy, vec2(0.0, -0.415), vec2(0.20, 0.032));
                    jaw *= 1.0 - lips;
                    float full = smoothstep(0.68, 0.74, groomed);
                    float bristle = 0.6 + 0.4 * rich(vBody * 190.0);
                    albedo = mix(albedo, mix(hairColour, vec3(0.50), 0.7 * grey) * 0.8 + 0.03, clamp(jaw, 0.0, 1.0) * mix(0.30, 0.88, full) * mix(1.0, bristle, close));
                    height += jaw * full * (rich(vBody * 260.0) - 0.5) * 0.0006 * close;
                    gloss *= 1.0 - 0.6 * clamp(jaw, 0.0, 1.0) * full;
                }
                // The edge of the lids: lashes, a line of paint on some women, and colour on the lid.
                float rim = step(abs(e.x), 1.08) * smoothstep(0.86, 1.00, m) * (1.0 - smoothstep(1.06, 1.30 + 0.25 * painted, m));
                float lashes = rim * (e.y > 0.0 ? 0.85 : 0.30) * (0.75 + 0.25 * rich(vec3(d.x * 120.0, d.y * 20.0, 0.2)));
                albedo = mix(albedo, vec3(0.045, 0.035, 0.03), clamp(lashes, 0.0, 1.0) * front);
                if (painted > 0.0 && e.y > 0.0) {
                    vec3 shadow = mix(vec3(0.38, 0.28, 0.30), vec3(0.25, 0.30, 0.42), step(0.5, fract(vTop.w * 13.0)));
                    albedo = mix(albedo, shadow, 0.40 * painted * step(abs(e.x), 1.15) * smoothstep(1.0, 1.3, m) * (1.0 - smoothstep(1.9, 2.9, e.y)));
                }
                if (uLod > 0) {
                    // No eyeball at this distance: the eye is drawn on the skin.
                    vec2 c = (d.xy - vec2(side * 0.335, 0.066)) / 0.047;
                    float iris = 1.0 - smoothstep(0.80, 0.98, length(c));
                    float pupil = 1.0 - smoothstep(0.28, 0.42, length(c));
                    vec3 irisColour = mix(vec3(0.20, 0.12, 0.06), vec3(0.25, 0.38, 0.45), step(0.72, vHair.w));
                    albedo = mix(albedo, vec3(0.80, 0.79, 0.76) * (0.75 + 0.25 * smoothstep(1.0, 0.0, e.y)), inEye);
                    albedo = mix(albedo, irisColour * (0.6 + 0.6 * length(c)), inEye * iris);
                    albedo = mix(albedo, vec3(0.02), inEye * pupil);
                    gloss = mix(gloss, 0.9, inEye);
                    shine = mix(shine, 120.0, inEye);
                } else {
                    // Behind the eyeball the skin is dark and wet.
                    albedo = mix(albedo, vec3(0.30, 0.10, 0.09), inEye);
                }
                // A little oil on the forehead, the nose and the chin.
                gloss += 0.20 * front * (spot(d.xy, vec2(0.0, 0.36), vec2(0.30, 0.14)) + spot(d.xy, vec2(0.0, -0.20), vec2(0.06, 0.14)) + 0.6 * spot(d.xy, vec2(0.0, -0.80), vec2(0.12, 0.08))
                                         + 0.5 * spots(d.xy, vec2(0.50, -0.12), vec2(0.14, 0.10)));
            }
            // The scalp under the hair takes its colour, so no skin shows between the strands.
            float edge = hairEdge(d, recede, fringe, sideburn);
            float crown = dot(d, normalize(vec3(0.0, 0.93, -0.30)));
            float cover = smoothstep(-0.01, 0.07, edge + (rich(vec3(atan(d.x, d.z) * 3.0, d.y * 3.0, vLook.z)) - 0.5) * 0.05 * near);
            cover *= 1.0 - bald * smoothstep(0.70, 0.86, crown);
            albedo = mix(albedo, mix(hairColour, vec3(0.50), 0.6 * grey) * 0.55, cover * (uLod == 3 ? 1.0 : 0.80));
            if (uLod == 3 && uVariant >= 2) albedo = mix(albedo, hairColour, step(0.0, edge));
        } else if (vBody.y > 1.58 && abs(vBody.x) > 0.055) {
            // Ears: thin, so the light comes through them a little.
            albedo = mix(albedo, albedo * vec3(1.12, 0.80, 0.78), 0.5);
        }
    }
    if (material == 9) {
        // An eyeball: the white, veined towards the corners; the iris, streaked from the pupil outwards
        // with a darker ring round it; the pupil; all of it wet. `turn` is the angle from where it looks.
        eye = true;
        float turn = vExtra.y, about = vExtra.z * 6.2832;
        vec2 on = sin(turn) * vec2(cos(about), sin(about));
        vec3 white = vec3(0.86, 0.84, 0.80) - vec3(0.02, 0.10, 0.10) * smoothstep(0.50, 1.00, turn) * (0.5 + 0.9 * smoothstep(0.55, 0.75, rich(vec3(on * 9.0, 0.3))));
        float kind = vHair.w;
        vec3 irisA = kind < 0.50 ? vec3(0.23, 0.12, 0.05) : (kind < 0.66 ? vec3(0.32, 0.24, 0.10) : (kind < 0.80 ? vec3(0.20, 0.33, 0.20) : (kind < 0.93 ? vec3(0.20, 0.36, 0.55) : vec3(0.40, 0.45, 0.48))));
        float ring = turn / 0.47;
        float streaks = rich(vec3(about * 2.2, ring * 0.6, kind * 5.0)) * 0.6 + rich(vec3(about * 6.5, ring * 1.3, 0.5)) * 0.4;
        vec3 iris = irisA * (0.55 + 0.95 * streaks) * (1.0 - 0.55 * smoothstep(0.72, 1.0, ring));
        iris = mix(iris, irisA * vec3(1.6, 1.35, 0.9) + 0.03, 0.55 * (1.0 - smoothstep(0.36, 0.60, ring)) * streaks);
        albedo = mix(white, iris, 1.0 - smoothstep(0.96, 1.03, ring));
        albedo = mix(albedo, vec3(0.012), 1.0 - smoothstep(0.30, 0.37, ring));
        // The upper lid and its lashes keep the light off the top of the eye.
        albedo *= 1.0 - 0.55 * smoothstep(0.02, 0.24, on.y) - 0.15 * smoothstep(0.30, 0.55, abs(on.x));
        gloss = 1.6; shine = 380.0; wrap = 0.25;
    }
    if (material == 1 || material == 8) {
        // Shirt, coat or dress. Cloth: a weave, folds that run round the trunk and down what hangs.
        albedo = vTop.rgb;
        float front = step(0.0, vBody.z);
        if (coat) {
            // A coat open on a shirt: lapels, a row of buttons, the shirt in the opening.
            float opening = (vBody.y - 1.20) * 0.42;
            float inside = front * step(abs(vBody.x), opening) * step(vBody.y, 1.50) * float(vMaterial == 1);
            albedo = mix(albedo, vec3(0.86, 0.87, 0.90) * (0.9 + 0.1 * vTop.w), inside);
            albedo *= 1.0 - 0.45 * front * (1.0 - smoothstep(0.0, 0.012, abs(abs(vBody.x) - max(opening, 0.008)))) * step(1.0, vBody.y);
            albedo *= 1.0 - 0.5 * front * (1.0 - smoothstep(0.008, 0.012, length(vec2(vBody.x - 0.03, mod(vBody.y, 0.11) - 0.055)))) * step(vBody.y, 1.2) * step(0.78, vBody.y);
            gloss = 0.08;
        } else if (!dress) {
            // A shirt: the button band, the collar, and a belt where it meets the trousers.
            albedo *= 1.0 - 0.22 * front * (1.0 - smoothstep(0.010, 0.014, abs(vBody.x))) * step(1.0, vBody.y);
            albedo = mix(albedo, albedo * 1.12 + 0.03, smoothstep(1.435, 1.445, vBody.y));
            if (vTop.w > 0.5) albedo *= 0.86 + 0.14 * step(0.5, fract(vBody.x * 38.0)) * near + 0.07 * (1.0 - near);    // stripes
        } else {
            // A dress: a band at the waist, the neckline open on the skin.
            albedo *= 1.0 - 0.3 * (1.0 - smoothstep(0.012, 0.018, abs(vBody.y - 1.045)));
            float neck = front * step(length(vec2(vBody.x * 1.1, vBody.y - 1.47)), 0.115) + step(1.435, vBody.y) * step(abs(vBody.x), 0.10);
            if (vMaterial == 1 && neck > 0.5) { albedo = skin; wrap = 0.35; }
            if (vTop.w > 0.6) albedo *= 0.82 + 0.30 * smoothstep(0.35, 0.65, rich(vBody * vec3(13.0, 13.0, 13.0)));           // a print
        }
        float folds = rich(vec3(vBody.x * 7.0, vBody.y * 19.0, vBody.z * 7.0 + vLook.z * 9.0)) * 0.006 + rich(vBody * vec3(31.0, 13.0, 31.0)) * 0.002;
        if (material == 8) folds = rich(vec3(atan(vBody.x, vBody.z) * 5.0, vBody.y * 2.5, vLook.z * 9.0)) * 0.012;
        height = folds + (rich(vBody * 97.0) - 0.5) * 0.0006 * near;
    }
    if (material == 2) {
        // Trousers: a crease down the front, folds behind the knee and at the ankle, a belt.
        albedo = vLegs.rgb;
        float knee = exp(-pow((vBody.y - 0.50) / 0.07, 2.0)) + exp(-pow((vBody.y - 0.14) / 0.06, 2.0)) + 0.5 * exp(-pow((vBody.y - 0.86) / 0.05, 2.0));
        height = rich(vec3(vBody.x * 9.0, vBody.y * 30.0, vBody.z * 9.0 + vLook.z * 5.0)) * (0.003 + 0.007 * knee) + rich(vBody * 41.0) * 0.0012;
        height += (rich(vBody * 113.0) - 0.5) * 0.0006 * near;
        albedo *= 0.93 + 0.14 * rich(vBody * vec3(60.0, 9.0, 60.0));           // the fade of worn cloth
        if (vBody.y > 0.955) {
            // Belt and buckle.
            float belt = step(0.975, vBody.y);
            albedo = mix(albedo, vec3(0.07, 0.05, 0.04), belt);
            float buckle = belt * step(0.0, vBody.z) * step(abs(vBody.x), 0.022);
            albedo = mix(albedo, vec3(0.75, 0.70, 0.55), buckle);
            gloss = mix(gloss, 0.8, max(buckle, belt * 0.3));
            height *= 1.0 - belt;
        }
    }
    if (material == 3) {
        // Shoes: leather over a darker sole.
        albedo = mix(vec3(0.05, 0.04, 0.04), vec3(0.32, 0.20, 0.12), vLegs.w * vLegs.w) * (0.9 + 0.2 * rich(vBody * 50.0));
        albedo = mix(albedo, vec3(0.03), step(vBody.y, 0.016));
        albedo = mix(albedo, vec3(0.85), 0.55 * step(0.4, vLegs.w) * step(vBody.y, 0.028) * step(0.016, vBody.y));
        gloss = 0.55; shine = 50.0;
    }
    if (material == 4) {
        // Hair on the scalp, one of several layers: is there a strand of this layer here? The layers
        // next to the skin are full; the outer ones are loose strands, fewer towards the hairline.
        hair = true;
        vec3 d = normalize(vBody - kHeadCentre);
        float layer = vExtra.y;
        float s, l, theta, combed, from;
        hairFlow(d, pole, comb, partPhi, s, l, theta, combed, from);
        float st = strands(s, l, vLook.z * 7.0 + layer * 3.1);
        float fine = 1.0 - smoothstep(7.0, 16.0, dist);
        float edge = hairEdge(d, recede, fringe, sideburn) + (st - 0.5) * 0.10 * fine - layer * 0.07;
        if (edge < 0.0) discard;
        if (crop > 0.5 && layer > 0.3) discard;                 // cropped: only what lies on the skin
        if (bald > 0.0 && dot(d, normalize(vec3(0.0, 0.93, -0.30))) > 0.86 - 0.16 * bald + (st - 0.5) * 0.06) discard;
        // A woman's hair drawn back to a bun, or a man's cropped hair, has no loose outer layers on top.
        float loose = mix(0.0, 0.60, layer) + 0.30 * (1.0 - smoothstep(0.0, 0.16, edge));
        if (st < loose * fine) discard;
        // The parting: a line of scalp where the comb divided the hair.
        float parted = comb * (1.0 - smoothstep(0.0, 0.035 + 0.05 * layer, abs(from))) * smoothstep(0.10, 0.30, theta) * (1.0 - smoothstep(1.25, 1.6, theta));
        if (parted > 0.5 && layer > 0.1) discard;
        float tone = rich(vec3(s * 8.3, l * 0.2, vLook.z + 0.9));
        // Grey comes strand by strand, finely mixed: never in stripes.
        albedo = mix(hairColour, vec3(0.60, 0.60, 0.58), clamp(grey * (0.75 + 0.5 * tone), 0.0, 1.0)) * (0.88 + 0.22 * st) * (0.70 + 0.30 * layer);
        albedo = mix(albedo, skin * 0.8, parted * 0.6);
        vec3 down = uphill(n, theta);
        strandWay = normalize(mix(down, cross(n, down) * sign(from), combed) + n * 1e-4);
        strandShift = (st - 0.5) * 0.5;
        height = (st - 0.5) * 0.0010 * near;
        gloss = 0.5; shine = 60.0;
    }
    if (material == 10) {
        // Hair that hangs, or is tied: strands run along the sheet; its end frays into separate strands.
        hair = true;
        float along = vExtra.y, across = fract(vExtra.z), layer = floor(vExtra.z);
        float st = strands(across * 5.0 + layer * 1.7, along * 1.4, vLook.z * 7.0 + layer * 2.3);
        float fine = 1.0 - smoothstep(7.0, 16.0, dist);
        float fray = uVariant == 2 ? smoothstep(0.72, 1.0, along) * 0.95 + 0.20 * layer + 0.35 * (1.0 - smoothstep(0.0, 0.05, min(across, 1.0 - across))) : 0.0;
        if (st < fray * fine) discard;
        float tone = rich(vec3(across * 40.0, along * 0.3, vLook.z + 0.9));
        albedo = mix(hairColour, vec3(0.60, 0.60, 0.58), clamp(grey * (0.75 + 0.5 * tone), 0.0, 1.0)) * (0.88 + 0.22 * st);
        strandWay = uphill(n, along);
        strandShift = (st - 0.5) * 0.5;
        height = (st - 0.5) * 0.0012 * near;
        gloss = 0.5; shine = 60.0;
    }
    // The palette is written as colours look on a screen; light works on what they reflect.
    if (!pictured) albedo = pow(albedo, vec3(1.7));
    if (near > 0.01 && height != 0.0) n = bumped(n, height * near);
    // Light: the sun, softened on skin as if a little of it went through; the sky; and the places the
    // light does not reach well (under the arms, between the legs, under the chin).
    float sun = dot(n, uSunDir);
    float direct = max(mix(sun, sun * 0.5 + 0.5, wrap), 0.0);
    float grey2 = dot(uSky, vec3(0.3, 0.5, 0.2));
    float upward = 0.5 + 0.5 * dot(n, uAxesUp);
    vec3 ambient = mix(vec3(grey2), uSky, 0.45) * (0.22 + 0.30 * upward) + vec3(0.10, 0.09, 0.08) * grey2 * (1.0 - upward);
    float open = vExtra.x;
    vec3 h = normalize(uSunDir + view);
    float fresnel = pow(1.0 - max(dot(n, view), 0.0), 4.0);
    vec3 col;
    if (hair) {
        // A strand is lit across its length and shines in a band that runs across the strands: one
        // white band, and a wider one of its own colour a little further along.
        vec3 t1 = normalize(strandWay + n * (strandShift - 0.10)), t2 = normalize(strandWay + n * (strandShift + 0.22));
        float lit = sqrt(max(1.0 - pow(dot(strandWay, uSunDir), 2.0), 0.0));
        float facing = smoothstep(-0.35, 0.45, sun);
        col = albedo * ((0.30 + 0.70 * lit) * facing * sunColor * (0.55 + 0.45 * open) + ambient * open + 0.02);
        float band1 = pow(sqrt(max(1.0 - pow(dot(t1, h), 2.0), 0.0)), 140.0), band2 = pow(sqrt(max(1.0 - pow(dot(t2, h), 2.0), 0.0)), 26.0);
        col += sunColor * facing * open * (band1 * 0.20 + band2 * 0.55 * albedo * 3.0) * (0.3 + 0.7 * near);
        col += ambient * fresnel * 0.20 * open;
    } else {
        col = albedo * (direct * sunColor * (0.55 + 0.45 * open) + ambient * open + 0.02);
        if (wrap > 0.2) {
            // The red of thin skin, where the light turns into shadow and where it comes through.
            col += albedo * vec3(0.36, 0.10, 0.05) * sunColor * max(0.0, 0.5 - abs(sun)) * 0.7 * open;
            col += albedo * vec3(0.10, 0.02, 0.01) * sunColor * smoothstep(0.0, -0.6, sun) * max(dot(-view, uSunDir), 0.0) * 0.6;
        }
        col += sunColor * pow(max(dot(n, h), 0.0), shine) * gloss * step(0.0, sun) * open;
        if (material == 0 || material == 5 || picturedSkin) col += sunColor * pow(max(dot(n, h), 0.0), 9.0) * gloss * 0.25 * step(0.0, sun) * open;     // the wide sheen of skin
        col += ambient * fresnel * 0.25 * open;
        if (eye) {
            // An eye always holds a light: the sky, mirrored as a small window above the pupil.
            vec3 mirror = reflect(-view, n);
            float window = smoothstep(0.88, 0.93, dot(mirror, normalize(uAxesUp * 0.75 + view * 0.66)));
            col += (mix(vec3(grey2), uSky, 0.5) * 1.1 + 0.05) * window + ambient * fresnel * 0.6;
        }
    }
    oCol = vec4(haze(col, length(vRel)), 1.0);
})";

// Darkens the pixels the shadows marked, or clears the marks.
const char* kScreenVs = R"(#version 450 core
void main() {
    vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2)) * 2.0 - 1.0;
    gl_Position = vec4(p, 0.0, 1.0);
})";
const char* kScreenFs = R"(#version 450 core
out vec4 oCol;
void main() { oCol = vec4(0.0, 0.0, 0.0, 1.0); })";

// Colours people wear and are. Each is picked from the person's seed.
struct Rgb {
    float r, g, b;
};
const Rgb kTops[] = {{0.85f, 0.86f, 0.88f}, {0.80f, 0.82f, 0.86f}, {0.10f, 0.12f, 0.20f}, {0.14f, 0.14f, 0.15f}, {0.45f, 0.47f, 0.50f}, {0.62f, 0.55f, 0.42f},
                     {0.35f, 0.10f, 0.12f}, {0.16f, 0.28f, 0.20f}, {0.20f, 0.33f, 0.52f}, {0.72f, 0.62f, 0.20f}, {0.55f, 0.20f, 0.12f}, {0.30f, 0.45f, 0.48f},
                     {0.68f, 0.48f, 0.52f}, {0.25f, 0.22f, 0.32f}, {0.50f, 0.36f, 0.24f}, {0.76f, 0.74f, 0.66f}};
const Rgb kCoats[] = {{0.07f, 0.08f, 0.10f}, {0.12f, 0.13f, 0.18f}, {0.22f, 0.23f, 0.25f}, {0.33f, 0.27f, 0.20f}, {0.42f, 0.36f, 0.28f}, {0.16f, 0.19f, 0.16f},
                      {0.28f, 0.12f, 0.10f}, {0.50f, 0.50f, 0.52f}};
const Rgb kLegs[] = {{0.06f, 0.07f, 0.09f}, {0.10f, 0.13f, 0.22f}, {0.16f, 0.22f, 0.36f}, {0.22f, 0.22f, 0.24f}, {0.36f, 0.33f, 0.27f}, {0.50f, 0.45f, 0.36f},
                     {0.14f, 0.12f, 0.10f}, {0.28f, 0.30f, 0.34f}};
const Rgb kHairs[] = {{0.03f, 0.025f, 0.02f}, {0.07f, 0.045f, 0.03f}, {0.16f, 0.09f, 0.045f}, {0.30f, 0.17f, 0.08f}, {0.52f, 0.38f, 0.18f}, {0.66f, 0.54f, 0.32f},
                      {0.36f, 0.12f, 0.05f}, {0.48f, 0.47f, 0.46f}, {0.75f, 0.74f, 0.72f}};

template <typename T, size_t N>
const T& pick(const T (&list)[N], Rng& rng) { return list[size_t(rng.rangeInt(0, int(N) - 1))]; }

// Moves a point out of a round obstacle without a jump: what lay within the radius is pressed into
// its outer half, so a path through the middle bends round it.
void stepAside(double& x, double& z, double ox, double oz, double radius) {
    const double dx = x - ox, dz = z - oz, d = std::hypot(dx, dz);
    if (d >= radius || d < 1e-6) return;
    const double pushed = 0.5 * (radius + d);
    x = ox + dx / d * pushed;
    z = oz + dz / d * pushed;
}

}  // namespace

// Uploads one kind of figure, at every level of detail.
void CrowdRenderer::addFigure(const FigureMesh lods[kFigureLods], bool woman) {
    figures_.emplace_back();
    groups_.emplace_back();
    women_.push_back(woman);
    for (int lod = 0; lod < kFigureLods; ++lod) {
        const FigureMesh& mesh = lods[lod];
        FigureBuffers& f = figures_.back()[size_t(lod)];
        f.count = GLsizei(mesh.indices.size());
        glGenVertexArrays(1, &f.vao);
        glGenBuffers(1, &f.vbo);
        glGenBuffers(1, &f.ibo);
        glBindVertexArray(f.vao);
        glBindBuffer(GL_ARRAY_BUFFER, f.vbo);
        glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(mesh.vertices.size() * sizeof(FigureVertex)), mesh.vertices.data(), GL_STATIC_DRAW);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, f.ibo);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, GLsizeiptr(mesh.indices.size() * sizeof(uint32_t)), mesh.indices.data(), GL_STATIC_DRAW);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(FigureVertex), reinterpret_cast<void*>(offsetof(FigureVertex, px)));
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(FigureVertex), reinterpret_cast<void*>(offsetof(FigureVertex, nx)));
        glEnableVertexAttribArray(2);
        glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, sizeof(FigureVertex), reinterpret_cast<void*>(offsetof(FigureVertex, boneA)));
        glEnableVertexAttribArray(3);
        glVertexAttribPointer(3, 3, GL_FLOAT, GL_FALSE, sizeof(FigureVertex), reinterpret_cast<void*>(offsetof(FigureVertex, shade)));
    }
    glBindVertexArray(0);
}

namespace {

// The pictures of one size as an array of layers, kept compressed on the graphics card. A picture
// that is missing or of another size leaves its layer grey.
GLuint makePictureArray(const std::string& directory, const std::vector<FigureTexture>& textures, bool large, int side) {
    int layers = 0;
    for (const FigureTexture& t : textures) layers += t.large == large ? 1 : 0;
    GLuint texture = 0;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D_ARRAY, texture);
    int levels = 1;
    for (int s = side; s > 4; s /= 2) ++levels;          // down to the size of one compressed block
    glTexStorage3D(GL_TEXTURE_2D_ARRAY, levels, GL_COMPRESSED_SRGB_ALPHA_S3TC_DXT5_EXT, side, side, std::max(layers, 1));
    auto finish = [&] {
        glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
        glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexParameterf(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAX_ANISOTROPY, 8.0f);
        glBindTexture(GL_TEXTURE_2D_ARRAY, 0);
        return texture;
    };
    // The graphics driver compresses the pictures, which takes seconds: what it made is kept in the
    // cache on disk, every level of every layer, under a key made of the files' sizes and dates.
    CacheKey key("figure pictures");
    key.add(uint64_t(1)).add(uint64_t(large)).add(uint64_t(side)).add(uint64_t(levels));
    for (const FigureTexture& t : textures)
        if (t.large == large) key.addFile(directory + "/" + t.file);
    const std::string entry = std::string("figures-") + (large ? "large" : "small") + ".bin";
    std::vector<std::vector<uint8_t>> cached;
    if (layers > 0 && readCacheEntry(entry, key.value(), cached) && int(cached.size()) == levels) {
        bool whole = true;
        for (int level = 0, s = side; level < levels; ++level, s /= 2)
            whole = whole && cached[size_t(level)].size() == size_t(std::max(s / 4, 1)) * size_t(std::max(s / 4, 1)) * 16 * size_t(layers);
        if (whole) {
            for (int level = 0, s = side; level < levels; ++level, s /= 2)
                glCompressedTexSubImage3D(GL_TEXTURE_2D_ARRAY, level, 0, 0, 0, s, s, layers, GL_COMPRESSED_SRGB_ALPHA_S3TC_DXT5_EXT,
                                          GLsizei(cached[size_t(level)].size()), cached[size_t(level)].data());
            return finish();
        }
    }
    const std::vector<uint8_t> grey(size_t(side) * side * 4, 128);
    // The files are read and unpacked side by side, then handed to the graphics card one by one.
    std::vector<std::future<FigureImage>> reading;
    for (const FigureTexture& t : textures) {
        if (t.large != large) continue;
        reading.push_back(std::async(std::launch::async, [path = directory + "/" + t.file] {
            FigureImage image;
            if (!loadFigurePicture(path, image)) image = FigureImage{};
            return image;
        }));
    }
    int layer = 0;
    bool allRead = true;      // a grey layer is not kept: the picture may be there at the next start
    for (const FigureTexture& t : textures) {
        if (t.large != large) continue;
        const FigureImage image = reading[size_t(layer)].get();
        const bool read = image.width == side && image.height == side;
        if (!read) {
            allRead = false;
            std::fprintf(stderr, "wormhole: cannot use the picture %s/%s\n", directory.c_str(), t.file.c_str());
        }
        glTexSubImage3D(GL_TEXTURE_2D_ARRAY, 0, 0, 0, layer, side, side, 1, GL_RGBA, GL_UNSIGNED_BYTE, read ? image.rgba.data() : grey.data());
        ++layer;
    }
    glGenerateMipmap(GL_TEXTURE_2D_ARRAY);
    if (layers > 0 && allRead) {
        cached.assign(size_t(levels), {});
        for (int level = 0; level < levels; ++level) {
            GLint bytes = 0;
            glGetTexLevelParameteriv(GL_TEXTURE_2D_ARRAY, level, GL_TEXTURE_COMPRESSED_IMAGE_SIZE, &bytes);
            cached[size_t(level)].resize(size_t(std::max(bytes, 0)));
            glPixelStorei(GL_PACK_ALIGNMENT, 1);
            glGetCompressedTexImage(GL_TEXTURE_2D_ARRAY, level, cached[size_t(level)].data());
        }
        writeCacheEntry(entry, key.value(), cached);
    }
    return finish();
}

}  // namespace

CrowdRenderer::CrowdRenderer(const std::string& assetsDirectory) {
    const std::string vs = std::string("#version 450 core\n") + kSitePlacementGlsl + kCastGlsl + kPeopleVs;
    const std::string fs = std::string("#version 450 core\n") + kSiteLightingGlsl + kSunShadowGlsl + kPeopleFs;
    peopleProgram_ = makeProgram("people", vs.c_str(), fs.c_str());
    row0Loc_ = glGetUniformLocation(peopleProgram_, "uRow0");
    variantLoc_ = glGetUniformLocation(peopleProgram_, "uVariant");
    lodLoc_ = glGetUniformLocation(peopleProgram_, "uLod");
    screenProgram_ = makeProgram("shadow screen", kScreenVs, kScreenFs);
    noise_ = makeNoiseTexture3D();
    glGenVertexArrays(1, &emptyVao_);

    // The cast read from files; without it, the figures built from code.
    FigureCast cast;
    std::string error;
    const std::string directory = assetsDirectory + "/figures";
    if (!assetsDirectory.empty() && loadFigureCast(directory, cast, error)) {
        cast_ = true;
        for (const FigureModel& model : cast.models) addFigure(model.lods, model.woman);
        // What each small picture does with the wearer's colours; its key colour as light reflects it.
        size_t small = 0;
        for (const FigureTexture& t : cast.textures) {
            if (t.large || small >= dyes_.size() / 4) continue;
            for (int c = 0; c < 3; ++c) dyes_[small * 4 + size_t(c)] = std::pow(t.key[c], 2.2f);
            dyes_[small * 4 + 3] = t.dye == FigureDye::Cloth ? 1.0f : (t.dye == FigureDye::Hair ? 2.0f : 0.0f);
            ++small;
        }
        for (const FigureModel& model : cast.models) {
            ages_.push_back(model.age);
            darkHair_.push_back(model.darkHair);
        }
        skins_ = makePictureArray(directory, cast.textures, true, 2048);
        cloths_ = makePictureArray(directory, cast.textures, false, 1024);
    } else {
        std::fprintf(stderr, "wormhole: no modelled figures (%s): the crowd is drawn from code\n", assetsDirectory.empty() ? "no assets directory" : error.c_str());
        for (int variant = 0; variant < kFigureVariants; ++variant) {
            FigureMesh lods[kFigureLods];
            for (int lod = 0; lod < kFigureLods; ++lod) lods[lod] = buildFigure(variant, lod);
            addFigure(lods, variant >= 2);
        }
    }

    glGenTextures(1, &boneTexture_);
    glBindTexture(GL_TEXTURE_2D, boneTexture_);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA32F, kRowTexels, kMaxPeople + kPilotRows);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glBindTexture(GL_TEXTURE_2D, 0);

    traffic_ = std::make_unique<TrafficRenderer>();
    aliens_ = std::make_unique<AlienRenderer>();
    life_ = std::make_unique<PlazaLifeRenderer>(assetsDirectory);
}

CrowdRenderer::~CrowdRenderer() {
    for (auto& kind : figures_)
        for (FigureBuffers& f : kind) {
            glDeleteBuffers(1, &f.vbo);
            glDeleteBuffers(1, &f.ibo);
            glDeleteVertexArrays(1, &f.vao);
        }
    glDeleteVertexArrays(1, &emptyVao_);
    glDeleteTextures(1, &boneTexture_);
    glDeleteTextures(1, &noise_);
    glDeleteTextures(1, &skins_);
    glDeleteTextures(1, &cloths_);
    glDeleteProgram(peopleProgram_);
    glDeleteProgram(screenProgram_);
}

void CrowdRenderer::takeFolkCues(std::vector<FolkCue>& out) { aliens_->takeCues(out); }

void CrowdRenderer::setSite(const Site& site, const model::SiteDressing& dressing) {
    site_ = site;
    aliens_->setSite(site);
    // Another people has its own folk and ships (alien_renderer.h), not human aircars.
    traffic_->setSite(aliens_->active() ? Site{} : site, dressing);
    life_->setSite(site);
}

namespace {

// The looks of a person, after the bones in their row of the texture: where they stand, their build,
// the colours they wear and are, and what tells one face from another. Everything is drawn from the
// person's own generator, in a fixed order.
// `modelAge`: for a figure read from a file, how old the model is (0 young .. 1 old); negative when the
// age is the person's to draw.
void writeLooks(float* out, Rng& rng, int variant, double x, double groundY, double z, double heading, double scale, double girth, double modelAge, bool darkHair) {
    const Rgb top = variant == 1 ? pick(kCoats, rng) : pick(kTops, rng), legs = pick(kLegs, rng);
    const double drawn = rng.uniform();
    const double age = modelAge < 0 ? drawn : std::clamp(0.12 + 0.80 * modelAge + 0.25 * (drawn - 0.5), 0.0, 1.0);
    Rgb hair = pick(kHairs, rng);
    if (age < 0.6 && hair.r > 0.4 && hair.b > 0.4) hair = kHairs[1];        // grey hair is for the old
    if (darkHair && hair.r > 0.2) hair = kHairs[size_t(hair.g * 97.0f) % 3];
    const float skin = float(rng.uniform()), shortSleeves = rng.uniform() < 0.35 ? 1.0f : 0.0f, pattern = float(rng.uniform());
    const float shoes = float(rng.uniform()), eyes = float(rng.uniform());
    // The face: how old, which cut of hair, how much beard or make-up, how many freckles.
    const float cut = float(rng.uniform()), groomed = float(rng.uniform()), freckles = float(rng.uniform());
    const float looks[24] = {float(x), float(groundY), float(z), float(heading),
                             float(scale), float(girth), skin, shortSleeves,
                             top.r, top.g, top.b, pattern,
                             legs.r, legs.g, legs.b, shoes,
                             hair.r, hair.g, hair.b, eyes,
                             float(age), cut, groomed, freckles};
    std::copy(looks, looks + 24, out);
}

// One bone, as three texels.
float* writeBone(float* out, const BoneTransform& b) {
    const float m[12] = {float(b.x.x), float(b.y.x), float(b.z.x), float(b.t.x), float(b.x.y), float(b.y.y), float(b.z.y), float(b.t.y),
                         float(b.x.z), float(b.y.z), float(b.z.z), float(b.t.z)};
    return std::copy(m, m + 12, out);
}

}  // namespace

// Works out where everyone near the camera is and what each bone does, and writes one row of the bone
// texture per person, grouped by kind of figure and level of detail.
void CrowdRenderer::updatePeople(const SiteView& view, bool crowd) {
    struct Entry {
        int variant, lod;
        float row[kRowTexels * 4];
    };
    static thread_local std::vector<Entry> entries;
    entries.clear();
    const int kinds = int(figures_.size());
    const bool pilotOnFoot = view.cameraM.y < 3.2;
    const bool shipDown = length(view.shipM) > 0.01 && view.shipM.y < 9.0;
    const double shipAngle = std::atan2(view.shipDir.x, view.shipDir.z);
    // A walker's place, bent round the pilot on foot and the ship on the ground.
    auto placeOf = [&](const Walker& w, double time, WalkerState& state) {
        state = walkerState(w, time);
        double x = state.x, z = state.z;
        if (w.kind != WalkerKind::Walks) return std::pair<double, double>(x, z);
        if (pilotOnFoot) stepAside(x, z, view.cameraM.x, view.cameraM.z, 2.2);
        if (shipDown) {
            // The ship's footprint is longer than wide: measured along and across the hull.
            const double c = std::cos(shipAngle), s = std::sin(shipAngle);
            const double dx = x - view.shipM.x, dz = z - view.shipM.z;
            double across = (dx * c - dz * s) / kShipHalfWidthM, along = (dx * s + dz * c) / kShipHalfLengthM;
            stepAside(across, along, 0.0, 0.0, 1.0);
            across *= kShipHalfWidthM;
            along *= kShipHalfLengthM;
            x = view.shipM.x + across * c + along * s;
            z = view.shipM.z - across * s + along * c;
        }
        return std::pair<double, double>(x, z);
    };
    // How long since the walkers were last placed, for how far each moved since (none after a jump in time).
    const double since = crowd && peopleTime_ >= 0.0 && view.time > peopleTime_ && view.time - peopleTime_ < 0.25 ? view.time - peopleTime_ : 0.0;
    if (crowd) peopleTime_ = view.time;
    for (const Walker& w : site_.walkers) {
        if (!crowd || int(entries.size()) >= kMaxPeople) break;
        WalkerState state, ahead;
        const auto [x, z] = placeOf(w, view.time, state);
        const double away = std::hypot(x - view.cameraM.x, z - view.cameraM.z);
        const double dist = std::hypot(away, view.cameraM.y);
        if (dist > kLodM[kFigureLods - 1]) continue;
        Rng rng(hashCombine(uint64_t(w.seed), 0x4C4F4F4Bull));
        Entry e;
        e.variant = rng.rangeInt(0, kinds - 1);
        e.lod = dist < kLodM[0] ? 0 : (dist < kLodM[1] ? 1 : (dist < kLodM[2] ? 2 : 3));
        const bool woman = women_[size_t(e.variant)];
        const double scale = (woman ? rng.range(1.54, 1.76) : rng.range(1.66, 1.92)) / 1.75;
        const double girth = rng.range(0.90, 1.22);
        // Heading: along the path as it is walked now, which turns away with the path when it bends.
        double heading = state.heading;
        if (w.kind == WalkerKind::Walks && state.moving > 0.02) {
            const auto [x2, z2] = placeOf(w, view.time + 0.2, ahead);
            if (std::hypot(x2 - x, z2 - z) > 0.02) {
                const double bent = std::atan2(x2 - x, z2 - z);
                heading += std::remainder(bent - heading, 2 * kPi) * (1.0 - std::fabs(double(state.curve)) * 0.8) * 0.999;
            }
        }
        // What the eyes go to: the gate for those who came to see it or who stop on their way; the
        // pilot, for those who stand, when the pilot comes close.
        FigureMotion motion;
        motion.act = w.kind == WalkerKind::Walks ? FigureAct::Walks : (w.kind == WalkerKind::Talks ? FigureAct::Talks : FigureAct::Watches);
        motion.walked = state.walked / scale;
        motion.pace = double(w.speed) / scale;
        motion.moving = state.moving;
        motion.curve = state.curve;
        motion.time = view.time + double(w.phase);
        motion.seed = w.seed;
        auto lookAt = [&](double tx, double ty, double tz, double weight) {
            const double yaw = std::remainder(std::atan2(tx - x, tz - z) - heading, 2 * kPi);
            motion.lookYaw = yaw;
            motion.lookPitch = std::atan2(ty - 1.6 * scale, std::hypot(tx - x, tz - z));
            motion.looking = weight * (1.0 - smoothstep(1.6, 2.6, std::fabs(yaw)));
        };
        if (w.kind == WalkerKind::Watches) lookAt(0.0, kGateCentreHeightM, 0.0, 1.0);
        else if (w.kind == WalkerKind::Walks && w.pauseAt >= 0) lookAt(0.0, kGateCentreHeightM, 0.0, 1.0 - state.moving);
        if (pilotOnFoot && w.kind != WalkerKind::Walks && away < 4.5) {
            const double notice = 1.0 - smoothstep(2.5, 4.5, away);
            if (notice > motion.looking * 0.8) lookAt(view.cameraM.x, view.cameraM.y, view.cameraM.z, notice);
        }
        const FigurePose pose = figurePose(motion);
        float* out = e.row;
        for (const BoneTransform& b : pose.bones) out = writeBone(out, b);
        writeLooks(out, rng, cast_ ? 0 : e.variant, x, -(x * x + z * z) / (2.0 * view.planetRadiusM), z, heading, scale, girth, cast_ ? ages_[size_t(e.variant)] : -1.0, cast_ && darkHair_[size_t(e.variant)]);
        float* moved = e.row + kMotionTexel * 4;
        moved[0] = moved[1] = moved[2] = moved[3] = 0.0f;
        if (since > 0.0 && w.kind == WalkerKind::Walks) {
            WalkerState was;
            const auto [x0, z0] = placeOf(w, view.time - since, was);
            moved[0] = float(x - x0);
            moved[2] = float(z - z0);
        }
        entries.push_back(e);
    }
    // The other players.
    const int room = rowBase_ > 0 ? kMaxPeople + kPilotRows - rowBase_ : kMaxPeople;
    for (const PilotFigure& p : view.pilots) {
        if (int(entries.size()) >= room) break;
        const double dist = length(p.atM + dvec3(0, 1.2, 0) - view.cameraM);
        if (dist > kLodM[kFigureLods - 1]) continue;
        Rng rng(hashCombine(uint64_t(p.seed), 0x50494C4Full));
        Entry e;
        e.variant = rng.rangeInt(0, kinds - 1);
        e.lod = dist < kLodM[0] ? 0 : (dist < kLodM[1] ? 1 : (dist < kLodM[2] ? 2 : 3));
        const double scale = (women_[size_t(e.variant)] ? rng.range(1.60, 1.74) : rng.range(1.70, 1.86)) / 1.75;
        const double girth = rng.range(0.92, 1.12);
        FigureMotion motion;
        motion.moving = smoothstep(0.05, 1.2, p.paceMS);
        motion.act = motion.moving > 0.02 ? FigureAct::Walks : FigureAct::Watches;
        motion.walked = p.walked / scale;
        motion.pace = clampd(p.paceMS, 1.2, 6.0) / scale;
        motion.time = view.time + double(p.seed % 97u);
        motion.seed = p.seed;
        motion.lookPitch = clampd(p.lookPitch, -0.7, 0.7);
        motion.looking = 1.0;
        motion.swimming = p.swimming;
        motion.waterM = p.waterM / scale;
        motion.stroke = p.stroke;
        motion.stroking = p.stroking;
        const FigurePose pose = figurePose(motion);
        float* out = e.row;
        for (const BoneTransform& b : pose.bones) out = writeBone(out, b);
        writeLooks(out, rng, cast_ ? 0 : e.variant, p.atM.x, p.atM.y, p.atM.z, p.heading, scale, girth, cast_ ? ages_[size_t(e.variant)] : -1.0, cast_ && darkHair_[size_t(e.variant)]);
        float* moved = e.row + kMotionTexel * 4;
        moved[0] = float(p.movedM.x);
        moved[1] = float(p.movedM.y);
        moved[2] = float(p.movedM.z);
        moved[3] = 0.0f;
        entries.push_back(e);
    }
    // The portrait scene: one figure of each kind in a row, turning their heads slowly; who they are
    // changes every few seconds.
    if (view.portrait.on) {
        const double h = view.portrait.heading, c = std::cos(h), sn = std::sin(h);
        for (int i = 0; i < 4 && int(entries.size()) < kMaxPeople; ++i) {
            Rng rng(hashCombine(uint64_t(i), uint64_t(std::floor(view.time / 5.0)), 0x504F5254ull));
            Entry e;
            e.variant = (view.portrait.first + i) % kinds;
            e.lod = 0;
            const double across = (i - 1.5) * 0.62;
            const double x = view.portrait.x + c * across, z = view.portrait.z - sn * across;
            const double scale = (women_[size_t(e.variant)] ? rng.range(1.62, 1.72) : rng.range(1.74, 1.84)) / 1.75;
            const double girth = rng.range(0.92, 1.12);
            FigureMotion motion;
            motion.act = FigureAct::Watches;
            motion.moving = 0;
            motion.time = view.time + i * 1.7;
            motion.seed = uint32_t(i + 1);
            motion.lookYaw = 0.55 * std::sin(view.time * 0.5 + i * 1.3);
            motion.lookPitch = 0.10 * std::sin(view.time * 0.37 + i);
            motion.looking = 1.0;
            const FigurePose pose = figurePose(motion);
            float* out = e.row;
            for (const BoneTransform& b : pose.bones) out = writeBone(out, b);
            writeLooks(out, rng, cast_ ? 0 : e.variant, x, -(x * x + z * z) / (2.0 * view.planetRadiusM), z, h, scale, girth, cast_ ? ages_[size_t(e.variant)] : -1.0, cast_ && darkHair_[size_t(e.variant)]);
            std::fill(e.row + kMotionTexel * 4, e.row + kRowTexels * 4, 0.0f);
            entries.push_back(e);
        }
    }
    // Rows in the order they are drawn: one run per kind and level.
    rows_.resize(entries.size() * size_t(kRowTexels) * 4);
    int row = 0;
    for (int variant = 0; variant < kinds; ++variant)
        for (int lod = 0; lod < kFigureLods; ++lod) {
            Group& g = groups_[size_t(variant)][size_t(lod)];
            g.row0 = rowBase_ + row;
            for (const Entry& e : entries) {
                if (e.variant != variant || e.lod != lod) continue;
                std::copy(e.row, e.row + kRowTexels * 4, rows_.begin() + std::ptrdiff_t(row) * kRowTexels * 4);
                ++row;
            }
            g.count = row - g.row0;
        }
    peopleDrawn_ = row;
    if (row > 0) {
        glBindTexture(GL_TEXTURE_2D, boneTexture_);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, rowBase_, kRowTexels, row, GL_RGBA, GL_FLOAT, rows_.data());
        glBindTexture(GL_TEXTURE_2D, 0);
    }
}

void CrowdRenderer::drawPeople(const SiteView& view, bool shadows, bool coarse) {
    if (peopleDrawn_ == 0) return;
    setSiteCommon(peopleProgram_, view, noise_);
    setCast(peopleProgram_, view, shadows);
    setFloat(peopleProgram_, "uShadowLight", shadowLight(view));
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, boneTexture_);
    setInt(peopleProgram_, "uBones", 1);
    glActiveTexture(GL_TEXTURE0);
    float joints[kFigureBones * 3];
    for (int i = 0; i < kFigureBones; ++i) {
        joints[i * 3] = float(kFigureJoints[i].x);
        joints[i * 3 + 1] = float(kFigureJoints[i].y);
        joints[i * 3 + 2] = float(kFigureJoints[i].z);
    }
    glUniform3fv(glGetUniformLocation(peopleProgram_, "uJoints"), kFigureBones, joints);
    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D_ARRAY, skins_);
    setInt(peopleProgram_, "uSkins", 2);
    glActiveTexture(GL_TEXTURE3);
    glBindTexture(GL_TEXTURE_2D_ARRAY, cloths_);
    setInt(peopleProgram_, "uCloths", 3);
    glUniform4fv(glGetUniformLocation(peopleProgram_, "uDye"), 48, dyes_.data());
    glActiveTexture(GL_TEXTURE0);
    for (int variant = 0; variant < int(figures_.size()); ++variant)
        for (int lod = 0; lod < kFigureLods; ++lod) {
            const Group& g = groups_[size_t(variant)][size_t(lod)];
            if (g.count == 0) continue;
            // A shadow does not need the finest mesh.
            const FigureBuffers& f = figures_[size_t(variant)][size_t(shadows ? std::max(lod, 2) : (coarse ? std::max(lod, 1) : lod))];
            glUniform1i(row0Loc_, g.row0);
            glUniform1i(variantLoc_, cast_ ? (women_[size_t(variant)] ? 2 : 0) : variant);
            glUniform1i(lodLoc_, lod);
            glBindVertexArray(f.vao);
            glDrawElementsInstanced(GL_TRIANGLES, f.count, GL_UNSIGNED_INT, nullptr, g.count);
        }
    glBindVertexArray(0);
}

template <typename Casters>
void CrowdRenderer::drawFlatShadows(const SiteView& view, const Casters& casters) {
    // The flattened casters mark the pixels they cover in the alpha channel, with how much
    // light is left there; then the whole picture is multiplied by its alpha.
    if (shadowLight(view) >= 0.995 || sunShadowState().on) return;      // the shadow maps hold them already
    glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_TRUE);
    glDepthMask(GL_FALSE);
    glDisable(GL_DEPTH_TEST);
    glUseProgram(screenProgram_);
    glBindVertexArray(emptyVao_);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glEnable(GL_DEPTH_TEST);
    casters();
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_FALSE);
    glDisable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ZERO, GL_DST_ALPHA);
    glUseProgram(screenProgram_);
    glBindVertexArray(emptyVao_);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glDisable(GL_BLEND);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
}

void CrowdRenderer::draw(const SiteView& view) {
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_GREATER);
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    if (sunShadowState().drawing) {
        // Into the sun's shadow maps: everyone as they stood at the last frame, in a simple mesh.
        if (peopleDrawn_ > 0) drawPeople(view, false, true);
        traffic_->draw(view, false);
        aliens_->draw(view, false);
        life_->draw(view, false);
        return;
    }
    if (site_.city || !view.pilots.empty()) {
        WX_TRACE("people");
        updatePeople(view, site_.city && !aliens_->active());
        drawPeople(view, false);
    } else {
        peopleDrawn_ = 0;
    }
    motionView_ = view;
    motionReady_ = true;
    {
        WX_TRACE("traffic");
        traffic_->draw(view, false);
    }
    if (aliens_->active()) {
        WX_TRACE("alien-folk");
        aliens_->draw(view, false);
    }
    {
        WX_TRACE("plaza-life");
        life_->draw(view, false);
    }

    drawFlatShadows(view, [&] {
        drawPeople(view, true);
        traffic_->draw(view, true);
        aliens_->draw(view, true);
        life_->draw(view, true);
    });
    // What is blended over the rest: the water of the fountains and the like.
    life_->drawBlended(view);
    glBindVertexArray(0);
}

void CrowdRenderer::drawMotion() {
    drawPilotsMotion();
    if (!motionReady_) return;
    motionReady_ = false;
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    if (peopleDrawn_ > 0) {
        glUseProgram(peopleProgram_);
        setInt(peopleProgram_, "uMotion", 1);
        drawPeople(motionView_, false);
        setInt(peopleProgram_, "uMotion", 0);
    }
    if (aliens_->active()) aliens_->drawMotion(motionView_);
    glBindVertexArray(0);
}

void CrowdRenderer::drawPilotsMotion() {
    if (pilotDraws_.empty()) return;
    const auto siteGroups = groups_;
    const int siteDrawn = peopleDrawn_;
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    glUseProgram(peopleProgram_);
    setInt(peopleProgram_, "uMotion", 1);
    for (const PilotDraw& d : pilotDraws_) {
        groups_ = d.groups;
        peopleDrawn_ = 1;
        drawPeople(d.view, false);
    }
    setInt(peopleProgram_, "uMotion", 0);
    groups_ = siteGroups;
    peopleDrawn_ = siteDrawn;
    pilotDraws_.clear();
    glBindVertexArray(0);
}

void CrowdRenderer::drawPilots(const SiteView& view) {
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_GREATER);
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    // Each in a row of its own past those of the site's people: what draw() left of them (their rows,
    // groups and count) is kept, for their motion and the next shadow maps, of which these are not.
    if (!pilotDraws_.empty() && pilotDraws_.front().view.time != view.time) pilotDraws_.clear();   // of an earlier frame
    const auto siteGroups = groups_;
    const int siteDrawn = peopleDrawn_;
    rowBase_ = kMaxPeople + std::min(int(pilotDraws_.size()), kPilotRows - 1);
    updatePeople(view, false);
    rowBase_ = 0;
    drawPeople(view, false);
    drawFlatShadows(view, [&] { drawPeople(view, true); });
    if (peopleDrawn_ > 0 && int(pilotDraws_.size()) < kPilotRows - 1) pilotDraws_.push_back({view, groups_});
    groups_ = siteGroups;
    peopleDrawn_ = siteDrawn;
    glBindVertexArray(0);
}

void CrowdRenderer::drawWild(const SiteView& view, const std::vector<WildProp>& things) {
    if (things.empty()) return;
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_GREATER);
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    life_->drawWild(view, things);
    glBindVertexArray(0);
}

std::vector<WildFarModel> CrowdRenderer::wildFarModels() const { return life_->wildFarModels(); }

void CrowdRenderer::setWildFar(const std::vector<WildFarProp>& trees) {
    life_->setWildFar(PlazaLifeRenderer::prepareWildFar(life_->wildFarModels(), trees));
}

void CrowdRenderer::drawWildFar(const SiteView& view, const WildFarReach& reach) {
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_GREATER);
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    life_->drawWildFar(view, reach);
    glBindVertexArray(0);
}

}  // namespace wx
