#include "planet/alien_parts.h"

#include <algorithm>
#include <cmath>

#include "core/hash.h"
#include "core/math.h"
#include "planet/site_obstacles.h"

namespace wx {

namespace {

constexpr float kTau = float(2.0 * kPi);

struct Rgb {
    float r, g, b;
};
Rgb mixRgb(Rgb a, Rgb b, float t) { return {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t}; }
Rgb scaled(Rgb a, float k) { return {a.r * k, a.g * k, a.b * k}; }

// A rectangle of a house, in the site's metres: its centre and its half sides.
struct Block {
    float x, z, hw, hd;
};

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

    // How many parts there are so far, and the parts added since `from` turned by `angle` about (x, z).
    size_t mark() const { return out_.size(); }
    void turn(size_t from, float x, float z, float angle) {
        const float c = std::cos(angle), s = std::sin(angle);
        for (size_t k = from; k < out_.size(); ++k) {
            ArchPart& p = out_[k];
            const float dx = p.x - x, dz = p.z - z;
            p.x = x + dx * c - dz * s;
            p.z = z + dx * s + dz * c;
            p.yaw += angle;
        }
    }

private:
    std::vector<ArchPart>& out_;
    int building_;
    float seed_;
    ArchPart scratch_;
};

// ---------------------------------------------------------------------------------------------
// Oomri: shells grown in clusters of bulbs, each swelling from a ring of coral and closing in a cap,
// ringed by growth bands, with a low round portal; lantern pods on stalks round them. Their shells
// take the colours of the sea floor, their caps a stronger colour of their own, so that from the air a
// town is a reef of tints and not a field of grey; and a house is grown in one of four habits.

const Rgb kShells[6] = {{0.92f, 0.85f, 0.72f}, {0.94f, 0.62f, 0.50f}, {0.54f, 0.78f, 0.66f},
                        {0.92f, 0.73f, 0.42f}, {0.84f, 0.58f, 0.64f}, {0.50f, 0.68f, 0.74f}};
const Rgb kCaps[5] = {{0.74f, 0.36f, 0.22f}, {0.30f, 0.56f, 0.48f}, {0.88f, 0.66f, 0.28f}, {0.58f, 0.34f, 0.46f}, {0.96f, 0.93f, 0.86f}};
const Rgb kCoral{0.62f, 0.46f, 0.40f}, kPod{0.66f, 1.0f, 0.52f};

// How a house is grown: 0 a cluster of bulbs, 1 a tall twisted conch, 2 a wide low limpet, 3 a bulb
// grown on a bulb. The landmark is always the hive.
int oomriHabit(const Building& b) {
    if (b.style == kAlienLandmark) return -1;
    const uint32_t h = uint32_t(mix64(uint64_t(b.seed) * 0x9E37ull + 0x4F48ull));
    const uint32_t pick = h % 100;
    return pick < 42 ? 0 : pick < 60 ? 1 : pick < 80 ? 2 : 3;
}

struct BulbForm {
    float taper = 0.58f, bulge = 0.30f, exponent = 2.0f, twist = 0.0f;
    float bottom = 0.0f;    // where its body starts: above 0 it is grown on another
    float capShare = 1.0f;  // of the cap's height to the radius of its top
};

// One bulb of radius r standing at (x, z), its cap at `top`. Its widest part stays inside r.
void oomriBulb(Parts& m, float x, float z, float r, float top, Rgb shell, Rgb cap, float seed, bool ruins, bool door, float doorYaw, BulbForm form = {}) {
    LoftSpec body;
    body.exponent = form.exponent;
    body.taper = form.taper;
    body.bulge = form.bulge;
    body.twist = form.twist;
    const float capR = r * body.taper;
    const float wallTop = std::max(top - capR * (1.05f + 0.25f * seed) * form.capShare, std::max(form.bottom + 1.0f, std::min(1.4f, top * 0.6f)));
    const float capH = top - wallTop;
    body.loftBottom = form.bottom;
    body.loftTop = wallTop;
    // The bulge swells the outline by (1 + bulge) at mid-height over a mean scale (1 + taper) / 2.
    const float fit = 1.0f / std::max(1.0f, (0.5f * (1.0f + body.taper)) * (1.0f + body.bulge));
    if (form.bottom <= 0.0f) m.loft(LoftKind::Body, PartKind::Stone, x, z, r * 1.0f, r * 1.0f, -1.5f, 0.35f, kCoral, 0.0f, LoftSpec{}).shades = true;
    m.loft(LoftKind::Body, PartKind::Facade, x, z, r * fit, r * fit, form.bottom, wallTop, shell, 0.0f, body).shades = true;
    // Growth bands round it, a little proud of the shell, in the colour of its cap.
    const int bands = std::clamp(int((wallTop - form.bottom) / 2.6f), 1, 6);
    for (int k = 1; k <= bands; ++k) {
        const float y = form.bottom + (wallTop - form.bottom) * float(k) / float(bands + 1);
        m.loft(LoftKind::Band, PartKind::Roof, x, z, r * fit, r * fit, y - 0.11f, y + 0.11f, mixRgb(scaled(shell, 0.8f), cap, 0.45f), 1.0f, body, 0.10f);
    }
    if (!ruins || seed > 0.5f) {
        m.add(ArchShape::Dome, PartKind::Roof, x, z, capR * fit * 1.02f, capR * fit * 1.02f, wallTop - 0.05f, wallTop + capH, 0.0f, cap).shades = true;
        // The small vent that crowns it.
        m.add(ArchShape::Cylinder, PartKind::Glass, x, z, capR * 0.16f, capR * 0.16f, wallTop + capH * 0.80f, top, 0.0f, kPod);
    }
    if (door) {
        const float reach = r * fit * 0.98f;
        const float dx = -std::sin(doorYaw) * reach, dz = std::cos(doorYaw) * reach;
        const float dh = std::min(2.8f, (wallTop - form.bottom) * 0.7f);
        m.add(ArchShape::Arch, PartKind::Stone, x + dx, z + dz, std::min(1.25f, r * 0.35f), 0.55f, form.bottom, form.bottom + dh, doorYaw, scaled(kCoral, 0.8f));
        m.add(ArchShape::BevelBox, PartKind::Lamp, x + dx * 0.97f, z + dz * 0.97f, std::min(0.85f, r * 0.24f), 0.2f, form.bottom, form.bottom + dh * 0.8f, doorYaw,
              {0.70f, 1.0f, 0.55f});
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
    const Rgb shell = mixRgb(kShells[b.seed % 6], kShells[(b.seed >> 3) % 6], float(rng.uniform()) * 0.3f);
    const Rgb cap = kCaps[(b.seed >> 6) % 5];
    const float rBase = std::min(b.halfW, b.halfD);
    if (b.style == kAlienLandmark) {
        // The great hive: three bulbs one upon the other, buttressed by roots, crowned by pods.
        const float r0 = rBase * 0.92f;
        const float h0 = b.height * 0.48f, h1 = b.height * 0.78f;
        const Rgb hive = mixRgb(shell, {0.95f, 0.80f, 0.62f}, 0.35f);
        oomriBulb(m, b.x, b.z, r0, h0, hive, cap, seed, ruins, true, 0.0f);
        if (!ruins) {
            LoftSpec upper;
            upper.exponent = 2.0f;
            upper.taper = 0.6f;
            upper.bulge = 0.25f;
            upper.loftBottom = h0 - r0 * 0.3f;
            upper.loftTop = h1;
            const float r1 = r0 * 0.48f;
            m.loft(LoftKind::Body, PartKind::Facade, b.x, b.z, r1, r1, h0 - r0 * 0.3f, h1, mixRgb(hive, {0.95f, 0.92f, 0.86f}, 0.3f), 0.0f, upper).shades = true;
            for (int k = 1; k <= 3; ++k) {
                const float y = upper.loftBottom + (h1 - upper.loftBottom) * float(k) / 4.0f;
                m.loft(LoftKind::Band, PartKind::Roof, b.x, b.z, r1, r1, y - 0.12f, y + 0.12f, cap, 1.0f, upper, 0.12f);
            }
            const float r2 = r1 * 0.6f;
            m.add(ArchShape::Dome, PartKind::Roof, b.x, b.z, r2, r2, h1 - 0.1f, b.height - 2.5f, 0.0f, cap).shades = true;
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
    const int habit = oomriHabit(b);
    // A low wall of coral round the yard, grown in a curve and not built along the lot, its front left
    // open: a ring of short pieces along the oval the lot holds, each of its own height.
    if (!ruins && rng.uniform() < 0.55) {
        const Rgb wall = mixRgb(kCoral, cap, 0.25f);
        const float h = float(rng.range(0.6, 1.1));
        const float ax = b.halfW - 0.35f, az = b.halfD - 0.35f, gap = float(rng.range(0.45, 0.8));
        const float from = float(kPi) * 0.5f + gap, to = float(kPi) * 2.5f - gap;
        const int pieces = std::clamp(int((ax + az) * 1.1f), 8, 22);
        for (int k = 0; k < pieces; ++k) {
            const float t0 = from + (to - from) * float(k) / float(pieces), t1 = from + (to - from) * float(k + 1) / float(pieces);
            const float x0 = b.x + ax * std::cos(t0), z0 = b.z + az * std::sin(t0), x1 = b.x + ax * std::cos(t1), z1 = b.z + az * std::sin(t1);
            const float half = 0.5f * std::hypot(x1 - x0, z1 - z0) + 0.08f;
            m.add(ArchShape::BevelBox, PartKind::Stone, 0.5f * (x0 + x1), 0.5f * (z0 + z1), half, 0.28f, -0.3f, h * float(rng.range(0.8, 1.15)),
                  std::atan2(z1 - z0, x1 - x0), wall);
        }
    }
    float cx = b.x, cz = b.z, r0 = rBase;
    if (habit == 1) {
        // A conch: one tall narrow shell, twisted, with two small bulbs at its foot.
        r0 = rBase * float(rng.range(0.42, 0.55));
        cx = b.x + (b.halfW - r0) * float(rng.range(-0.4, 0.4));
        cz = b.z + (b.halfD - r0) * float(rng.range(-0.5, 0.1));
        BulbForm conch;
        conch.taper = 0.22f;
        conch.bulge = 0.12f;
        conch.exponent = 2.7f;
        conch.twist = float(rng.range(0.8, 1.6)) * (rng.uniform() < 0.5 ? -1.0f : 1.0f);
        conch.capShare = 2.2f;
        oomriBulb(m, cx, cz, r0, b.height, shell, cap, seed, ruins, true, 0.0f, conch);
    } else if (habit == 2) {
        // A limpet: one wide low shell over the lot, ribbed, its cap broad.
        r0 = rBase * 0.9f;
        BulbForm limpet;
        limpet.taper = 0.82f;
        limpet.bulge = 0.10f;
        limpet.capShare = 0.45f;
        oomriBulb(m, cx, cz, r0, std::min(b.height, r0 * 0.75f + 2.0f), shell, cap, seed, ruins, true, 0.0f, limpet);
    } else if (habit == 3) {
        // A bulb grown upon a bulb, the upper one in a second tint.
        r0 = rBase * 0.70f;
        cx = b.x + (b.halfW - r0) * float(rng.range(-0.5, 0.5));
        cz = b.z - (b.halfD - r0) * 0.4f;
        const float lowTop = b.height * float(rng.range(0.45, 0.58));
        BulbForm low;
        low.capShare = 0.5f;
        oomriBulb(m, cx, cz, r0, lowTop, shell, mixRgb(shell, cap, 0.5f), seed, ruins, true, 0.0f, low);
        if (!ruins) {
            BulbForm high;
            high.bottom = lowTop - 0.6f;
            high.taper = 0.5f;
            oomriBulb(m, cx, cz, r0 * 0.55f, b.height, kShells[(b.seed >> 9) % 6], cap, float(rng.uniform()), ruins, false, 0.0f, high);
        }
    } else {
        // A cluster: the main bulb somewhere towards the back of the lot, its door to the front (+z).
        r0 = rBase * (b.style == 2 ? 0.78f : float(rng.range(0.52, 0.68)));
        cx = b.x + (b.halfW - r0) * float(rng.range(-0.7, 0.7));
        cz = b.z - (b.halfD - r0) * float(rng.range(0.2, 0.7));
        oomriBulb(m, cx, cz, r0, b.height, shell, cap, seed, ruins, true, 0.0f);
    }
    // Smaller bulbs round it, each in a tint of its own.
    const int others = habit == 2 ? int(rng.uniform() * 1.5) : habit == 1 ? 2 : b.style == 2 ? 1 : 1 + int(rng.uniform() * 3.99);
    for (int k = 0; k < others; ++k) {
        const float r1 = std::max(1.0f, r0 * float(rng.range(habit == 1 ? 0.55 : 0.36, habit == 1 ? 0.85 : 0.6)));
        // Somewhere in the lot clear of the main bulb.
        for (int attempt = 0; attempt < 12; ++attempt) {
            const float x = b.x + (b.halfW - r1) * float(rng.range(-1.0, 1.0)), z = b.z + (b.halfD - r1) * float(rng.range(-1.0, 1.0));
            if (std::hypot(x - cx, z - cz) < r0 * 0.92f + r1 * 0.75f) continue;
            const float h = std::max(b.height * float(rng.range(0.25, 0.6)), r1 * 1.3f + 1.0f);
            oomriBulb(m, x, z, r1, std::min(h, b.height), mixRgb(shell, kShells[(b.seed >> (5 + k)) % 6], 0.6f), kCaps[(b.seed >> (8 + k)) % 5], float(rng.uniform()),
                      ruins, rng.uniform() < 0.5, float(rng.rangeInt(0, 3)) * float(kPi) * 0.5f);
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
    // The stepped plinth of basalt, in one of three plans so that from the air a town is not a grid of
    // lots: the whole lot, a star of two squares (the plan of their crystals), or two slabs that
    // overlap at a corner. `on` tells whether a point stands on it, with a margin.
    const int plan = b.style == kAlienLandmark ? 0 : int(mix64(uint64_t(b.seed) * 0x5653ull + 0x504Cull) % 3);
    const float star = std::min(b.halfW, b.halfD) * 0.97f / 1.42f;
    const Block slabA{b.x - b.halfW * 0.25f, b.z - b.halfD * 0.2f, b.halfW * 0.72f, b.halfD * 0.77f};
    const Block slabB{b.x + b.halfW * 0.3f, b.z + b.halfD * 0.35f, b.halfW * 0.66f, b.halfD * 0.6f};
    auto inBlock = [](const Block& k, float x, float z, float margin) { return std::fabs(x - k.x) < k.hw - margin && std::fabs(z - k.z) < k.hd - margin; };
    auto on = [&](float x, float z, float margin) {
        if (plan == 1) return std::fabs(x - b.x) < star - margin && std::fabs(z - b.z) < star - margin;
        if (plan == 2) return inBlock(slabA, x, z, margin) || inBlock(slabB, x, z, margin);
        return std::fabs(x - b.x) < b.halfW * 0.86f - margin && std::fabs(z - b.z) < b.halfD * 0.86f - margin;
    };
    if (plan == 1) {
        for (int k = 0; k < 2; ++k) {
            const float turn = float(k) * float(kPi) * 0.25f;
            m.add(ArchShape::BevelBox, PartKind::Stone, b.x, b.z, star, star, -2.0f, 0.55f, turn, kBasalt).shades = true;
            m.add(ArchShape::BevelBox, PartKind::Stone, b.x, b.z, star * 0.88f, star * 0.88f, 0.55f, 1.05f, turn, scaled(kBasalt, 1.25f)).shades = true;
        }
    } else if (plan == 2) {
        for (const Block& k : {slabA, slabB}) {
            m.add(ArchShape::BevelBox, PartKind::Stone, k.x, k.z, k.hw, k.hd, -2.0f, 0.55f, 0.0f, kBasalt).shades = true;
            m.add(ArchShape::BevelBox, PartKind::Stone, k.x, k.z, k.hw - 0.5f, k.hd - 0.5f, 0.55f, 1.05f, 0.0f, scaled(kBasalt, 1.25f)).shades = true;
        }
    } else {
        m.add(ArchShape::BevelBox, PartKind::Stone, b.x, b.z, b.halfW * 0.97f, b.halfD * 0.97f, -2.0f, 0.55f, 0.0f, kBasalt).shades = true;
        m.add(ArchShape::BevelBox, PartKind::Stone, b.x, b.z, b.halfW * 0.86f, b.halfD * 0.86f, 0.55f, 1.05f, 0.0f, scaled(kBasalt, 1.25f)).shades = true;
    }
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
    // On a star the hall is square and turned with its points; on two slabs it stands on the larger.
    const float hallH = std::min(b.height * 0.32f, 3.0f + 2.0f * float(rng.uniform()));
    const Block hall = plan == 1 ? Block{b.x, b.z, star * 0.74f, star * 0.74f}
                     : plan == 2 ? Block{slabA.x, slabA.z + slabA.hd * 0.1f, slabA.hw * 0.72f, slabA.hd * 0.62f}
                                 : Block{b.x, b.z + b.halfD * 0.12f, b.halfW * 0.72f, b.halfD * 0.72f * 0.8f};
    const float hallYaw = plan == 1 ? float(kPi) * 0.25f : 0.0f;
    m.add(ArchShape::TaperBox, PartKind::Facade, hall.x, hall.z, hall.hw, hall.hd, 1.0f, 1.0f + hallH, hallYaw, {0.21f, 0.19f, 0.27f}, 1.0f).shades = true;
    m.add(ArchShape::BevelBox, PartKind::Stone, hall.x, hall.z, hall.hw * 0.70f, hall.hd * 0.70f, 1.0f + hallH - 0.05f, 1.0f + hallH + 0.35f, hallYaw,
          scaled(kBasalt, 1.4f));
    const float w = rBase * (b.style == 1 ? 0.30f : 0.36f) * (plan == 0 ? 1.0f : 0.82f);
    const float main = std::max(b.height, hallH + 4.0f);
    float mx = b.x + (b.halfW - w * 1.45f) * float(rng.range(-0.5, 0.5)), mz = b.z - (b.halfD - w * 1.45f) * 0.45f;
    if (plan == 1) mx = b.x, mz = b.z;
    if (plan == 2) mx = slabA.x + (slabA.hw - w * 1.45f) * float(rng.range(-0.4, 0.4)), mz = slabA.z - (slabA.hd - w * 1.45f) * 0.4f;
    vessikCrystal(m, mx, mz, w, 1.0f, main, float(rng.range(0.0, 1.5)), c, true, ruins);
    const int others = 2 + int(rng.uniform() * 3.99);
    for (int k = 0; k < others; ++k) {
        const float ww = w * float(rng.range(0.32, 0.62));
        for (int attempt = 0; attempt < 8; ++attempt) {
            const float x = b.x + (b.halfW - ww * 1.45f) * float(rng.range(-1.0, 1.0)), z = b.z + (b.halfD - ww * 1.45f) * float(rng.range(-1.0, 1.0));
            if (std::hypot(x - mx, z - mz) < (w + ww) * 1.42f || !on(x, z, ww * 0.9f)) continue;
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

// What a Taluun roof carries, the side they show the sky: a garden of beds in rows with a tree, a
// court under a great striped awning laid with rugs, a basin of water among pots, cloths hung out to
// dry over a mosaic floor, the round vats of a dyer, each of its own strong colour, or spices and
// fruit spread out to dry in patches. Within hw, hd of (x, z), from `y` to `top`.
void taluunRoof(Parts& m, Rng& rng, float x, float z, float hw, float hd, float y, float top, Rgb cloth, bool terrace) {
    const Rgb wood{0.36f, 0.24f, 0.16f};
    const float room = top - y;
    if (hw < 1.6f || hd < 1.6f || room < 0.8f) return;
    const int motif = terrace ? (rng.uniform() < 0.6 ? 1 : 2) : rng.rangeInt(0, 5);
    switch (motif) {
    case 4: {
        // A dyer's vats: rows of round tubs rimmed in white, each of its own colour (style 2: the dye).
        static const Rgb kDyes[5] = {{0.12f, 0.16f, 0.52f}, {0.90f, 0.62f, 0.08f}, {0.66f, 0.10f, 0.12f}, {0.16f, 0.48f, 0.30f}, {0.52f, 0.16f, 0.46f}};
        const float r = std::clamp(std::min(hw, hd) * 0.22f, 0.55f, 0.95f), pitch = r * 2.0f + 0.45f;
        const int nx = std::clamp(int(hw * 2.0f / pitch), 1, 6), nz = std::clamp(int(hd * 2.0f / pitch), 1, 6);
        const int palette = rng.rangeInt(0, 4);
        for (int i = 0; i < nx; ++i)
            for (int k = 0; k < nz; ++k) {
                if (rng.uniform() < 0.15) continue;
                const float vx = x + (float(i) - 0.5f * float(nx - 1)) * pitch, vz = z + (float(k) - 0.5f * float(nz - 1)) * pitch;
                const Rgb dye = kDyes[(palette + (rng.uniform() < 0.55 ? 0 : rng.rangeInt(1, 4))) % 5];
                m.add(ArchShape::Cylinder, PartKind::Stone, vx, vz, r, r, y - 0.05f, y + 0.45f, 0.0f, kRim);
                m.add(ArchShape::Cylinder, PartKind::Roof, vx, vz, r * 0.82f, r * 0.82f, y + 0.2f, y + 0.42f, 0.0f, dye, 2.0f);
            }
        break;
    }
    case 5: {
        // Spices and fruit spread out to dry on mats in patches of colour (style 3), a basket here and there.
        static const Rgb kSpread[5] = {{0.86f, 0.42f, 0.08f}, {0.70f, 0.12f, 0.08f}, {0.92f, 0.76f, 0.16f}, {0.42f, 0.30f, 0.14f}, {0.56f, 0.60f, 0.20f}};
        const int patches = rng.rangeInt(3, 7);
        for (int k = 0; k < patches; ++k) {
            const float pw = hw * float(rng.range(0.15, 0.32)), pd = hd * float(rng.range(0.15, 0.32));
            const float px = x + (hw - pw) * float(rng.range(-0.95, 0.95)), pz = z + (hd - pd) * float(rng.range(-0.95, 0.95));
            m.add(ArchShape::BevelBox, PartKind::Roof, px, pz, pw, pd, y - 0.02f, y + 0.07f, 0.0f, kSpread[rng.rangeInt(0, 4)], 3.0f);
        }
        for (int k = 0; k < 3; ++k) {
            const float bx = x + hw * float(rng.range(-0.8, 0.8)), bz = z + hd * float(rng.range(-0.8, 0.8));
            m.add(ArchShape::Cylinder, PartKind::Metal, bx, bz, 0.3f, 0.3f, y, y + 0.45f, 0.0f, {0.62f, 0.46f, 0.26f});
        }
        break;
    }
    case 0: {
        // Beds in rows, a path between each, and a tree in one corner.
        const bool alongX = hw >= hd;
        const float length = (alongX ? hw : hd) * 0.85f, across = (alongX ? hd : hw) * 0.85f;
        const int rows = std::clamp(int(across / 1.4f), 1, 6);
        for (int k = 0; k < rows; ++k) {
            const float v = -across + across * (2.0f * float(k) + 1.0f) / float(rows);
            const float bx = alongX ? x : x + v, bz = alongX ? z + v : z;
            m.add(ArchShape::BevelBox, PartKind::Stone, bx, bz, alongX ? length : 0.42f, alongX ? 0.42f : length, y - 0.05f, y + 0.35f, 0.0f, {0.60f, 0.38f, 0.24f});
            m.add(ArchShape::BevelBox, PartKind::Foliage, bx, bz, alongX ? length * 0.97f : 0.36f, alongX ? 0.36f : length * 0.97f, y + 0.3f,
                  y + std::min(room, float(rng.range(0.5, 0.9))), 0.0f, {0.9f, 1.0f, 0.85f});
        }
        if (room > 2.5f) {
            const float tx = x + hw * 0.7f * (rng.uniform() < 0.5 ? -1.0f : 1.0f), tz = z + hd * 0.7f * (rng.uniform() < 0.5 ? -1.0f : 1.0f);
            const float r = std::min({hw * 0.3f, hd * 0.3f, 1.6f});
            m.add(ArchShape::Cylinder, PartKind::Metal, tx, tz, 0.12f, 0.12f, y, y + std::min(room, 3.2f) * 0.5f, 0.0f, wood);
            m.add(ArchShape::Foliage, PartKind::Foliage, tx, tz, r, r, y + std::min(room, 3.2f) * 0.35f, y + std::min(room, 3.2f), 0.0f, {0.95f, 1.0f, 0.88f});
        }
        break;
    }
    case 1: {
        // A court: rugs laid on the floor, an awning on four poles over part of it.
        for (int k = 0; k < 2; ++k) {
            const float rw = hw * float(rng.range(0.25, 0.45)), rd = hd * float(rng.range(0.25, 0.45));
            const float rx = x + (hw - rw) * float(rng.range(-0.9, 0.9)), rz = z + (hd - rd) * float(rng.range(-0.9, 0.9));
            m.add(ArchShape::BevelBox, PartKind::Roof, rx, rz, rw, rd, y - 0.02f, y + 0.05f, 0.0f, kCloths[rng.rangeInt(0, 3)], 1.0f);
        }
        if (room > 2.4f) {
            const float aw = hw * float(rng.range(0.45, 0.7)), ad = hd * float(rng.range(0.45, 0.7));
            const float ax = x + (hw - aw) * float(rng.range(-0.8, 0.8)), az = z + (hd - ad) * float(rng.range(-0.8, 0.8));
            const float h = std::min(room, 2.6f);
            m.add(ArchShape::SlantRoof, PartKind::Roof, ax, az, aw, ad, y + h - 0.45f, y + h, rng.uniform() < 0.5 ? 0.0f : float(kPi), cloth, 1.0f);
            for (float sx : {-1.0f, 1.0f})
                for (float sz : {-1.0f, 1.0f})
                    m.add(ArchShape::Cylinder, PartKind::Metal, ax + sx * (aw - 0.12f), az + sz * (ad - 0.12f), 0.06f, 0.06f, y, y + h - 0.3f, 0.0f, wood);
        }
        break;
    }
    case 2: {
        // A basin of water rimmed in white, pots round it.
        const float pw = hw * 0.45f, pd = hd * 0.45f;
        m.add(ArchShape::BevelBox, PartKind::Stone, x, z, pw + 0.25f, pd + 0.25f, y - 0.05f, y + 0.32f, 0.0f, kRim);
        m.add(ArchShape::BevelBox, PartKind::Water, x, z, pw, pd, y - 0.04f, y + 0.26f, 0.0f, {1, 1, 1});
        for (int k = 0; k < 4; ++k) {
            const float px = x + (k % 2 == 0 ? -1.0f : 1.0f) * (pw + 0.9f), pz = z + (k < 2 ? -1.0f : 1.0f) * (pd + 0.9f);
            if (std::fabs(px - x) > hw - 0.3f || std::fabs(pz - z) > hd - 0.3f) continue;
            m.add(ArchShape::Cylinder, PartKind::Stone, px, pz, 0.28f, 0.28f, y, y + 0.5f, 0.0f, {0.72f, 0.40f, 0.24f});
            m.add(ArchShape::Foliage, PartKind::Foliage, px, pz, 0.38f, 0.38f, y + 0.4f, y + std::min(room, 1.3f), 0.0f, {0.95f, 1.0f, 0.88f});
        }
        break;
    }
    default: {
        // Cloths hung out to dry on lines between posts, each of its own colour.
        const bool alongX = hw >= hd;
        const float length = (alongX ? hw : hd) * 0.8f;
        const int lines = std::clamp(int((alongX ? hd : hw) / 1.6f), 1, 4);
        const float h = std::min(room, 2.2f);
        for (int k = 0; k < lines; ++k) {
            const float v = ((alongX ? hd : hw) * 0.8f) * (2.0f * (float(k) + 0.5f) / float(lines) - 1.0f);
            for (float s : {-1.0f, 1.0f}) {
                const float px = alongX ? x + s * length : x + v, pz = alongX ? z + v : z + s * length;
                m.add(ArchShape::Cylinder, PartKind::Metal, px, pz, 0.05f, 0.05f, y, y + h, 0.0f, wood);
            }
            const int cloths = std::max(1, int(length / 0.9f));
            for (int c = 0; c < cloths; ++c) {
                if (rng.uniform() < 0.3) continue;
                const float u = -length + length * (2.0f * float(c) + 1.0f) / float(cloths);
                const float cx = alongX ? x + u : x + v, cz = alongX ? z + v : z + u;
                const float half = length / float(cloths) * 0.42f;
                m.add(ArchShape::BevelBox, PartKind::Roof, cx, cz, alongX ? half : 0.02f, alongX ? 0.02f : half, y + h * float(rng.range(0.25, 0.45)), y + h - 0.05f, 0.0f,
                      kCloths[rng.rangeInt(0, 3)], 1.0f);
            }
        }
        break;
    }
    }
}


// How a Taluun house is built, so that from the air a town is a patchwork and not a grid of the same
// square: 0 terraces standing back from one side, 1 wings round a court open to the sky, 2 blocks of
// different heights side by side, 3 a house under a tall wind tower, 4 a house with whitewashed domes
// on its roof, 5 a round house of rings of terraces, 6 two wings in an L round a yard, 7 a house of
// one of the other kinds turned askew on its lot. The landmark is always the stepped tower (-1).
int taluunHabit(const Building& b) {
    if (b.style == kAlienLandmark) return -1;
    const uint32_t h = uint32_t(mix64(uint64_t(b.seed) * 0x7A1Bull + 0x54ull));
    const uint32_t pick = h % 100;
    const float narrow = std::min(b.halfW, b.halfD);
    if (narrow >= 7.0f && pick < 14) return 1;
    if (pick < 28) return 0;
    if (pick < 42) return 2;
    if (pick < 52 && narrow >= 3.5f) return 3;
    if (pick < 60 && narrow >= 3.0f) return 4;
    if (pick < 73 && narrow >= 2.5f) return 5;
    if (pick < 87 && narrow >= 4.0f) return 6;
    if (narrow >= 3.0f) return 7;
    return 2;
}

// The finish of the top of a block of clay, which its walls carry as their style (alien_glsl.h): 0
// tiles in bands round a star, 1 lime wash, 2 blue glazed tiles, 3 turf, 4 rows of fired tiles, 5
// plaster painted in a strong colour. Drawn from the house's seed so that the far blocks know it too
// (settlement_renderer.cpp): the block `k` of a house takes the finish after that of block k - 1.
float taluunFinish(int k) { return float(k); }

struct StackTop {
    Block top;
    float y;   // the height of its roof
};

// A stack of `levels` terraces on `base`, from y0 up to y1, each standing back from the one under it:
// `side` 0 from the front, 1 from the left, 2 from the right, 3 all round, 4 towards a corner that
// changes from one level to the next. The freed strip of each terrace carries a garden, and an awning
// on poles against the wall above it. `door`: a door at the front of the lowest.
StackTop taluunStack(Parts& m, Rng& rng, const Block& base, float y0, float y1, int levels, int side, float shrink, Rgb clay, Rgb rim, Rgb cloth,
                     float finish, bool ruins, bool door, float exponent = 7.0f) {
    const bool round = exponent < 4.0f;
    const Rgb wood{0.36f, 0.24f, 0.16f};
    const float levelH = (y1 - y0) / float(levels);
    Block c = base;
    float roofY = y0;
    for (int k = 0; k < levels; ++k) {
        const float bottom = y0 + float(k) * levelH, top = bottom + levelH - 0.3f;
        if (ruins && k > 0 && rng.uniform() < 0.5) break;
        if (k == 0 && door) {
            // The door at the front, under a short awning.
            const float face = c.z + c.hd, dh = std::min(2.4f, (top - bottom) * 0.7f);
            m.add(ArchShape::BevelBox, PartKind::Metal, c.x, face + 0.02f, std::min(0.7f, c.hw * 0.3f), 0.12f, bottom, bottom + dh, 0.0f, {0.22f, 0.13f, 0.08f});
            if (!ruins)
                m.add(ArchShape::SlantRoof, PartKind::Roof, c.x, std::min(face + 0.22f, base.z + base.hd + 0.1f), std::min(1.2f, c.hw * 0.45f), 0.25f,
                      std::min(bottom + dh + 0.1f, top - 0.4f), std::min(bottom + dh + 0.5f, top), float(kPi), cloth, 1.0f);
        }
        LoftSpec walls;
        walls.exponent = exponent;
        walls.taper = 0.96f;
        walls.loftBottom = bottom;
        walls.loftTop = top;
        m.loft(LoftKind::Body, PartKind::Facade, c.x, c.z, c.hw, c.hd, k == 0 ? (y0 <= 0.0f ? -2.0f : y0 - 0.2f) : bottom - 0.2f, top, clay, finish, walls).shades = true;
        m.loft(LoftKind::Band, PartKind::Stone, c.x, c.z, c.hw * 0.96f, c.hd * 0.96f, top - 0.02f, top + 0.32f, rim, 0.0f, walls, 0.12f).shades = true;
        roofY = top + 0.3f;
        if (k + 1 >= levels) break;
        // The next one stands back.
        Block n = c;
        switch (side) {
        case 0:
            n.hw = c.hw * (1.0f - shrink * 0.6f), n.hd = c.hd * (1.0f - shrink);
            n.z = c.z - (c.hd - n.hd) * 0.55f;
            break;
        case 1:
        case 2:
            n.hw = c.hw * (1.0f - shrink), n.hd = c.hd * (1.0f - shrink * 0.5f);
            n.x = c.x + (c.hw - n.hw) * 0.55f * (side == 1 ? 1.0f : -1.0f);
            n.z = c.z - (c.hd - n.hd) * 0.5f;
            break;
        case 3:
            n.hw = c.hw * (1.0f - shrink * 0.8f), n.hd = c.hd * (1.0f - shrink * 0.8f);
            break;
        default: {
            n.hw = c.hw * (1.0f - shrink), n.hd = c.hd * (1.0f - shrink);
            const float sx = rng.uniform() < 0.5 ? -1.0f : 1.0f, sz = rng.uniform() < 0.5 ? -1.0f : 1.0f;
            n.x = c.x + (c.hw - n.hw) * 0.5f * sx;
            n.z = c.z + (c.hd - n.hd) * 0.5f * sz;
            break;
        }
        }
        if (!ruins && round) {
            // Round terraces: pots of shrubs round the ring the next one leaves free.
            const float ring = 0.5f * ((c.hw - n.hw) + (c.hd - n.hd));
            if (ring > 0.9f) {
                const int pots = std::clamp(int((c.hw + c.hd) * 0.9f), 4, 10);
                const float a0 = float(rng.uniform()) * kTau;
                for (int p = 0; p < pots; ++p) {
                    const float a = a0 + kTau * float(p) / float(pots);
                    const float px = c.x + (c.hw * 0.9f - ring * 0.5f) * std::cos(a) * 0.96f, pz = c.z + (c.hd * 0.9f - ring * 0.5f) * std::sin(a) * 0.96f;
                    m.add(ArchShape::Foliage, PartKind::Foliage, px, pz, 0.5f, 0.5f, top + 0.3f, top + 1.3f, 0.0f, {0.92f, 1.0f, 0.86f});
                }
            }
        } else if (!ruins) {
            // The widest strip the next one leaves free: a planter along it, a tree at one end, and
            // over a door in the wall above, an awning on poles.
            const float strips[4] = {(c.z + c.hd) - (n.z + n.hd), (n.z - n.hd) - (c.z - c.hd), (c.x + c.hw) - (n.x + n.hw), (n.x - n.hw) - (c.x - c.hw)};
            const int wide = int(std::max_element(strips, strips + 4) - strips);
            const float depth = strips[wide] - 0.5f;
            if (depth > 1.8f) {
                const bool alongX = wide < 2;
                const float sgn = wide % 2 == 0 ? 1.0f : -1.0f;
                const float length = alongX ? c.hw * 0.96f : c.hd * 0.96f;
                // The outer edge of the strip and the foot of the wall above it, across the strip.
                const float edge = alongX ? c.z + sgn * (c.hd * 0.92f - 0.35f) : c.x + sgn * (c.hw * 0.92f - 0.35f);
                const float wall = alongX ? n.z + sgn * n.hd : n.x + sgn * n.hw;
                const float along = alongX ? c.x : c.z;
                auto at = [&](float u, float v, float& px, float& pz) {
                    px = alongX ? u : v;
                    pz = alongX ? v : u;
                };
                float px, pz;
                at(along - length * 0.5f, edge, px, pz);
                m.add(ArchShape::BevelBox, PartKind::Foliage, px, pz, alongX ? length * 0.32f : 0.35f, alongX ? 0.35f : length * 0.32f, top + 0.3f, top + 0.95f, 0.0f,
                      {0.9f, 1.0f, 0.86f});
                at(along + length * 0.62f, edge - sgn * 0.25f, px, pz);
                m.add(ArchShape::Foliage, PartKind::Foliage, px, pz, 0.9f, 0.9f, top + 0.3f, top + std::min(2.2f, levelH * 0.6f), 0.0f, {0.95f, 1.0f, 0.88f});
                if (rng.uniform() < 0.75 && levelH > 3.3f) {
                    const float span = std::min(alongX ? n.hw * 0.45f : n.hd * 0.45f, 3.5f), reach = std::min(depth, 2.4f);
                    const float au = along + (alongX ? n.hw : n.hd) * float(rng.range(-0.3, 0.3)), av = wall + sgn * reach * 0.5f;
                    at(au, av, px, pz);
                    const float ah = std::min(2.6f, levelH - 0.7f);
                    m.add(ArchShape::SlantRoof, PartKind::Roof, px, pz, alongX ? span : reach * 0.5f, alongX ? reach * 0.5f : span, top + ah, top + ah + 0.5f,
                          alongX ? (sgn > 0 ? float(kPi) : 0.0f) : (sgn > 0 ? float(kPi) * 0.5f : -float(kPi) * 0.5f), cloth, 1.0f);
                    for (float s : {-1.0f, 1.0f}) {
                        at(au + s * (span - 0.15f), wall + sgn * (reach - 0.15f), px, pz);
                        m.add(ArchShape::Cylinder, PartKind::Metal, px, pz, 0.07f, 0.07f, top + 0.3f, top + ah + 0.05f, 0.0f, wood);
                    }
                }
            }
        }
        c = n;
    }
    return {c, roofY};
}

// The pavilion of cloth on four poles that a roof may carry, from y up `room` metres.
void taluunPavilion(Parts& m, float x, float z, float pr, float y, float room, Rgb cloth) {
    if (room < 2.4f || pr < 0.6f) return;
    const float poles = std::min(2.0f, room - 0.9f);
    for (int k = 0; k < 4; ++k) {
        const float a = kTau * (float(k) + 0.5f) / 4.0f;
        m.add(ArchShape::Cylinder, PartKind::Metal, x + pr * std::cos(a), z + pr * std::sin(a), 0.09f, 0.09f, y, y + poles, 0.0f, {0.36f, 0.24f, 0.16f});
    }
    m.add(ArchShape::HipRoof, PartKind::Roof, x, z, pr * 1.25f, pr * 1.25f, y + poles - 0.1f, y + std::min(room, poles + 0.9f), float(kPi) * 0.25f, cloth, 1.0f);
}

// What the top of a block carries, given the room left under the building's height.
void taluunTop(Parts& m, Rng& rng, const StackTop& t, float height, Rgb cloth, bool ruins) {
    if (ruins) return;
    const float headroom = std::min(height - t.y, 3.2f);
    if (headroom > 0.8f) taluunRoof(m, rng, t.top.x, t.top.z, t.top.hw * 0.88f, t.top.hd * 0.88f, t.y - 0.3f, t.y - 0.3f + headroom, cloth, false);
}

void taluunBuilding(Parts& m, const Building& b, bool ruins, bool turned = false) {
    if (taluunHabit(b) == 7 && !turned) {
        // Askew: a house of another kind on the largest lot that fits turned by the angle, then turned.
        Rng askew(hashCombine(uint64_t(b.seed), 0x5455524Eull));
        const float angle = float(askew.range(0.22, 0.62)) * (askew.uniform() < 0.5 ? -1.0f : 1.0f);
        const float c = std::cos(angle), sn = std::fabs(std::sin(angle));
        const float k = std::min(b.halfW / (b.halfW * c + b.halfD * sn), b.halfD / (b.halfW * sn + b.halfD * c));
        Building inner = b;
        inner.halfW = b.halfW * k;
        inner.halfD = b.halfD * k;
        inner.yaw = 0.0f;
        for (uint32_t t = 1; t < 24; ++t) {
            inner.seed = b.seed ^ (t * 0x9E3779B9u);
            const int h = taluunHabit(inner);
            if (h != 7 && h != 1) break;
        }
        const size_t from = m.mark();
        taluunBuilding(m, inner, ruins, true);
        m.turn(from, b.x, b.z, angle);
        // Shrubs in two of the corners it leaves free.
        if (!ruins)
            for (int corner = 0; corner < 2; ++corner) {
                const float sx = corner == 0 ? 1.0f : -1.0f, sz = (angle > 0.0f) == (corner == 0) ? 1.0f : -1.0f;
                const float r = std::min({b.halfW, b.halfD, 6.0f}) * 0.16f + 0.3f;
                m.add(ArchShape::Foliage, PartKind::Foliage, b.x + sx * (b.halfW - r - 0.2f), b.z + sz * (b.halfD - r - 0.2f), r, r, 0.0f, 1.0f + r, 0.0f,
                      {0.92f, 1.0f, 0.86f});
            }
        return;
    }
    Rng rng(hashCombine(uint64_t(b.seed), 0x54414C55ull));
    const Rgb clay = mixRgb(kClays[b.seed % 4], kClays[(b.seed >> 4) % 4], float(rng.uniform()) * 0.35f);
    const Rgb cloth = kCloths[(b.seed >> 2) % 4];
    // Most rims are lime-washed; some houses paint theirs blue, or leave them in fired clay.
    const uint32_t rimPick = (b.seed >> 9) % 20;
    const Rgb rim = rimPick < 14 ? kRim : rimPick < 17 ? Rgb{0.30f, 0.50f, 0.68f} : Rgb{0.68f, 0.34f, 0.20f};
    const bool landmark = b.style == kAlienLandmark;
    const int habit = taluunHabit(b) == 7 ? 0 : taluunHabit(b);
    Block lot{b.x, b.z, b.halfW * 0.96f, b.halfD * 0.96f};
    if (!landmark && habit != 1) {
        // Not every house fills its lot: some stand back from the street or to one side, so that their
        // fronts do not line up along it.
        Rng within(hashCombine(uint64_t(b.seed), 0x4C4F54ull));
        const float sw = float(within.range(0.80, 0.96)), sd = float(within.range(0.80, 0.96));
        // What sticks out of a front (an awning over the door) keeps inside the lot.
        const float hw = std::min(b.halfW * sw, b.halfW - 0.4f), hd = std::min(b.halfD * sd, b.halfD - 0.4f);
        const float ox = std::max(b.halfW - 0.4f - hw, 0.0f), oz = std::max(b.halfD - 0.4f - hd, 0.0f);
        lot = {b.x + ox * float(within.range(-1.0, 1.0)), b.z + oz * float(within.range(-1.0, 1.0)), hw, hd};
    }
    // Its blocks other than the first: another shade of clay.
    auto shade = [&](int k) { return k == 0 ? clay : mixRgb(clay, kClays[(b.seed + uint32_t(k) * 3) % 4], 0.6f); };

    if (habit == 1) {
        // Wings round a court: the back one the tallest, terraced towards the court, the front one low
        // with the door, the sides between; in the court a garden round a basin or a tree.
        const float t = std::clamp(std::min(lot.hw, lot.hd) * 0.34f, 2.4f, 5.0f);
        const float backH = std::max(b.height - 1.6f, 3.4f), frontH = std::max(3.2f, b.height * float(rng.range(0.4, 0.6)));
        const Block back{lot.x, lot.z - lot.hd + t, lot.hw, t};
        const Block front{lot.x, lot.z + lot.hd - t * 0.8f, lot.hw, t * 0.8f};
        const float sideFrom = lot.z - lot.hd + 2.0f * t, sideTo = lot.z + lot.hd - 1.6f * t;
        const float sideZ = 0.5f * (sideFrom + sideTo), sideHd = 0.5f * (sideTo - sideFrom);
        const StackTop tb = taluunStack(m, rng, back, 0.0f, backH, std::clamp(int(backH / 4.2f), 1, 3), 0, 0.22f, clay, rim, cloth, taluunFinish(0), ruins, false);
        taluunTop(m, rng, tb, b.height, cloth, ruins);
        const StackTop tf = taluunStack(m, rng, front, 0.0f, frontH, 1, 0, 0.0f, shade(1), rim, cloth, taluunFinish(1), ruins, true);
        taluunTop(m, rng, tf, std::min(b.height, frontH + 2.4f), cloth, ruins);
        if (sideHd > 1.0f)
            for (float s : {-1.0f, 1.0f}) {
                const Block wing{lot.x + s * (lot.hw - t * 0.45f), sideZ, t * 0.45f, sideHd};
                const float h = std::max(3.2f, b.height * float(rng.range(0.45, 0.8)));
                taluunStack(m, rng, wing, 0.0f, h, 1, 0, 0.0f, shade(s < 0 ? 2 : 1), rim, cloth, taluunFinish(s < 0 ? 2 : 1), ruins, false);
            }
        // The court, open to the sky.
        const float cw = lot.hw - t * 0.9f - 0.3f, cz = 0.5f * (lot.z - lot.hd + 2.0f * t + lot.z + lot.hd - 1.6f * t), cd = sideHd - 0.3f;
        if (cw > 1.4f && cd > 1.4f) {
            m.add(ArchShape::BevelBox, PartKind::Stone, lot.x, cz, cw, cd, -0.1f, 0.06f, 0.0f, scaled(kRim, 0.9f));
            if (!ruins) {
                if (rng.uniform() < 0.55) {
                    const float pw = cw * 0.4f, pd = cd * 0.4f;
                    m.add(ArchShape::BevelBox, PartKind::Stone, lot.x, cz, pw + 0.25f, pd + 0.25f, 0.0f, 0.4f, 0.0f, rim);
                    m.add(ArchShape::BevelBox, PartKind::Water, lot.x, cz, pw, pd, 0.0f, 0.34f, 0.0f, {1, 1, 1});
                } else {
                    const float r = std::min({cw, cd, 3.2f}) * 0.8f;
                    m.add(ArchShape::Cylinder, PartKind::Metal, lot.x, cz, 0.16f, 0.16f, 0.0f, std::min(b.height, 5.0f) * 0.55f, 0.0f, {0.36f, 0.24f, 0.16f});
                    m.add(ArchShape::Foliage, PartKind::Foliage, lot.x, cz, r, r, std::min(b.height, 5.0f) * 0.35f, std::min(b.height, 5.5f), 0.0f, {0.95f, 1.0f, 0.88f});
                }
                for (float sx : {-1.0f, 1.0f})
                    for (float sz : {-1.0f, 1.0f})
                        m.add(ArchShape::Foliage, PartKind::Foliage, lot.x + sx * (cw - 0.5f), cz + sz * (cd - 0.5f), 0.45f, 0.45f, 0.0f, 1.2f, 0.0f, {0.9f, 1.0f, 0.86f});
            }
        }
        return;
    }
    if (habit == 2) {
        // Blocks side by side along the longer side of the lot, each of its own height, shade and
        // finish, the tallest terraced.
        const bool alongX = lot.hw >= lot.hd;
        const int count = (alongX ? lot.hw : lot.hd) > 7.0f && rng.uniform() < 0.6 ? 3 : 2;
        float share[3], total = 0;
        for (int k = 0; k < count; ++k) total += share[k] = float(rng.range(0.7, 1.3));
        const int tallest = rng.rangeInt(0, count - 1);
        const int doorAt = alongX ? rng.rangeInt(0, count - 1) : count - 1;
        // One of them, in some houses, a round drum.
        const int drum = (b.seed >> 17) % 10 < 4 ? int((b.seed >> 21) % uint32_t(count)) : -1;
        float from = -(alongX ? lot.hw : lot.hd);
        for (int k = 0; k < count; ++k) {
            const float span = 2.0f * (alongX ? lot.hw : lot.hd) * share[k] / total;
            const float mid = from + span * 0.5f;
            from += span;
            // Not all as deep: some stand back from the street, others reach it.
            const float across = (alongX ? lot.hd : lot.hw) * float(rng.range(0.72, 1.0));
            const float off = ((alongX ? lot.hd : lot.hw) - across) * (rng.uniform() < 0.7 ? -1.0f : 1.0f);
            Block blk = alongX ? Block{lot.x + mid, lot.z + off, span * 0.5f - 0.15f, across} : Block{lot.x + off, lot.z + mid, across, span * 0.5f - 0.15f};
            const float h = k == tallest ? std::max(b.height - float(rng.range(1.2, 2.8)), 3.0f) : std::max(3.0f, b.height * float(rng.range(0.35, 0.75)));
            const int levels = std::clamp(int(h / 4.2f), 1, 4);
            const int side = rng.rangeInt(0, 4);
            if (k == drum) {
                const StackTop top = taluunStack(m, rng, blk, 0.0f, h, levels, 3, 0.2f, shade(k), rim, cloth, taluunFinish(k), ruins, k == doorAt, 2.2f);
                taluunTop(m, rng, StackTop{{top.top.x, top.top.z, top.top.hw * 0.72f, top.top.hd * 0.72f}, top.y}, k == tallest ? b.height : std::min(b.height, h + 2.6f),
                          kCloths[(b.seed + uint32_t(k)) % 4], ruins);
                continue;
            }
            const StackTop top = taluunStack(m, rng, blk, 0.0f, h, levels, side, 0.2f, shade(k), rim, cloth, taluunFinish(k), ruins, k == doorAt);
            taluunTop(m, rng, top, k == tallest ? b.height : std::min(b.height, h + 2.6f), kCloths[(b.seed + uint32_t(k)) % 4], ruins);
        }
        return;
    }
    if (habit == 3) {
        // A wind tower over a low house: a tall square shaft at a back corner, open at the top on all
        // four sides behind slats, capped flat in white.
        const float s = std::clamp(std::min(lot.hw, lot.hd) * 0.3f, 1.3f, 2.6f);
        const float corner = rng.uniform() < 0.5 ? -1.0f : 1.0f;
        const float tx = lot.x + corner * (lot.hw - s), tz = lot.z - lot.hd + s;
        const float houseH = std::max(3.0f, b.height * float(rng.range(0.4, 0.58)));
        const StackTop top = taluunStack(m, rng, lot, 0.0f, houseH, std::clamp(int(houseH / 4.0f), 1, 2), 0, 0.2f, clay, rim, cloth, taluunFinish(0), ruins, true);
        taluunTop(m, rng, StackTop{{top.top.x - corner * s * 0.5f, top.top.z + s * 0.5f, std::max(top.top.hw - s, 0.5f), std::max(top.top.hd - s * 0.5f, 0.5f)}, top.y},
                  std::min(b.height, houseH + 2.8f), cloth, ruins);
        const float towerTop = ruins ? std::max(houseH + 1.0f, b.height * 0.7f) : b.height - 0.35f;
        // Some towers are round.
        const bool roundTower = (b.seed >> 19) % 10 < 4;
        LoftSpec walls;
        walls.exponent = roundTower ? 2.2f : 7.0f;
        walls.taper = 0.94f;
        walls.loftBottom = 0.0f;
        walls.loftTop = towerTop;
        m.loft(LoftKind::Body, PartKind::Facade, tx, tz, s, s, -2.0f, towerTop, shade(1), taluunFinish(1), walls).shades = true;
        m.add(roundTower ? ArchShape::Cylinder : ArchShape::BevelBox, PartKind::Stone, tx, tz, s * 1.06f, s * 1.06f, towerTop - 0.05f, towerTop + 0.3f, 0.0f, rim).shades =
            true;
        if (!ruins && towerTop - houseH > 3.0f)
            for (int k = 0; k < 4; ++k) {
                // Three dark slats on each face.
                const float a = float(k) * float(kPi) * 0.5f, ox = std::sin(a), oz = std::cos(a);
                for (int j = 0; j < 3; ++j) {
                    const float y = towerTop - 0.55f - 0.45f * float(j);
                    m.add(ArchShape::BevelBox, PartKind::Metal, tx + ox * (s * 0.94f), tz + oz * (s * 0.94f), std::fabs(oz) * s * 0.7f + 0.06f, std::fabs(ox) * s * 0.7f + 0.06f,
                          y - 0.12f, y + 0.12f, 0.0f, {0.16f, 0.10f, 0.07f});
                }
            }
        return;
    }
    if (habit == 4) {
        // Whitewashed domes over the store rooms, one large or a cluster of small ones.
        const float houseH = std::max(3.0f, b.height * float(rng.range(0.5, 0.7)));
        const StackTop top = taluunStack(m, rng, lot, 0.0f, houseH, std::clamp(int(houseH / 4.2f), 1, 2), rng.rangeInt(0, 4), 0.18f, clay, rim, cloth, taluunFinish(0), ruins,
                                         true);
        if (ruins) return;
        const float room = b.height - top.y;
        const int domes = rng.uniform() < 0.4 ? 1 : rng.rangeInt(2, 4);
        const float r0 = std::min(top.top.hw, top.top.hd) * (domes == 1 ? 0.62f : 0.4f);
        for (int k = 0; k < domes; ++k) {
            const float r = std::min(r0 * float(rng.range(0.7, 1.0)), room / 0.95f);
            if (r < 0.6f) break;
            float dx = 0, dz = 0;
            if (domes > 1) {
                dx = (k % 2 == 0 ? -1.0f : 1.0f) * (top.top.hw - r - 0.2f);
                dz = (k < 2 ? 1.0f : -1.0f) * (top.top.hd - r - 0.2f) * (domes == 2 ? 0.0f : 1.0f);
            }
            const float x = top.top.x + dx, z = top.top.z + dz;
            const Rgb wash = k == 0 && rng.uniform() < 0.3 ? Rgb{0.36f, 0.58f, 0.74f} : scaled(kRim, 1.02f);
            m.add(ArchShape::Cylinder, PartKind::Stone, x, z, r, r, top.y - 0.35f, top.y + 0.15f, 0.0f, wash).shades = true;
            m.add(ArchShape::Dome, PartKind::Stone, x, z, r, r, top.y + 0.1f, top.y + 0.1f + r * 0.85f, 0.0f, wash).shades = true;
        }
        return;
    }

    if (habit == 5) {
        // A round house: rings of terraces each inside the one under it, under a whitewashed dome or a
        // roof garden; sometimes a lower drum joined to it in a corner of the lot.
        const float hw = std::min(lot.hw, lot.hd * 1.3f), hd = std::min(lot.hd, lot.hw * 1.3f);
        const float cx = lot.x + (lot.hw - hw) * float(rng.range(-0.8, 0.8)), cz = lot.z - (lot.hd - hd) * float(rng.range(0.0, 0.8));
        const float houseH = std::max(3.2f, b.height - float(rng.range(1.0, 2.6)));
        const int levels = std::clamp(int(houseH / 4.0f), 1, 4);
        const StackTop top = taluunStack(m, rng, {cx, cz, hw, hd}, 0.0f, houseH, levels, 3, 0.24f, clay, rim, cloth, taluunFinish(0), ruins, true, 2.2f);
        const float room = b.height - top.y, r = std::min(top.top.hw, top.top.hd);
        if (!ruins && rng.uniform() < 0.45 && room > r * 0.5f) {
            const Rgb wash = rng.uniform() < 0.3 ? Rgb{0.36f, 0.58f, 0.74f} : scaled(kRim, 1.02f);
            m.add(ArchShape::Dome, PartKind::Stone, top.top.x, top.top.z, r * 0.9f, r * 0.9f, top.y - 0.2f, top.y - 0.2f + std::min(room, r * 0.8f), 0.0f, wash).shades = true;
        } else {
            taluunTop(m, rng, StackTop{{top.top.x, top.top.z, top.top.hw * 0.7f, top.top.hd * 0.7f}, top.y}, b.height, cloth, ruins);
        }
        if (rng.uniform() < 0.55) {
            const float ra = std::min(lot.hw, lot.hd) * float(rng.range(0.26, 0.36));
            const float sx = rng.uniform() < 0.5 ? -1.0f : 1.0f;
            const float ax = lot.x + sx * (lot.hw - ra), az = lot.z + (lot.hd - ra);
            const float h = std::max(3.0f, houseH * float(rng.range(0.4, 0.7)));
            const StackTop annex = taluunStack(m, rng, {ax, az, ra, ra}, 0.0f, h, 1, 3, 0.0f, shade(1), rim, cloth, taluunFinish(1), ruins, false, 2.2f);
            if (!ruins && ra > 1.2f)
                m.add(ArchShape::Cone, PartKind::Roof, ax, az, ra * 0.92f, ra * 0.92f, annex.y - 0.1f, std::min(b.height, annex.y + ra * 0.7f), 0.0f, cloth, 1.0f);
        }
        return;
    }
    if (habit == 6) {
        // An L: a terraced wing across the back, a lower one down a side to the street, the door in it,
        // and in the yard between them a tree or a basin; the end of the side wing a round tower in some.
        const float sx = rng.uniform() < 0.5 ? -1.0f : 1.0f;
        const float t = lot.hd * float(rng.range(0.36, 0.48)), w = lot.hw * float(rng.range(0.34, 0.48));
        const Block back{lot.x, lot.z - lot.hd + t, lot.hw, t};
        const float wingFrom = lot.z - lot.hd + 2.0f * t - 0.3f, wingTo = lot.z + lot.hd;
        const Block wing{lot.x + sx * (lot.hw - w), 0.5f * (wingFrom + wingTo), w, 0.5f * (wingTo - wingFrom)};
        const float backH = std::max(3.2f, b.height - float(rng.range(0.6, 2.2))), wingH = std::max(3.0f, b.height * float(rng.range(0.4, 0.68)));
        const StackTop tb = taluunStack(m, rng, back, 0.0f, backH, std::clamp(int(backH / 4.2f), 1, 3), 0, 0.22f, clay, rim, cloth, taluunFinish(0), ruins, false);
        taluunTop(m, rng, tb, b.height, cloth, ruins);
        const bool tower = (b.seed >> 15) % 10 < 5 && wing.hd > w * 2.2f;
        const Block wingBody = tower ? Block{wing.x, wing.z - w * 0.5f, wing.hw, wing.hd - w * 0.5f} : wing;
        const StackTop tw = taluunStack(m, rng, wingBody, 0.0f, wingH, std::clamp(int(wingH / 4.2f), 1, 2), sx > 0.0f ? 1 : 2, 0.2f, shade(1), rim, cloth,
                                        taluunFinish(1), ruins, !tower);
        taluunTop(m, rng, tw, std::min(b.height, wingH + 2.4f), kCloths[(b.seed + 1u) % 4], ruins);
        if (tower) {
            const float tr = w * 0.98f, th = std::min(b.height, wingH + float(rng.range(1.5, 3.5)));
            const StackTop tt = taluunStack(m, rng, {wing.x, wingTo - tr, tr, tr}, 0.0f, th, 1, 3, 0.0f, shade(2), rim, cloth, taluunFinish(2), ruins, true, 2.2f);
            if (!ruins && b.height - tt.y > 1.0f)
                m.add(ArchShape::Cone, PartKind::Roof, wing.x, wingTo - tr, tr * 0.95f, tr * 0.95f, tt.y - 0.1f, std::min(b.height, tt.y + tr * 0.9f), 0.0f, cloth, 1.0f);
        }
        // The yard, open to the street.
        const float yx0 = lot.x - sx * lot.hw, yx1 = wing.x - sx * w, yz0 = back.z + t, yz1 = lot.z + lot.hd;
        const float yx = 0.5f * (yx0 + yx1), yz = 0.5f * (yz0 + yz1), yhw = 0.5f * std::fabs(yx1 - yx0) - 0.3f, yhd = 0.5f * (yz1 - yz0) - 0.3f;
        if (yhw > 1.2f && yhd > 1.2f) {
            m.add(ArchShape::BevelBox, PartKind::Stone, yx, yz, yhw, yhd, -0.1f, 0.06f, 0.0f, scaled(kRim, 0.88f));
            if (!ruins) {
                const float r = std::min({yhw, yhd, 3.0f}) * 0.7f;
                if (rng.uniform() < 0.6) {
                    m.add(ArchShape::Cylinder, PartKind::Metal, yx, yz, 0.15f, 0.15f, 0.0f, std::min(b.height, 5.0f) * 0.55f, 0.0f, {0.36f, 0.24f, 0.16f});
                    m.add(ArchShape::Foliage, PartKind::Foliage, yx, yz, r, r, std::min(b.height, 5.0f) * 0.35f, std::min(b.height, 5.5f), 0.0f, {0.95f, 1.0f, 0.88f});
                } else {
                    m.add(ArchShape::Cylinder, PartKind::Stone, yx, yz, r, r, 0.0f, 0.42f, 0.0f, rim);
                    m.add(ArchShape::BevelBox, PartKind::Water, yx, yz, r * 0.62f, r * 0.62f, 0.0f, 0.36f, 0.0f, {1, 1, 1});
                }
            }
        }
        return;
    }

    // Terraces (and the landmark): each standing back from the one under it, a platform moored above
    // the tallest ones.
    const bool floats = !ruins && (landmark || b.style == 1 || b.style == 3) && b.height > 9.0f;
    // The terraces take the lower part of the height when a platform floats above them.
    const bool pavilion = !floats && !ruins && b.height > 8.0f;
    // A plain roof keeps room under the building's height for what it carries (taluunRoof).
    const float carried = rng.uniform() < 0.6 ? 1.4f : 2.8f;
    const float built = floats ? b.height * (landmark ? 0.58f : 0.62f) : pavilion ? b.height - 3.0f : std::max(b.height - carried, 2.6f);
    const int levels = std::clamp(int(built / (landmark ? 5.5f : 4.2f)), 1, landmark ? 9 : 5);
    const int side = landmark ? 3 : int((b.seed >> 13) % 5);
    // Some houses round off their corners: soft walls of clay, not a box.
    const float corners = !landmark && (b.seed >> 23) % 20 < 7 ? 3.4f : 7.0f;
    const StackTop top = taluunStack(m, rng, lot, 0.0f, built, levels, corners < 4.0f ? 3 : side, landmark ? 0.11f : 0.17f, clay, rim, cloth, taluunFinish(0), ruins, true,
                                     corners);
    const float roofY = top.y, hw = top.top.hw, hd = top.top.hd, cx = top.top.x, cz = top.top.z;
    // The top: what the roof carries, seen from the air. A pavilion or a platform leaves less room.
    if (!ruins) {
        const float headroom = floats ? std::min(4.0f, b.height - roofY - 1.0f) : pavilion ? 3.0f : b.height - roofY;
        if (pavilion) {
            // Round the pavilion only rugs fit.
            Rng rugs(hashCombine(uint64_t(b.seed), 0x52554753ull));
            taluunRoof(m, rugs, cx, cz, hw * 0.9f, hd * 0.9f, roofY - 0.3f, roofY + 0.3f, cloth, true);
        } else if (headroom > 0.8f) {
            taluunRoof(m, rng, cx, cz, hw * 0.88f, hd * 0.88f, roofY - 0.3f, roofY - 0.3f + headroom, cloth, floats);
        }
    }
    if (!floats) {
        if (pavilion) taluunPavilion(m, cx, cz, std::min(hw, hd) * 0.42f, roofY, b.height - roofY, cloth);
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
        const float pTop = roofY + slot * float(k + 1);
        taluunPlatform(m, cx, cz, r, bottom, pTop, kCloths[(b.seed + uint32_t(k)) % 4], k == platforms - 1 || !landmark);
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
        case People::Oomri: {
            // Their houses vary much in height: a conch stands tall over the low limpets.
            const int habit = oomriHabit(b);
            const float vary = 0.6f + 0.8f * float((b.seed >> 11) % 1000) / 1000.0f;
            const float grown = habit == 1 ? 1.9f : habit == 2 ? 0.55f : habit == 3 ? 1.25f : 1.0f;
            b.height = std::max(b.height * 0.72f * vary * grown, narrow * (habit == 2 ? 0.6f : 1.05f) + 1.0f);
            break;
        }
        case People::Vessik: b.height = std::max(b.height * 1.45f, narrow * 2.2f + 3.0f); break;
        case People::Taluun: {
            // Low courts and tall towers side by side: the skyline of a Taluun town is ragged.
            const float vary = float((b.seed >> 7) % 1000) / 1000.0f;
            b.height = std::max(b.height * (0.6f + 0.9f * vary * vary + 0.25f * vary), 4.5f);
            break;
        }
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

std::vector<AlienLight> alienLights(const Site& site) {
    std::vector<AlienLight> out;
    if (!alienPeople(site.people) || !site.city || site.state == SettlementState::Ruins) return out;
    Rng rng(hashCombine(site.seed, 0x4C494748ull));
    const SiteObstacles ground(site, 4.0);
    const double R = std::min(double(site.cityRadius) * 0.92, 1500.0);
    constexpr size_t kMost = 3000;
    // How far apart a people sets its lights along a way: the Taluun hang many small lanterns, the
    // Vessik few bright crystals.
    const double spacing = site.people == People::Oomri ? 21.0 : site.people == People::Vessik ? 34.0 : 16.0;
    auto add = [&](double x, double z, bool check) {
        if (out.size() >= kMost) return;
        if (check && (ground.distance(x, z) < 0.9 || std::hypot(x, z) > R)) return;
        AlienLight l{};
        l.x = float(x);
        l.z = float(z);
        l.seed = float(rng.uniform());
        l.form = rng.uniform() < (site.people == People::Taluun ? 0.25 : 0.3) ? 1 : 0;
        const float* own = peopleLook(site.people).light;
        Rgb c{own[0], own[1], own[2]};
        switch (site.people) {
        case People::Oomri:
            // Green-gold, some more gold, some more green.
            c = mixRgb({0.55f, 1.0f, 0.38f}, {1.0f, 0.84f, 0.36f}, float(rng.uniform()) * (l.form ? 0.4f : 0.8f));
            l.height = l.form ? 1.1f : float(rng.range(3.2, 4.4));
            break;
        case People::Vessik:
            c = rng.uniform() < 0.7 ? mixRgb({0.62f, 0.50f, 1.0f}, {0.86f, 0.62f, 1.0f}, float(rng.uniform())) : Rgb{0.50f, 0.84f, 1.0f};
            l.height = l.form ? 1.6f : float(rng.range(2.6, 3.4));
            break;
        case People::Taluun:
            c = mixRgb({1.0f, 0.70f, 0.32f}, rng.uniform() < 0.3 ? Rgb{1.0f, 0.46f, 0.40f} : Rgb{1.0f, 0.86f, 0.52f}, float(rng.uniform()));
            l.height = l.form ? float(rng.range(4.5, 6.0)) : float(rng.range(2.6, 3.1));
            break;
        case People::Human: break;
        }
        l.rgb[0] = c.r;
        l.rgb[1] = c.g;
        l.rgb[2] = c.b;
        out.push_back(l);
    };
    if (hasFormalPlaza(site)) {
        // Where a human plaza has its lamp posts.
        for (const PlazaThing& t : plazaThings())
            if (t.kind == PlazaThingKind::Lamp) add(t.x, t.z, false);
    } else if (site.gate) {
        // A ring round the gate's clearing, off the paths that leave it.
        for (int k = 0; k < 8; ++k) {
            const double a = kPi * 0.25 * (k + 0.5);
            add(24.0 * std::cos(a), 24.0 * std::sin(a), true);
        }
    }
    // Along the lanes, on alternate sides.
    for (const Lane& lane : site.lanes) {
        const double len = std::hypot(double(lane.bx - lane.ax), double(lane.bz - lane.az));
        if (len < 1.0) continue;
        const double dx = (lane.bx - lane.ax) / len, dz = (lane.bz - lane.az) / len;
        int side = rng.uniform() < 0.5 ? 1 : -1;
        for (double s = spacing * rng.range(0.3, 0.8); s < len; s += spacing * rng.range(0.85, 1.2)) {
            const double off = (double(lane.halfWidth) + 0.9) * side;
            add(lane.ax + dx * s + dz * off, lane.az + dz * s - dx * off, true);
            side = -side;
        }
    }
    // Along the streets of the grid, on the pavements, away from the old core, the avenue and the plaza.
    if (site.block >= 40.0f) {
        const double block = site.block, street = block / 64.0, pave = 8.0 * street;
        const int lines = int(R / block) + 1;
        for (int axis = 0; axis < 2; ++axis)
            for (int k = -lines; k < lines; ++k)
                for (int side : {-1, 1}) {
                    const double across = (k + 0.5) * block + side * pave;
                    for (double along = -R + spacing * rng.range(0.0, 1.0); along < R; along += spacing * rng.range(0.9, 1.15)) {
                        if (rng.uniform() < 0.35) continue;
                        const double x = axis == 0 ? across : along, z = axis == 0 ? along : across, r = std::hypot(x, z);
                        if (r > R) continue;
                        if (!site.lanes.empty() && r < double(site.organicRadius) + 20.0) continue;
                        if (site.gate && (r < kPlazaRadiusM + 6.0 || (std::fabs(x) < 40.0 && z < 0.0 && z > -std::min(420.0, double(site.cityRadius) * 0.55)))) continue;
                        add(x, z, true);
                    }
                }
    }
    // A place without streets or lanes enough: a light by the door of one house in two or three.
    if (out.size() * 3 < site.buildings.size())
        for (const Building& b : site.buildings) {
            if (rng.uniform() < 0.55) continue;
            const double side = rng.range(-0.6, 0.6) * b.halfW, front = b.halfD + 1.6;
            const double c = std::cos(double(b.yaw)), sn = std::sin(double(b.yaw));
            add(b.x + side * c - front * sn, b.z + side * sn + front * c, true);
        }
    if (site.people == People::Oomri && !out.empty()) {
        // The pods of a grove grow alike, their membranes thinner in some groves than in others: from
        // afar, where a pool is a pixel or two, their light lies in patches as each pool is mottled
        // near by, with as much light in all.
        const uint64_t groves = hashCombine(site.seed, 0x47524F56ull);
        auto corner = [&](double a, double b) {
            return double(hashCombine(groves, uint64_t(int64_t(a) + 65536), uint64_t(int64_t(b) + 65536)) % 4096u) / 4095.0;
        };
        std::vector<double> share(out.size());
        double sum = 0;
        for (size_t i = 0; i < out.size(); ++i) {
            const double x = out[i].x / 46.0, z = out[i].z / 46.0, ix = std::floor(x), iz = std::floor(z);
            const double sx = smoothstep(0.0, 1.0, x - ix), sz = smoothstep(0.0, 1.0, z - iz);
            const double n = (corner(ix, iz) * (1 - sx) + corner(ix + 1, iz) * sx) * (1 - sz) + (corner(ix, iz + 1) * (1 - sx) + corner(ix + 1, iz + 1) * sx) * sz;
            share[i] = 0.2 + 1.6 * smoothstep(0.25, 0.75, n) + 0.25 * (double(out[i].seed) - 0.5);
            sum += share[i];
        }
        const double keep = double(out.size()) / sum;
        for (size_t i = 0; i < out.size(); ++i)
            for (float& c : out[i].rgb) c = float(c * share[i] * keep);
    }
    return out;
}

AlienPool alienPool(People people, const AlienLight& l) {
    const float h2 = l.height * l.height;
    switch (people) {
    case People::Oomri: return {0.24f * h2 + 0.5f, 0.6f};        // the pods: a soft round pool, kept small
    case People::Vessik: return {0.55f * h2, 0.9f};              // the crystals: a crisp core and its rays, as one
    case People::Taluun: return {1.1f * h2 + 1.0f, 0.82f};       // the lanterns: a broad warm pool
    case People::Human: break;
    }
    return {1.0f, 0.0f};
}

float alienPoolPattern(People people, const AlienLight& l, float dx, float dz, float texel) {
    const float r = std::sqrt(dx * dx + dz * dz), ang = std::atan2(dz, dx);
    // Within a texel or two of the light no direction can be told apart.
    const float shown = smoothstep(0.7 * double(texel), 2.5 * double(texel), double(r));
    float f = 1.0f;
    switch (people) {
    case People::Oomri: {
        // Mottled by the membrane of the pod: value noise of about the ground shader's grain.
        const float x = (l.x + dx) * 0.35f + l.seed * 7.0f, z = (l.z + dz) * 0.35f + l.seed * 3.0f;
        const float ix = std::floor(x), iz = std::floor(z), fx = x - ix, fz = z - iz;
        auto corner = [&](float a, float b) { return float(hashCombine(uint64_t(int64_t(a) + 4096), uint64_t(int64_t(b) + 4096)) % 1024u) / 1023.0f; };
        const float sx = fx * fx * (3 - 2 * fx), sz = fz * fz * (3 - 2 * fz);
        const float n = (corner(ix, iz) * (1 - sx) + corner(ix + 1, iz) * sx) * (1 - sz) + (corner(ix, iz + 1) * (1 - sx) + corner(ix + 1, iz + 1) * sx) * sz;
        f = 0.4f + 1.2f * n;
        break;
    }
    case People::Vessik:
        // The rays of the facets.
        f = 0.8f + 2.0f * float(std::pow(std::fabs(std::cos(3.0 * (double(ang) + double(l.seed) * 2.0 * kPi))), 8.0));
        break;
    case People::Taluun:
        // The slats of the lantern's shade.
        f = 1.0f + 0.3f * float(std::cos(8.0 * double(ang) + 2.0 * kPi * double(l.seed))) * 0.5f;
        break;
    case People::Human: break;
    }
    return 1.0f + (f - 1.0f) * float(shown);
}

AlienLightMap alienLightMap(People people, const std::vector<AlienLight>& lights) {
    AlienLightMap map;
    if (lights.empty() || !alienPeople(people)) return map;
    float reach = 0, widest = 0;
    for (const AlienLight& l : lights) {
        reach = std::max({reach, std::fabs(l.x), std::fabs(l.z)});
        widest = std::max(widest, alienPool(people, l).spread2);
    }
    map.halfM = reach + 2.2f * std::sqrt(widest) + 4.0f;
    map.size = map.halfM > 320.0f ? 1024 : 512;
    map.rgb.assign(size_t(map.size) * size_t(map.size) * 3, 0.0f);
    const float texel = 2.0f * map.halfM / float(map.size);
    std::vector<float> weights;
    for (const AlienLight& l : lights) {
        const AlienPool pool = alienPool(people, l);
        // The mean over a texel: the pool widened by the texel's own width, its peak lowered to keep
        // the light it throws.
        const float spread2 = pool.spread2 + texel * texel / 6.0f, peak = pool.peak * pool.spread2 / spread2;
        const float radius = std::sqrt(4.6f * spread2);   // where it falls under a hundredth
        const float cx = (l.x + map.halfM) / texel - 0.5f, cz = (l.z + map.halfM) / texel - 0.5f, cells = radius / texel;
        const int i0 = std::max(0, int(std::floor(cx - cells))), i1 = std::min(map.size - 1, int(std::ceil(cx + cells)));
        const int j0 = std::max(0, int(std::floor(cz - cells))), j1 = std::min(map.size - 1, int(std::ceil(cz + cells)));
        // With a coarse likeness of the pattern the ground draws near (alienPoolPattern), as much
        // light in all as the plain pool.
        weights.clear();
        double plain = 0, patterned = 0;
        for (int j = j0; j <= j1; ++j)
            for (int i = i0; i <= i1; ++i) {
                const float dx = (float(i) - cx) * texel, dz = (float(j) - cz) * texel;
                const float w = peak * std::exp(-(dx * dx + dz * dz) / spread2);
                const float f = w < 1e-4f ? 0.0f : w * alienPoolPattern(people, l, dx, dz, texel);
                weights.push_back(f);
                plain += w < 1e-4f ? 0.0 : double(w);
                patterned += double(f);
            }
        const float keep = patterned > 0.0 ? float(plain / patterned) : 0.0f;
        size_t k = 0;
        for (int j = j0; j <= j1; ++j)
            for (int i = i0; i <= i1; ++i) {
                const float w = weights[k++] * keep;
                if (w <= 0.0f) continue;
                float* t = &map.rgb[(size_t(j) * size_t(map.size) + size_t(i)) * 3];
                t[0] += w * l.rgb[0];
                t[1] += w * l.rgb[1];
                t[2] += w * l.rgb[2];
            }
    }
    return map;
}

float alienPoolReach(People people, const AlienLight& l) {
    const AlienPool pool = alienPool(people, l);
    // Where its round pool falls under a hundredth of its peak; the Vessik's rays reach further, the
    // Taluun's lanterns sway. The ground's shader draws nothing beyond 20 m.
    float reach = std::sqrt(4.6f * pool.spread2);
    if (people == People::Vessik) reach = std::max(reach, 1.3f * l.height * 3.0f);
    if (people == People::Taluun) reach += 0.1f * l.height;
    return std::min(reach, 20.0f);
}

AlienLightGrid alienLightGrid(People people, const std::vector<AlienLight>& lights, float cellM) {
    AlienLightGrid grid;
    if (lights.empty() || !alienPeople(people) || lights.size() >= AlienLightGrid::kNone) return grid;
    float reach = 0;
    for (const AlienLight& l : lights) reach = std::max({reach, std::fabs(l.x), std::fabs(l.z)});
    grid.cellM = cellM;
    grid.cells = int(std::ceil((reach + 20.0f) * 2.0f / cellM));
    grid.halfM = 0.5f * float(grid.cells) * cellM;
    const size_t cells = size_t(grid.cells) * size_t(grid.cells);
    // Each cell's candidates with their strength at the nearest point of the cell, then the strongest kept.
    std::vector<std::vector<std::pair<float, uint16_t>>> found(cells);
    for (size_t i = 0; i < lights.size(); ++i) {
        const AlienLight& l = lights[i];
        const AlienPool pool = alienPool(people, l);
        const float r = alienPoolReach(people, l);
        const int i0 = std::max(0, int(std::floor((l.x - r + grid.halfM) / cellM))), i1 = std::min(grid.cells - 1, int(std::floor((l.x + r + grid.halfM) / cellM)));
        const int j0 = std::max(0, int(std::floor((l.z - r + grid.halfM) / cellM))), j1 = std::min(grid.cells - 1, int(std::floor((l.z + r + grid.halfM) / cellM)));
        for (int j = j0; j <= j1; ++j)
            for (int k = i0; k <= i1; ++k) {
                const float x0 = float(k) * cellM - grid.halfM, z0 = float(j) * cellM - grid.halfM;
                const float dx = std::max({x0 - l.x, l.x - (x0 + cellM), 0.0f}), dz = std::max({z0 - l.z, l.z - (z0 + cellM), 0.0f});
                const float d2 = dx * dx + dz * dz;
                if (d2 > r * r) continue;
                const float strength = pool.peak * std::exp(-d2 / pool.spread2) * (l.rgb[0] + l.rgb[1] + l.rgb[2]) + 1e-6f / (1.0f + d2);
                found[size_t(j) * size_t(grid.cells) + size_t(k)].push_back({strength, uint16_t(i)});
            }
    }
    grid.index.assign(cells * AlienLightGrid::kPerCell, AlienLightGrid::kNone);
    for (size_t c = 0; c < cells; ++c) {
        auto& list = found[c];
        const size_t keep = std::min(list.size(), size_t(AlienLightGrid::kPerCell));
        std::partial_sort(list.begin(), list.begin() + std::ptrdiff_t(keep), list.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
        for (size_t k = 0; k < keep; ++k) grid.index[c * AlienLightGrid::kPerCell + k] = list[k].second;
    }
    return grid;
}

std::vector<AlienGlow> alienGlows(const std::vector<AlienLight>& lights, size_t most) {
    std::vector<AlienGlow> out;
    if (lights.empty() || most == 0) return out;
    const float each = 1.0f / float(lights.size());
    if (lights.size() <= most) {
        for (const AlienLight& l : lights) out.push_back({l.x, l.z, {l.rgb[0], l.rgb[1], l.rgb[2]}, each});
        return out;
    }
    // Square cells, larger and larger until no more of them hold a light than there may be points.
    float reach = 1.0f;
    for (const AlienLight& l : lights) reach = std::max({reach, std::fabs(l.x), std::fabs(l.z)});
    float cell = std::max(2.0f, 2.0f * reach / std::sqrt(float(most)) * 0.5f);
    std::vector<std::pair<uint64_t, size_t>> keyed(lights.size());
    for (;; cell *= 1.18f) {
        for (size_t i = 0; i < lights.size(); ++i) {
            const int64_t cx = int64_t(std::floor(lights[i].x / cell)), cz = int64_t(std::floor(lights[i].z / cell));
            keyed[i] = {(uint64_t(uint32_t(int32_t(cx))) << 32) | uint64_t(uint32_t(int32_t(cz))), i};
        }
        std::sort(keyed.begin(), keyed.end());
        size_t cells = 0;
        for (size_t i = 0; i < keyed.size(); ++i) cells += i == 0 || keyed[i].first != keyed[i - 1].first;
        if (cells <= most) break;
    }
    for (size_t i = 0; i < keyed.size();) {
        size_t j = i;
        double x = 0, z = 0, rgb[3] = {0, 0, 0};
        for (; j < keyed.size() && keyed[j].first == keyed[i].first; ++j) {
            const AlienLight& l = lights[keyed[j].second];
            x += l.x, z += l.z;
            for (int c = 0; c < 3; ++c) rgb[c] += l.rgb[c];
        }
        const double n = double(j - i);
        out.push_back({float(x / n), float(z / n), {float(rgb[0] / n), float(rgb[1] / n), float(rgb[2] / n)}, float(n) * each});
        i = j;
    }
    return out;
}

const uint16_t* AlienLightGrid::at(double x, double z) const {
    static const uint16_t none[kPerCell] = {kNone, kNone, kNone, kNone, kNone, kNone, kNone, kNone};
    if (cells == 0) return none;
    const int i = int(std::floor((x + halfM) / cellM)), j = int(std::floor((z + halfM) / cellM));
    if (i < 0 || j < 0 || i >= cells || j >= cells) return none;
    return &index[(size_t(j) * size_t(cells) + size_t(i)) * kPerCell];
}

void AlienLightMap::at(double x, double z, float out[3]) const {
    out[0] = out[1] = out[2] = 0.0f;
    if (size == 0) return;
    const double texel = 2.0 * double(halfM) / double(size);
    const double u = (x + halfM) / texel - 0.5, v = (z + halfM) / texel - 0.5;
    const int i = int(std::floor(u)), j = int(std::floor(v));
    const double fu = u - i, fv = v - j;
    for (int dj = 0; dj < 2; ++dj)
        for (int di = 0; di < 2; ++di) {
            const int ii = std::clamp(i + di, 0, size - 1), jj = std::clamp(j + dj, 0, size - 1);
            const double w = (di ? fu : 1.0 - fu) * (dj ? fv : 1.0 - fv);
            const float* t = &rgb[(size_t(jj) * size_t(size) + size_t(ii)) * 3];
            for (int c = 0; c < 3; ++c) out[c] += float(w * t[c]);
        }
}

void alienLightParts(std::vector<ArchPart>& out, const Site& site, const std::vector<AlienLight>& lights) {
    for (const AlienLight& l : lights) {
        Parts m(out, -1, l.seed);
        const Rgb glow{l.rgb[0], l.rgb[1], l.rgb[2]};
        const float yaw = l.seed * kTau;
        switch (site.people) {
        case People::Oomri:
            if (l.form == 0) {
                oomriPod(m, l.x, l.z, l.height);
                m.add(ArchShape::Dome, PartKind::Stone, l.x, l.z, 0.45f, 0.45f, -0.2f, 0.25f, 0.0f, kCoral);
            } else {
                // Glowcaps: three bulbs on short stems of different heights, from one root.
                m.add(ArchShape::Dome, PartKind::Stone, l.x, l.z, 0.7f, 0.7f, -0.25f, 0.3f, 0.0f, kCoral);
                for (int k = 0; k < 3; ++k) {
                    const float a = yaw + kTau * float(k) / 3.0f, d = 0.32f, h = l.height * (0.55f + 0.25f * float(k));
                    const float x = l.x + d * std::cos(a), z = l.z + d * std::sin(a), r = 0.20f + 0.06f * float(k);
                    m.add(ArchShape::Cylinder, PartKind::Metal, x, z, 0.05f, 0.05f, 0.1f, h - r * 0.6f, 0.0f, {0.42f, 0.36f, 0.30f});
                    m.add(ArchShape::Dome, PartKind::Glass, x, z, r, r, h - r * 0.7f, h + r * 0.5f, 0.0f, glow);
                }
            }
            break;
        case People::Vessik: {
            m.add(ArchShape::BevelBox, PartKind::Stone, l.x, l.z, 0.42f, 0.42f, -0.2f, 0.32f, yaw, kBasalt);
            const float w = l.form == 0 ? 0.20f : 0.15f;
            vessikCrystal(m, l.x, l.z, w, 0.3f, l.height, yaw, glow, true, false);
            if (l.form == 1)
                for (int k = 0; k < 2; ++k) {
                    const float a = yaw + float(k) * 2.6f + 1.0f;
                    vessikCrystal(m, l.x + 0.32f * std::cos(a), l.z + 0.32f * std::sin(a), 0.09f, 0.3f, l.height * (0.55f + 0.15f * float(k)), a, glow, true, false);
                }
            break;
        }
        case People::Taluun: {
            const Rgb wood{0.36f, 0.24f, 0.16f};
            const Rgb cloth = kCloths[size_t(l.seed * 4.0f) % 4];
            if (l.form == 0) {
                // A crook: a post, an arm, a lantern hung from it under a cloth cap.
                const float ax = std::cos(yaw), az = std::sin(yaw), reach = 0.55f, top = l.height + 0.7f;
                m.add(ArchShape::Cylinder, PartKind::Metal, l.x, l.z, 0.07f, 0.07f, -0.2f, top, 0.0f, wood);
                m.add(ArchShape::BevelBox, PartKind::Metal, l.x + ax * reach * 0.5f, l.z + az * reach * 0.5f, reach * 0.5f + 0.05f, 0.05f, top - 0.1f, top, yaw, wood);
                const float lx = l.x + ax * reach, lz = l.z + az * reach;
                m.add(ArchShape::Cylinder, PartKind::Metal, lx, lz, 0.015f, 0.015f, l.height + 0.25f, top - 0.05f, 0.0f, wood);
                m.add(ArchShape::Cylinder, PartKind::Beacon, lx, lz, 0.17f, 0.17f, l.height - 0.28f, l.height + 0.12f, 0.0f, glow);
                m.add(ArchShape::Cone, PartKind::Roof, lx, lz, 0.26f, 0.26f, l.height + 0.1f, l.height + 0.32f, 0.0f, cloth, 1.0f);
            } else {
                // A string of lanterns between two tall poles.
                const float ax = std::cos(yaw), az = std::sin(yaw), half = 1.6f;
                for (float s : {-1.0f, 1.0f})
                    m.add(ArchShape::Cylinder, PartKind::Metal, l.x + ax * half * s, l.z + az * half * s, 0.06f, 0.06f, -0.2f, l.height + 0.4f, 0.0f, wood);
                m.add(ArchShape::BevelBox, PartKind::Metal, l.x, l.z, half, 0.012f, l.height + 0.30f, l.height + 0.33f, yaw, wood);
                for (int k = 0; k < 3; ++k) {
                    const float t = (float(k) - 1.0f) * half * 0.55f;
                    const Rgb c = k == 1 ? glow : mixRgb(glow, {1.0f, 0.5f, 0.45f}, 0.4f);
                    m.add(ArchShape::Cylinder, PartKind::Beacon, l.x + ax * t, l.z + az * t, 0.13f, 0.13f, l.height - 0.05f, l.height + 0.25f, 0.0f, c);
                }
            }
            break;
        }
        case People::Human: break;
        }
    }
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
