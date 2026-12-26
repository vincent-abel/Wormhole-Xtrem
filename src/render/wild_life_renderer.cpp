#include "render/wild_life_renderer.h"

#include <algorithm>
#include <cmath>
#include <string>

#include "core/hash.h"
#include "planet/sward.h"
#include "render/crowd_common.h"
#include "render/shadow_map.h"
#include "render/view_frustum.h"
#include "render/wild_life_meshes.h"

namespace wx {

namespace {

constexpr double kWindHeading = 1.1;   // as PlazaLifeRenderer's
constexpr double kMinWingPixels = 14.0; // the least span of a bird on the screen
constexpr int kAnimalFloats = 16;       // the instance data of an animal: four vec4
constexpr double kFarthestPlantM = 3000.0;   // the far forest's reach
// A tree built from code turns into its far mesh between these distances (metres), by a dither: the far
// mesh is coarse, so it only takes over once the tree is a few tens of pixels on the screen.
constexpr double kFarMeshM[2] = {750.0, 850.0};

// The plants: they bend with the wind, more towards their top, and the grass and the leaves flutter.
const char* kPlantVs = R"(
layout(location=0) in vec3 aPos; layout(location=1) in vec3 aNormal;
layout(location=2) in vec4 aData;    // part, along, across, how far it sways (metres per metre of size)
layout(location=3) in vec4 aWhere;   // x, height, z, heading
layout(location=4) in vec4 aLook;    // size, seed, how much of it is shown (the far forest: its share of groves), how far it has turned into its far mesh
layout(location=5) in vec4 aDrawn0;  // the far forest: how much higher than its foot the ground is drawn,
layout(location=6) in vec4 aDrawn1;  // at each level of detail (metres)
uniform vec2 uWind;
uniform float uLodSide;              // 1 when this is the far mesh of a tree, which takes over from its finer ones
uniform vec2 uFarMesh;               // between these distances (metres) a tree of the far forest turns into its far mesh
out vec3 vLocal; out vec3 vRel; out vec3 vNormal; out vec3 vModel; out vec4 vData; out float vSeed;
flat out float vShown, vLodT;
void main() {
    vec4 where = aWhere;
    vShown = aLook.z;
    vLodT = aLook.w;
    if (uFar > 0.5) {
        // A tree of the far forest: as much of it as its distance asks for, at the level of detail it asks
        // for, on the ground as it is drawn there.
        float distM = length(placed(aWhere.xyz)) * 1000.0;
        vShown = farShown(distM, aLook.z);
        vLodT = smoothstep(uFarMesh.x, uFarMesh.y, distM);
        where.y += farLift(aDrawn0, aDrawn1, distM);
        if (vShown <= 0.0 || (uLodSide > 0.5 ? vLodT <= 0.0 : vLodT >= 1.0)) {
            gl_Position = vec4(2.0, 2.0, 2.0, 1.0);   // out of sight: nothing is drawn
            return;
        }
    }
    float s = aLook.x, seed = aLook.y, t = uTime;
    int part = int(aData.x + 0.5);
    vec3 p = aPos * s;
    if (part == 0 || part == 2) {
        // Per-tree silhouette variation: varied crown width/height ratio and subtle organic lean.
        float h1 = fract(sin(seed * 91.3458) * 47453.5453);
        float h2 = fract(sin(seed * 127.1317 + 1.7) * 43758.5453);
        float h3 = fract(sin(seed * 269.5123 + 3.1) * 29713.1921);
        float widthVar = 0.80 + 0.42 * h1;
        float heightVar = 0.88 + 0.26 * h2;
        p.xz *= widthVar;
        p.y *= heightVar;
        float lean = (h3 - 0.5) * 0.06 * aPos.y * aPos.y * s;
        p.x += lean;
        p.z += (h1 - 0.5) * 0.04 * aPos.y * aPos.y * s;
    }
    float c = cos(where.w), sn = sin(where.w);
    vec3 local = vec3(where.x + p.x * c + p.z * sn, where.y + p.y, where.z - p.x * sn + p.z * c);
    float gust = 0.6 + 0.4 * sin(t * 0.31 + where.x * 0.02 + seed * 3.0) * sin(t * 0.17 + where.z * 0.03);
    float sway = mod(aData.w, 10.0) * s;
    float wave = 0.75 + 0.25 * sin(t * 1.3 + seed * 9.0 + where.x * 0.3);
    if (part == 4 || part == 11 || part == 12 || part == 5 || part == 10)
        wave = 0.55 + 0.45 * sin(t * 2.1 + where.x * 0.35 + where.z * 0.29 + aPos.x * 3.0);   // the grass ripples in waves
    local.xz += uWind * sway * gust * wave + vec2(-uWind.y, uWind.x) * sway * 0.3 * sin(t * 0.9 + seed * 5.0 + aPos.z * 2.0);
    local.y -= sway * 0.25 * gust * wave * gust;
    vData = aData;
    vSeed = seed;
    vModel = aPos;
    vLocal = local;
    vRel = placed(local);
    vNormal = uAxes * vec3(aNormal.x * c + aNormal.z * sn, aNormal.y, -aNormal.x * sn + aNormal.z * c);
    gl_Position = uViewProj * vec4(vRel, 1.0);
})";
const char* kPlantFs = R"(
in vec3 vLocal; in vec3 vRel; in vec3 vNormal; in vec3 vModel; in vec4 vData; in float vSeed;
flat in float vShown, vLodT;
uniform float uLodSide;
uniform vec3 uLeaf, uNeedle, uDryLeaf, uGrass, uBark, uAlienBody, uAlienTip, uGlow;
uniform vec3 uBloom[3];
uniform float uGlows, uCasting;
out vec4 oCol;
float hash1(float x) { return fract(sin(x * 91.3458) * 47453.5453); }
// Sharpens a cut-out mask to a pixel and dithers its edge, so that it neither blurs nor crawls.
bool cut(float inside) {
    float a = (inside - 0.5) / max(fwidth(inside), 1e-4) + 0.5;
    float dither = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
    return a < 0.25 + 0.5 * dither;
}
void main() {
    // A far tree handing over to the far forest shows that much of itself, by a dither.
    if (vShown < 1.0 && fract(52.9829189 * fract(dot(gl_FragCoord.xy + 29.0, vec2(0.06711056, 0.00583715)))) >= vShown) discard;
    // A tree turning into its far mesh: each pixel shows the one or the other.
    if (vLodT > 0.0 || uLodSide > 0.5) {
        float k = fract(52.9829189 * fract(dot(gl_FragCoord.xy + 41.0, vec2(0.06711056, 0.00583715))));
        if (uLodSide > 0.5 ? k >= vLodT : k < vLodT) discard;
    }
    int part = int(vData.x + 0.5);
    float u = vData.y, v = vData.z;
    float d = length(vRel);
    // The cut-outs: needles along a branch, the leaflets of a frond, the petals of a flower.
    if (part == 2) {
        float off = abs(v - 0.5) * 2.0;
        float tuft = 0.80 + 0.20 * sin(u * 21.0 + vSeed * 17.0) * cos(u * 9.0 - vSeed * 7.0);
        float width = ((1.0 - pow(u, 1.5)) * 0.92 + 0.08) * tuft;
        float twigs = abs(fract(u * 8.0 - off * 1.35 + vSeed * 2.3) - 0.5) * 2.0;
        float farFill = smoothstep(0.05, 0.30, d);
        float inside = (1.0 - smoothstep(width * 0.72, width, off)) * mix(smoothstep(0.12, 0.55, twigs) * 0.45 + 0.55 * (1.0 - off * 0.85), 1.0, farFill * 0.75);
        inside = max(inside, 1.0 - smoothstep(0.06, 0.13, off));
        if (cut(inside)) discard;
    } else if (part == 3 || part == 13) {
        float off = abs(v - 0.5) * 2.0;
        float width = sin(3.1416 * min(u * 1.1 + 0.05, 1.0));
        float leaflets = abs(fract(u * 18.0 + off * 1.5) - 0.5) * 2.0;
        float inside = (1.0 - smoothstep(width * 0.85, width, off)) * smoothstep(0.08, 0.25, leaflets + 0.15 * (1.0 - off) + clamp(d / 0.08, 0.0, 0.65));
        inside = max(inside, 1.0 - smoothstep(0.04, 0.09, off));
        if (cut(inside)) discard;
    } else if (part == 5) {
        vec2 q = vec2(u, v) * 2.0 - 1.0;
        float r = length(q), a = atan(q.y, q.x);
        float petals = 4.0 + floor(hash1(vSeed * 7.0 + floor(vData.w / 10.0)) * 4.0);
        float edge = 0.55 + 0.45 * abs(cos(a * petals * 0.5));
        if (cut(1.0 - smoothstep(edge * 0.9, edge, r))) discard;
    }
    if (uCasting > 0.5) { oCol = vec4(0.0); return; }   // drawn into the shadow maps: only its depth counts
    vec3 n = normalize(vNormal);
    if (!gl_FrontFacing) n = -n;
    vec3 view = normalize(-vRel);
    bool sheet = part == 1 || part == 2 || part == 3 || part == 4 || part == 5 || part == 11 || part == 12 || part == 13;
    bool blade = part == 4 || part == 11 || part == 12;
    if (blade) n = normalize(vNormal);   // a blade keeps its soft upward normal from both sides
    else if (sheet && dot(n, view) < 0.0) n = -n;
    float grain = rich(vModel * 3.1 + vSeed * 7.0);
    float shade = 0.85 + 0.3 * fract(vSeed * 13.7);
    vec3 albedo, glow = vec3(0.0);
    float translucent = 0.0, gloss = 0.03, open = 1.0, groundAO = 1.0;
    if (part == 0) {
        // Bark; ringed on a palm, dark on its nuts, with crisp root-collar ground contact AO and damp moss near soil.
        float rings = vData.z > 0.5 && vData.z < 1.5 ? 0.75 + 0.25 * smoothstep(0.2, 0.6, abs(fract(vModel.y * 38.0) - 0.5) * 2.0) : 1.0;
        float ridge = rich(vec3(atan(vModel.x, vModel.z) * 2.2, vModel.y * 6.0, vSeed * 5.0));
        albedo = uBark * (0.55 + 0.8 * ridge) * rings * (vData.z > 1.5 ? 0.45 : 1.0);
        float collar = smoothstep(0.0, 0.13, vModel.y);
        albedo *= mix(vec3(0.56, 0.62, 0.50), vec3(1.0), collar);
        groundAO = mix(0.22, 1.0, smoothstep(0.0, 0.16, vModel.y));
        open = groundAO * mix(0.58, 1.0, smoothstep(0.05, 0.85, vModel.y));
    } else if (part == 2) {
        vec3 tipTint = mix(vec3(0.86, 0.94, 0.88), vec3(1.16, 1.12, 0.86), u);
        albedo = uNeedle * tipTint * (0.76 + 0.48 * grain) * shade * (0.72 + 0.38 * u);
        translucent = 0.48;
        groundAO = mix(0.62, 1.0, smoothstep(0.04, 0.20, vModel.y));
        open = groundAO * mix(0.42, 1.0, clamp(vModel.y * 0.55 + u * 0.55, 0.0, 1.0));
    } else if (part == 3) {
        float fernHue = fract(vSeed * 19.7);
        vec3 fernTint = mix(vec3(0.68, 0.80, 0.54), vec3(0.96, 0.90, 0.62), fernHue * 0.45 + u * 0.55);
        albedo = uLeaf * fernTint * (0.80 + 0.36 * grain) * shade;
        groundAO = mix(0.36, 1.0, smoothstep(0.0, 0.36, vModel.y + u * 0.20));
        open = groundAO * mix(0.62, 1.0, u);
        translucent = 0.64;
        gloss = 0.06;
    } else if (part == 4 || part == 12 || part == 11) {
        // A blade: dark at its foot, in the shade of the others, lighter and yellower to its tip.
        float tussockHue = fract(vSeed * 23.1);
        vec3 meadowTone = mix(vec3(0.86, 0.96, 0.78), vec3(1.14, 0.98, 0.66), tussockHue);
        vec3 tip = part == 12 ? uDryLeaf * 1.45 : part == 11 ? mix(uGrass, uAlienTip, 0.55) : uGrass * meadowTone * vec3(1.06, 1.04, 0.74);
        vec3 foot = (part == 12 ? uDryLeaf * 0.85 : uGrass * meadowTone * 0.70);
        albedo = mix(foot, tip, smoothstep(0.0, 1.0, u)) * (0.82 + 0.36 * v) * (0.86 + 0.28 * grain);
        groundAO = mix(0.45, 1.0, smoothstep(0.0, 0.38, u));
        open = groundAO * mix(0.60, 1.0, u);
        translucent = 0.60;
        if (part == 11) glow = uGlow * uGlows * smoothstep(0.7, 1.0, u) * (0.2 + 2.5 * uNight);
    } else if (part == 5) {
        int which = int(floor(vData.w / 10.0 + 0.01));
        vec2 q = vec2(u, v) * 2.0 - 1.0;
        albedo = which == 0 ? uBloom[0] : which == 1 ? uBloom[1] : uBloom[2];
        albedo = mix(vec3(0.85, 0.65, 0.12), albedo, smoothstep(0.18, 0.3, length(q))) * (0.85 + 0.3 * grain);
        groundAO = mix(0.65, 1.0, smoothstep(0.0, 0.35, vModel.y));
        open = groundAO;
        translucent = 0.48;
    } else if (part == 6) {
        // Cactus and succulent: waxy, ribbed, with pale spines in rows.
        vec3 flesh = vData.w > 0.5 ? mix(uLeaf, vec3(0.32, 0.45, 0.42), 0.6) : mix(uLeaf, vec3(0.20, 0.36, 0.16), 0.5);
        float spines = vData.w > 0.5 ? 0.0 : step(0.92, fract(v * 12.0 + 0.5)) * step(0.6, fract(u * 30.0));
        albedo = mix(flesh * (0.75 + 0.4 * grain), vec3(0.75, 0.7, 0.55), spines * 0.6);
        if (vData.w > 0.5) albedo = mix(albedo, albedo * 1.4 + vec3(0.05, 0.03, 0.0), smoothstep(0.85, 1.0, u));   // dry tips
        groundAO = mix(0.32, 1.0, smoothstep(0.0, 0.14, vModel.y));
        open = groundAO;
        gloss = 0.12;
    } else if (part == 7) {
        // The body of a strange plant: its own colour, banded; the top of a parasol's disc in that of its tips.
        float bands = 0.8 + 0.2 * sin(vModel.y * 40.0 + grain * 4.0);
        albedo = uAlienBody * (0.75 + 0.5 * grain) * bands * shade;
        if (vData.z > 1.5 && vData.z < 2.5) albedo = mix(uAlienBody, uAlienTip, 0.45) * (0.7 + 0.6 * rich(vModel * 9.0 + vSeed));
        if (vData.z > 2.5 && vData.z < 3.5) albedo = uAlienBody * 0.4;
        if (vData.z > 3.5 && vData.z < 4.5) albedo = mix(uAlienBody, vec3(0.8, 0.78, 0.7), 0.6);
        if (vData.z > 4.5) { albedo = uAlienBody * 0.5; glow = uGlow * uGlows * 0.15; }
        groundAO = mix(0.28, 1.0, smoothstep(0.0, 0.14, vModel.y));
        open = groundAO;
        gloss = 0.08;
    } else if (part == 8) {
        // What glows: bulbs, caps, the tips of the tendrils. By day it is only bright; at night it shines,
        // each pulsing slowly in its own time.
        albedo = uAlienTip * (0.8 + 0.3 * grain);
        float pulse = 0.75 + 0.25 * sin(uTime * 0.9 + vSeed * 30.0 + vData.y * 1.7);
        glow = uGlow * uGlows * pulse * (0.3 + 6.0 * uNight);
        translucent = 0.5;
        gloss = 0.2;
    } else if (part == 9) {
        // Crystal: dark glassy faces with a bright edge, veins that glow at night.
        float vein = smoothstep(0.92, 1.0, rich(vModel * 6.0 + vData.w)) + smoothstep(0.9, 1.0, u);
        albedo = mix(uAlienBody * 0.5, uAlienTip, 0.15 + 0.3 * u);
        glow = uGlow * uGlows * vein * (0.15 + 4.0 * uNight);
        gloss = 0.6;
    } else if (part == 10) {
        albedo = vec3(0.22, 0.13, 0.07) * (0.8 + 0.4 * grain);
    } else {
        // 13: a strange frond.
        albedo = mix(uAlienBody, uAlienTip, 0.3 * u) * (0.8 + 0.4 * grain) * shade;
        translucent = 0.6;
    }
    float farTree = smoothstep(0.12, 0.55, d);
    vec3 litN = normalize(mix(n, uAxesUp, (part == 2 || part == 3) ? 0.32 * farTree : 0.0));
    float sun = cityShadow(vLocal);
    float upward = 0.5 + 0.5 * dot(litN, uAxesUp);
    vec3 ambient = skyAmbient(litN, open);
    vec3 moon = uNight * vec3(0.028, 0.042, 0.068) * (0.45 + 0.55 * max(dot(litN, -uSunDir), 0.0)) * open;
    float facing = dot(litN, uSunDir);
    float directAO = mix(0.42, 1.0, groundAO);
    vec3 direct = uSunColor * sun * directAO * (sheet ? max(facing * 0.75 + 0.25, 0.0) : max(facing, 0.0));
    vec3 col = albedo * (direct + ambient + moon + 0.02 * open);
    // Subsurface backlit leaf/needle translucency + warm sunlit outer-foliage scatter.
    float backScatter = pow(max(dot(-view, uSunDir), 0.0), 2.5) * (0.35 + 0.65 * max(-facing, 0.0));
    float edgeScatter = 0.18 * (0.5 + 0.5 * facing) * smoothstep(0.15, 0.9, u);
    col += albedo * vec3(0.85, 1.0, 0.52) * uSunColor * sun * translucent * (backScatter + edgeScatter) * directAO;
    col += uSunColor * sun * directAO * pow(max(dot(litN, normalize(uSunDir + view)), 0.0), part == 9 ? 80.0 : 30.0) * gloss;
    col = haze(col, d) + glow * exp(-d / max(uHazeKm * 2.0, 0.5));
    oCol = vec4(col, 1.0);
})";

// The animals: legs that swing about their hips, a neck that bends down to graze, wings that beat, a
// body that bends from head to tail as a fish swims.
const char* kAnimalVs = R"(
layout(location=0) in vec3 aPos; layout(location=1) in vec3 aNormal;
layout(location=2) in vec4 aData;    // part, then what the part needs
layout(location=3) in vec4 aWhere;   // x, height, z, heading
layout(location=4) in vec4 aLook;    // size, seed, gait, pace
layout(location=5) in vec4 aMore;    // graze (a fish: how much of it shows), alarm, pitch, depth of a fish
layout(location=6) in vec4 aMoved;   // how far it went since the last frame (x, height, z), in metres
uniform int uKind;
out vec3 vLocal; out vec3 vRel; out vec3 vNormal; out vec3 vModel; out vec4 vData; out float vSeed; out vec2 vMore;
out vec2 vMotion;                    // how far the point moved on the screen since the last frame, in NDC
flat out float vBeat;
vec3 turnX(vec3 p, float a) { float c = cos(a), s = sin(a); return vec3(p.x, p.y * c - p.z * s, p.y * s + p.z * c); }
vec3 turnZ(vec3 p, float a) { float c = cos(a), s = sin(a); return vec3(p.x * c - p.y * s, p.x * s + p.y * c, p.z); }
void main() {
    int part = int(aData.x + 0.5);
    float gait = aLook.z, pace = aLook.w, graze = aMore.x;
    vBeat = sin(gait) * (0.2 + 0.8 * pace);   // a bird: its wings up (1) or down (-1)
    vec3 p = aPos, n = aNormal;
    bool walker = uKind == 0 || uKind == 1 || uKind == 4;
    if (part == 1) {
        // A leg swings about its hip, the further the faster it goes; at a gallop the pairs come together.
        float swing = sin(gait + aData.y) * (0.12 + 0.5 * pace) * step(0.02, pace);
        vec3 hip = vec3(p.x, aData.z, aData.w);
        p = hip + turnX(p - hip, swing);
        n = turnX(n, swing);
        // The foot is lifted as it comes forward.
        p.y += max(cos(gait + aData.y), 0.0) * 0.06 * pace * clamp((aData.z - aPos.y) / max(aData.z, 0.01), 0.0, 1.0);
    }
    if (part == 2 && walker) {
        // Head and neck: down to the grass, up and alert when frightened.
        float pivotZ = mod(aData.w, 100.0);
        vec3 pivot = vec3(0.0, aData.z, pivotZ);
        float bend = graze * (uKind == 1 ? 1.35 : 1.05) - aMore.y * 0.15 + 0.04 * sin(gait * 2.0) * pace;
        p = pivot + turnX(p - pivot, bend);
        n = turnX(n, bend);
    }
    if (part == 3) {
        if (uKind == 2) {
            float span = aData.y, side = aData.z;
            float beat = sin(gait) * (0.2 + 0.8 * pace);
            float angle = side * (0.12 + 0.95 * beat * (0.4 + 0.9 * span));
            p = turnZ(p, angle);
            n = turnZ(n, angle);
        } else {
            // A floater's wings ripple from the body to their tips.
            float span = aData.y;
            p.y += sin(gait - span * 3.0) * span * (0.18 + 0.12 * pace);
        }
    }
    if (part == 4) p.x += sin(gait * (uKind == 5 ? 0.6 : 0.5) - aData.y * 3.0) * aData.y * (uKind == 5 ? 0.25 : 0.05);
    if (part == 5) p.x += sin(gait - aData.y * 5.0) * aData.y * aData.y * (0.10 + 0.08 * pace);
    if (walker) p.y += abs(sin(gait)) * 0.035 * pace;   // the body rises and falls with the stride
    p = turnX(p, -aMore.z);   // nose up or down
    p *= aLook.x;
    n = turnX(n, -aMore.z);
    float c = cos(aWhere.w), s = sin(aWhere.w);
    vec3 local = vec3(aWhere.x + p.x * c + p.z * s, aWhere.y + p.y, aWhere.z - p.x * s + p.z * c);
    vData = aData;
    vSeed = aLook.y;
    vMore = vec2(aMore.x, aMore.w);
    vModel = aPos;
    vLocal = local;
    vRel = placed(local);
    vNormal = uAxes * vec3(n.x * c + n.z * s, n.y, -n.x * s + n.z * c);
    // A fish is seen through the surface of the water, which is drawn as one with the ground: it is
    // drawn as far nearer the eye as it swims under the surface, and blended there.
    vec3 seen = vRel;
    if (uKind == 3) seen -= normalize(vRel) * min((aMore.w + 0.2 * aLook.x + 0.1) * 0.001 / max(abs(dot(normalize(vRel), uAxes[1])), 0.25), length(vRel) * 0.5);
    gl_Position = uViewProj * vec4(seen, 1.0);
    vec4 before = uViewProj * vec4(seen + placed(local - aMoved.xyz) - vRel, 1.0);
    vMotion = gl_Position.xy / gl_Position.w - before.xy / max(before.w, 1e-6);
})";
const char* kAnimalFs = R"(
in vec3 vLocal; in vec3 vRel; in vec3 vNormal; in vec3 vModel; in vec4 vData; in float vSeed; in vec2 vMore;
in vec2 vMotion;
flat in float vBeat;
uniform vec3 uCoatA, uCoatB, uGlow;
uniform float uGlows, uUnderwater, uCasting;
uniform int uKind;
uniform int uMotion;                 // 1: only the motion on the screen is drawn (drawAnimalsMotion())
out vec4 oCol;
void main() {
    if (uCasting > 0.5) { oCol = vec4(0.0); return; }   // drawn into the shadow maps: only its depth counts
    if (uMotion == 1) { oCol = vec4(vMotion, 0.0, 1.0); return; }
    int part = int(vData.x + 0.5);
    vec3 n = normalize(vNormal);
    if (!gl_FrontFacing) n = -n;
    vec3 view = normalize(-vRel);
    if ((part == 3 || part == 4) && dot(n, view) < 0.0) n = -n;
    float grain = rich(vModel * 7.0 + vSeed * 11.0);
    // Its coat: the main colour on its back, the other under it, with a pattern of its own.
    float belly = smoothstep(0.1, -0.5, vModel.y < 0.0 ? -1.0 : dot(normalize(vNormal), uAxesUp) - 0.3);
    float marks = smoothstep(0.55, 0.75, rich(vModel * vec3(3.0, 5.0, 3.0) + vSeed * 3.0));
    vec3 coat = mix(uCoatA, uCoatB, max(belly * 0.8, marks * 0.35)) * (0.82 + 0.36 * fract(vSeed * 17.3)) * (0.85 + 0.3 * grain);
    vec3 glow = vec3(0.0);
    float gloss = 0.04;
    if (part == 1 && vModel.y < 0.07 && (uKind == 0 || uKind == 1)) coat = vec3(0.06, 0.05, 0.04);   // hooves
    if (part == 2 && vData.w > 50.0) coat = vec3(0.55, 0.5, 0.42);                                     // horns
    if (part == 2 && uKind == 2 && vData.w > 0.5) coat = vec3(0.8, 0.6, 0.2);                           // a beak
    if (part == 5) {
        // A fish: dark back, silver sides, pale belly, a shimmer.
        coat = mix(uCoatA, uCoatB, smoothstep(0.3, -0.4, dot(normalize(vNormal), uAxesUp)));
        gloss = 0.35;
    }
    if (part == 6) { coat = uCoatB; glow = uGlow * uGlows * (0.4 + 2.0 * uNight) * (0.75 + 0.25 * sin(uTime * 2.0 + vModel.z * 9.0)); }
    float sun = cityShadow(vLocal);
    float grey = dot(uSky, vec3(0.3, 0.5, 0.2));
    float upward = 0.5 + 0.5 * dot(n, uAxesUp);
    vec3 ambient = skyAmbient(n, 1.0);
    vec3 col = coat * (uSunColor * sun * max(dot(n, uSunDir), 0.0) + ambient + 0.02);
    col += uSunColor * sun * pow(max(dot(n, normalize(uSunDir + view)), 0.0), 40.0) * gloss;
    float alpha = 1.0;
    if (uUnderwater > 0.5) {
        // Seen through the water: the deeper it swims, the more it takes the colour of the water and
        // the less of it shows; looked at along the surface, the water mirrors the sky and hides it, as
        // it does from far off.
        float below = vMore.y;
        float steep = abs(dot(view, uAxesUp));
        float clear = exp(-below / 1.8) * smoothstep(0.12, 0.45, steep) * (1.0 - smoothstep(35.0, 70.0, length(vRel) * 1000.0));
        vec3 water = vec3(0.05, 0.20, 0.22) * (0.25 + 0.75 * (1.0 - uNight));
        // The sun through the surface plays over its back, and its silver flank flashes as it turns.
        float flash = pow(max(dot(reflect(-uSunDir, n), view), 0.0), 6.0) * smoothstep(-0.2, 0.4, dot(normalize(vNormal), uAxesUp) + 0.3);
        col += coat * uSunColor * sun * flash * 0.6;
        col = mix(water, col, 0.6 + 0.35 * clear);
        alpha = (0.5 + 0.45 * clear) * vMore.x * smoothstep(0.05, 0.25, steep);
        // Its back darkens a little towards the edge of the body, as the water dims what it sees edge-on.
        alpha *= 0.75 + 0.25 * abs(dot(n, view));
    }
    float d = length(vRel);
    if (uKind == 2) {
        // A bird against the sky: further off, less of its colour and more of its dark outline; and as
        // its wings are too small there to be seen beating, they flicker instead, the pale underside
        // flashing as they rise and the dark back as they fall, so that a far flock twinkles as one.
        // (A bird spans hardly a pixel there, and the frames blend it with the sky round it: it is drawn
        // darker than its colour so that the flock still reads as dark against the sky.)
        float far = smoothstep(0.06, 0.3, d);
        col *= 1.0 - 0.78 * far;
        if (part == 3) col *= 1.0 + smoothstep(0.2, 0.45, d) * 0.5 * vBeat;
        d *= 0.25;
    }
    oCol = vec4(haze(col, d) + glow, alpha);
})";


// The sward: tufts of short blades standing on the slope of the ground under them, in the colour the
// ground is drawn with at their foot (read from the picture before the sward; a tuft whose foot is hidden
// by something nearer, such as the crest of a hill, is not drawn at all, for no colour of its own would
// match the ground round it). Near
// the eye they are a living grass round that colour: fresher or yellower in patches and blade by blade,
// with straw among them, dark at their feet, lighter to their tips, the sun showing through them; they
// ripple in the wind. Towards the edge of its reach the tufts shrink into the ground and take its colour
// exactly, so that the sward ends without a line.
const char* kSwardVs = R"(
layout(location=0) in vec3 aPos; layout(location=1) in vec3 aNormal;
layout(location=2) in vec4 aData;    // part, along, shade, sway
layout(location=3) in vec4 aWhere;   // x, height, z, heading
layout(location=4) in vec4 aLook;    // height of the blades, seed, normal of the ground x, z
layout(location=5) in float aDry;    // dryness
uniform vec2 uWind;
uniform vec2 uPictureSize;           // pixels
uniform float uRange;                // metres: the tufts are gone there
uniform sampler2D uGroundDepth;      // the depth of the picture before the sward (reversed: the nearer, the greater)
out vec3 vLocal; out vec3 vRel; out vec3 vNormal; out vec4 vData; out float vSeed;
flat out vec3 vGroundN; flat out vec3 vFoot; flat out vec2 vFootUv; flat out float vDry, vFootPixels;
void main() {
    float seed = aLook.y, t = uTime;
    // It shrinks into the ground organically towards the edge of its reach rather than ending on a line.
    vec3 footRel = placed(aWhere.xyz);
    float distM = length(footRel) * 1000.0;
    float fadeStart = uRange * (0.46 + 0.16 * fract(seed * 19.31));
    float fadeEnd = uRange * (0.84 + 0.16 * fract(seed * 37.73));
    float h = aLook.x * (1.0 - smoothstep(fadeStart, fadeEnd, distM));
    float c = cos(aWhere.w), sn = sin(aWhere.w);
    vec2 off = vec2(aPos.x * c + aPos.z * sn, -aPos.x * sn + aPos.z * c);
    vec3 ground = vec3(aLook.z, sqrt(max(1.0 - aLook.z * aLook.z - aLook.w * aLook.w, 0.05)), aLook.w);
    // The foot of each blade on the plane of the ground under the tuft.
    float foot = -(ground.x * off.x + ground.z * off.y) / ground.y;
    vec3 local = vec3(aWhere.x + off.x, aWhere.y + foot + aPos.y * h, aWhere.z + off.y);
    float along = aData.y;
    float wave = 0.55 + 0.45 * sin(t * 2.1 + local.x * 0.35 + local.z * 0.29 + seed * 2.0);
    float gust = 0.6 + 0.4 * sin(t * 0.31 + local.x * 0.02) * sin(t * 0.17 + local.z * 0.03);
    float sway = along * along * h * 0.35 * gust * wave;
    local.xz += uWind * sway + vec2(-uWind.y, uWind.x) * sway * 0.3 * sin(t * 0.9 + seed * 5.0 + aPos.z * 7.0);
    local.y -= sway * 0.2;
    vLocal = local;
    vRel = placed(local);
    // A soft normal, between the blade's and the ground's, so that the tuft is lit as one with the ground.
    vec3 bn = vec3(aNormal.x * c + aNormal.z * sn, aNormal.y, -aNormal.x * sn + aNormal.z * c);
    float far = smoothstep(6.0, 32.0, length(vRel) * 1000.0);
    vNormal = uAxes * normalize(mix(ground, bn, 0.3 * (1.0 - far)));
    vGroundN = uAxes * ground;
    vData = aData;
    vSeed = seed;
    vDry = aDry;
    // Where its foot is in the picture, and how many pixels the tuft spans.
    vFoot = aWhere.xyz + ground * 0.03;
    vec4 clip = uViewProj * vec4(footRel, 1.0);
    vFootUv = clip.w > 1e-6 ? clamp(clip.xy / clip.w * 0.5 + 0.5, 0.0, 1.0) : vec2(0.5, 0.0);
    vec4 top = uViewProj * vec4(placed(aWhere.xyz + ground * max(h, 0.05)), 1.0);
    vFootPixels = clip.w > 1e-6 && top.w > 1e-6 ? length(top.xy / top.w - clip.xy / clip.w) * 0.5 * uPictureSize.y : 64.0;
    // Where the picture holds something nearer than the foot (the crest of a hill hides it, or a rock),
    // the whole tuft is left out: depth times distance is the same everywhere.
    bool hidden = false;
    if (clip.w > 1e-6) {
        float scene = texelFetch(uGroundDepth, ivec2(vFootUv * (uPictureSize - 1.0) + 0.5), 0).r;
        float sceneW = scene > 0.0 ? clip.z / scene : 1e9;
        hidden = clip.w - sceneW > 0.5 * (0.0006 + 0.03 * clip.w);
    }
    gl_Position = h < 0.02 || hidden ? vec4(2.0, 2.0, 2.0, 1.0) : uViewProj * vec4(vRel, 1.0);
})";
const char* kSwardFs = R"(
layout(early_fragment_tests) in;
in vec3 vLocal; in vec3 vRel; in vec3 vNormal; in vec4 vData; in float vSeed;
flat in vec3 vGroundN; flat in vec3 vFoot; flat in vec2 vFootUv; flat in float vDry, vFootPixels;
uniform sampler2D uGround;           // the picture as it stood before the sward, with its mipmaps
uniform vec3 uGrassTone;             // the world's own grass
uniform float uStrange;              // 1 on a strange world, whose grass is of its own colour
out vec4 oCol;
float luma(vec3 c) { return dot(c, vec3(0.3, 0.55, 0.15)); }
float hash(float x) { return fract(sin(x) * 43758.5453); }
// The light of the sun and the sky on a surface facing n, the sun let through `sun`.
vec3 lightOn(vec3 n, float sun) {
    float grey = dot(uSky, vec3(0.3, 0.5, 0.2));
    float upward = 0.5 + 0.5 * dot(n, uAxesUp);
    vec3 ambient = skyAmbient(n, 1.0);
    return uSunColor * sun * max(dot(n, uSunDir) * 0.85 + 0.15, 0.0) + ambient + 0.02;
}
void main() {
    float u = clamp(vData.y, 0.0, 1.0), v = vData.z;
    float d = length(vRel) * 1000.0;
    vec3 n = normalize(vNormal);
    vec3 view = normalize(-vRel);
    float sun = cityShadow(vLocal), sunAtFoot = cityShadow(vFoot);
    vec3 groundLight = max(lightOn(normalize(vGroundN), sunAtFoot), vec3(0.03));
    // The ground at its foot as drawn there (lit, shaded and veiled), blurred over about the tuft's size.
    float lod = max(log2(vFootPixels * 0.5), 0.0);
    vec3 ground = textureLod(uGround, vFootUv, lod).rgb;
    // Near, the blades are a grass of their own round that colour; further off, all of it fades into the
    // ground's own colour.
    float far = smoothstep(20.0, 47.0, d);
    float lum = luma(ground);
    vec3 grass = mix(ground, uGrassTone * lum / max(luma(uGrassTone), 0.02), uStrange > 0.5 ? 0.5 : 0.3);
    grass = max(mix(vec3(luma(grass)), grass, 1.3), vec3(0.0));
    // Fresher and bluer, or yellower, in patches some metres across and blade by blade.
    float blade = hash(v * 91.7 + vSeed * 47.3), other = hash(v * 37.1 + vSeed * 13.9 + 0.5);
    float patchy = rich(vFoot * 0.19 + vec3(0.37, 0.0, 0.11));
    float warm = clamp(0.5 + 1.5 * (patchy - 0.5) + 0.6 * (blade - 0.5) + 0.4 * vDry, 0.0, 1.0);
    // (On a strange world, only lighter or darker in its own colour.)
    grass *= mix(mix(vec3(0.84, 1.07, 0.86), vec3(1.14, 1.0, 0.70), warm), vec3(0.85 + 0.3 * warm), uStrange);
    // Some blades turned to straw, more of them on dry ground; the whole tuft drier there.
    float straw = step(other, 0.06 + 0.45 * vDry);
    vec3 dried = uStrange > 0.5 ? mix(vec3(lum), grass, 0.5) * 1.2 : vec3(1.25, 1.05, 0.62) * lum;
    grass = mix(grass, dried, max(vDry * 0.6, straw * 0.9));
    grass *= mix(1.0, 1.15, straw);
    // Dark at the foot in the shade of the others, lighter to the tip; the less the blades show, the less so.
    float detail = 1.0 - smoothstep(6.0, 32.0, d);
    vec3 tip = mix(vec3(1.32, 1.38, 1.0), vec3(1.45, 1.38, 1.12), straw);
    vec3 shade = mix(vec3(mix(0.8, 0.45, detail)), tip, pow(u, 0.75)) * (0.86 + 0.28 * v) * (0.9 + 0.2 * fract(vSeed * 13.7));
    vec3 lit = lightOn(n, sun) / groundLight;
    vec3 col = grass * shade * clamp(lit, vec3(0.3), vec3(3.0));
    // The sun through the blades when it is behind them, warmer through straw.
    vec3 albedo = grass / groundLight;
    float behind = pow(max(dot(-view, uSunDir), 0.0), 3.0);
    col += albedo * mix(vec3(0.75, 1.0, 0.45), vec3(1.0, 0.85, 0.45), straw) * uSunColor * sun * (0.55 + 0.25 * detail) * u * u * behind;
    oCol = vec4(mix(col, ground, far), 1.0);
}
)";

void setColour(GLuint prog, const char* name, const float rgb[3]) { glUniform3f(glGetUniformLocation(prog, name), rgb[0], rgb[1], rgb[2]); }

}  // namespace

void WildLifeRenderer::upload(GLuint& vao, GLuint& vbo, GLuint& instances, const std::vector<Vertex>& vertices, int instanceVec4s) {
    glGenVertexArrays(1, &vao);
    glGenBuffers(1, &vbo);
    glGenBuffers(1, &instances);
    glBindVertexArray(vao);
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(vertices.size() * sizeof(Vertex)), vertices.data(), GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex), nullptr);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex), reinterpret_cast<void*>(3 * sizeof(float)));
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, sizeof(Vertex), reinterpret_cast<void*>(6 * sizeof(float)));
    glBindBuffer(GL_ARRAY_BUFFER, instances);
    for (int k = 0; k < instanceVec4s; ++k) {
        glEnableVertexAttribArray(GLuint(3 + k));
        glVertexAttribPointer(GLuint(3 + k), 4, GL_FLOAT, GL_FALSE, GLsizei(instanceVec4s * 4 * sizeof(float)), reinterpret_cast<void*>(size_t(k) * 4 * sizeof(float)));
        glVertexAttribDivisor(GLuint(3 + k), 1);
    }
    glBindVertexArray(0);
}

WildLifeRenderer::WildLifeRenderer() {
    const std::string pvs = std::string("#version 450 core\n") + kSitePlacementGlsl + kFarForestGlsl + "uniform float uTime;\n" + kPlantVs;
    const std::string pfs = std::string("#version 450 core\n") + kSiteLightingGlsl + kSunShadowGlsl + kCityShadowGlsl + kPlantFs;
    plantProgram_ = makeProgram("wild plants", pvs.c_str(), pfs.c_str());
    const std::string avs = std::string("#version 450 core\n") + kSitePlacementGlsl + kAnimalVs;
    const std::string afs = std::string("#version 450 core\n") + kSiteLightingGlsl + kSunShadowGlsl + kCityShadowGlsl + kAnimalFs;
    animalProgram_ = makeProgram("wild animals", avs.c_str(), afs.c_str());
    noise_ = makeNoiseTexture3D();

    auto append = [](std::vector<Vertex>& all, const std::vector<WildVertex>& mesh, Mesh& at) {
        at.first = GLint(all.size());
        at.count = GLsizei(mesh.size());
        for (const WildVertex& v : mesh) all.push_back({v.px, v.py, v.pz, v.nx, v.ny, v.nz, v.part, v.a, v.b, v.c});
    };
    std::vector<Vertex> all;
    for (int s = 0; s < kSpeciesCount; ++s) {
        farMesh_[s] = plantHasFarMesh(Species(s));
        for (int lod = 0; lod < kPlantLods; ++lod) {
            float radius = 1;
            const std::vector<WildVertex> mesh = plantMesh(Species(s), lod, radius);
            append(all, mesh, plants_[s][lod]);
            plants_[s][lod].radius = std::max(radius, 0.1f);
        }
    }
    upload(plantVao_, plantVbo_, plantInstances_, all, 2);
    // The same meshes, with the far forest's trees: 16 floats each.
    glGenVertexArrays(1, &plantFarVao_);
    glGenBuffers(1, &plantFarInstances_);
    glBindVertexArray(plantFarVao_);
    glBindBuffer(GL_ARRAY_BUFFER, plantVbo_);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex), nullptr);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex), reinterpret_cast<void*>(3 * sizeof(float)));
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, sizeof(Vertex), reinterpret_cast<void*>(6 * sizeof(float)));
    glBindBuffer(GL_ARRAY_BUFFER, plantFarInstances_);
    for (GLuint k = 0; k < 4; ++k) {
        glEnableVertexAttribArray(3 + k);
        glVertexAttribPointer(3 + k, 4, GL_FLOAT, GL_FALSE, 16 * sizeof(float), reinterpret_cast<void*>(size_t(k) * 4 * sizeof(float)));
        glVertexAttribDivisor(3 + k, 1);
    }
    glBindVertexArray(0);
    all.clear();
    for (int k = 0; k < kCreatureCount; ++k)
        for (int lod = 0; lod < kLods; ++lod) {
            float radius = 1;
            const std::vector<WildVertex> mesh = animalMesh(Creature(k), lod, radius);
            append(all, mesh, animals_[k][lod]);
            animals_[k][lod].radius = std::max(radius, 0.1f);
        }
    upload(animalVao_, animalVbo_, animalInstances_, all, 4);
    all.clear();
    for (int lod = 0; lod < kSwardLods; ++lod) append(all, swardMesh(lod), sward_[lod]);
    upload(swardVao_, swardVbo_, swardInstances_, all, 3);
    // A tuft is two vec4 and its dryness.
    glBindVertexArray(swardVao_);
    glBindBuffer(GL_ARRAY_BUFFER, swardInstances_);
    for (GLuint k = 0; k < 3; ++k)
        glVertexAttribPointer(3 + k, k < 2 ? 4 : 1, GL_FLOAT, GL_FALSE, sizeof(WildTuft), reinterpret_cast<void*>(size_t(k) * 4 * sizeof(float)));
    glBindVertexArray(0);
    const std::string svs = std::string("#version 450 core\n") + kSitePlacementGlsl + "uniform float uTime;\n" + kSwardVs;
    const std::string sfs = std::string("#version 450 core\n") + kSiteLightingGlsl + kSunShadowGlsl + kCityShadowGlsl + kSwardFs;
    swardProgram_ = makeProgram("sward", svs.c_str(), sfs.c_str());
    glGenBuffers(1, &swardCommands_);
}

WildLifeRenderer::~WildLifeRenderer() {
    GLuint buffers[] = {plantVbo_, plantInstances_, animalVbo_, animalInstances_, swardVbo_, swardInstances_, swardCommands_, plantFarInstances_};
    glDeleteBuffers(8, buffers);
    glDeleteFramebuffers(1, &groundFbo_);
    glDeleteTextures(1, &groundCopy_);
    glDeleteTextures(1, &groundDepth_);
    GLuint arrays[] = {plantVao_, animalVao_, swardVao_, plantFarVao_};
    glDeleteVertexArrays(4, arrays);
    glDeleteProgram(swardProgram_);
    glDeleteTextures(1, &noise_);
    glDeleteProgram(plantProgram_);
    glDeleteProgram(animalProgram_);
}

void WildLifeRenderer::setLook(const FloraLook& look, uint64_t planetSeed, PlanetType type) {
    look_ = look;
    // The coats of the animals of this world: earthy for the herds, a little different on each world.
    Rng rng(hashCombine(planetSeed, 0x434F4154ull));
    auto set = [&](Creature c, float r, float g, float b, float r2, float g2, float b2) {
        const float k = float(rng.range(0.8, 1.2)), j = float(rng.range(-0.04, 0.04));
        float* a = coat_[int(c)][0];
        float* d = coat_[int(c)][1];
        a[0] = r * k + j; a[1] = g * k; a[2] = b * k - j;
        d[0] = r2; d[1] = g2; d[2] = b2;
    };
    set(Creature::Grazer, 0.34f, 0.22f, 0.12f, 0.70f, 0.62f, 0.50f);
    if (rng.uniform() < 0.3) set(Creature::Grazer, 0.12f, 0.11f, 0.10f, 0.80f, 0.78f, 0.74f);   // dark and pied
    set(Creature::Strider, 0.55f, 0.42f, 0.27f, 0.78f, 0.70f, 0.56f);
    if (type == PlanetType::Desert) set(Creature::Strider, 0.62f, 0.48f, 0.30f, 0.82f, 0.74f, 0.60f);
    set(Creature::Bird, 0.13f, 0.12f, 0.12f, 0.34f, 0.32f, 0.29f);
    set(Creature::Fish, 0.38f, 0.46f, 0.47f, 0.90f, 0.90f, 0.86f);
    for (int i = 0; i < 3; ++i) {
        coat_[int(Creature::Crawler)][0][i] = look.alienBody[i];
        coat_[int(Creature::Crawler)][1][i] = look.alienTip[i] * 0.8f;
        coat_[int(Creature::Floater)][0][i] = look.alienBody[i] * 0.8f + 0.1f;
        coat_[int(Creature::Floater)][1][i] = look.alienTip[i];
    }
}

void WildLifeRenderer::usePlants(const SiteView& view, const WildFarReach* reach) {
    setSiteCommon(plantProgram_, view, noise_);
    setFarReach(plantProgram_, reach);
    glUniform2f(glGetUniformLocation(plantProgram_, "uFarMesh"), float(kFarMeshM[0]), float(kFarMeshM[1]));
    glUniform2f(glGetUniformLocation(plantProgram_, "uWind"), float(std::sin(kWindHeading)), float(std::cos(kWindHeading)));
    setColour(plantProgram_, "uLeaf", look_.leaf);
    setColour(plantProgram_, "uNeedle", look_.needle);
    setColour(plantProgram_, "uDryLeaf", look_.dryLeaf);
    setColour(plantProgram_, "uGrass", look_.grass);
    setColour(plantProgram_, "uBark", look_.bark);
    setColour(plantProgram_, "uAlienBody", look_.alienBody);
    setColour(plantProgram_, "uAlienTip", look_.alienTip);
    setColour(plantProgram_, "uGlow", look_.glow);
    glUniform3fv(glGetUniformLocation(plantProgram_, "uBloom"), 3, &look_.bloom[0][0]);
    setFloat(plantProgram_, "uGlows", look_.glows ? 1.0 : 0.0);
    setFloat(plantProgram_, "uCasting", sunShadowState().drawing ? 1.0 : 0.0);
    glDisable(GL_CULL_FACE);
}

void WildLifeRenderer::drawPlants(const SiteView& view, const std::vector<WildPlant>& plants) {
    plantsDrawn_ = 0;
    if (plants.empty()) return;
    const ViewFrustum frustum(view.viewProj);
    // Each plant at the level of detail its distance asks for, measured in its own size; the ground
    // cover thins out to nothing at the edge of its reach rather than vanishing at once; a tree with a
    // far mesh turns into it by a dither from some hundreds of metres.
    std::vector<float> lists[kSpeciesCount][kPlantLods];
    for (const WildPlant& p : plants) {
        const int s = int(p.species);
        if (s <= 0 || s >= kSpeciesCount || plants_[s][0].count == 0) continue;
        const double radiusM = plants_[s][0].radius * p.sizeM;
        const dvec3 rel = siteRelativeKm(view, p.atM + dvec3(0, radiusM * 0.5, 0));
        const double d = length(rel) * 1000.0;
        if (!frustum.sees(rel, radiusM / 1000.0)) continue;
        const bool cover = p.species == Species::Grass || p.species == Species::DryGrass || p.species == Species::Flowers || p.species == Species::AlienGrass ||
                           p.species == Species::Reeds || p.species == Species::Fern || (p.sizeM < 1.0f && p.species == Species::Glowcap);
        double size = p.sizeM;
        if (cover) {
            const double jitter = 0.86 + 0.22 * p.seed;
            const double reach = (p.species == Species::Fern ? 118.0
                                : p.species == Species::Grass ? 105.0
                                : p.species == Species::Reeds ? 95.0
                                : p.species == Species::Flowers ? 72.0 : 76.0) * jitter;
            if (d > reach) continue;
            const double fadeFrom = p.species == Species::Grass ? reach * 0.64 : reach * 0.68;
            size *= smoothstep(reach, fadeFrom, d);   // shrinks away gently towards the edge
            if (size < 0.05) continue;
        }
        // A conifer keeps its fine, dense crown out further than the other trees (a sparse whorl reads
        // as a thin crown once the tree is a few tens of metres off).
        const int lod = d / std::max(radiusM, 0.5) < ((cover || p.species == Species::Conifer) ? 12.0 : 4.5) ? 0 : 1;
        if (d > kFarthestPlantM || p.shown <= 0.0f) continue;
        const float turned = farMesh_[s] && !sunShadowState().drawing ? float(smoothstep(kFarMeshM[0], kFarMeshM[1], length(siteRelativeKm(view, p.atM)) * 1000.0)) : 0.0f;
        const float q[8] = {float(p.atM.x), float(p.atM.y), float(p.atM.z), p.heading, float(size), p.seed, p.shown, turned};
        if (turned < 1.0f) lists[s][lod].insert(lists[s][lod].end(), q, q + 8);
        if (turned > 0.0f) lists[s][2].insert(lists[s][2].end(), q, q + 8);
        ++plantsDrawn_;
    }
    usePlants(view, nullptr);
    glBindVertexArray(plantVao_);
    glBindBuffer(GL_ARRAY_BUFFER, plantInstances_);
    for (int s = 0; s < kSpeciesCount; ++s)
        for (int lod = 0; lod < kPlantLods; ++lod) {
            const std::vector<float>& list = lists[s][lod];
            if (list.empty()) continue;
            setFloat(plantProgram_, "uLodSide", lod == 2 ? 1.0 : 0.0);
            glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(list.size() * sizeof(float)), list.data(), GL_STREAM_DRAW);
            glDrawArraysInstanced(GL_TRIANGLES, plants_[s][lod].first, plants_[s][lod].count, GLsizei(list.size() / 8));
        }
    glBindVertexArray(0);
}

std::vector<float> WildLifeRenderer::farRadii() const {
    std::vector<float> radii(kSpeciesCount, 0.0f);
    for (int s = 0; s < kSpeciesCount; ++s) radii[size_t(s)] = plants_[s][0].count > 0 ? plants_[s][0].radius : 0.0f;
    return radii;
}

FarForestBuffer WildLifeRenderer::prepareFarPlants(const std::vector<float>& radii, const std::vector<WildFarPlant>& plants) {
    // By species, in patches; the patches near where the view is fixed first: those alone may come near
    // enough to the eye to be drawn with their finer mesh.
    std::vector<float> each[kSpeciesCount];
    double tallM[kSpeciesCount] = {};
    for (const WildFarPlant& f : plants) {
        const WildPlant& p = f.plant;
        const int s = int(p.species);
        if (s <= 0 || s >= kSpeciesCount || size_t(s) >= radii.size() || radii[size_t(s)] <= 0.0f) continue;
        each[s].insert(each[s].end(), {float(p.atM.x), float(p.atM.y), float(p.atM.z), p.heading, p.sizeM, p.seed, p.shown, 0.0f});
        each[s].insert(each[s].end(), std::begin(f.drawnM), std::end(f.drawnM));
        tallM[s] = std::max(tallM[s], double(radii[size_t(s)] * p.sizeM));
    }
    FarForestBuffer out;
    out.groups.resize(kSpeciesCount);
    for (int s = 0; s < kSpeciesCount; ++s) out.groups[size_t(s)] = binFarTrees(each[s], out.all, kFarMeshM[1] + kWildFarAnchorM, tallM[s] + 60.0);
    return out;
}

void WildLifeRenderer::setFarPlants(const std::vector<WildFarPlant>& plants) {
    const FarForestBuffer buffer = prepareFarPlants(farRadii(), plants);
    for (int s = 0; s < kSpeciesCount; ++s) farPatches_[s] = std::move(buffer.groups[size_t(s)]);
    glBindBuffer(GL_ARRAY_BUFFER, plantFarInstances_);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(buffer.all.size() * sizeof(float)), buffer.all.empty() ? nullptr : buffer.all.data(), GL_STATIC_DRAW);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
}

void WildLifeRenderer::drawFarPlants(const SiteView& view, const WildFarReach& reach) {
    bool any = false;
    for (int s = 0; s < kSpeciesCount; ++s) any = any || !farPatches_[s].empty();
    if (!any) return;
    usePlants(view, &reach);
    glBindVertexArray(plantFarVao_);
    const ViewFrustum frustum(view.viewProj);
    std::vector<std::pair<int, int>> runs;
    auto draw = [&](const Mesh& mesh) {
        for (const auto& [first, count] : runs) glDrawArraysInstancedBaseInstance(GL_TRIANGLES, mesh.first, mesh.count, count, GLuint(first));
    };
    for (int s = 0; s < kSpeciesCount; ++s) {
        if (farPatches_[s].empty()) continue;
        // The finer mesh for the nearer ones, the far mesh for all in sight; each leaves the other's pixels.
        if (!farMesh_[s]) {
            glUniform2f(glGetUniformLocation(plantProgram_, "uFarMesh"), 1e9f, 2e9f);
            setFloat(plantProgram_, "uLodSide", 0.0);
            farRuns(farPatches_[s], view, frustum, false, runs);
            draw(plants_[s][1]);
            glUniform2f(glGetUniformLocation(plantProgram_, "uFarMesh"), float(kFarMeshM[0]), float(kFarMeshM[1]));
            continue;
        }
        setFloat(plantProgram_, "uLodSide", 0.0);
        farRuns(farPatches_[s], view, frustum, true, runs);
        draw(plants_[s][1]);
        setFloat(plantProgram_, "uLodSide", 1.0);
        farRuns(farPatches_[s], view, frustum, false, runs);
        draw(plants_[s][2]);
    }
    glBindVertexArray(0);
}

void WildLifeRenderer::drawAnimals(const SiteView& view, const std::vector<WildAnimal>& animals) {
    animalsDrawn_ = 0;
    if (animals.empty()) return;
    const ViewFrustum frustum(view.viewProj);
    std::vector<float> lists[kCreatureCount][kLods];
    // The angle a pixel spans, from the projection and the height of the viewport.
    GLint viewport[4] = {0, 0, 1, 1};
    glGetIntegerv(GL_VIEWPORT, viewport);
    const float* m = view.viewProj.m;
    const double row1 = std::sqrt(double(m[1]) * m[1] + double(m[5]) * m[5] + double(m[9]) * m[9]);
    const double row3 = std::sqrt(double(m[3]) * m[3] + double(m[7]) * m[7] + double(m[11]) * m[11]);
    const double pixel = 2.0 * row3 / std::max(row1 * double(std::max(viewport[3], 1)), 1e-9);
    for (const WildAnimal& a : animals) {
        const int k = int(a.kind);
        if (k < 0 || k >= kCreatureCount) continue;
        double radiusM = animals_[k][0].radius * a.sizeM;
        const dvec3 rel = siteRelativeKm(view, a.atM);
        const double d = length(rel) * 1000.0;
        // What flies is drawn no smaller than a few pixels across, so that a flock far off still reads as
        // birds rather than as specks; the nearer ones keep their size.
        float size = a.sizeM;
        if (a.kind == Creature::Bird || a.kind == Creature::Floater) {
            const double grow = std::clamp(kMinWingPixels * pixel * d / (2.0 * radiusM), 1.0, 5.0);
            size *= float(grow);
            radiusM *= grow;
        }
        // Past some hundreds of times its size an animal is less than a pixel.
        if (d > radiusM * 450.0 || !frustum.sees(rel, radiusM / 1000.0)) continue;
        // A fish where the water is too shallow to hold it is not drawn.
        if (a.kind == Creature::Fish && a.shown < 0.02f) continue;
        const int lod = d < radiusM * 40.0 ? 0 : 1;
        const float graze = a.kind == Creature::Fish ? a.shown : a.graze;   // a fish does not graze: how much of it shows
        lists[k][lod].insert(lists[k][lod].end(), {float(a.atM.x), float(a.atM.y), float(a.atM.z), a.heading, size, a.seed, a.gait, a.pace, graze,
                                                   a.alarm, a.pitch, a.belowM, float(a.movedM.x), float(a.movedM.y), float(a.movedM.z), 0.0f});
        ++animalsDrawn_;
    }
    setSiteCommon(animalProgram_, view, noise_);
    setColour(animalProgram_, "uGlow", look_.glow);
    setFloat(animalProgram_, "uGlows", look_.glows ? 1.0 : 0.0);
    setFloat(animalProgram_, "uCasting", sunShadowState().drawing ? 1.0 : 0.0);
    glDisable(GL_CULL_FACE);
    glBindVertexArray(animalVao_);
    glBindBuffer(GL_ARRAY_BUFFER, animalInstances_);
    for (int k = 0; k < kCreatureCount; ++k) {
        setInt(animalProgram_, "uKind", k);
        setColour(animalProgram_, "uCoatA", coat_[k][0]);
        setColour(animalProgram_, "uCoatB", coat_[k][1]);
        const bool fish = k == int(Creature::Fish);
        setFloat(animalProgram_, "uUnderwater", fish ? 1.0 : 0.0);
        if (fish) {
            glEnable(GL_BLEND);
            glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        }
        for (int lod = 0; lod < kLods; ++lod) {
            const std::vector<float>& list = lists[k][lod];
            if (list.empty()) continue;
            glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(list.size() * sizeof(float)), list.data(), GL_STREAM_DRAW);
            glDrawArraysInstanced(GL_TRIANGLES, animals_[k][lod].first, animals_[k][lod].count, GLsizei(list.size() / kAnimalFloats));
        }
        if (fish) glDisable(GL_BLEND);
    }
    glBindVertexArray(0);
    if (!sunShadowState().drawing) {
        for (int k = 0; k < kCreatureCount; ++k)
            for (int lod = 0; lod < kLods; ++lod) motionLists_[k][lod].swap(lists[k][lod]);
        motionView_ = view;
        motionReady_ = animalsDrawn_ > 0;
    }
}

void WildLifeRenderer::drawAnimalsMotion() {
    if (!motionReady_) return;
    motionReady_ = false;
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    setSiteCommon(animalProgram_, motionView_, noise_);
    setFloat(animalProgram_, "uCasting", 0.0);
    setInt(animalProgram_, "uMotion", 1);
    glBindVertexArray(animalVao_);
    glBindBuffer(GL_ARRAY_BUFFER, animalInstances_);
    for (int k = 0; k < kCreatureCount; ++k) {
        setInt(animalProgram_, "uKind", k);
        for (int lod = 0; lod < kLods; ++lod) {
            const std::vector<float>& list = motionLists_[k][lod];
            if (list.empty()) continue;
            glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(list.size() * sizeof(float)), list.data(), GL_STREAM_DRAW);
            glDrawArraysInstanced(GL_TRIANGLES, animals_[k][lod].first, animals_[k][lod].count, GLsizei(list.size() / kAnimalFloats));
        }
    }
    setInt(animalProgram_, "uMotion", 0);
    glBindVertexArray(0);
}

void WildLifeRenderer::setSward(const std::vector<WildTuft>& tufts, std::vector<WildSwardPatch> patches) {
    swardPatches_ = std::move(patches);
    glBindBuffer(GL_ARRAY_BUFFER, swardInstances_);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(tufts.size() * sizeof(WildTuft)), tufts.data(), GL_STATIC_DRAW);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
}

void WildLifeRenderer::drawSward(const SiteView& view) {
    tuftsDrawn_ = 0;
    if (swardPatches_.empty() || sunShadowState().drawing) return;   // too low to cast a shadow worth its cost
    // Each patch in sight at the level of detail its nearest tufts ask for, all in one call.
    struct Command {
        GLuint count, instances, first, baseInstance;
    };
    std::vector<Command> commands;
    commands.reserve(swardPatches_.size());
    const ViewFrustum frustum(view.viewProj);
    for (const WildSwardPatch& p : swardPatches_) {
        const double d = std::max(length(p.middleM - view.cameraM) - p.radiusM, 0.0);
        if (d > Sward::kRangeM || p.count == 0 || !frustum.sees(siteRelativeKm(view, p.middleM), (p.radiusM + 0.5) / 1000.0)) continue;
        const int lod = d < 8.0 ? 0 : d < 19.0 ? 1 : 2;
        commands.push_back({GLuint(sward_[lod].count), GLuint(p.count), GLuint(sward_[lod].first), GLuint(p.first)});
        tuftsDrawn_ += p.count;
    }
    if (commands.empty()) return;

    // The picture as it stands, ground and all, copied with its mipmaps for the tufts to take its colour.
    GLint viewport[4] = {0, 0, 1, 1}, drawn = 0, read = 0;
    glGetIntegerv(GL_VIEWPORT, viewport);
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &drawn);
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &read);
    const int w = std::max(viewport[2], 1), h = std::max(viewport[3], 1);
    if (w != groundW_ || h != groundH_) {
        glDeleteTextures(1, &groundCopy_);
        glGenTextures(1, &groundCopy_);
        glBindTexture(GL_TEXTURE_2D, groundCopy_);
        const int levels = 1 + int(std::floor(std::log2(double(std::max(w, h)))));
        glTexStorage2D(GL_TEXTURE_2D, levels, GL_RGBA16F, w, h);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glDeleteTextures(1, &groundDepth_);
        glGenTextures(1, &groundDepth_);
        glBindTexture(GL_TEXTURE_2D, groundDepth_);
        glTexStorage2D(GL_TEXTURE_2D, 1, GL_DEPTH_COMPONENT32F, w, h);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        if (!groundFbo_) glGenFramebuffers(1, &groundFbo_);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, groundFbo_);
        glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, groundCopy_, 0);
        glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, groundDepth_, 0);
        groundW_ = w;
        groundH_ = h;
    }
    const GLboolean scissor = glIsEnabled(GL_SCISSOR_TEST);
    if (scissor) glDisable(GL_SCISSOR_TEST);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, GLuint(drawn));
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, groundFbo_);
    glBlitFramebuffer(viewport[0], viewport[1], viewport[0] + w, viewport[1] + h, 0, 0, w, h, GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT, GL_NEAREST);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, GLuint(drawn));
    glBindFramebuffer(GL_READ_FRAMEBUFFER, GLuint(read));
    if (scissor) glEnable(GL_SCISSOR_TEST);
    glBindTexture(GL_TEXTURE_2D, groundCopy_);
    glGenerateMipmap(GL_TEXTURE_2D);

    setSiteCommon(swardProgram_, view, noise_);
    glUniform2f(glGetUniformLocation(swardProgram_, "uWind"), float(std::sin(kWindHeading)), float(std::cos(kWindHeading)));
    glUniform2f(glGetUniformLocation(swardProgram_, "uPictureSize"), float(w), float(h));
    setFloat(swardProgram_, "uRange", Sward::kRangeM);
    setColour(swardProgram_, "uGrassTone", look_.grass);
    setFloat(swardProgram_, "uStrange", look_.alien > 0 ? 1.0 : 0.0);
    const GLint unit = 7;
    glActiveTexture(GL_TEXTURE0 + unit + 1);
    glBindTexture(GL_TEXTURE_2D, groundDepth_);
    setInt(swardProgram_, "uGroundDepth", unit + 1);
    glActiveTexture(GL_TEXTURE0 + unit);
    glBindTexture(GL_TEXTURE_2D, groundCopy_);
    setInt(swardProgram_, "uGround", unit);
    glDisable(GL_CULL_FACE);
    glBindVertexArray(swardVao_);
    glBindBuffer(GL_DRAW_INDIRECT_BUFFER, swardCommands_);
    glBufferData(GL_DRAW_INDIRECT_BUFFER, GLsizeiptr(commands.size() * sizeof(Command)), commands.data(), GL_STREAM_DRAW);
    glMultiDrawArraysIndirect(GL_TRIANGLES, nullptr, GLsizei(commands.size()), 0);
    glBindBuffer(GL_DRAW_INDIRECT_BUFFER, 0);
    glBindVertexArray(0);
    glBindTexture(GL_TEXTURE_2D, 0);
    glActiveTexture(GL_TEXTURE0 + unit + 1);
    glBindTexture(GL_TEXTURE_2D, 0);
    glActiveTexture(GL_TEXTURE0);
}

}  // namespace wx
