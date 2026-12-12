// The fields and the roads round a settlement, for the shaders that draw them: the patches of the
// settlements (settlement_renderer.cpp) and the outskirts of the gate city (site_renderer.cpp).
#pragma once

namespace wx {

// The same layout of the ground round a settlement as settlements.cpp works out (fieldParcelAt,
// roadDistanceM), so that what is drawn is where the trees keep off; and the colours of the crops.
inline const char* const kGroundLayoutGlsl = R"(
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
// The first `joined` roads go as far as `reach`, the others end at `trackEnd`.
float roadDistance(uint seed, vec4 exits, int count, int joined, vec2 p, float reach, float trackEnd) {
    float best = 1e9;
    for (int k = 0; k < count; ++k) {
        float c = cos(exits[k]), s = sin(exits[k]);
        float t = p.x * c + p.y * s;
        if (t < 0.0 || t > (k < joined ? reach : min(reach, trackEnd))) continue;
        best = min(best, abs(-p.x * s + p.y * c - roadOffset(seed, k, t)));
    }
    return best;
}

vec3 cropColour(float h, int era) {
    if (era == 1) return h < 0.4 ? vec3(0.40, 0.335, 0.19) : h < 0.6 ? vec3(0.27, 0.205, 0.14) : h < 0.82 ? vec3(0.20, 0.25, 0.11) : vec3(0.31, 0.31, 0.18);
    if (era == 4) return h < 0.35 ? vec3(0.125, 0.18, 0.08) : h < 0.65 ? vec3(0.19, 0.25, 0.11) : h < 0.85 ? vec3(0.40, 0.335, 0.16) : vec3(0.31, 0.32, 0.31);
    // Ripe wheat, pale barley, young green, dark fodder, ploughed earth, fallow; rape in flower later on.
    if (h < 0.22) return vec3(0.46, 0.375, 0.17);
    if (h < 0.34) return vec3(0.44, 0.395, 0.24);
    if (h < 0.52) return vec3(0.195, 0.255, 0.105);
    if (h < 0.64) return vec3(0.125, 0.16, 0.075);
    if (h < 0.80) return vec3(0.235, 0.175, 0.12);
    if (era == 3 && h < 0.84) return vec3(0.52, 0.45, 0.11);
    return vec3(0.265, 0.26, 0.15);
}
// How much of a parcel covers the natural ground: less and less towards the edge of the farmland,
// each in its own measure, so that it thins out into the country.
float parcelCover(uint id, vec2 centre, float builtM, float fieldsM) {
    float out01 = clamp((length(centre) - builtM) / max(fieldsM - builtM, 1.0), 0.0, 1.0);
    return mix(0.95, 0.42, smoothstep(0.35, 1.0, out01 + 0.3 * (gunit(ghash(id ^ 0x31u)) - 0.5)));
}
// What grows on the parcels under a point, seen from where a pixel spans `px` metres: near, the parcels
// themselves; from where they are too small to be told apart, parcels twice, four times... as wide, laid
// out the same way, each size giving way to the next. They stay where they are on the ground, and their
// edges are as soft as a pixel is wide, so nothing of it jumps or shimmers as the camera moves.
void parcelsAtScale(uint seed, vec2 p, float scale, float px, float builtM, float fieldsM, int era, out vec3 colour, out float cover) {
    float turn = gunit(ghash(seed ^ 7u)) * kPi, c = cos(turn), s = sin(turn);
    vec2 q = vec2(p.x * c + p.y * s, -p.x * s + p.y * c) / scale;
    ivec2 g = ivec2(floor(q / kParcel)), best = g;
    vec2 a = vec2(0.0);
    uint id = 0u;
    float d = 1e30;
    for (int i = -1; i <= 1; ++i)
        for (int j = -1; j <= 1; ++j) {
            uint h;
            vec2 pt = parcelPoint(seed, g + ivec2(i, j), h);
            float dd = dot(q - pt, q - pt);
            if (dd < d) { d = dd; a = pt; id = h; best = g + ivec2(i, j); }
        }
    // Every neighbour whose edge is within a pixel shares it.
    float soft = max(0.75 * px / scale, 0.05), all = 0.0;
    colour = vec3(0.0);
    cover = 0.0;
    for (int i = -1; i <= 1; ++i)
        for (int j = -1; j <= 1; ++j) {
            uint h = id;
            vec2 pt = a;
            float w = 1.0;
            if (i != 0 || j != 0) {
                pt = parcelPoint(seed, best + ivec2(i, j), h);
                vec2 dir = pt - a;
                float edge = dot((pt + a) * 0.5 - q, dir) / max(length(dir), 1e-3);
                w = 1.0 - smoothstep(0.0, soft, edge);
                if (w <= 0.0) continue;
            }
            float sown = parcelSown(h, pt * scale, builtM, fieldsM) ? w * parcelCover(h, pt * scale, builtM, fieldsM) : 0.0;
            // A wider parcel is several in one: nearer to the mean of them all.
            colour += sown * mix(cropColour(gunit(ghash(h ^ 0x11u)), era), vec3(0.27, 0.245, 0.13), scale > 1.5 ? 0.22 : 0.0);
            cover += sown;
            all += w;
        }
    colour /= max(cover, 1e-4);
    cover /= all;
}
void parcelsFromAfar(uint seed, vec2 p, float px, float builtM, float fieldsM, int era, out vec3 colour, out float cover) {
    // Never so wide that the place would have only a few of them: from further still they run together.
    float level = clamp(log2(px * 5.0 / kParcel.y), 0.0, max(log2(fieldsM * 0.16 / kParcel.y), 0.0)), whole = floor(level), next = smoothstep(0.2, 0.8, level - whole);
    parcelsAtScale(seed, p, exp2(whole), px, builtM, fieldsM, era, colour, cover);
    if (next <= 0.0) return;
    vec3 wider;
    float widerCover;
    parcelsAtScale(seed, p, exp2(whole + 1.0), px, builtM, fieldsM, era, wider, widerCover);
    float both = mix(cover, widerCover, next);
    colour = mix(colour * cover, wider * widerCover, next) / max(both, 1e-4);
    cover = both;
}
// Earth of the lanes and roads.
vec3 earthColour(int era) { return era >= 4 ? vec3(0.36, 0.37, 0.40) : era == 3 ? vec3(0.31, 0.275, 0.225) : vec3(0.43, 0.35, 0.24); }
)";

}  // namespace wx
