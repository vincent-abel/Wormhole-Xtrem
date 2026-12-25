// The materials of the buildings of the peoples other than humans (planet/peoples.h,
// planet/alien_parts.h), for the fragment shader of a site's buildings: the Oomri's nacre shells and
// glowing pods, the Vessik's crystals and basalt, the Taluun's clay, white rims and striped cloth.
#pragma once

namespace wx {

// Goes into the site's building shader (site_renderer.cpp) just before its main(), after the varyings
// and the helpers it reads.
inline const char* const kAlienSurfaceGlsl = R"(
uniform int uPeople;   // 0 humans, 1 Oomri, 2 Vessik, 3 Taluun (peoples.h)
// Shades a part of a building of another people: what it is made of, how it glows. False for humans,
// and for what every people shares (water, gardens, lamp heads), which the eras' materials shade.
bool alienSurface(int kind, int style, float seed, vec3 N, vec3 toEye, float nightLit, float stain, float fade,
                  inout vec3 albedo, inout vec3 n, inout float metal, inout float rough, inout float ao, inout vec3 glow) {
    if (uPeople == 0 || kind == 6 || kind == 7 || kind == 8) return false;
    vec3 tint = vTint.rgb;
    vec3 up = vec3(0.0, 1.0, 0.0);
    vec3 T = abs(N.y) > 0.95 ? vec3(1.0, 0.0, 0.0) : normalize(cross(up, N));
    float h = vLocal.y, ndv = max(dot(N, toEye), 0.0);
    vec2 f = vFace;
    if (uPeople == 1) {
        // Oomri.
        if (kind == 5 || kind == 3) {
            // The pods: a membrane veined like a leaf, lit from within, breathing slowly.
            float vein = rich(vLocal * 1.9 + seed * 9.0);
            float pulse = 0.80 + 0.20 * sin(uTime * 1.3 + seed * 31.0 + vLocal.x * 0.4 + vLocal.z * 0.3);
            albedo = tint * (0.30 + 0.25 * vein);
            rough = 0.32;
            glow = tint * (0.18 + (kind == 3 ? 2.2 : 1.3) * nightLit) * pulse * (0.55 + 0.7 * vein);
            return true;
        }
        if (kind == 2) {
            albedo = tint * (0.85 + 0.3 * rich(vLocal * 2.0));
            rough = 0.7;
            return true;
        }
        if (kind == 1) {
            // Coral: porous, warmer in its hollows.
            float pore = rich(vLocal * 2.7 + seed * 3.0), big = rich(vLocal * 0.6);
            albedo = tint * (0.62 + 0.42 * pore) * (0.85 + 0.3 * big);
            n = normalize(N + (T * (pore - 0.5) + up * (big - 0.5)) * 0.5 * fade);
            rough = 0.88;
            ao = 0.7 + 0.3 * pore;
            return true;
        }
        // The shell: fine growth lines, ribs running up it, and the sheen of nacre that turns with the view.
        float wobble = rich(vec3(f.x * 0.25, h * 0.12, seed * 7.0));
        float lines = sin(h * 6.0 + wobble * 6.0);
        float rib = kind == 0 ? sin(f.x * 2.2 + wobble * 1.5) : 0.0;
        n = normalize(N + (T * rib * 0.20 + up * lines * 0.04) * fade);
        vec3 nacre = 0.5 + 0.5 * cos(6.2831 * (ndv * 1.1 + h * 0.015 + vec3(0.0, 0.33, 0.67)) + seed * 4.0);
        albedo = tint * (0.86 + 0.08 * lines + 0.10 * stain) * mix(vec3(1.0), 0.75 + 0.5 * nacre, 0.22);
        rough = kind == 4 ? 0.26 : 0.36;
        metal = 0.06;
        if (kind == 0) {
            // Round windows in rows, dark by day, a share of them glowing at night.
            vec2 cell = vec2(floor(f.x / 3.4), floor((h - 0.4) / 3.2));
            vec2 q = vec2(fract(f.x / 3.4) - 0.5, fract((h - 0.4) / 3.2) - 0.45) * vec2(3.4, 3.2);
            float room = step(1.2, h) * step(h, vSpan.y - 1.6) * step(0.45, hash(cell + seed * 17.0));
            float port = (1.0 - smoothstep(0.42, 0.50, length(q))) * room;
            float rim = (1.0 - smoothstep(0.50, 0.62, length(q))) * room - port;
            albedo = mix(albedo, tint * 0.55, rim);
            albedo = mix(albedo, vec3(0.03, 0.05, 0.04), port);
            rough = mix(rough, 0.1, port);
            float on = step(hash(cell * 1.7 + seed * 5.0), 0.62);
            glow += vec3(0.62, 1.0, 0.46) * port * on * (0.05 + 1.1 * nightLit);
        }
        return true;
    }
    if (uPeople == 2) {
        // Vessik.
        if (kind == 5) {
            // Crystal: deep colour under a mirror-hard skin, veins of light running through it, brighter
            // towards its point; against the sun the light comes through.
            float v = rich(vLocal * vec3(0.10, 0.035, 0.10) + seed * 5.0);
            float vein = (smoothstep(0.58, 0.64, v) - smoothstep(0.64, 0.72, v)) * visible(0.6, h);
            float rise = 0.35 + 0.65 * smoothstep(vSpan.x, vSpan.y, h);
            albedo = tint * (0.30 + 0.08 * stain);
            metal = 0.35;
            rough = 0.07;
            float through = pow(max(dot(-toEye, uSunSite), 0.0), 6.0) * step(0.0, uSunSite.y);
            glow = tint * ((0.10 + 0.45 * nightLit) * rise * (0.30 + 2.2 * vein) + tint * through * 0.9 * uSunColor * (1.0 - uNight));
            glow += tint * pow(1.0 - ndv, 3.0) * (0.10 + 0.25 * nightLit);
            return true;
        }
        if (kind == 3) {
            float pulse = 0.75 + 0.25 * sin(uTime * 2.1 + seed * 19.0);
            albedo = tint * 0.4;
            rough = 0.1;
            glow = mix(tint, vec3(1.0), 0.35) * (0.9 + 3.5 * nightLit) * pulse;
            return true;
        }
        if (kind == 0) {
            // The dark hall: glass-black panels, narrow slits of light in rows.
            vec2 panel = vec2(fract(f.x / 2.6), fract((h - 1.0) / 2.4));
            float seam = max(line(panel.x - 0.5, 0.012 * 2.6) , 0.0) * visible(0.1, f.x);
            float row = abs(panel.y - 0.55);
            float slit = (1.0 - smoothstep(0.035, 0.06, row)) * step(1.6, h) * step(h, vSpan.y - 0.4);
            albedo = tint * (0.55 + 0.25 * stain) * (1.0 - 0.4 * seam);
            metal = 0.4;
            rough = 0.22;
            glow = vec3(0.62, 0.52, 1.0) * slit * (0.10 + 2.2 * nightLit) * (0.6 + 0.4 * hash(vec2(floor(f.x / 2.6), floor(h / 2.4)) + seed));
            return true;
        }
        // Basalt: dark, cut in hexagons on its top, the joints faintly lit at night.
        float grain = rich(vLocal * 1.6 + seed);
        albedo = tint * (0.75 + 0.5 * grain);
        rough = 0.55;
        if (N.y > 0.7) {
            vec2 p = vLocal.xz / 1.6;
            vec2 r = vec2(1.0, 1.7320508);
            vec2 a = mod(p, r) - r * 0.5, b = mod(p - r * 0.5, r) - r * 0.5;
            vec2 g = dot(a, a) < dot(b, b) ? a : b;
            float edge = 0.5 - max(abs(g.x), dot(abs(g), normalize(r)));
            float joint = (1.0 - smoothstep(0.02, 0.05, edge)) * visible(0.4, p.x);
            albedo *= 1.0 - 0.5 * joint;
            glow = vec3(0.56, 0.44, 0.98) * joint * nightLit * 0.6;
        }
        return true;
    }
    // Taluun.
    if (kind == 0 && N.y > 0.8) {
        // The floor of a roof or a terrace, finished as each house has it (taluunFinish): the block
        // `style` of a house takes the finish after that of the one before.
        int finish = (int(fract(seed * 5.31) * 6.0) + style) % 6;
        vec2 q = vTop;
        if (finish == 1) {
            // Lime wash, renewed in patches, cracked here and there.
            float patchy = rich(vec3(vLocal.xz * 0.35, seed * 5.0)), crack = rich(vec3(vLocal.xz * 2.4, seed));
            albedo = vec3(0.90, 0.87, 0.80) * (0.86 + 0.12 * patchy) * (0.92 + 0.1 * stain) * (1.0 - 0.25 * (1.0 - smoothstep(0.02, 0.05, abs(crack - 0.5))) * visible(0.3, vLocal.x));
            rough = 0.82;
            return true;
        }
        if (finish == 2) {
            // Glazed tiles, blue and white, laid in a check.
            vec2 cell = floor(q / 0.5);
            float check = mod(cell.x + cell.y, 2.0);
            vec3 blue = mix(vec3(0.10, 0.28, 0.52), vec3(0.12, 0.44, 0.50), fract(seed * 3.7));
            albedo = mix(blue, vec3(0.86, 0.88, 0.86), check) * (0.9 + 0.12 * hash(cell + seed));
            vec2 tile = abs(fract(q / 0.5) - 0.5);
            albedo *= 0.85 + 0.15 * (1.0 - smoothstep(0.43, 0.48, max(tile.x, tile.y)) * visible(0.25, q.x));
            rough = 0.28;
            return true;
        }
        if (finish == 3) {
            // Turf: the roof grown over with grass, darker in its hollows.
            float tuft = rich(vLocal * vec3(1.6, 0.0, 1.6) + seed * 4.0), patchy = rich(vLocal * vec3(0.25, 0.0, 0.25));
            albedo = mix(vec3(0.16, 0.30, 0.08), vec3(0.34, 0.40, 0.14), patchy) * (0.75 + 0.45 * tuft);
            rough = 0.95;
            return true;
        }
        if (finish == 4) {
            // Rows of fired tiles, each row a little out of line with the next.
            float row = floor(vLocal.z / 0.38), along = vLocal.x / 0.52 + 0.5 * mod(row, 2.0);
            vec2 f2 = vec2(fract(along), fract(vLocal.z / 0.38));
            float joint = max(1.0 - smoothstep(0.0, 0.08, f2.x) , 1.0 - smoothstep(0.0, 0.12, f2.y)) * visible(0.2, vLocal.z);
            albedo = vec3(0.60, 0.26, 0.14) * (0.8 + 0.3 * hash(vec2(floor(along), row) + seed)) * (1.0 - 0.35 * joint);
            rough = 0.7;
            return true;
        }
        if (finish == 5) {
            // Plaster painted in a strong colour, faded by the sun.
            float pick = fract(seed * 11.3);
            vec3 paint = pick < 0.34 ? vec3(0.84, 0.46, 0.48) : pick < 0.67 ? vec3(0.90, 0.66, 0.24) : vec3(0.40, 0.58, 0.76);
            albedo = paint * (0.82 + 0.2 * rich(vLocal * 0.5 + seed * 3.0)) * (0.9 + 0.12 * stain);
            rough = 0.8;
            return true;
        }
        float ring = max(abs(q.x), abs(q.y));
        float band = floor(ring / 1.3);
        vec3 a = vec3(0.70, 0.32, 0.18), b = vec3(0.80, 0.72, 0.56), c = seed < 0.5 ? vec3(0.14, 0.46, 0.48) : vec3(0.24, 0.26, 0.56);
        float pick = mod(band + floor(seed * 3.0), 3.0);
        vec3 floorCol = pick < 1.0 ? tint : pick < 2.0 ? mix(a, tint, 0.3) : (fract(seed * 7.0) < 0.5 ? b : mix(c, tint, 0.35));
        // A star of the third colour along the diagonals in the middle, thin lines of it between bands.
        float diag = 1.0 - smoothstep(0.10, 0.20, abs(abs(q.x) - abs(q.y)));
        floorCol = mix(floorCol, c, diag * step(ring, 1.3 * (1.0 + floor(seed * 2.0))) * 0.85);
        float lines = step(0.5, fract((band + 1.0) * 0.5)) * (1.0 - smoothstep(0.03, 0.07, abs(fract(ring / 1.3) - 0.5)));
        floorCol = mix(floorCol, c, lines * visible(0.4, ring));
        vec2 tile = abs(fract(q / 0.45) - 0.5);
        float grout = (1.0 - smoothstep(0.42, 0.48, max(tile.x, tile.y))) * visible(0.25, q.x);
        albedo = floorCol * (0.88 + 0.12 * grout) * (0.90 + 0.15 * stain);
        rough = 0.75;
        return true;
    }
    if (kind == 0) {
        // Clay walls: rendered by hand, a painted frieze under the rim, arched windows in rows.
        float plaster = rich(vLocal * 0.45 + seed * 2.0), fine = rich(vLocal * 3.1);
        albedo = tint * (0.80 + 0.22 * plaster + 0.08 * fine) * (0.88 + 0.18 * stain);
        n = normalize(N + (T * (fine - 0.5) + up * (plaster - 0.5)) * 0.12 * fade);
        rough = 0.86;
        float below = vSpan.y - h;
        float frieze = step(0.45, below) * step(below, 1.15);
        float zig = step(0.5, fract(f.x * 0.55 + abs(fract(below * 1.4) - 0.5)));
        albedo = mix(albedo, mix(vec3(0.12, 0.46, 0.50), vec3(0.92, 0.88, 0.80), zig), frieze * 0.85 * visible(0.4, f.x));
        float bottom = max(vSpan.x, 0.0) + 0.2;
        float hb = h - bottom;
        float u = fract(f.x / 3.3) - 0.5;
        vec2 cell = vec2(floor(f.x / 3.3), floor(bottom));
        float has = step(0.3, hash(cell + seed * 13.0)) * step(2.9, vSpan.y - bottom);
        float arch = max(hb - 1.9, 0.0) / 0.34;
        float window = step(0.9, hb) * (1.0 - smoothstep(0.9, 1.0, length(vec2(u / 0.15, arch)))) * has;
        albedo = mix(albedo, vec3(0.05, 0.035, 0.03), window);
        float on = step(hash(cell * 2.1 + seed), 0.66);
        glow = vec3(1.0, 0.70, 0.36) * window * on * (0.04 + 1.1 * nightLit);
        return true;
    }
    if (kind == 4 && style == 2) {
        // The dye in a vat: deep, still and glossy.
        albedo = tint * (0.75 + 0.15 * rich(vLocal * 2.0 + seed));
        rough = 0.12;
        return true;
    }
    if (kind == 4 && style == 3) {
        // Spices and fruit spread to dry: a grainy heap of one colour.
        float grain = rich(vLocal * 9.0 + seed * 3.0);
        albedo = tint * (0.7 + 0.5 * grain);
        rough = 0.95;
        return true;
    }
    if (kind == 4) {
        // Woven cloth in broad stripes; the sun shines through it.
        float stripe = step(0.5, fract((vLocal.x + vLocal.z) * 0.42 + seed * 3.0));
        float weave = rich(vLocal * 6.0);
        albedo = mix(tint, vec3(0.92, 0.88, 0.80), stripe * 0.8) * (0.85 + 0.2 * weave);
        rough = 0.92;
        glow = albedo * uSunColor * 0.12 * (1.0 - uNight) * max(dot(-N, uSunSite), 0.0);
        return true;
    }
    if (kind == 3) {
        float pulse = 0.85 + 0.15 * sin(uTime * 1.7 + seed * 23.0);
        albedo = tint * 0.5;
        glow = tint * (0.06 + 3.0 * nightLit) * pulse;
        return true;
    }
    if (kind == 2) {
        albedo = tint * (0.8 + 0.35 * rich(vLocal * vec3(0.8, 3.0, 0.8)));
        rough = 0.72;
        return true;
    }
    // The white rims and the platforms: lime-washed, a little worn.
    float wash = rich(vLocal * 0.9 + seed);
    albedo = tint * (0.86 + 0.16 * wash) * (0.92 + 0.1 * stain);
    rough = 0.7;
    return true;
}
)";

}  // namespace wx
