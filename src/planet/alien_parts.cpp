#include "planet/alien_parts.h"

#include <algorithm>
#include <cmath>

#include "core/hash.h"
#include "core/math.h"

namespace wx {

namespace {

constexpr float kTau = float(2.0 * kPi);

struct Rgb {
    float r, g, b;
};
Rgb mixRgb(Rgb a, Rgb b, float t) { return {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t}; }
Rgb scaled(Rgb a, float k) { return {a.r * k, a.g * k, a.b * k}; }

// Adds the parts of one building, in the site's metres, as cityParts' own maker does.
class Parts {
public:
    Parts(std::vector<ArchPart>& out, int building, float seed) : out_(out), building_(building), seed_(seed) {}
    ArchPart& add(ArchShape shape, PartKind kind, float x, float z, float hw, float hd, float bottom, float top, float yaw, Rgb c, float style = 0.0f) {
        ArchPart p;
        p.shape = shape;
        p.kind = kind;
        p.x = x;
        p.z = z;
        p.halfW = hw;
        p.halfD = hd;
        p.bottom = bottom;
        p.top = top;
        p.yaw = yaw;
        p.style = style;
        p.seed = seed_;
        p.r = c.r;
        p.g = c.g;
        p.b = c.b;
        p.building = building_;
        p.round = shape == ArchShape::Cylinder || shape == ArchShape::Cone || shape == ArchShape::Dome || shape == ArchShape::Spire;
        if (top <= bottom + 0.02f || hw <= 0.01f || hd <= 0.01f) {
            scratch_ = p;
            return scratch_;
        }
        out_.push_back(p);
        return out_.back();
    }
    // A sculpted part: the outline lofted between bottom and top as `spec` says.
    ArchPart& loft(LoftKind kind, PartKind part, float x, float z, float hw, float hd, float bottom, float top, Rgb c, float style, LoftSpec spec,
                   float out = 0.0f) {
        spec.kind = kind;
        spec.out = out;
        ArchPart& p = add(ArchShape::BevelBox, part, x, z, hw, hd, bottom, top, 0.0f, c, style);
        p.loft = spec;
        p.round = true;
        return p;
    }

private:
    std::vector<ArchPart>& out_;
    int building_;
    float seed_;
    ArchPart scratch_;
};

// ---------------------------------------------------------------------------------------------
// Oomri: shells grown in clusters of bulbs, each swelling from a ring of coral and closing in a cap,
// ringed by growth bands, with a low round portal; lantern pods on stalks round them.

const Rgb kShells[4] = {{0.88f, 0.84f, 0.76f}, {0.90f, 0.74f, 0.66f}, {0.70f, 0.80f, 0.74f}, {0.84f, 0.76f, 0.60f}};
const Rgb kCoral{0.62f, 0.46f, 0.40f}, kPod{0.66f, 1.0f, 0.52f};

// One bulb of radius r standing at (x, z), its cap at `top`. Its widest part stays inside r.
void oomriBulb(Parts& m, float x, float z, float r, float top, Rgb shell, float seed, bool ruins, bool door, float doorYaw) {
    LoftSpec body;
    body.exponent = 2.0f;
    body.taper = 0.58f;
    body.bulge = 0.30f;
    const float capR = r * body.taper;
    const float wallTop = std::max(top - capR * (1.05f + 0.25f * seed), std::min(1.4f, top * 0.6f));
    const float capH = top - wallTop;
    body.loftBottom = 0.0f;
    body.loftTop = wallTop;
    // The bulge swells the outline by (1 + bulge) at mid-height over a mean scale (1 + taper) / 2.
    const float fit = 1.0f / std::max(1.0f, (0.5f * (1.0f + body.taper)) * (1.0f + body.bulge));
    m.loft(LoftKind::Body, PartKind::Stone, x, z, r * 1.0f, r * 1.0f, -1.5f, 0.35f, kCoral, 0.0f, LoftSpec{}).shades = true;
    m.loft(LoftKind::Body, PartKind::Facade, x, z, r * fit, r * fit, 0.0f, wallTop, shell, 0.0f, body).shades = true;
    // Growth bands round it, a little proud of the shell.
    const int bands = std::clamp(int(wallTop / 2.6f), 1, 5);
    for (int k = 1; k <= bands; ++k) {
        const float y = wallTop * float(k) / float(bands + 1);
        m.loft(LoftKind::Band, PartKind::Roof, x, z, r * fit, r * fit, y - 0.09f, y + 0.09f, scaled(shell, 0.86f), 1.0f, body, 0.10f);
    }
    if (!ruins || seed > 0.5f) {
        m.add(ArchShape::Dome, PartKind::Roof, x, z, capR * fit * 1.02f, capR * fit * 1.02f, wallTop - 0.05f, wallTop + capH, 0.0f, mixRgb(shell, {0.96f, 0.94f, 0.90f}, 0.4f))
            .shades = true;
        // The small vent that crowns it.
        m.add(ArchShape::Cylinder, PartKind::Glass, x, z, capR * 0.16f, capR * 0.16f, wallTop + capH * 0.80f, top, 0.0f, kPod);
    }
    if (door) {
        const float reach = r * fit * 0.98f;
        const float dx = -std::sin(doorYaw) * reach, dz = std::cos(doorYaw) * reach;
        const float dh = std::min(2.8f, wallTop * 0.7f);
        m.add(ArchShape::Arch, PartKind::Stone, x + dx, z + dz, std::min(1.25f, r * 0.35f), 0.55f, 0.0f, dh, doorYaw, scaled(kCoral, 0.8f));
        m.add(ArchShape::BevelBox, PartKind::Lamp, x + dx * 0.97f, z + dz * 0.97f, std::min(0.85f, r * 0.24f), 0.2f, 0.0f, dh * 0.8f, doorYaw, {0.70f, 1.0f, 0.55f});
    }
}

// A lantern pod on a curved stalk: a stem, and a glowing bud at its top.
void oomriPod(Parts& m, float x, float z, float h) {
    m.add(ArchShape::Cylinder, PartKind::Metal, x, z, 0.09f, 0.09f, -0.3f, h - 0.6f, 0.0f, {0.42f, 0.36f, 0.30f});
    m.add(ArchShape::Cylinder, PartKind::Glass, x, z, 0.32f, 0.32f, h - 0.9f, h - 0.4f, 0.0f, kPod);
    m.add(ArchShape::Dome, PartKind::Glass, x, z, 0.32f, 0.32f, h - 0.4f, h, 0.0f, kPod);
    m.add(ArchShape::Cone, PartKind::Metal, x, z, 0.36f, 0.36f, h - 1.05f, h - 0.85f, 0.0f, {0.42f, 0.36f, 0.30f});
}

void oomriBuilding(Parts& m, const Building& b, bool ruins) {
    Rng rng(hashCombine(uint64_t(b.seed), 0x4F4F4D52ull));
    const float seed = float(b.seed % 4096) / 4096.0f;
    const Rgb shell = mixRgb(kShells[b.seed % 4], kShells[(b.seed >> 3) % 4], float(rng.uniform()) * 0.4f);
    const float rBase = std::min(b.halfW, b.halfD);
    if (b.style == kAlienLandmark) {
        // The great hive: three bulbs one upon the other, buttressed by roots, crowned by pods.
        const float r0 = rBase * 0.92f;
        const float h0 = b.height * 0.48f, h1 = b.height * 0.78f;
        oomriBulb(m, b.x, b.z, r0, h0, shell, seed, ruins, true, 0.0f);
        if (!ruins) {
            LoftSpec upper;
            upper.exponent = 2.0f;
            upper.taper = 0.6f;
            upper.bulge = 0.25f;
            upper.loftBottom = h0 - r0 * 0.3f;
            upper.loftTop = h1;
            const float r1 = r0 * 0.48f;
            m.loft(LoftKind::Body, PartKind::Facade, b.x, b.z, r1, r1, h0 - r0 * 0.3f, h1, mixRgb(shell, {0.95f, 0.92f, 0.86f}, 0.3f), 0.0f, upper).shades = true;
            for (int k = 1; k <= 3; ++k) {
                const float y = upper.loftBottom + (h1 - upper.loftBottom) * float(k) / 4.0f;
                m.loft(LoftKind::Band, PartKind::Roof, b.x, b.z, r1, r1, y - 0.12f, y + 0.12f, scaled(shell, 0.85f), 1.0f, upper, 0.12f);
            }
            const float r2 = r1 * 0.6f;
            m.add(ArchShape::Dome, PartKind::Roof, b.x, b.z, r2, r2, h1 - 0.1f, b.height - 2.5f, 0.0f, mixRgb(shell, {0.98f, 0.96f, 0.92f}, 0.5f)).shades = true;
            m.add(ArchShape::Cylinder, PartKind::Beacon, b.x, b.z, r2 * 0.22f, r2 * 0.22f, b.height - 3.2f, b.height, 0.0f, kPod);
            // A crown of pods round the shoulder of the lower bulb.
            for (int k = 0; k < 8; ++k) {
                const float a = kTau * float(k) / 8.0f + seed;
                const float pr = r0 * 0.66f;
                const float px = b.x + pr * std::cos(a), pz = b.z + pr * std::sin(a);
                m.add(ArchShape::Cylinder, PartKind::Glass, px, pz, 0.55f, 0.55f, h0 - 0.4f, h0 + 0.5f, 0.0f, kPod);
                m.add(ArchShape::Dome, PartKind::Glass, px, pz, 0.55f, 0.55f, h0 + 0.5f, h0 + 1.2f, 0.0f, kPod);
            }
        }
        // Roots that buttress it, between the bulb and the edge of its lot.
        for (int k = 0; k < 6; ++k) {
            const float a = kTau * (float(k) + 0.5f) / 6.0f + seed;
            const float rr = r0 * 0.9f;
            m.add(ArchShape::TaperBox, PartKind::Stone, b.x + rr * std::cos(a), b.z + rr * std::sin(a), 1.1f, 0.45f, -1.0f, std::min(h0 * 0.35f, 7.0f),
                  a + float(kPi) * 0.5f, scaled(kCoral, 0.9f));
        }
        return;
    }
    // A cluster: the main bulb towards the back of the lot, its door to the front (+z), one to three
    // smaller ones round it, pods between them.
    const float r0 = rBase * (b.style == 2 ? 0.78f : 0.62f);
    const float cx = b.x + (b.halfW - r0) * float(rng.range(-0.6, 0.6)), cz = b.z - (b.halfD - r0) * 0.55f;
    oomriBulb(m, cx, cz, r0, b.height, shell, seed, ruins, true, 0.0f);
    const int others = b.style == 2 ? 1 : 1 + int(rng.uniform() * 2.99);
    for (int k = 0; k < others; ++k) {
        const float r1 = r0 * float(rng.range(0.40, 0.58));
        // Somewhere in the lot clear of the main bulb.
        for (int attempt = 0; attempt < 10; ++attempt) {
            const float x = b.x + (b.halfW - r1) * float(rng.range(-1.0, 1.0)), z = b.z + (b.halfD - r1) * float(rng.range(-1.0, 1.0));
            if (std::hypot(x - cx, z - cz) < r0 * 0.92f + r1 * 0.75f) continue;
            const float h = std::max(b.height * float(rng.range(0.38, 0.62)), r1 * 1.3f + 1.0f);
            oomriBulb(m, x, z, r1, std::min(h, b.height), mixRgb(shell, kShells[(b.seed >> 5) % 4], 0.5f), float(rng.uniform()), ruins, rng.uniform() < 0.5,
                      float(rng.rangeInt(0, 3)) * float(kPi) * 0.5f);
            break;
        }
    }
    if (!ruins) {
        const int pods = 1 + int(rng.uniform() * 2.5);
        for (int k = 0; k < pods; ++k) {
            const float x = b.x + (b.halfW - 0.6f) * float(rng.range(-1.0, 1.0)), z = b.z + (b.halfD - 0.6f) * float(rng.range(0.2, 1.0));
            if (std::hypot(x - cx, z - cz) < r0 + 0.6f) continue;
            oomriPod(m, x, z, std::min(b.height, float(rng.range(3.2, 5.0))));
        }
    }
}

// ---------------------------------------------------------------------------------------------
// Vessik: crystals on black stone. A crystal is two square prisms, one turned by an eighth of a turn
// over the other, ended by two hipped points: eight facets and as many edges, a star in plan.

const Rgb kCrystals[4] = {{0.58f, 0.46f, 0.98f}, {0.42f, 0.58f, 1.0f}, {0.86f, 0.50f, 0.90f}, {0.40f, 0.86f, 0.92f}};
const Rgb kBasalt{0.11f, 0.105f, 0.13f};

// A crystal of half width w from `bottom` to `top`, turned by `yaw`. It keeps within w * 1.42 of (x, z).
void vessikCrystal(Parts& m, float x, float z, float w, float bottom, float top, float yaw, Rgb c, bool lit, bool ruins) {
    const float point = std::min(w * 2.2f, (top - bottom) * 0.45f);
    const float shaft = top - point;
    for (int k = 0; k < 2; ++k) {
        const float turn = yaw + float(k) * float(kPi) * 0.25f;
        m.add(ArchShape::BevelBox, PartKind::Glass, x, z, w, w, bottom, shaft, turn, c, float(k)).shades = true;
        if (!ruins) m.add(ArchShape::HipRoof, PartKind::Glass, x, z, w * 1.0f, w * 1.0f, shaft - 0.02f, top, turn, scaled(c, 1.1f), 2.0f + float(k));
    }
    if (ruins) {
        // Broken off: a jagged stump.
        m.add(ArchShape::TaperBox, PartKind::Glass, x, z, w * 0.7f, w * 0.7f, shaft - 0.1f, shaft + w * 0.8f, yaw + 0.4f, scaled(c, 0.7f));
    } else if (lit) {
        // The glowing heart near its point, seen through the facets.
        m.add(ArchShape::HipRoof, PartKind::Beacon, x, z, w * 0.32f, w * 0.32f, top - point * 0.55f, top - point * 0.05f, yaw + 0.39f, c);
    }
}

void vessikBuilding(Parts& m, const Building& b, bool ruins) {
    Rng rng(hashCombine(uint64_t(b.seed), 0x56455353ull));
    const Rgb c = kCrystals[b.seed % 4];
    const float rBase = std::min(b.halfW, b.halfD);
    // The stepped plinth of basalt.
    m.add(ArchShape::BevelBox, PartKind::Stone, b.x, b.z, b.halfW * 0.97f, b.halfD * 0.97f, -2.0f, 0.55f, 0.0f, kBasalt).shades = true;
    m.add(ArchShape::BevelBox, PartKind::Stone, b.x, b.z, b.halfW * 0.86f, b.halfD * 0.86f, 0.55f, 1.05f, 0.0f, scaled(kBasalt, 1.25f)).shades = true;
    if (b.style == kAlienLandmark) {
        // The needle: one crystal far above the rest, a ring of lesser ones round its foot, and a hall
        // of dark glass between them.
        const float w = rBase * 0.34f;
        vessikCrystal(m, b.x, b.z, w, 1.0f, b.height, 0.2f, mixRgb(c, {0.9f, 0.9f, 1.0f}, 0.15f), true, ruins);
        for (int k = 0; k < 6; ++k) {
            const float a = kTau * float(k) / 6.0f + 0.3f;
            const float rr = rBase * 0.66f, ww = rBase * 0.13f;
            vessikCrystal(m, b.x + rr * std::cos(a), b.z + rr * std::sin(a), ww, 1.0f, b.height * float(rng.range(0.16, 0.30)), a, kCrystals[(b.seed + uint32_t(k)) % 4],
                          k % 2 == 0, ruins);
        }
        m.add(ArchShape::TaperBox, PartKind::Facade, b.x, b.z, rBase * 0.62f, rBase * 0.62f, 1.0f, 6.5f, 0.39f, {0.20f, 0.18f, 0.28f}, 1.0f).shades = true;
        return;
    }
    // A hall of dark faceted stone at the foot, where they live, and the crystals they grow over it.
    const float hallH = std::min(b.height * 0.32f, 3.0f + 2.0f * float(rng.uniform()));
    const float hallW = b.halfW * 0.72f, hallD = b.halfD * 0.72f;
    m.add(ArchShape::TaperBox, PartKind::Facade, b.x, b.z + b.halfD * 0.12f, hallW, hallD * 0.8f, 1.0f, 1.0f + hallH, 0.0f, {0.21f, 0.19f, 0.27f}, 1.0f).shades = true;
    m.add(ArchShape::BevelBox, PartKind::Stone, b.x, b.z + b.halfD * 0.12f, hallW * 0.70f, hallD * 0.56f, 1.0f + hallH - 0.05f, 1.0f + hallH + 0.35f, 0.0f,
          scaled(kBasalt, 1.4f));
    const float w = rBase * (b.style == 1 ? 0.30f : 0.36f);
    const float main = std::max(b.height, hallH + 4.0f);
    const float mx = b.x + (b.halfW - w * 1.45f) * float(rng.range(-0.5, 0.5)), mz = b.z - (b.halfD - w * 1.45f) * 0.45f;
    vessikCrystal(m, mx, mz, w, 1.0f, main, float(rng.range(0.0, 1.5)), c, true, ruins);
    const int others = 2 + int(rng.uniform() * 3.99);
    for (int k = 0; k < others; ++k) {
        const float ww = w * float(rng.range(0.32, 0.62));
        for (int attempt = 0; attempt < 8; ++attempt) {
            const float x = b.x + (b.halfW - ww * 1.45f) * float(rng.range(-1.0, 1.0)), z = b.z + (b.halfD - ww * 1.45f) * float(rng.range(-1.0, 1.0));
            if (std::hypot(x - mx, z - mz) < (w + ww) * 1.42f) continue;
            vessikCrystal(m, x, z, ww, 1.0f, std::max(main * float(rng.range(0.28, 0.66)), 2.0f + ww * 3.0f), float(rng.range(0.0, 1.5)),
                          kCrystals[(b.seed >> (k + 1)) % 4], rng.uniform() < 0.4, ruins);
            break;
        }
    }
}

// ---------------------------------------------------------------------------------------------
// Taluun: terraces of clay, each a little behind the one under it, rimmed in white, under striped
// awnings, gardens along their edges; on the higher ones a round platform moored in the air, lit from
// beneath.

const Rgb kClays[4] = {{0.80f, 0.54f, 0.32f}, {0.74f, 0.42f, 0.27f}, {0.88f, 0.72f, 0.48f}, {0.80f, 0.56f, 0.46f}};
const Rgb kRim{0.93f, 0.90f, 0.84f};
const Rgb kCloths[4] = {{0.95f, 0.62f, 0.15f}, {0.80f, 0.18f, 0.13f}, {0.14f, 0.55f, 0.58f}, {0.24f, 0.25f, 0.58f}};

// A platform of radius r moored at (x, z) from `bottom` to `top`, a pavilion on it when there is room.
void taluunPlatform(Parts& m, float x, float z, float r, float bottom, float top, Rgb cloth, bool pavilion) {
    const float deck = std::min(0.9f, (top - bottom) * 0.3f);
    m.add(ArchShape::Cone, PartKind::Stone, x, z, r * 0.78f, r * 0.78f, bottom, bottom + deck * 1.4f, 0.0f, scaled(kRim, 0.92f)).shades = true;
    // The keel under it, pointed downwards: a cone turned over is not a primitive, so a ring of
    // shrinking discs.
    for (int k = 0; k < 3; ++k) {
        const float rr = r * (0.62f - 0.18f * float(k));
        m.add(ArchShape::Cylinder, PartKind::Stone, x, z, rr, rr, bottom - 0.45f * float(k + 1), bottom - 0.45f * float(k), 0.0f, scaled(kRim, 0.8f - 0.08f * float(k)));
    }
    m.add(ArchShape::Cylinder, PartKind::Beacon, x, z, r * 0.16f, r * 0.16f, bottom - 1.55f, bottom - 1.30f, 0.0f, {1.0f, 0.78f, 0.40f});
    m.add(ArchShape::Cylinder, PartKind::Stone, x, z, r, r, bottom + deck * 0.6f, bottom + deck * 1.4f, 0.0f, kRim).shades = true;
    m.add(ArchShape::Cylinder, PartKind::Lamp, x, z, r * 1.0f, r * 1.0f, bottom + deck * 0.45f, bottom + deck * 0.62f, 0.0f, {1.0f, 0.80f, 0.45f});
    const float floorY = bottom + deck * 1.4f;
    if (pavilion && top - floorY > 2.4f) {
        const float pr = r * 0.62f;
        for (int k = 0; k < 6; ++k) {
            const float a = kTau * float(k) / 6.0f;
            m.add(ArchShape::Cylinder, PartKind::Metal, x + pr * 0.92f * std::cos(a), z + pr * 0.92f * std::sin(a), 0.12f, 0.12f, floorY, top - (top - floorY) * 0.38f,
                  0.0f, {0.36f, 0.24f, 0.16f});
        }
        m.add(ArchShape::Cone, PartKind::Roof, x, z, pr * 1.08f, pr * 1.08f, top - (top - floorY) * 0.42f, top, 0.0f, cloth, 1.0f);
    } else {
        m.add(ArchShape::Foliage, PartKind::Foliage, x, z, r * 0.6f, r * 0.6f, floorY - 0.1f, std::min(top, floorY + 1.6f), 0.0f, {0.95f, 1.0f, 0.9f});
    }
    // The moorings: thin cables down to the roof under it.
    for (int k = 0; k < 3; ++k) {
        const float a = kTau * float(k) / 3.0f + 0.5f;
        m.add(ArchShape::Cylinder, PartKind::Metal, x + r * 0.7f * std::cos(a), z + r * 0.7f * std::sin(a), 0.04f, 0.04f, bottom - 6.0f, bottom + deck, 0.0f,
              {0.30f, 0.26f, 0.22f});
    }
}

void taluunBuilding(Parts& m, const Building& b, bool ruins) {
    Rng rng(hashCombine(uint64_t(b.seed), 0x54414C55ull));
    const Rgb clay = mixRgb(kClays[b.seed % 4], kClays[(b.seed >> 4) % 4], float(rng.uniform()) * 0.35f);
    const Rgb cloth = kCloths[(b.seed >> 2) % 4];
    const bool landmark = b.style == kAlienLandmark;
    const bool floats = !ruins && (landmark || b.style == 1 || b.style == 3) && b.height > 9.0f;
    // The terraces take the lower part of the height when a platform floats above them.
    const bool pavilion = !floats && !ruins && b.height > 8.0f;
    const float built = floats ? b.height * (landmark ? 0.58f : 0.62f) : pavilion ? b.height - 3.0f : b.height;
    const int levels = std::clamp(int(built / (landmark ? 5.5f : 4.2f)), 1, landmark ? 9 : 5);
    const float levelH = built / float(levels);
    float hw = b.halfW * 0.96f, hd = b.halfD * 0.96f, cz = b.z;
    const float shrink = landmark ? 0.11f : 0.17f;
    for (int k = 0; k < levels; ++k) {
        const float bottom = float(k) * levelH, top = bottom + levelH - 0.3f;
        if (ruins && k > 0 && rng.uniform() < 0.5) break;
        if (k == 0) {
            // The door at the front, under a short awning.
            const float face = cz + hd, dh = std::min(2.4f, top * 0.7f);
            m.add(ArchShape::BevelBox, PartKind::Metal, b.x, face + 0.02f, std::min(0.7f, hw * 0.3f), 0.12f, 0.0f, dh, 0.0f, {0.22f, 0.13f, 0.08f});
            if (!ruins)
                m.add(ArchShape::SlantRoof, PartKind::Roof, b.x, std::min(face + 0.22f, b.z + b.halfD - 0.02f), std::min(1.2f, hw * 0.45f), 0.25f, std::min(dh + 0.1f, top - 0.4f), std::min(dh + 0.5f, top),
                      float(kPi), cloth, 1.0f);
        }
        LoftSpec walls;
        walls.exponent = 7.0f;
        walls.taper = 0.96f;
        walls.loftBottom = bottom;
        walls.loftTop = top;
        m.loft(LoftKind::Body, PartKind::Facade, b.x, cz, hw, hd, k == 0 ? -2.0f : bottom - 0.2f, top, clay, 0.0f, walls).shades = true;
        m.loft(LoftKind::Band, PartKind::Stone, b.x, cz, hw * 0.96f, hd * 0.96f, top - 0.02f, top + 0.32f, kRim, 0.0f, walls, 0.12f).shades = true;
        // The next one stands back, mostly from the front, leaving a terrace there.
        const float nhw = hw * (1.0f - shrink * 0.6f), nhd = hd * (1.0f - shrink);
        const float ncz = cz - (hd - nhd) * 0.55f;
        if (!ruins && k + 1 < levels) {
            // Along the front of the terrace: a garden, and an awning on poles over a door.
            const float front = cz + hd * 0.96f * 0.96f - 0.5f, back = ncz + nhd;
            const float depth = std::max(0.0f, front - back);
            if (depth > 1.8f) {
                m.add(ArchShape::BevelBox, PartKind::Foliage, b.x - hw * 0.55f, front - 0.35f, hw * 0.3f, 0.35f, top + 0.3f, top + 0.95f, 0.0f, {0.9f, 1.0f, 0.86f});
                m.add(ArchShape::Foliage, PartKind::Foliage, b.x + hw * 0.62f, front - 0.6f, 0.9f, 0.6f, top + 0.3f, top + 2.2f, 0.0f, {0.95f, 1.0f, 0.88f});
                const float aw = std::min(nhw * 0.45f, 3.5f);
                const float ax = b.x + nhw * float(rng.range(-0.3, 0.3));
                m.add(ArchShape::SlantRoof, PartKind::Roof, ax, back + std::min(depth, 2.4f) * 0.5f, aw, std::min(depth, 2.4f) * 0.5f, top + 2.6f, top + 3.1f,
                      float(kPi), cloth, 1.0f);
                for (float s : {-1.0f, 1.0f})
                    m.add(ArchShape::Cylinder, PartKind::Metal, ax + s * (aw - 0.15f), back + std::min(depth, 2.4f) - 0.15f, 0.07f, 0.07f, top + 0.3f, top + 2.65f, 0.0f,
                          {0.36f, 0.24f, 0.16f});
            }
        }
        if (k + 1 < levels) {
            hw = nhw;
            hd = nhd;
            cz = ncz;
        }
    }
    const float roofY = float(levels) * levelH;
    if (!floats) {
        if (pavilion) {
            // A light pavilion of cloth on the roof.
            const float pr = std::min(hw, hd) * 0.42f;
            for (int k = 0; k < 4; ++k) {
                const float a = kTau * (float(k) + 0.5f) / 4.0f;
                m.add(ArchShape::Cylinder, PartKind::Metal, b.x + pr * std::cos(a), cz + pr * std::sin(a), 0.09f, 0.09f, roofY, roofY + 2.0f, 0.0f, {0.36f, 0.24f, 0.16f});
            }
            m.add(ArchShape::HipRoof, PartKind::Roof, b.x, cz, pr * 1.25f, pr * 1.25f, roofY + 1.9f, roofY + 2.9f, float(kPi) * 0.25f, cloth, 1.0f);
        }
        return;
    }
    // The platforms moored above: one over a house, three over the landmark, each higher and smaller.
    const int platforms = landmark ? 3 : 1;
    const float room = b.height - roofY;
    float r = std::min(hw, hd) * (landmark ? 1.25f : 1.1f);
    r = std::min(r, std::min(b.halfW, b.halfD) * 0.95f);
    for (int k = 0; k < platforms; ++k) {
        const float slot = room / float(platforms);
        const float bottom = roofY + slot * float(k) + std::min(5.0f, slot * 0.38f);
        const float top = roofY + slot * float(k + 1);
        taluunPlatform(m, b.x, cz, r, bottom, top, kCloths[(b.seed + uint32_t(k)) % 4], k == platforms - 1 || !landmark);
        r *= 0.78f;
    }
}

}  // namespace

void shapeAlienSite(Site& site) {
    if (site.buildings.empty()) return;
    size_t middle = 0;
    double nearest = 1e30;
    for (size_t i = 0; i < site.buildings.size(); ++i) {
        Building& b = site.buildings[i];
        const float narrow = std::min(b.halfW, b.halfD);
        switch (site.people) {
        case People::Oomri: b.height = std::max(b.height * 0.72f, narrow * 1.05f + 1.0f); break;
        case People::Vessik: b.height = std::max(b.height * 1.45f, narrow * 2.2f + 3.0f); break;
        case People::Taluun: b.height = std::max(b.height, 5.0f); break;
        case People::Human: break;
        }
        // The landmark wants room: a lot at least as wide as most.
        const double d = std::hypot(double(b.x), double(b.z)) - 2.0 * double(narrow);
        if (d < nearest) {
            nearest = d;
            middle = i;
        }
    }
    Building& mark = site.buildings[middle];
    mark.style = kAlienLandmark;
    const float narrow = std::min(mark.halfW, mark.halfD);
    const float factor = site.people == People::Vessik ? 2.4f : site.people == People::Oomri ? 1.7f : 2.0f;
    const float least = site.people == People::Vessik ? 34.0f : site.people == People::Oomri ? narrow * 1.9f + 4.0f : 22.0f;
    mark.height = std::min(std::max(mark.height * factor, least), 420.0f);
}

void alienBuildingParts(std::vector<ArchPart>& out, const Site& site, const Building& b, int index, bool ruins) {
    Parts m(out, index, float(b.seed % 4096) / 4096.0f);
    switch (site.people) {
    case People::Oomri: oomriBuilding(m, b, ruins); break;
    case People::Vessik: vessikBuilding(m, b, ruins); break;
    case People::Taluun: taluunBuilding(m, b, ruins); break;
    case People::Human: break;
    }
}

}  // namespace wx
