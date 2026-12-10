#include "render/ground_textures.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

#include "core/disk_cache.h"
#include "core/hash.h"
#include "core/math.h"
#include "core/paths.h"
#include "render/figure_assets.h"
#include "render/texture_synth.h"

namespace wx {

namespace {

constexpr int kSize = 2048;
constexpr float kTau = 6.2831853f;

float sat(float x) { return std::clamp(x, 0.0f, 1.0f); }
float step01(float a, float b, float x) {
    const float t = sat((x - a) / (b - a));
    return t * t * (3.0f - 2.0f * t);
}
float fract(float x) {
    const int i = int(x);
    return x - float(x < float(i) ? i - 1 : i);
}
float unit(uint64_t h) { return float(h >> 40) * (1.0f / 16777216.0f); }
// Distance from a coordinate measured in cells to the nearest cell border, in cells.
float toEdge(float x) { const float f = fract(x); return std::min(f, 1.0f - f); }

using Fn = std::function<Texel(float, float)>;
std::shared_ptr<Fbm> fbm(uint64_t seed, int period, int octaves, float gain = 0.5f) { return std::make_shared<Fbm>(seed, period, octaves, gain); }
std::shared_ptr<Cells> cells(uint64_t seed, int period) { return std::make_shared<Cells>(seed, period); }
std::shared_ptr<Lattice> lattice(uint64_t seed, int period) { return std::make_shared<Lattice>(seed, period); }

// ---- Natural grounds: grey variations ------------------------------------------------------------

Fn grass() {
    auto clumps = fbm(11, 8, 5), blades = fbm(12, 128, 4, 0.65f), fine = fbm(13, 512, 2, 0.7f), dryMap = fbm(14, 6, 3), bare = fbm(15, 5, 5);
    auto tufts = cells(16, 40);
    return [=](float u, float v) {
        const float c = clumps->at(u, v);
        // Blades lie more or less one way: the noise is squeezed across them.
        const float b = blades->at(u * 4.0f + c * 0.6f, v), f = fine->at(u * 2.0f, v);
        float f1, f2, id;
        tufts->at(u, v, f1, f2, &id);
        const float tuft = (1.0f - step01(0.15f, 0.55f, f1)) * (0.5f + 0.5f * id);
        const float earth = step01(0.63f, 0.74f, bare->at(u, v));          // worn patches of bare soil
        float tone = 0.30f + 0.30f * c + 0.24f * b + 0.12f * f + 0.10f * tuft;
        const float dry = step01(0.52f, 0.70f, dryMap->at(u, v));          // yellowed patches
        Texel t{tone * (1.0f + 0.22f * dry), tone * 1.04f, tone * (0.86f - 0.18f * dry), 0.40f * b + 0.25f * c + 0.15f * f + 0.20f * tuft};
        const float soil = 0.36f + 0.25f * f;
        t.r = t.r + (soil * 1.25f - t.r) * earth;
        t.g = t.g + (soil * 0.95f - t.g) * earth;
        t.b = t.b + (soil * 0.70f - t.b) * earth;
        t.height *= 1.0f - 0.6f * earth;
        return t;
    };
}

Fn rock() {
    auto warp = fbm(21, 6, 4), grain = fbm(23, 128, 4, 0.6f), body = fbm(24, 12, 5), hue = fbm(25, 5, 3), pits = fbm(26, 512, 2);
    auto blocks = cells(22, 9), flecks = cells(27, 220);
    return [=](float u, float v) {
        const float w = warp->at(u, v) - 0.5f;
        float f1, f2, g1, g2;
        blocks->at(u + w * 0.05f, v + w * 0.05f, f1, f2);
        flecks->at(u, v, g1, g2);
        const float crack = 1.0f - step01(0.0f, 0.07f, f2 - f1);          // dark seams between blocks
        const float fine = 1.0f - step01(0.0f, 0.02f, std::fabs(grain->at(u * 0.5f, v * 0.5f) - 0.5f));   // hairline cracks
        const float strata = 0.5f + 0.5f * std::sin((v + w * 0.12f) * kTau * 14.0f);
        const float g = grain->at(u, v), b = body->at(u, v), p = pits->at(u, v);
        const float fleck = 1.0f - step01(0.10f, 0.30f, g1);
        float tone = 0.30f + 0.30f * b + 0.10f * strata + 0.16f * g + 0.06f * p + 0.08f * fleck - 0.30f * crack - 0.10f * fine;
        const float warm = hue->at(u, v) - 0.5f;                          // patches of rust and of lichen
        return Texel{tone * (1.02f + 0.16f * warm), tone, tone * (0.97f - 0.16f * warm),
                     sat(0.50f * b + 0.15f * strata + 0.18f * g + 0.07f * p + 0.1f * f1 - 0.55f * crack - 0.15f * fine)};
    };
}

Fn sand() {
    auto warp = fbm(31, 5, 4), dunes = fbm(32, 4, 4), patch = fbm(35, 16, 4);
    auto grain = lattice(33, 1024), speck = lattice(34, 512);
    return [=](float u, float v) {
        const float w = warp->at(u, v) - 0.5f;
        const float ripples = 0.5f + 0.5f * std::sin((v + w * 0.10f) * kTau * 26.0f + u * kTau * 3.0f);
        const float sharp = ripples * ripples * (3.0f - 2.0f * ripples);  // crests a little sharper than troughs
        const float d = dunes->at(u, v), g = grain->at(u, v), s = speck->at(u, v), p = patch->at(u, v);
        const float dark = step01(0.80f, 0.95f, s);                       // dark grains
        float tone = 0.40f + 0.11f * sharp + 0.16f * d + 0.13f * g + 0.06f * p - 0.12f * dark;
        return Texel{tone * 1.03f, tone, tone * 0.94f, 0.42f * sharp + 0.42f * d + 0.10f * g + 0.06f * p};
    };
}

Fn snow() {
    auto drifts = fbm(41, 5, 5), crust = fbm(42, 48, 4, 0.6f), wind = fbm(44, 64, 3);
    auto sparkle = lattice(43, 1024);
    return [=](float u, float v) {
        const float d = drifts->at(u, v), c = crust->at(u, v), w = wind->at(u * 4.0f, v);
        const float s1 = sparkle->at(u, v), s2 = s1 * s1, s = s2 * s2 * s2 * s1;
        const float tone = 0.44f + 0.10f * d + 0.05f * c + 0.03f * w + 0.25f * s;
        return Texel{tone * 0.98f, tone, tone * 1.04f, 0.62f * d + 0.25f * c + 0.13f * w};
    };
}

Fn regolith() {
    auto stones = cells(51, 28), gravel = cells(52, 90), grit = cells(55, 300);
    auto dust = fbm(53, 10, 5), grain = fbm(54, 256, 3, 0.6f);
    return [=](float u, float v) {
        float f1, f2, g1, g2, h1, h2, id;
        stones->at(u, v, f1, f2, &id);
        gravel->at(u, v, g1, g2);
        grit->at(u, v, h1, h2);
        const float pebbles = (1.0f - step01(0.10f, 0.32f, f1)) * step01(0.25f, 0.6f, id);   // stones sitting on the dust
        const float small = 1.0f - step01(0.15f, 0.40f, g1), tiny = 1.0f - step01(0.2f, 0.45f, h1);
        const float d = dust->at(u, v), g = grain->at(u, v);
        const float shadow = step01(0.30f, 0.36f, f1) * (1.0f - step01(0.36f, 0.5f, f1)) * step01(0.25f, 0.6f, id);
        const float tone = 0.34f + 0.22f * d + 0.12f * g + 0.14f * pebbles + 0.06f * small + 0.04f * tiny - 0.10f * shadow;
        return Texel{tone * 1.01f, tone, tone * 0.98f, sat(0.33f * d + 0.42f * pebbles + 0.14f * small + 0.06f * tiny + 0.05f * g)};
    };
}

Fn basalt() {
    auto warp = fbm(61, 8, 3), pits = fbm(64, 160, 3, 0.6f), glaze = fbm(65, 20, 4);
    auto columns = cells(62, 14), bubbles = cells(66, 180);
    return [=](float u, float v) {
        const float w = warp->at(u, v) - 0.5f;
        float f1, f2, id, b1, b2;
        columns->at(u + w * 0.03f, v + w * 0.03f, f1, f2, &id);
        bubbles->at(u, v, b1, b2);
        const float crack = 1.0f - step01(0.0f, 0.05f, f2 - f1);          // cooling cracks between columns
        const float hole = 1.0f - step01(0.10f, 0.22f, b1);               // burst gas bubbles
        const float p = pits->at(u, v), g = glaze->at(u, v);
        const float tone = 0.36f + 0.10f * id + 0.14f * p + 0.06f * g - 0.28f * crack - 0.12f * hole;
        return Texel{tone, tone * 0.98f, tone * 0.99f, sat(0.5f + 0.2f * id + 0.15f * p - 0.6f * crack - 0.25f * hole)};
    };
}

// ---- Built materials: true colours ---------------------------------------------------------------

// Painted steel plating, 8 m across: eight rows of plates of unequal lengths, with a groove between
// them, a row of rivets along every edge, chipped paint, stains and a few plates of another batch.
Fn hullPlate() {
    auto stain = fbm(71, 6, 5), peel = fbm(72, 256, 3, 0.6f), chip = fbm(73, 96, 4, 0.6f), streak = fbm(74, 48, 4);
    // Where each row of plates is cut: for every slot of every row, the slots of the cuts on either
    // side of it, and the two numbers that set the plate's tone.
    constexpr int rows = 8, slots = 32;
    struct Plate {
        int lo, hi;
        float tone, batch;
    };
    auto plates = std::make_shared<std::vector<Plate>>(size_t(rows) * slots);
    for (int row = 0; row < rows; ++row) {
        const auto cut = [&](int k) { k = ((k % slots) + slots) % slots; return k % 4 == (row * 3) % 4 && unit(hashCombine(700, uint64_t(row), uint64_t(k))) < 0.8f; };
        for (int at = 0; at < slots; ++at) {
            int lo = at, hi = at + 1;
            while (!cut(lo) && at - lo < slots) --lo;
            while (!cut(hi) && hi - at < slots) ++hi;
            const uint64_t id = hashCombine(701, uint64_t(row), uint64_t(((lo % slots) + slots) % slots));
            (*plates)[size_t(row) * slots + size_t(at)] = {lo, hi, unit(id), unit(hashCombine(id, 9))};
        }
    }
    return [=](float u, float v) {
        const int row = std::min(int(v * rows), rows - 1), at = std::min(int(u * slots), slots - 1);
        const Plate& plate = (*plates)[size_t(row) * slots + size_t(at)];
        const float tile = 8.0f;
        const float dx = std::min(u * slots - float(plate.lo), float(plate.hi) - u * slots) * (tile / slots);      // metres to the plate's ends
        const float dy = toEdge(v * rows) * (tile / rows);
        const float d = std::min(dx, dy);
        const float tone = plate.tone, batch = plate.batch;
        const float groove = 1.0f - step01(0.003f, 0.009f, d);
        const float bevel = step01(0.0f, 0.035f, d);
        // Rivets 12.5 cm apart, 4 cm inside the edge.
        const bool alongX = dy < dx;
        const float along = alongX ? u * tile : v * tile, across = d - 0.04f;
        const float ra = (fract(along / 0.125f) - 0.5f) * 0.125f;
        const float rivet = 1.0f - step01(0.006f, 0.013f, std::sqrt(ra * ra + across * across));
        const float s = stain->at(u, v), p = peel->at(u, v), c = chip->at(u, v), k = streak->at(u * 8.0f, v);
        // Paint wears off along the edges first, down to dark primer and bare metal.
        const float worn = step01(0.72f, 0.80f, c + 0.24f * (1.0f - step01(0.0f, 0.05f, d)) + 0.10f * (s - 0.5f));
        float grey = 0.36f * (0.95f + 0.09f * tone) * (0.90f + 0.18f * s) * (0.95f + 0.10f * k) * (0.985f + 0.03f * p);
        if (batch > 0.92f) grey *= 0.86f;
        float r = grey, g = grey * 1.01f, b = grey * 1.035f;
        const float metal = 0.17f + 0.10f * p;
        r += (metal * 1.05f - r) * worn; g += (metal - g) * worn; b += (metal * 0.95f - b) * worn;
        const float dark = 1.0f - 0.50f * groove;
        const float h = 0.50f + 0.10f * (tone - 0.5f) + 0.05f * bevel - 0.40f * groove + 0.16f * rivet + 0.025f * (p - 0.5f) - 0.03f * worn;
        return Texel{r * dark, g * dark, b * dark, sat(h)};
    };
}

// Cast concrete, 4.8 m across: the marks of the formwork panels and of their ties, pores, stains.
Fn concrete() {
    auto cloud = fbm(81, 5, 5), stains = fbm(82, 24, 4), fine = fbm(83, 256, 3, 0.65f), cracks = fbm(85, 7, 4);
    auto pores = cells(84, 260), big = cells(86, 60);
    return [=](float u, float v) {
        const float tile = 4.8f;
        const float px = u * 4.0f, py = v * 2.0f;                           // panels 1.2 m by 2.4 m
        const float d = std::min(toEdge(px) * 1.2f, toEdge(py) * 2.4f);
        const float joint = 1.0f - step01(0.002f, 0.007f, d);
        // Four tie holes per panel.
        const float hx = (std::fabs(fract(px) - 0.5f) - 0.30f) * 1.2f, hy = (std::fabs(fract(py) - 0.5f) - 0.30f) * 2.4f;
        const float tie = 1.0f - step01(0.012f, 0.020f, std::sqrt(hx * hx + hy * hy));
        float f1, f2, id, b1, b2, bid;
        pores->at(u, v, f1, f2, &id);
        big->at(u, v, b1, b2, &bid);
        const float pore = (1.0f - step01(0.05f, 0.20f, f1)) * step01(0.55f, 0.8f, id) + (1.0f - step01(0.04f, 0.12f, b1)) * step01(0.75f, 0.9f, bid);
        const float crack = 1.0f - step01(0.0f, 0.006f, std::fabs(cracks->at(u, v) - 0.5f));
        const float panel = unit(hashCombine(800, uint64_t(int(std::floor(px)) & 3), uint64_t(int(std::floor(py)) & 1)));
        const float c = cloud->at(u, v), s = stains->at(u * 4.0f, v), f = fine->at(u, v);
        float grey = 0.30f * (0.80f + 0.36f * c) * (0.86f + 0.24f * s) * (0.92f + 0.16f * f) * (0.94f + 0.10f * panel);
        grey *= 1.0f - 0.55f * sat(pore) - 0.45f * crack * step01(0.5f, 0.7f, c) - 0.25f * joint - 0.75f * tie;
        (void)tile;
        return Texel{grey * 1.02f, grey, grey * 0.96f, sat(0.55f + 0.06f * (f - 0.5f) + 0.04f * (panel - 0.5f) - 0.25f * sat(pore) - 0.12f * joint - 0.4f * tie - 0.15f * crack)};
    };
}

// Brick in running bond, 2.56 m across: twelve bricks by thirty-six courses.
Fn brick() {
    auto face = fbm(91, 96, 4, 0.6f), mortarGrain = fbm(92, 384, 2), soot = fbm(93, 6, 5), dent = fbm(94, 40, 3);
    return [=](float u, float v) {
        const int across = 12, courses = 36;
        const float cy = v * courses;
        const int course = int(std::floor(cy));
        const float cx = u * across + 0.5f * float(course & 1);
        const int col = int(std::floor(cx));
        const float w = 2.56f / across, h = 2.56f / courses;
        const float f = face->at(u, v), dn = dent->at(u, v);
        // The edges of a brick are a little ragged.
        const float d = std::min(toEdge(cx) * w, toEdge(cy) * h) - 0.004f * (dn - 0.5f) * 2.0f;
        const float mortar = 1.0f - step01(0.004f, 0.008f, d);
        const uint64_t id = hashCombine(900, uint64_t(((col % across) + across) % across), uint64_t(course % courses));
        const float tone = unit(id), kind = unit(hashCombine(id, 5));
        float r = 0.30f, g = 0.105f, b = 0.065f;
        if (kind > 0.85f) { r = 0.16f; g = 0.075f; b = 0.06f; }                // overfired
        else if (kind < 0.12f) { r = 0.36f; g = 0.17f; b = 0.10f; }            // pale
        const float shade = (0.78f + 0.40f * tone) * (0.78f + 0.44f * f) * (0.80f + 0.36f * soot->at(u, v));
        r *= shade; g *= shade; b *= shade;
        const float mg = 0.33f * (0.85f + 0.3f * mortarGrain->at(u, v));
        r += (mg * 1.03f - r) * mortar; g += (mg - g) * mortar; b += (mg * 0.94f - b) * mortar;
        const float round = step01(0.0f, 0.012f, d);
        return Texel{r, g, b, sat(mortar * 0.22f + (1.0f - mortar) * (0.50f + 0.20f * round + 0.10f * (tone - 0.5f) + 0.14f * (f - 0.5f)))};
    };
}

// Cut stone without joints, 3 m across: a fine-grained grey granite with flecks and faint veins.
Fn stone() {
    auto cloud = fbm(101, 4, 5), grain = fbm(102, 512, 2, 0.7f), vein = fbm(103, 6, 5), wear = fbm(106, 32, 4);
    auto mica = cells(104, 300), quartz = cells(105, 170);
    return [=](float u, float v) {
        float f1, f2, id, q1, q2, qid;
        mica->at(u, v, f1, f2, &id);
        quartz->at(u, v, q1, q2, &qid);
        const float dark = (1.0f - step01(0.10f, 0.30f, f1)) * step01(0.45f, 0.7f, id);
        const float light = (1.0f - step01(0.15f, 0.38f, q1)) * step01(0.5f, 0.8f, qid);
        const float c = cloud->at(u, v), g = grain->at(u, v), w = wear->at(u, v);
        const float line = 1.0f - step01(0.0f, 0.012f, std::fabs(vein->at(u, v) - 0.5f));
        float grey = 0.33f * (0.84f + 0.30f * c) * (0.90f + 0.20f * g) * (0.92f + 0.16f * w);
        grey = grey * (1.0f - 0.55f * dark) + 0.16f * light + 0.05f * line;
        return Texel{grey * 1.02f, grey, grey * 0.95f, sat(0.52f + 0.05f * (g - 0.5f) - 0.10f * dark + 0.05f * light + 0.08f * (w - 0.5f))};
    };
}

// Asphalt, 4 m across: stones of all greys held in tar, patches and cracks.
Fn asphalt() {
    auto stones = cells(111, 230), coarse = cells(112, 90);
    auto cloud = fbm(113, 5, 5), crackMap = fbm(114, 5, 4), tar = fbm(115, 128, 3);
    return [=](float u, float v) {
        float f1, f2, id, c1, c2, cid;
        stones->at(u, v, f1, f2, &id);
        coarse->at(u, v, c1, c2, &cid);
        const float pebble = (1.0f - step01(0.18f, 0.42f, f1));
        const float big = (1.0f - step01(0.12f, 0.30f, c1)) * step01(0.6f, 0.8f, cid);
        const float c = cloud->at(u, v);
        const float crack = (1.0f - step01(0.0f, 0.007f, std::fabs(crackMap->at(u, v) - 0.5f))) * step01(0.45f, 0.6f, c);
        float grey = 0.030f + 0.085f * pebble * (0.35f + 0.9f * id) + 0.10f * big * cid + 0.02f * tar->at(u, v);
        grey *= (0.75f + 0.5f * c) * (1.0f - 0.8f * crack);
        return Texel{grey * 1.01f, grey, grey * 1.03f, sat(0.30f + 0.36f * pebble * (0.4f + 0.6f * id) + 0.22f * big - 0.3f * crack)};
    };
}

// Paving, 2.4 m across: eight by eight concrete slabs, each a little different, with sand in the joints.
Fn paver() {
    auto face = fbm(121, 128, 4, 0.6f), cloud = fbm(122, 6, 4), chipMap = fbm(123, 48, 3);
    auto pits = cells(124, 320);
    return [=](float u, float v) {
        const int n = 8;
        const float px = u * n, py = v * n + 0.5f * float(int(std::floor(u * n)) & 1);
        const float chip = chipMap->at(u, v);
        const float d = std::min(toEdge(px), toEdge(py)) * 0.30f - 0.006f * (chip - 0.5f);
        const float joint = 1.0f - step01(0.003f, 0.007f, d);
        const uint64_t id = hashCombine(1200, uint64_t(int(std::floor(px)) % n), uint64_t(int(std::floor(py)) % n));
        const float tone = unit(id);
        float f1, f2, pid;
        pits->at(u, v, f1, f2, &pid);
        const float pit = (1.0f - step01(0.06f, 0.2f, f1)) * step01(0.6f, 0.85f, pid);
        const float f = face->at(u, v), c = cloud->at(u, v);
        float grey = 0.31f * (0.84f + 0.28f * tone) * (0.86f + 0.26f * f) * (0.86f + 0.26f * c) * (1.0f - 0.45f * pit);
        float r = grey * 1.02f, g = grey, b = grey * 0.95f;
        const float sand = 0.13f + 0.08f * f;
        r += (sand * 1.2f - r) * joint; g += (sand - g) * joint; b += (sand * 0.75f - b) * joint;
        const float round = step01(0.0f, 0.018f, d);
        return Texel{r, g, b, sat(joint * 0.25f + (1.0f - joint) * (0.48f + 0.16f * round + 0.10f * (tone - 0.5f) + 0.06f * (f - 0.5f) - 0.15f * pit))};
    };
}

// Metal cladding, 4.8 m across: brushed panels 1.2 m by 0.6 m in dark joints.
Fn cladding() {
    auto brush = fbm(131, 256, 3, 0.7f), cloud = fbm(132, 6, 4), streak = fbm(133, 32, 4);
    return [=](float u, float v) {
        const float px = u * 4.0f, py = v * 8.0f;
        const float d = std::min(toEdge(px) * 1.2f, toEdge(py) * 0.6f);
        const float joint = 1.0f - step01(0.004f, 0.010f, d);
        const uint64_t id = hashCombine(1300, uint64_t(int(std::floor(px)) & 3), uint64_t(int(std::floor(py)) & 7));
        const float tone = unit(id);
        const float b = brush->at(u, v * 16.0f), c = cloud->at(u, v), s = streak->at(u * 8.0f, v);
        float grey = 0.42f * (0.92f + 0.12f * tone) * (0.90f + 0.18f * b) * (0.90f + 0.18f * c) * (0.92f + 0.14f * s);
        grey *= 1.0f - 0.85f * joint;
        const float edge = step01(0.0f, 0.03f, d);
        return Texel{grey * 0.98f, grey, grey * 1.03f, sat(0.50f + 0.06f * edge + 0.03f * (b - 0.5f) + 0.05f * (tone - 0.5f) - 0.35f * joint)};
    };
}

// Roof ballast, 3 m across: rounded gravel.
Fn roofGravel() {
    auto pebbles = cells(141, 150), small = cells(142, 340);
    auto cloud = fbm(143, 6, 4);
    return [=](float u, float v) {
        float f1, f2, id, s1, s2, sid;
        pebbles->at(u, v, f1, f2, &id);
        small->at(u, v, s1, s2, &sid);
        const float round = 1.0f - step01(0.0f, 0.5f, f1), bit = 1.0f - step01(0.1f, 0.45f, s1);
        const float gap = 1.0f - step01(0.0f, 0.10f, f2 - f1);
        float grey = (0.16f + 0.22f * id) * (0.55f + 0.6f * round) * (0.8f + 0.4f * cloud->at(u, v)) * (1.0f - 0.6f * gap) + 0.03f * bit;
        const float warm = sid - 0.5f;
        return Texel{grey * (1.03f + 0.10f * warm), grey, grey * (0.94f - 0.10f * warm), sat(0.20f + 0.60f * round * (0.5f + 0.5f * id) + 0.10f * bit - 0.15f * gap)};
    };
}

// ---- Photographed materials (assets/materials, written by tools/fetch_assets.py) ------------------

// A built layer that a photographed material fills: its name in assets/materials, the built layer that
// stands in for it when it is missing, and whether its repetition may be broken by blending in a second,
// turned sample (only for materials without a pattern that the turn would show).
struct Photo {
    int layer;
    const char* name;
    int fallback;
    bool blend;
};
constexpr Photo kPhotos[] = {
    {kConcrete, "concrete", kConcrete, true},           {kBrick, "brick", kBrick, false},
    {kStone, "stone", kStone, true},                    {kAsphalt, "asphalt", kAsphalt, true},
    {kPaver, "paver", kPaver, false},                   {kCladding, "cladding", kCladding, false},
    {kRoofGravel, "gravel", kRoofGravel, true},         {kConcreteBands, "concrete_bands", kConcrete, false},
    {kBrickFactory, "brick_factory", kBrick, false},    {kGranite, "granite", kStone, false},
    {kCobble, "cobble", kPaver, false},                 {kSetts, "setts", kPaver, false},
    {kPlaster, "plaster", kConcrete, true},             {kClay, "clay", kRoofGravel, true},
    {kWood, "wood", kConcrete, false},                  {kWoodOld, "wood_old", kConcrete, false},
    {kRoofTiles, "roof_tiles", kBrick, false},          {kRoofSlates, "roof_slates", kBrick, false},
    {kThatch, "thatch", kLawn, false},                  {kDirt, "dirt", kRoofGravel, true},
    {kMud, "mud", kRoofGravel, true},                   {kStoneBlocks, "stone_blocks", kStone, false},
    {kRust, "rust", kCladding, false},                  {kCorrugated, "corrugated", kCladding, false},
};

// The directory of the photographed materials and the metres each covers, from its materials.txt.
struct PhotoCatalogue {
    std::string directory;
    std::unordered_map<std::string, float> metres;
};
const PhotoCatalogue& photoCatalogue() {
    static const PhotoCatalogue catalogue = [] {
        PhotoCatalogue c;
        const std::string assets = findAssetsDirectory("");
        if (assets.empty()) return c;
        c.directory = assets + "/materials";
        std::ifstream in(fsPath(c.directory + "/materials.txt"));
        std::string line;
        while (std::getline(in, line)) {
            if (line.empty() || line[0] == '#') continue;
            std::istringstream fields(line);
            std::string name;
            float metres = 0;
            if (fields >> name >> metres && metres > 0.0f) c.metres[name] = metres;
        }
        return c;
    }();
    return catalogue;
}
bool readPicture(const std::string& path, std::vector<uint8_t>& rgba, int& size) {
    std::vector<uint8_t> bytes;
    FigureImage image;
    if (!readWholeFile(path, bytes) || !decodeQoi(bytes, image) || image.width != image.height) return false;
    size = image.width;
    rgba = std::move(image.rgba);
    return true;
}
std::function<bool(MaterialPictures&)> photoLoader(const char* name) {
    const PhotoCatalogue& c = photoCatalogue();
    if (!c.metres.count(name)) return {};
    const std::string base = c.directory + "/" + name;
    return [base](MaterialPictures& out) {
        int albedoSize = 0, normalSize = 0;
        return readPicture(base + "_albedo.qoi", out.albedo, albedoSize) && readPicture(base + "_normal.qoi", out.normal, normalSize) &&
               albedoSize == normalSize && (out.size = albedoSize) > 0;
    };
}

// Every layer, the natural grounds first, then the generated built ones (which the photographs replace
// when they load), then the photographs of the added built layers. They are generated in the background
// from the moment the program starts, while the galaxy is being built, and uploaded when first asked for.
constexpr size_t kFirstPhoto = size_t(kGroundLayers) + 9;
std::vector<MaterialSpec> allSpecs() {
    std::vector<MaterialSpec> specs = {
        {grass, 3.0f, 0.35f}, {rock, 9.0f, 0.5f}, {sand, 3.5f, 0.2f}, {snow, 1.5f, 0.1f}, {regolith, 6.0f, 0.45f}, {basalt, 7.0f, 0.5f},
        {hullPlate, 2.2f, 0.25f}, {concrete, 3.0f, 0.3f}, {brick, 5.0f, 0.35f}, {stone, 1.2f, 0.15f}, {asphalt, 4.0f, 0.4f},
        {paver, 4.0f, 0.35f}, {cladding, 2.0f, 0.2f}, {roofGravel, 6.0f, 0.5f}, {grass, 3.0f, 0.35f}};
    static const char* const names[] = {"grass", "rock", "sand", "snow", "regolith", "basalt", "hull_plate", "concrete", "brick",
                                        "stone", "asphalt", "paver", "cladding", "roof_gravel", "lawn"};
    for (size_t i = 0; i < specs.size(); ++i) specs[i].cacheName = names[i];
    for (const Photo& p : kPhotos) {
        MaterialSpec* spec = nullptr;
        if (p.layer < 9) spec = &specs[size_t(kGroundLayers + p.layer)];
        else spec = &specs.emplace_back(MaterialSpec{nullptr, 0.0f, 0.0f, {}, p.name});
        spec->load = photoLoader(p.name);
        if (spec->load) {
            const std::string base = photoCatalogue().directory + "/" + p.name;
            spec->sources = {base + "_albedo.qoi", base + "_normal.qoi"};
        }
    }
    return specs;
}
MaterialSynthesis& synthesis() {
    // Textures made ahead of time and shipped with the game, if any, are read after the user's cache.
    static MaterialSynthesis all((addCacheReadDirectory(shippedCacheDirectory(findAssetsDirectory(""))), allSpecs()), kSize);
    return all;
}
// Starts the generation before main() runs.
const struct Starter {
    Starter() { synthesis(); }
} starter;

// Per built layer, for the shaders: x = factor of the texture coordinates, y = layer of the array,
// z = mean luminance of a photographed material (0 for a generated one), w = 1 to blend a second sample.
float gBuiltInfo[kBuiltLayers * 4] = {};

}  // namespace

GroundTextures makeGroundTextures() {
    const MaterialArray a = synthesis().upload(0, kGroundLayers);
    return {a.albedo, a.normal};
}

const GroundTextures& builtTextures() {
    static const GroundTextures textures = [] {
        MaterialSynthesis& all = synthesis();
        std::vector<size_t> materials;
        for (int i = 0; i < 9; ++i) {
            materials.push_back(size_t(kGroundLayers + i));
            float* info = &gBuiltInfo[i * 4];
            info[0] = 1.0f;
            info[1] = float(i);
        }
        const PhotoCatalogue& catalogue = photoCatalogue();
        size_t added = kFirstPhoto;
        for (const Photo& p : kPhotos) {
            const size_t spec = p.layer < 9 ? size_t(kGroundLayers + p.layer) : added++;
            const MaterialInfo made = all.info(spec);
            float* info = &gBuiltInfo[p.layer * 4];
            if (made.loaded) {
                if (p.layer >= 9) {
                    info[1] = float(materials.size());
                    materials.push_back(spec);
                }
                info[0] = kBuiltTileM[p.layer] / (catalogue.metres.at(p.name) * float(made.repeats));
                info[2] = std::max(made.luminance, 0.01f);
                info[3] = p.blend ? 1.0f : 0.0f;
            } else if (p.layer >= 9) {
                info[0] = kBuiltTileM[p.layer] / kBuiltTileM[p.fallback];
                info[1] = float(p.fallback);
            }
        }
        const MaterialArray a = all.upload(materials);
        return GroundTextures{a.albedo, a.normal};
    }();
    return textures;
}

const char* const kBuiltMaterialGlsl = R"(
uniform sampler2DArray uAlbedo, uNormalMap;
uniform vec4 uBuiltMat[26];
// Weight of the second sample, and the turn that makes it.
float builtMix(vec4 m, vec2 t) { return m.w * smoothstep(0.38, 0.62, texture(uNoise, vec3(t * 0.17, 0.83)).r); }
const mat2 kBuiltTurn = mat2(0.6, 0.8, -0.8, 0.6);
vec4 builtColour(float layer, vec2 uv) {
    vec4 m = uBuiltMat[int(layer)];
    vec2 t = uv * m.x;
    vec4 c = texture(uAlbedo, vec3(t, m.y));
    float w = builtMix(m, t);
    if (w > 0.001) c = mix(c, texture(uAlbedo, vec3(kBuiltTurn * t * 0.71 + 0.37, m.y)), w);
    return c;
}
vec2 builtBump(float layer, vec2 uv) {
    vec4 m = uBuiltMat[int(layer)];
    vec2 t = uv * m.x;
    vec2 b = texture(uNormalMap, vec3(t, m.y)).xy * 2.0 - 1.0;
    float w = builtMix(m, t);
    if (w > 0.001) b = mix(b, transpose(kBuiltTurn) * (texture(uNormalMap, vec3(kBuiltTurn * t * 0.71 + 0.37, m.y)).xy * 2.0 - 1.0), w);
    return b;
}
bool builtPhoto(float layer) { return uBuiltMat[int(layer)].z > 0.0; }
// A photographed colour brought to the brightness of `tint` (as on the generated materials, about
// 0.55 of it), with a third of its own saturation taken away and most of the tint's hue given.
vec3 builtPhotoAlbedo(float layer, vec3 rgb, vec3 tint) {
    const vec3 kLum = vec3(0.2126, 0.7152, 0.0722);
    float tl = max(dot(tint, kLum), 1e-3);
    float target = min(0.55 * tl, 0.62);
    vec3 own = mix(vec3(dot(rgb, kLum)), rgb, 0.65);
    return own * (target / uBuiltMat[int(layer)].z) * mix(vec3(1.0), tint / tl, 0.7);
}
float builtRough(float layer, vec4 c, float fallback) { return builtPhoto(layer) ? mix(fallback, c.a, 0.7) : fallback; }
)";

void setBuiltMaterialUniforms(GLuint program) {
    builtTextures();
    glUniform4fv(glGetUniformLocation(program, "uBuiltMat"), kBuiltLayers, gBuiltInfo);
}

}  // namespace wx
