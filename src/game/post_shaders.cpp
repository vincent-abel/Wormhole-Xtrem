#include "game/post_shaders.h"

namespace wx {

const char* const kBlitVs = R"(#version 450 core
out vec2 vUv;
void main() {
    vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));
    vUv = p;
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
})";
// Copies a picture as it is, into every sample of a multisampled target.
const char* const kCopyFs = R"(#version 450 core
uniform sampler2D uSrc;
out vec4 oCol;
void main() { oCol = texelFetch(uSrc, ivec2(gl_FragCoord.xy), 0); })";
const char* const kTonemapFs = R"(#version 450 core
in vec2 vUv;
uniform sampler2D uHdr;
uniform sampler3D uNoise;
uniform int uPortalMode;   // 0: normal space. 1: a window on hyperspace opens ahead (the tunnel shows inside
                           // its circle). 2: a window on normal space opens at the end of the tunnel.
uniform float uPortal;     // radius of that window, in screen heights; 3 or more covers the screen
uniform float uStretch;    // 0..1, how far the stars are drawn out towards the window
uniform float uBurst;      // 0..1, the blue-white glare when the ship crosses the window
uniform float uFlash;      // 0..1, the white flash of a wormhole
uniform float uGate;      // 1 in the tunnel between two gates
uniform float uRush;      // how far that tunnel has been run through
uniform vec2 uBend;        // where its far end has swung to, away from the suns met
uniform int uPathCount;    // the real stars of the way now in sight
uniform vec4 uPathAt[32];  // each: where it is round the tunnel (xy), its size (z), its brightness (w)
uniform vec3 uPathTint[32];
uniform vec4 uBand;        // the galactic plane seen from the tunnel: its normal across the view (xy) and along it (z), and how far below or above the way lies the disk (w)
uniform float uCrowd;      // 0..1, how few stars there are round the way .. how many
uniform sampler2D uHeld;   // the last picture before stepping into a gate's surface
uniform float uHold;       // 0..1, how much of it is still seen
uniform float uHeldZoom;   // how far it has been run into
uniform float uTime, uAspect;
uniform sampler2D uBloom;  // the glow of bright lights
uniform float uBloomGain;
uniform float uFilm;       // 0 in space .. 1 near the ground of a world: how much of the filmic curve is used
uniform float uFilmExposure;
uniform float uDither;     // 1: break the smooth gradients (a black hole's disc) into noise finer than a step of 8 bits
out vec4 oCol;
float hash21(vec2 p) { return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453); }
// The stars seen through the walls of a gate's tunnel: they come out of the far end and stream past,
// in three layers at different speeds. `angle` and `depth` are polar coordinates round the tunnel;
// a star keeps its place in `q` while `flow` grows, so its depth falls and it comes towards the
// traveller, like the clouds of the walls. `crowd` is how many there are, from the real density of
// stars round the way.
vec3 passingStars(float angle, float depth, float flow, float crowd) {
    float keep = 0.88 - 0.36 * crowd;   // a cell holds a star when its hash is above this
    vec3 sum = vec3(0.0);
    for (int layer = 0; layer < 3; ++layer) {
        float n = 26.0 + 18.0 * float(layer);
        vec2 q = vec2(angle / 6.2831853 * n, log(depth + 1.0) * (5.0 + 2.0 * float(layer)) + flow * (0.9 + 0.5 * float(layer)));
        vec2 cell = floor(q), f = fract(q) - 0.5;
        float h = hash21(cell + float(layer) * 17.0);
        if (h > keep) {
            vec2 at = vec2(hash21(cell + 3.1) - 0.5, hash21(cell + 7.7) - 0.5) * 0.6;
            vec2 off = f - at;
            // Drawn out along the flight, and faded out before the edge of its cell so it is not cut.
            float streak = exp(-(off.x * off.x * 240.0 + off.y * off.y * 16.0)) * (1.0 - smoothstep(0.30, 0.5, abs(f.y))) * (1.0 - smoothstep(0.35, 0.5, abs(f.x)));
            vec3 tint = mix(vec3(1.0, 0.82, 0.62), vec3(0.70, 0.85, 1.0), hash21(cell + 11.0));
            sum += tint * streak * (h - keep) / (1.0 - keep) * 1.8;
        }
    }
    return sum;
}
// The filmic curve near the ground: Stephen Hill's fit of the ACES transforms, shadows darker and
// highlights rolling off, then a touch more saturation. Space keeps its plain exponential curve.
vec3 filmic(vec3 c) {
    const mat3 toAces = mat3(0.59719, 0.07600, 0.02840, 0.35458, 0.90834, 0.13383, 0.04823, 0.01566, 0.83777);
    const mat3 fromAces = mat3(1.60475, -0.10208, -0.00327, -0.53108, 1.10813, -0.07276, -0.07367, -0.00605, 1.07602);
    vec3 v = toAces * (c * uFilmExposure);
    v = (v * (v + 0.0245786) - 0.000090537) / (v * (0.983729 * v + 0.4329510) + 0.238081);
    v = clamp(fromAces * v, 0.0, 1.0);
    // A light grade over the curve: the shadows a little cool and the highlights a little warm, so the
    // picture has the colour of a photograph and not of a scan.
    float grey = dot(v, vec3(0.2126, 0.7152, 0.0722));
    v = mix(v, v * vec3(0.94, 0.98, 1.10), (1.0 - grey) * (1.0 - grey) * 0.5);
    v = mix(v, v * vec3(1.06, 1.00, 0.90), grey * grey * 0.4);
    return clamp(mix(vec3(grey), v, 1.08), 0.0, 1.0);
}
void main() {
    vec2 d = (vUv - 0.5) * vec2(uAspect, 1.0);
    float r = length(d) + 1e-4;
    // Normal space. When the ship lunges at the window, or has just dropped out of one, every light is
    // drawn out into a streak that points at the middle of the screen.
    vec3 c = vec3(0.0);
    if (uStretch > 0.001) {
        float reach = uStretch * 0.45 * smoothstep(0.0, 0.5, r);
        for (int i = 0; i < 12; ++i) c += texture(uHdr, 0.5 + (vUv - 0.5) * (1.0 - reach * float(i) / 11.0)).rgb;
        c *= (1.0 + 0.9 * uStretch) / 12.0;
    } else {
        c = texture(uHdr, vUv).rgb;
    }
    if (uBloomGain > 0.0) c += texture(uBloom, vUv).rgb * uBloomGain;
    // A stray NaN from the scene would stay black even under the tunnel, where mixing cannot hide it.
    if (any(isnan(c)) || any(isinf(c))) c = vec3(0.0);
    c = uFilm > 0.0 ? mix(1.0 - exp(-c * 1.15), filmic(c), uFilm) : 1.0 - exp(-c * 1.15);
    if (uPortalMode != 0) {
        // Hyperspace is a tunnel of blue cloud that the ship flies along: its walls come out of the
        // bright mouth far ahead, grow and sweep past the ship, twisting slowly.
        // A gate's tunnel winds between the stars: its far end swings away from each sun met on the
        // way as it nears, the more so the deeper, so that the way ahead bends round it.
        vec2 dw = d - uGate * uBend * (1.0 - smoothstep(0.0, 0.9, r));
        float rw = length(dw) + 1e-4;
        float angle = atan(dw.y, dw.x);
        float depth = 0.30 / rw;
        float flow = uTime + uRush;
        float twist = angle + depth * 0.22 + flow * 0.12;
        vec3 p1 = vec3(cos(twist) * 0.9, sin(twist) * 0.9, depth * 0.55 + flow * 1.5);
        vec3 p2 = vec3(cos(twist * 2.0) * 0.7 + 3.1, sin(twist * 2.0) * 0.7, depth * 1.6 + flow * 2.8);
        vec3 p3 = vec3(cos(angle * 3.0) * 1.6, sin(angle * 3.0) * 1.6, depth * 0.12 + flow * 0.8);
        float clouds = texture(uNoise, p1).r * 0.62 + texture(uNoise, p2).r * 0.38;
        float billow = smoothstep(0.36, 0.72, clouds);
        float filaments = pow(smoothstep(0.52, 0.80, texture(uNoise, p3).r), 2.0);
        vec3 tunnel = mix(vec3(0.01, 0.03, 0.16), vec3(0.10, 0.36, 0.95), billow);
        tunnel += vec3(0.45, 0.75, 1.0) * billow * billow * 0.35;
        tunnel += vec3(0.65, 0.88, 1.0) * filaments * (0.14 + 0.55 * uGate);
        tunnel = mix(tunnel, tunnel.grb * vec3(0.9, 1.25, 1.1) + vec3(0.02, 0.10, 0.16), uGate * 0.55);      // a gate's tunnel is paler and greener
        tunnel *= 0.30 + 0.95 * smoothstep(0.0, 0.55, rw);          // the walls nearest the ship are brightest
        tunnel += vec3(0.75, 0.90, 1.0) * exp(-rw * rw * 55.0) * 1.3;  // the mouth of the tunnel
        if (uGate > 0.5) {
            // Its walls are hardly more than a veil: through them space rushes past, the galaxy's band
            // of light across the sky where its plane truly lies, its stars streaming by, and the real
            // suns that lie near the way, each going by on its own side, on the outside of the bend.
            vec3 space = vec3(0.001, 0.002, 0.006) + vec3(0.008, 0.006, 0.016) * texture(uNoise, vec3(dw * 0.7, uRush * 0.01)).r;
            float off = (dot(dw, uBand.xy) + uBand.z) * inversesqrt(1.0 + dot(dw, dw)) + uBand.w;   // the sine of the height above the plane
            float dust = texture(uNoise, vec3(angle * 0.6, log(depth + 1.0) * 1.3 + flow * 0.35, 0.3)).r;
            space += vec3(0.090, 0.075, 0.056) * exp(-off * off * 20.0) * (0.25 + 1.1 * smoothstep(0.40, 0.70, dust)) * smoothstep(0.0, 0.25, rw);
            space += passingStars(angle, depth, flow, uCrowd) * 1.5;
            for (int k = 0; k < uPathCount; ++k) {
                vec4 at = uPathAt[k];
                float dist = length(dw - at.xy);
                space += uPathTint[k] * at.w * (exp(-dist * dist / (at.z * at.z)) * 2.5 + exp(-dist / (at.z * 4.0)) * 0.35);
            }
            float veil = 0.01 + 0.10 * billow * billow + 0.12 * filaments;   // how little cloud hides space
            tunnel = mix(space, tunnel, clamp(veil, 0.0, 1.0));
            tunnel += vec3(0.75, 0.90, 1.0) * exp(-rw * rw * 55.0) * 1.1;   // the far end still shines through
        }

        // The window between the two spaces: a circle with a ragged, turning, burning edge.
        float ragged = texture(uNoise, vec3(cos(angle) * 0.9, sin(angle) * 0.9, uTime * 0.5)).r - 0.5;
        float lobes = texture(uNoise, vec3(cos(angle + uTime * 0.8) * 0.35, sin(angle + uTime * 0.8) * 0.35, uTime * 0.2 + 0.5)).r - 0.5;
        float radius = uPortal * (1.0 + 0.30 * ragged + 0.25 * lobes);
        float soft = 0.05 * radius + 0.003;
        float inside = 1.0 - smoothstep(radius - soft, radius + soft, r);
        float inTunnel = uPortalMode == 1 ? inside : 1.0 - inside;
        float rim = exp(-pow((r - radius) / (0.10 * radius + 0.006), 2.0));
        // Its light spills on the side of normal space.
        float spill = uPortalMode == 1 ? exp(-max(r - radius, 0.0) / (0.55 * radius + 0.01)) * (1.0 - inside)
                                       : exp(-max(radius - r, 0.0) / (0.55 * radius + 0.01)) * inside;
        c = mix(c, tunnel, inTunnel);
        c += vec3(0.55, 0.80, 1.0) * (rim * (1.3 + 0.8 * ragged) + spill * 0.35) * step(uPortal, 2.9);
    }
    if (uHold > 0.0) {
        // Stepping into the surface: the picture of it that filled the view rushes past and melts
        // into the glare, which then thins on the tunnel.
        vec3 held = texture(uHeld, 0.5 + (vUv - 0.5) / uHeldZoom).rgb;
        c = mix(c, pow(held, vec3(2.2)), uHold);   // back from the gamma of the kept picture
    }
    c = mix(c, vec3(0.80, 0.92, 1.0), uBurst);
    c = mix(c, vec3(1.0), uFlash);
    oCol = vec4(pow(c, vec3(1.0 / 2.2)) + (hash21(gl_FragCoord.xy) - 0.5) * (uDither / 255.0), 1.0);
})";

}  // namespace wx
