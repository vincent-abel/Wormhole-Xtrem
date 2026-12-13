#include "planet/city_parts.h"

#include <algorithm>
#include <cmath>
#include <unordered_map>

#include "core/hash.h"
#include "core/math.h"
#include "model/site_dressing.h"
#include "planet/alien_parts.h"
#include "planet/collision.h"

namespace wx {

namespace {

constexpr float kHalfPi = float(kPi * 0.5);
constexpr double kLotM = 64.0;
// Buildings this close to the gate get the small things that only show from near: shrubs, trees on
// the terraces, aerials.
constexpr float kNearM = 460.0f;

struct Rgb {
    float r, g, b;
};

// The four faces of a block: the way out of each, the turn that sets a part's own +z towards the
// block and its own x along the face.
struct Face {
    float nx, nz, yaw;
    bool alongX;   // the face runs along x (south and north)
};
constexpr Face kFaces[4] = {{0, -1, 0.0f, true}, {0, 1, float(kPi), true}, {1, 0, kHalfPi, false}, {-1, 0, -kHalfPi, false}};

// Adds the parts of one building (or of the plaza) to the list.
class Maker {
public:
    Maker(std::vector<ArchPart>& out, int building, float seed) : out_(out), building_(building), seed_(seed) {}

    ArchPart& add(ArchShape shape, PartKind kind, float x, float z, float hw, float hd, float bottom, float top, float yaw, Rgb c,
                  float style = 0.0f) {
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
    // A sculpted part: the loft `spec` (its kind says body or band) inside the box (hw, hd).
    ArchPart& loft(LoftKind kind, PartKind part, float x, float z, float hw, float hd, float bottom, float top, Rgb c, float style,
                   LoftSpec spec, float out = 0.0f) {
        spec.kind = kind;
        spec.out = out;
        ArchPart& p = add(ArchShape::BevelBox, part, x, z, hw, hd, bottom, top, 0.0f, c, style);
        p.loft = spec;
        p.round = true;
        return p;
    }
    // The same, placed at (u, v) in the frame of a block centred at (cx, cz) turned by `yaw`.
    ArchPart& addIn(float cx, float cz, float frameYaw, float u, float v, ArchShape shape, PartKind kind, float hw, float hd, float bottom,
                    float top, float yaw, Rgb c, float style = 0.0f) {
        const float co = std::cos(frameYaw), si = std::sin(frameYaw);
        return add(shape, kind, cx + u * co - v * si, cz + u * si + v * co, hw, hd, bottom, top, frameYaw + yaw, c, style);
    }
    // A part against a face of a block of half sizes (hw, hd) centred at (cx, cz): `out` metres beyond
    // the face, `along` metres along it, `depth` its own half depth away from the face.
    ArchPart& onFace(int f, float cx, float cz, float hw, float hd, float along, float out, ArchShape shape, PartKind kind, float halfAlong,
                     float depth, float bottom, float top, Rgb c, float style = 0.0f) {
        const Face& face = kFaces[f];
        const float reach = (face.alongX ? hd : hw) + out;
        const float tx = std::cos(face.yaw), tz = std::sin(face.yaw);
        return add(shape, kind, cx + face.nx * reach + tx * along, cz + face.nz * reach + tz * along, halfAlong, depth, bottom, top, face.yaw, c,
                   style);
    }

private:
    std::vector<ArchPart>& out_;
    int building_;
    float seed_;
    ArchPart scratch_;
};

float faceHalf(int f, float hw, float hd) { return kFaces[f].alongX ? hw : hd; }

// ---------------------------------------------------------------------------------------------
// Scifi: towers of glass on stepped podiums, framed by white piers, fins and slanted buttresses,
// crowned by tapered glass, spires and aerials.

void sciFiBuilding(Maker& m, const Building& b, bool ruins, bool near) {
    const std::vector<SolidBox> solid = buildingTiers(b, CivilizationEra::SciFi);
    std::vector<SolidBox> tiers = solid;
    const bool mast = solid.size() > 1 && solid.back().halfW <= 0.5 + 1e-6 && b.height >= 125.0f;
    if (mast) tiers.pop_back();
    const int count = int(tiers.size());
    const bool podium = count > 1;
    const int style = b.style;
    Rng rng(hashCombine(uint64_t(b.seed), 0x53434946ull));

    const Rgb white{0.93f, 0.95f, 0.98f}, granite{0.62f, 0.66f, 0.72f}, steel{0.78f, 0.84f, 0.90f};
    Rgb wall{0.98f, 0.99f, 1.00f};
    if (style == 1) wall = {0.88f, 0.94f, 1.00f};
    else if (style == 2) wall = {0.99f, 0.96f, 0.90f};
    else if (style == 3) wall = {0.72f, 0.78f, 0.86f};
    const float wallStyle = style == 1 ? 1.0f : (style == 2 ? 2.0f : (style == 3 ? 3.0f : 0.0f));
    const float x = b.x, z = b.z;

    // Each tower gets a sculpt of its own: how round its plan is, how it narrows, swells and turns
    // as it rises. Every outline stays inside the tier's box, so the collisions still hold.
    LoftSpec sculpt;
    sculpt.loftBottom = podium ? float(tiers[0].top) : 0.5f;
    sculpt.loftTop = float(tiers.back().top);
    const float tall = sculpt.loftTop - sculpt.loftBottom;
    if (style == 1) {
        sculpt.exponent = 2.0f;
        const double pick = rng.uniform();
        if (pick < 0.35) sculpt.bulge = -float(rng.range(0.05, 0.12));     // waisted
        else if (pick < 0.6) sculpt.taper = float(rng.range(0.78, 0.92));  // narrowing
    } else if (style == 2) {
        sculpt.exponent = 4.0f;
    } else if (style == 3) {
        sculpt.exponent = 14.0f;
    } else {
        const double pick = rng.uniform();
        sculpt.exponent = pick < 0.3 ? 4.5f : (pick < 0.7 ? 7.0f : 11.0f);
        if (tall > 50.0f && rng.uniform() < 0.45) sculpt.twist = float(rng.range(0.25, 0.7)) * (rng.uniform() < 0.5 ? -1.0f : 1.0f);
        if (rng.uniform() < 0.5) sculpt.taper = float(rng.range(0.78, 0.94));
    }
    const bool sculpted = sculpt.twist != 0.0f || sculpt.taper != 1.0f || sculpt.bulge != 0.0f;

    // Two wide steps of granite round the foot of the building, softly rounded.
    LoftSpec plinth;
    plinth.exponent = 9.0f;
    m.loft(LoftKind::Body, PartKind::Stone, x, z, b.halfW + 0.35f, b.halfD + 0.35f, -4.0f, 0.28f, granite, 0.0f, plinth);
    m.loft(LoftKind::Body, PartKind::Stone, x, z, b.halfW + 0.12f, b.halfD + 0.12f, 0.28f, 0.56f, granite, 0.0f, plinth);

    // The podium: a rounded front, ribbon windows between white floor slabs, a cornice, a glass
    // balustrade, and a garden on its roof round the foot of the tower.
    if (podium) {
        const float hw = float(tiers[0].halfW), hd = float(tiers[0].halfD), top = float(tiers[0].top);
        LoftSpec base;
        base.exponent = 5.0f;
        m.loft(LoftKind::Body, PartKind::Facade, x, z, hw * 0.985f, hd * 0.985f, 0.5f, top, {0.94f, 0.96f, 1.0f}, 4.0f, base).shades = true;
        for (float y = 4.2f; y < top - 1.5f; y += 4.2f)
            m.loft(LoftKind::Band, PartKind::Stone, x, z, hw * 0.985f, hd * 0.985f, y - 0.22f, y + 0.22f, white, 0.0f, base, 0.25f);
        m.loft(LoftKind::Band, PartKind::Stone, x, z, hw * 0.985f, hd * 0.985f, top - 0.25f, top + 0.45f, white, 0.0f, base, 0.3f);
        if (!ruins) {
            for (int f = 0; f < 4; ++f) {
                const float half = faceHalf(f, hw, hd) * 0.62f;
                m.onFace(f, x, z, hw, hd, 0.0f, 0.12f, ArchShape::BevelBox, PartKind::Glass, half, 0.05f, top + 0.45f, top + 1.5f,
                         {0.8f, 0.95f, 1.0f});
            }
            // Planters along the inner edge of the terrace, hedges on them, and a few trees near the gate.
            const float thw = float(tiers[1].halfW), thd = float(tiers[1].halfD);
            const float gapX = hw - thw, gapZ = hd - thd;
            for (int f = 0; f < 4; ++f) {
                const float gap = kFaces[f].alongX ? gapZ : gapX;
                if (gap < 2.2f) continue;
                const float half = faceHalf(f, thw, thd) * 0.8f;
                const float out = gap * 0.5f;
                m.onFace(f, x, z, thw, thd, 0.0f, out, ArchShape::BevelBox, PartKind::Stone, half, 0.55f, top + 0.4f, top + 1.15f, granite);
                m.onFace(f, x, z, thw, thd, 0.0f, out, ArchShape::BevelBox, PartKind::Foliage, half * 0.97f, 0.45f, top + 1.1f, top + 1.75f,
                         {0.85f, 1.0f, 0.85f});
                if (near && (f == 0 || f == 2))
                    for (float u : {-0.55f, 0.55f})
                        m.onFace(f, x, z, thw, thd, u * half, out, ArchShape::Foliage, PartKind::Foliage, 1.9f, 1.9f, top + 1.3f, top + 5.6f,
                                 {0.95f, 1.0f, 0.92f});
            }
        }
        // A canopy over the way in, on the south.
        m.onFace(0, x, z, hw, hd, 0.0f, 1.3f, ArchShape::BevelBox, PartKind::Metal, std::min(7.0f, hw * 0.4f), 1.3f, 4.4f, 4.75f, steel);
    }

    // The tower: its tiers share one sculpt, so a twist or a taper runs through the setbacks.
    for (int t = podium ? 1 : 0; t < count; ++t) {
        const float hw = float(tiers[size_t(t)].halfW) * (style == 1 ? 0.94f : 1.0f);
        const float hd = float(tiers[size_t(t)].halfD) * (style == 1 ? 0.94f : 1.0f);
        const float top = float(tiers[size_t(t)].top);
        const float bottom = t == 0 ? 0.5f : float(tiers[size_t(t) - 1].top) - 0.3f;
        const bool last = t == count - 1;
        LoftSpec tier = sculpt;
        if (style == 2) {
            // Terraced: each step narrows a little on its own.
            tier.loftBottom = bottom;
            tier.loftTop = top;
            tier.taper = 0.9f;
        }
        ArchPart& body = m.loft(LoftKind::Body, PartKind::Facade, x, z, hw, hd, bottom, top, wall, wallStyle, tier);
        body.shades = true;
        body.roof = last;
        // White slabs every few floors and a cornice: real ledges that catch the light.
        const float every = style == 1 ? 14.4f : (style == 2 ? 7.2f : 10.8f);
        for (float y = bottom + every; y < top - 2.0f; y += every)
            m.loft(LoftKind::Band, PartKind::Stone, x, z, hw, hd, y - 0.22f, y + 0.22f, white, 0.0f, tier, style == 1 ? 0.35f : 0.28f);
        m.loft(LoftKind::Band, PartKind::Stone, x, z, hw, hd, top - 0.5f, top + 0.6f, white, 0.0f, tier, 0.4f);
        if (style == 1 && !sculpted) {
            // Ribs of white metal up the glass, eight round the ellipse.
            for (int k = 0; k < 8; ++k) {
                const float a = float(2.0 * kPi * k / 8.0) + 0.2f;
                const float ex = hw * std::cos(a), ez = hd * std::sin(a);
                const float nx = std::cos(a) / hw, nz = std::sin(a) / hd, nl = std::hypot(nx, nz);
                m.add(ArchShape::BevelBox, PartKind::Metal, x + ex + 0.15f * nx / nl, z + ez + 0.15f * nz / nl, 0.42f, 0.22f, bottom,
                      top + 0.4f, std::atan2(nz, nx) + kHalfPi, white);
            }
        } else if (style == 0 && !sculpted && sculpt.exponent > 6.0f) {
            // Vertical fins on the flat middle of the two faces that catch the sun most.
            for (int f : {0, 2}) {
                const float half = faceHalf(f, hw, hd) * 0.55f;
                m.onFace(f, x, z, hw, hd, 0.0f, 0.32f, ArchShape::FinRow, PartKind::Metal, half, 0.32f, bottom + 0.4f, top - 0.4f, steel);
            }
        } else if (style == 3) {
            // An exoskeleton of braced white frames, a few floors to a bay.
            const float bay = std::max(18.0f, std::min(hw, hd) * 1.6f);
            for (int f = 0; f < 4; ++f) {
                const float half = faceHalf(f, hw, hd) * 0.9f;
                for (float y = bottom; y + bay * 0.5f < top; y += bay)
                    m.onFace(f, x, z, hw, hd, 0.0f, 0.42f, ArchShape::Brace, PartKind::Stone, half, 0.32f, y, std::min(top, y + bay), white);
            }
        } else if (style == 2 && !ruins) {
            // Terraced: a hedge round the top of each step, and trees near the gate.
            m.add(ArchShape::BevelBox, PartKind::Foliage, x, z, hw * 0.62f, hd * 0.62f, top + 0.3f, top + 1.0f, 0.0f, {0.9f, 1.0f, 0.9f});
            if (near && top < 140.0f)
                m.add(ArchShape::Foliage, PartKind::Foliage, x + hw * 0.3f, z - hd * 0.3f, 2.3f, 2.3f, top + 0.6f, top + 5.0f, 0.0f,
                      {0.95f, 1.0f, 0.95f});
        }
        // Slanted buttresses that rise from the podium's roof onto the tower.
        if (podium && t == 1 && style == 3 && top - bottom > 24.0f) {
            const float rise = std::min(0.32f * (top - bottom), 26.0f);
            for (int f = 0; f < 4; ++f) {
                const float gap = kFaces[f].alongX ? float(tiers[0].halfD) - hd : float(tiers[0].halfW) - hw;
                const float reach = std::min(gap - 0.3f, 4.5f) * 0.5f;
                if (reach < 0.6f) continue;
                const float half = faceHalf(f, hw, hd);
                for (float u : {-0.62f, 0.62f})
                    m.onFace(f, x, z, hw, hd, u * half, reach, ArchShape::SlantRoof, PartKind::Stone, 0.55f, reach, bottom + 0.2f,
                             bottom + rise, white);
            }
        }
    }

    // The crown.
    const float hw = float(tiers.back().halfW), hd = float(tiers.back().halfD), roof = float(tiers.back().top);
    const float rCrown = std::min(hw, hd);
    auto aerials = [&](float base, float spread, int n) {
        if (ruins || !near) return;
        for (int k = 0; k < n; ++k) {
            const float a = float(rng.range(0.0, 2.0 * kPi));
            const float ax = x + spread * std::cos(a), az = z + spread * std::sin(a), h = float(rng.range(7.0, 15.0));
            m.add(ArchShape::Cylinder, PartKind::Metal, ax, az, 0.16f, 0.16f, base, base + h, 0.0f, steel);
            m.add(ArchShape::Cylinder, PartKind::Beacon, ax, az, 0.26f, 0.26f, base + h - 0.6f, base + h, 0.0f, {1.0f, 0.35f, 0.25f});
        }
    };
    if (style == 0) {
        if (b.height >= 45.0f) {
            const float crownTop = roof + std::clamp(rCrown * 0.9f, 5.0f, 16.0f);
            // A glass crown that carries on the tower's sculpt and closes it to a point of light.
            LoftSpec crown;
            crown.exponent = sculpt.exponent;
            crown.loftBottom = roof + 0.5f;
            crown.loftTop = crownTop;
            crown.taper = 0.45f;
            crown.twist = tall > 0.0f ? sculpt.twist * (crownTop - roof) / tall * 2.0f : 0.0f;
            const float shrink = 0.9f * sculpt.taper;
            m.loft(LoftKind::Body, PartKind::Glass, x, z, hw * shrink, hd * shrink, roof + 0.5f, crownTop, {0.75f, 0.92f, 1.0f}, 0.0f, crown).yaw =
                sculpt.twist;
            m.loft(LoftKind::Band, PartKind::Stone, x, z, hw * shrink, hd * shrink, crownTop - 0.6f, crownTop, white, 0.0f, crown, 0.25f).yaw =
                sculpt.twist;
            if (b.height >= 80.0f && !mast)
                m.add(ArchShape::Spire, PartKind::Metal, x, z, rCrown * 0.22f, rCrown * 0.22f, crownTop + 0.4f, crownTop + std::min(0.22f * b.height, 34.0f),
                      0.0f, steel);
            aerials(crownTop + 0.4f, rCrown * 0.4f, 2);
        } else {
            m.add(ArchShape::BevelBox, PartKind::Metal, x - hw * 0.3f, z + hd * 0.2f, hw * 0.3f, hd * 0.25f, roof + 0.5f, roof + 3.4f, 0.0f, steel);
            if (!ruins)
                m.add(ArchShape::BevelBox, PartKind::Foliage, x + hw * 0.35f, z - hd * 0.3f, hw * 0.4f, hd * 0.45f, roof + 0.5f, roof + 1.2f, 0.0f,
                      {0.9f, 1.0f, 0.9f});
            aerials(roof + 3.3f, rCrown * 0.2f, 1);
        }
    } else if (style == 1) {
        const float r = rCrown * 0.94f * sculpt.taper;
        const float domeTop = roof + std::max(3.5f, r * 0.55f);
        m.add(ArchShape::Dome, PartKind::Glass, x, z, r * 0.82f, r * 0.82f, roof + 0.5f, domeTop, 0.0f, {0.75f, 0.92f, 1.0f});
        if (!mast && b.height >= 60.0f)
            m.add(ArchShape::Spire, PartKind::Metal, x, z, 0.9f, 0.9f, domeTop - 0.6f, domeTop + std::min(0.18f * b.height, 26.0f), 0.0f, steel);
        aerials(roof + 0.5f, r * 0.9f, 2);
    } else if (style == 2) {
        m.add(ArchShape::Dome, PartKind::Glass, x, z, rCrown * 0.5f, rCrown * 0.5f, roof + 0.5f, roof + std::max(3.0f, rCrown * 0.42f), 0.0f,
              {0.72f, 0.95f, 0.88f});
    } else {
        m.add(ArchShape::SlantRoof, PartKind::Glass, x, z, hw * 0.86f, hd * 0.86f, roof + 0.4f, roof + std::clamp(rCrown * 0.5f, 4.0f, 12.0f), 0.0f,
              {0.36f, 0.56f, 0.80f});
        aerials(roof + 0.5f, rCrown * 0.3f, 1);
    }
    if (mast) {
        const float base = roof, tip = b.height * 1.32f;
        m.add(ArchShape::Spire, PartKind::Metal, x, z, std::min(3.2f, rCrown * 0.35f), std::min(3.2f, rCrown * 0.35f), base + 0.5f,
              base + (tip - base) * 0.75f, 0.0f, steel);
        m.add(ArchShape::Cylinder, PartKind::Metal, x, z, 0.25f, 0.25f, base + (tip - base) * 0.7f, tip, 0.0f, steel);
        if (!ruins) m.add(ArchShape::Cylinder, PartKind::Beacon, x, z, 0.42f, 0.42f, tip - 1.6f, tip, 0.0f, {0.38f, 0.90f, 1.0f});
    }
}

// Glazed skybridges between neighbouring towers: a deck, glass, a roof, a braced truss on each side.
void sciFiSkybridges(std::vector<ArchPart>& out, const Site& site, const model::SiteDressing* dressing) {
    std::unordered_map<uint64_t, const Building*> lots;
    auto key = [](int gx, int gz) { return (uint64_t(uint32_t(gx)) << 32) | uint64_t(uint32_t(gz)); };
    for (const Building& b : site.buildings) lots[key(int(std::lround(b.x / kLotM)), int(std::lround(b.z / kLotM)))] = &b;
    // How far the tower reaches from its centre along x or z at a height.
    auto reach = [&](const Building& b, float y, bool alongX) {
        for (const SolidBox& t : buildingTiers(b, site.era))
            if (t.top > y) {
                const float r = float(alongX ? t.halfW : t.halfD);
                return b.style == 1 ? float(std::min(t.halfW, t.halfD)) * 0.94f : r;
            }
        return 0.0f;
    };
    const Rgb deck{0.72f, 0.78f, 0.86f}, glass{0.75f, 0.92f, 1.0f}, white{0.92f, 0.95f, 0.99f}, steel{0.80f, 0.85f, 0.92f};
    // A tower drawn from a model has no skybridge: its walls are not where the bridge would meet them.
    auto dressed = [&](const Building& b) { return dressing && dressing->of(size_t(&b - site.buildings.data())); };
    for (const Building& a : site.buildings) {
        if (a.height < 40.0f) continue;
        const int gx = int(std::lround(a.x / kLotM)), gz = int(std::lround(a.z / kLotM));
        for (int dir = 0; dir < 2; ++dir) {
            const auto it = lots.find(key(gx + (dir == 0 ? 1 : 0), gz + (dir == 1 ? 1 : 0)));
            if (it == lots.end()) continue;
            const Building& o = *it->second;
            if (o.height < 40.0f || dressed(a) || dressed(o)) continue;
            // Not across the open boulevard to the south.
            if (dir == 0 && (a.x < 0.0f) != (o.x < 0.0f) && a.z < 0.0f && a.z > -420.0f) continue;
            Rng rng(hashCombine(uint64_t(a.seed), uint64_t(o.seed), 0x425249444745ull));
            if (rng.uniform() > 0.40) continue;
            const float y = std::clamp(std::min(a.height, o.height) * float(rng.range(0.45, 0.72)), 18.0f, 75.0f);
            const bool alongX = dir == 0;
            const float ra = reach(a, y + 4.0f, alongX), ro = reach(o, y + 4.0f, alongX);
            if (ra <= 0.0f || ro <= 0.0f) continue;
            const float from = (alongX ? a.x : a.z) + ra - 0.4f, to = (alongX ? o.x : o.z) - ro + 0.4f;
            if (to - from < 6.0f) continue;
            const float mid = 0.5f * (from + to), half = 0.5f * (to - from);
            const float across = alongX ? 0.5f * (a.z + o.z) : 0.5f * (a.x + o.x);
            const float mx = alongX ? mid : across, mz = alongX ? across : mid;
            // Parts with their own z along the bridge, and with their own x along it (the trusses).
            const float yawZ = alongX ? kHalfPi : 0.0f, yawX = alongX ? 0.0f : kHalfPi;
            Maker m(out, -1, float(a.seed % 4096) / 4096.0f);
            m.add(ArchShape::BevelBox, PartKind::Metal, mx, mz, 2.7f, half, y - 0.25f, y + 0.55f, yawZ, deck);
            m.add(ArchShape::BevelBox, PartKind::Glass, mx, mz, 2.35f, half, y + 0.55f, y + 3.25f, yawZ, glass);
            m.add(ArchShape::BevelBox, PartKind::Stone, mx, mz, 2.8f, half, y + 3.25f, y + 3.8f, yawZ, white);
            // A keel under the deck.
            m.add(ArchShape::TaperBox, PartKind::Stone, mx, mz, 1.6f, half, y - 1.5f, y - 0.2f, yawZ, white).top = y - 0.2f;
            const int panels = std::max(1, int(std::lround(2.0f * half / 4.2f)));
            const float panelHalf = half / float(panels);
            for (float side : {-1.0f, 1.0f})
                for (int k = 0; k < panels; ++k) {
                    const float along = -half + panelHalf * float(2 * k + 1);
                    const float px = alongX ? mid + along : across + side * 2.55f;
                    const float pz = alongX ? across + side * 2.55f : mid + along;
                    m.add(ArchShape::Brace, PartKind::Metal, px, pz, panelHalf, 0.09f, y + 0.5f, y + 3.3f, yawX, steel);
                }
        }
    }
}

// ---------------------------------------------------------------------------------------------
// Medieval: half-timbered houses with jettied floors and dormers, manors with towers, keeps behind
// crenellated curtain walls, and churches held up by buttresses under spires.

void medievalBuilding(Maker& m, const Building& b, bool ruins) {
    Rng rng(hashCombine(uint64_t(b.seed), 0x54494552ull));
    const float seed = float(b.seed % 4096) / 4096.0f;
    (void)seed;
    const float style = float(b.style);
    const float yawCardinal = float(rng.rangeInt(0, 3)) * kHalfPi;
    const float hw = b.halfW * 0.84f, hd = b.halfD * 0.84f;
    const Rgb slate{0.34f, 0.38f, 0.46f}, stone{0.80f, 0.75f, 0.66f}, oak{0.30f, 0.21f, 0.14f};

    // Dormers on the two slopes of a gable roof whose ridge runs along the roof's own z.
    auto dormers = [&](float rx, float rz, float ryaw, float rw, float rd, float eave, float roofH, Rgb tile) {
        if (rd < 5.5f || roofH < 3.4f) return;
        for (float s : {-1.0f, 1.0f})
            for (float v : {-0.42f, 0.42f}) {
                const float u = s * rw * 0.52f;
                const float base = eave + roofH * (1.0f - 0.80f) - 0.2f, top = std::min(eave + roofH * 0.80f, base + 2.6f);
                const float dyaw = s > 0 ? -kHalfPi : kHalfPi;
                m.addIn(rx, rz, ryaw, u, v * rd, ArchShape::Dormer, PartKind::Roof, 1.05f, 1.5f, base, top, dyaw, tile, style);
                m.addIn(rx, rz, ryaw, u + s * 1.42f, v * rd, ArchShape::BevelBox, PartKind::Glass, 0.06f, 0.55f, base + 0.35f, base + 1.35f, 0.0f,
                        {0.65f, 0.62f, 0.58f});
            }
    };

    if (b.style == 0) {
        // Townhouse: stone ground floor, jettied half-timbered floors, gable roof with dormers.
        const float groundH = std::min(3.8f, b.height * 0.34f);
        const float wallTop = b.height;
        const bool turned = hw > hd;
        const float ridgeYaw = turned ? yawCardinal + kHalfPi : yawCardinal;
        const float rw = turned ? hd : hw, rd = turned ? hw : hd;
        const float roofH = std::clamp(rw * float(rng.range(0.62, 1.05)), 3.8f, 10.0f);
        // Stone ground floor with softened edges, then each floor of timber jettied out over the one
        // below on an oak sill: the street front steps out as it rises.
        LoftSpec walls;
        walls.exponent = 40.0f;
        m.loft(LoftKind::Body, PartKind::Facade, b.x, b.z, hw * 0.92f, hd * 0.92f, -3.0f, groundH, {0.78f, 0.73f, 0.64f}, 2.0f, walls).yaw =
            yawCardinal;
        const int floors = std::max(1, int(std::round((wallTop - groundH) / 3.1f)));
        const float floorH = (wallTop - groundH) / float(floors);
        const float jetty = std::min(0.32f, std::min(hw, hd) * 0.05f);
        for (int k = 0; k < floors; ++k) {
            const float grow = 0.96f + float(k + 1) * jetty / std::min(hw, hd);
            const float fw = hw * std::min(grow, 1.12f), fd = hd * std::min(grow, 1.12f);
            const float y0 = groundH + floorH * float(k);
            m.loft(LoftKind::Band, PartKind::Stone, b.x, b.z, fw - jetty, fd - jetty, y0 - 0.2f, y0 + 0.14f, oak, 0.0f, walls, jetty + 0.12f).yaw =
                yawCardinal;
            ArchPart& f = m.loft(LoftKind::Body, PartKind::Facade, b.x, b.z, fw, fd, y0 + 0.1f, y0 + floorH + (k == floors - 1 ? 0.0f : 0.1f),
                                 {0.92f, 0.87f, 0.76f}, 0.0f, walls);
            f.yaw = yawCardinal;
            f.shades = true;
        }
        const bool redTile = rng.uniform() < 0.70;
        const Rgb tile = redTile ? Rgb{0.76f, 0.36f, 0.24f} : Rgb{0.38f, 0.42f, 0.48f};
        // Eaves well over the jettied top floor, bargeboards over the gables.
        m.add(ArchShape::GableRoof, PartKind::Roof, b.x, b.z, rw * 1.22f, rd * 1.16f, wallTop - 0.35f, wallTop + roofH, ridgeYaw, tile).roof = true;
        // Bargeboards along the gables, a ridge of tiles.
        m.addIn(b.x, b.z, ridgeYaw, 0.0f, 0.0f, ArchShape::BevelBox, PartKind::Stone, 0.22f, rd * 1.18f, wallTop + roofH - 0.25f,
                wallTop + roofH + 0.18f, 0.0f, {tile.r * 0.8f, tile.g * 0.8f, tile.b * 0.8f});
        if (!ruins) dormers(b.x, b.z, ridgeYaw, rw * 1.08f, rd, wallTop - 0.15f, roofH, tile);
        m.addIn(b.x, b.z, ridgeYaw, rw * 0.42f, -rd * 0.30f, ArchShape::BevelBox, PartKind::Stone, 0.65f, 0.65f, wallTop, wallTop + roofH + 1.8f, 0.0f,
                {0.68f, 0.64f, 0.58f});
        m.addIn(b.x, b.z, ridgeYaw, rw * 0.42f, -rd * 0.30f, ArchShape::BevelBox, PartKind::Stone, 0.8f, 0.8f, wallTop + roofH + 1.6f,
                wallTop + roofH + 2.0f, 0.0f, {0.58f, 0.55f, 0.50f});
    } else if (b.style == 1) {
        // Manor: plastered and timbered under a hipped roof with dormers, a round corner tower.
        const float wallTop = b.height;
        const bool turned = hw > hd;
        const float ridgeYaw = turned ? kHalfPi : 0.0f;
        const float rw = turned ? hd : hw, rd = turned ? hw : hd;
        const float roofH = std::clamp(rw * 0.60f, 3.5f, 7.5f);
        m.add(ArchShape::BevelBox, PartKind::Stone, b.x, b.z, hw + 0.25f, hd + 0.25f, -3.0f, 1.0f, 0.0f, {0.66f, 0.62f, 0.55f});
        LoftSpec walls;
        walls.exponent = 40.0f;
        m.loft(LoftKind::Body, PartKind::Facade, b.x, b.z, hw, hd, 0.9f, wallTop, {0.88f, 0.82f, 0.72f}, 1.0f, walls).shades = true;
        for (float y : {wallTop * 0.5f, wallTop - 0.4f})
            m.loft(LoftKind::Band, PartKind::Stone, b.x, b.z, hw, hd, y - 0.2f, y + 0.25f, stone, 0.0f, walls, 0.2f);
        const Rgb tile{0.64f, 0.34f, 0.24f};
        m.add(ArchShape::HipRoof, PartKind::Roof, b.x, b.z, rw * 1.08f, rd * 1.08f, wallTop - 0.12f, wallTop + roofH, ridgeYaw, tile).roof = true;
        if (!ruins) dormers(b.x, b.z, ridgeYaw, rw * 1.08f, rd * 0.7f, wallTop - 0.12f, roofH, tile);
        const float tx = b.x + hw * 0.78f, tz = b.z + hd * 0.78f;
        m.add(ArchShape::Cylinder, PartKind::Facade, tx, tz, 2.2f, 2.2f, -2.0f, wallTop + 3.2f, 0.0f, {0.80f, 0.75f, 0.66f}, 1.0f);
        m.add(ArchShape::Cylinder, PartKind::Stone, tx, tz, 2.45f, 2.45f, wallTop + 2.6f, wallTop + 3.25f, 0.0f, stone);
        m.add(ArchShape::Cone, PartKind::Roof, tx, tz, 2.6f, 2.6f, wallTop + 3.1f, wallTop + 8.4f, 0.0f, slate).roof = true;
        m.add(ArchShape::Cylinder, PartKind::Metal, tx, tz, 0.08f, 0.08f, wallTop + 8.2f, wallTop + 9.6f, 0.0f, {0.45f, 0.40f, 0.30f});
    } else if (b.style == 2) {
        // Castle: a keep with machicolations and crenels, four turrets, a crenellated curtain wall
        // with an arched gate.
        const float kw = hw * 0.70f, kd = hd * 0.70f;
        const Rgb keepStone{0.84f, 0.79f, 0.69f}, wallStone{0.76f, 0.71f, 0.62f};
        m.add(ArchShape::TaperBox, PartKind::Stone, b.x, b.z, kw * 1.12f, kd * 1.12f, -4.0f, 3.5f, 0.0f, {0.70f, 0.66f, 0.58f});
        LoftSpec keep;
        keep.exponent = 30.0f;
        m.loft(LoftKind::Body, PartKind::Facade, b.x, b.z, kw, kd, 3.2f, b.height, keepStone, 2.0f, keep).shades = true;
        // String courses up the keep, and corbels under the parapet.
        for (float y = 3.2f + 9.0f; y < b.height - 4.0f; y += 9.0f)
            m.loft(LoftKind::Band, PartKind::Stone, b.x, b.z, kw, kd, y - 0.25f, y + 0.2f, wallStone, 0.0f, keep, 0.18f);
        m.loft(LoftKind::Band, PartKind::Stone, b.x, b.z, kw, kd, b.height - 2.2f, b.height - 1.1f, wallStone, 0.0f, keep, 0.3f);
        m.add(ArchShape::BevelBox, PartKind::Stone, b.x, b.z, kw + 0.45f, kd + 0.45f, b.height - 1.1f, b.height, 0.0f, wallStone);
        for (int f = 0; f < 4; ++f)
            m.onFace(f, b.x, b.z, kw + 0.45f, kd + 0.45f, 0.0f, -0.5f, ArchShape::Crenel, PartKind::Stone, faceHalf(f, kw + 0.45f, kd + 0.45f), 0.5f,
                     b.height, b.height + 2.0f, wallStone);
        for (float sx : {-1.0f, 1.0f})
            for (float sz : {-1.0f, 1.0f}) {
                const float cx = b.x + sx * kw * 0.95f, cz = b.z + sz * kd * 0.95f;
                const float th = b.height + 3.6f;
                m.add(ArchShape::Cylinder, PartKind::Stone, cx, cz, 2.5f, 2.5f, -2.0f, th, 0.0f, {0.74f, 0.69f, 0.61f});
                m.add(ArchShape::Cylinder, PartKind::Stone, cx, cz, 2.85f, 2.85f, th - 1.0f, th, 0.0f, wallStone);
                m.add(ArchShape::Cone, PartKind::Roof, cx, cz, 3.0f, 3.0f, th - 0.1f, th + 5.6f, 0.0f, slate).roof = true;
            }
        // Curtain wall round the keep, open to the south where the gatehouse stands.
        const float ww = hw * 0.97f, wd = hd * 0.97f, wallH = std::clamp(b.height * 0.28f, 6.0f, 10.0f);
        for (int f = 1; f < 4; ++f)
            m.onFace(f, b.x, b.z, ww, wd, 0.0f, -0.6f, ArchShape::Crenel, PartKind::Stone, faceHalf(f, ww, wd), 0.6f, -2.0f, wallH, wallStone);
        const float gate = std::min(4.2f, ww * 0.3f);
        for (float s : {-1.0f, 1.0f}) {
            const float half = 0.5f * (ww - gate);
            m.onFace(0, b.x, b.z, ww, wd, s * (gate + half), -0.6f, ArchShape::Crenel, PartKind::Stone, half, 0.6f, -2.0f, wallH, wallStone);
            m.onFace(0, b.x, b.z, ww, wd, s * (gate + 1.0f), -1.2f, ArchShape::BevelBox, PartKind::Stone, 1.5f, 1.2f, -2.0f, wallH + 2.5f, wallStone);
            m.onFace(0, b.x, b.z, ww, wd, s * (gate + 1.0f), -1.2f, ArchShape::Crenel, PartKind::Stone, 1.5f, 1.2f, wallH + 2.5f, wallH + 3.6f,
                     wallStone);
        }
        m.onFace(0, b.x, b.z, ww, wd, 0.0f, -0.6f, ArchShape::Arch, PartKind::Stone, gate, 0.6f, 0.0f, wallH, wallStone);
    } else {
        // Church: a nave held up by buttresses with pinnacles, a slate roof, an apse, and a bell tower
        // under a spire ringed by pinnacles.
        const float naveH = b.height * 0.55f;
        const float nw = hw * 0.74f, nd = hd * 0.74f;
        const Rgb churchStone{0.82f, 0.77f, 0.68f};
        LoftSpec nave;
        nave.exponent = 30.0f;
        m.loft(LoftKind::Body, PartKind::Facade, b.x, b.z, nw, nd, -4.0f, naveH, churchStone, 3.0f, nave).shades = true;
        m.loft(LoftKind::Band, PartKind::Stone, b.x, b.z, nw, nd, -0.2f, 0.9f, churchStone, 0.0f, nave, 0.22f);
        m.loft(LoftKind::Band, PartKind::Stone, b.x, b.z, nw, nd, naveH - 0.7f, naveH - 0.1f, churchStone, 0.0f, nave, 0.25f);
        m.add(ArchShape::GableRoof, PartKind::Roof, b.x, b.z, nw * 1.06f, nd * 1.02f, naveH - 0.1f, naveH + std::clamp(nw * 0.9f, 5.0f, 10.0f), 0.0f,
              slate);
        const float reach = std::clamp((hw - nw) * 0.8f, 1.2f, 3.2f) * 0.5f;
        const int bays = std::max(2, int(2.0f * nd / 5.5f));
        for (int f : {2, 3})
            for (int k = 0; k < bays; ++k) {
                const float along = -nd + (2.0f * nd) * (float(k) + 0.5f) / float(bays);
                m.onFace(f, b.x, b.z, nw, nd, along, reach, ArchShape::SlantRoof, PartKind::Stone, 0.45f, reach, -1.0f, naveH * 0.85f, churchStone);
                if (!ruins)
                    m.onFace(f, b.x, b.z, nw, nd, along, 0.35f, ArchShape::Spire, PartKind::Stone, 0.42f, 0.42f, naveH * 0.85f - 0.2f,
                             naveH * 0.85f + 2.6f, churchStone);
            }
        // The apse closes the east... here the north end of the nave.
        const float apse = std::min(nw * 0.62f, b.halfD - nd - 0.2f);
        if (apse > 1.5f) {
            m.add(ArchShape::Cylinder, PartKind::Facade, b.x, b.z + nd, apse, apse, -2.0f, naveH * 0.8f, 0.0f, churchStone, 3.0f);
            m.add(ArchShape::Cone, PartKind::Roof, b.x, b.z + nd, apse * 1.06f, apse * 1.06f, naveH * 0.8f - 0.1f, naveH * 0.8f + apse * 0.8f, 0.0f,
                  slate);
        }
        const float tw = std::min(hw, hd) * 0.40f;
        const float tz = b.z - nd + tw;
        const float towerTop = b.height * 0.86f;
        m.loft(LoftKind::Body, PartKind::Facade, b.x, tz, tw, tw, -2.0f, towerTop, {0.84f, 0.79f, 0.70f}, 3.0f, nave).shades = true;
        for (float y = towerTop * 0.35f; y < towerTop - tw * 2.0f; y += towerTop * 0.3f)
            m.loft(LoftKind::Band, PartKind::Stone, b.x, tz, tw, tw, y - 0.2f, y + 0.2f, churchStone, 0.0f, nave, 0.2f);
        m.add(ArchShape::BevelBox, PartKind::Stone, b.x, tz, tw + 0.3f, tw + 0.3f, towerTop - 0.6f, towerTop + 0.2f, 0.0f, churchStone);
        // Belfry openings on all four sides.
        m.add(ArchShape::Arch, PartKind::Stone, b.x, tz, tw * 0.75f, tw + 0.05f, towerTop - tw * 2.0f, towerTop - 0.8f, 0.0f, churchStone);
        m.add(ArchShape::Arch, PartKind::Stone, b.x, tz, tw * 0.75f, tw + 0.05f, towerTop - tw * 2.0f, towerTop - 0.8f, kHalfPi, churchStone);
        m.add(ArchShape::Spire, PartKind::Roof, b.x, tz, tw * 1.02f, tw * 1.02f, towerTop + 0.1f, b.height + 14.0f, 0.0f, slate).roof = true;
        for (float sx : {-1.0f, 1.0f})
            for (float sz : {-1.0f, 1.0f})
                m.add(ArchShape::Spire, PartKind::Stone, b.x + sx * tw * 0.92f, tz + sz * tw * 0.92f, 0.45f, 0.45f, towerTop + 0.1f, towerTop + 3.8f, 0.0f,
                      churchStone);
        m.add(ArchShape::Cylinder, PartKind::Metal, b.x, tz, 0.14f, 0.14f, b.height + 13.5f, b.height + 16.0f, 0.0f, {0.75f, 0.65f, 0.38f});
    }
}

// ---------------------------------------------------------------------------------------------
// Industrial: brick halls under sawtooth roofs, chimneys with iron bands, water towers on braced
// legs, warehouses with cornices and fire escapes, a domed hall, gas holders in their iron frames.

void industrialBuilding(Maker& m, const Building& b, bool ruins) {
    Rng rng(hashCombine(uint64_t(b.seed), 0x54494552ull));
    const float seed = float(b.seed % 4096) / 4096.0f;
    const float style = float(b.style);
    const float yawCardinal = float(rng.rangeInt(0, 3)) * kHalfPi;
    const float hw = b.halfW * 0.90f, hd = b.halfD * 0.90f;
    const Rgb iron{0.30f, 0.33f, 0.36f}, brick{0.62f, 0.30f, 0.22f}, sandstone{0.78f, 0.74f, 0.64f};

    auto waterTower = [&](float tx, float tz, float base) {
        const float legs = 7.0f, tank = 4.6f;
        m.add(ArchShape::Brace, PartKind::Metal, tx, tz, 1.9f, 0.1f, base, base + legs, 0.0f, iron);
        m.add(ArchShape::Brace, PartKind::Metal, tx, tz, 1.9f, 0.1f, base, base + legs, kHalfPi, iron);
        m.add(ArchShape::Cylinder, PartKind::Metal, tx, tz, 2.4f, 2.4f, base + legs, base + legs + tank, 0.0f, {0.42f, 0.36f, 0.30f});
        for (float y : {0.3f, 0.5f, 0.75f})
            m.add(ArchShape::Cylinder, PartKind::Metal, tx, tz, 2.48f, 2.48f, base + legs + tank * y - 0.1f, base + legs + tank * y + 0.1f, 0.0f, iron);
        m.add(ArchShape::Cone, PartKind::Roof, tx, tz, 2.6f, 2.6f, base + legs + tank, base + legs + tank + 1.8f, 0.0f, {0.34f, 0.36f, 0.40f});
    };
    auto chimney = [&](float cx, float cz, float r, float base, float top) {
        m.add(ArchShape::TaperBox, PartKind::Facade, cx, cz, r * 1.5f, r * 1.5f, base, base + 8.0f, 0.0f, {0.78f, 0.40f, 0.30f}, 1.0f);
        m.add(ArchShape::Cylinder, PartKind::Beacon, cx, cz, r, r, base + 7.5f, top, 0.0f, {0.52f, 0.32f, 0.26f});
        for (float f : {0.35f, 0.6f, 0.85f}) {
            const float y = base + 7.5f + (top - base - 7.5f) * f;
            m.add(ArchShape::Cylinder, PartKind::Metal, cx, cz, r * 1.08f, r * 1.08f, y - 0.2f, y + 0.2f, 0.0f, iron);
        }
        m.add(ArchShape::Cylinder, PartKind::Stone, cx, cz, r * 1.18f, r * 1.18f, top - 0.8f, top, 0.0f, {0.40f, 0.30f, 0.26f});
    };

    if (b.style == 0) {
        // Factory hall: brick with piers, a sawtooth roof, a chimney and a water tower.
        const float hallH = std::min(b.height, 26.0f);
        m.add(ArchShape::BevelBox, PartKind::Stone, b.x, b.z, hw, hd, -4.0f, 1.6f, 0.0f, {0.56f, 0.54f, 0.52f});
        LoftSpec brickWalls;
        brickWalls.exponent = 40.0f;
        m.loft(LoftKind::Body, PartKind::Facade, b.x, b.z, hw * 0.96f, hd * 0.96f, 1.5f, hallH, {0.88f, 0.44f, 0.32f}, 0.0f, brickWalls).shades = true;
        for (int f = 0; f < 4; ++f) {
            const float half = faceHalf(f, hw * 0.96f, hd * 0.96f);
            const int piers = std::max(2, int(half / 3.4f));
            for (int k = 0; k <= piers; ++k) {
                const float along = -half + 0.5f + (2.0f * half - 1.0f) * float(k) / float(piers);
                m.onFace(f, b.x, b.z, hw * 0.96f, hd * 0.96f, along, 0.25f, ArchShape::BevelBox, PartKind::Stone, 0.42f, 0.25f, 1.5f, hallH + 0.3f, brick);
            }
        }
        m.loft(LoftKind::Band, PartKind::Stone, b.x, b.z, hw * 0.96f, hd * 0.96f, hallH - 0.6f, hallH + 0.1f, sandstone, 0.0f, brickWalls, 0.4f);
        m.add(ArchShape::Sawtooth, PartKind::Roof, b.x, b.z, hw * 0.98f, hd * 0.98f, hallH - 0.1f, hallH + 4.8f, yawCardinal, {0.48f, 0.54f, 0.60f}).roof =
            true;
        const float sx = b.x + hw * 0.68f, sz = b.z + hd * 0.68f;
        chimney(sx, sz, 1.45f, 0.0f, hallH + 16.0f + seed * 12.0f);
        if (!ruins) waterTower(b.x - hw * 0.62f, b.z - hd * 0.58f, hallH + 0.5f);
        // A loading canopy on iron brackets over the south door.
        m.onFace(0, b.x, b.z, hw, hd, -hw * 0.3f, 1.2f, ArchShape::BevelBox, PartKind::Metal, std::min(5.0f, hw * 0.3f), 1.2f, 4.5f, 4.8f, iron);
    } else if (b.style == 1) {
        // Warehouse or tenement: stone ground floor, brick above, a cornice, chimney stacks along the
        // hipped roof, and an iron fire escape.
        const float wallTop = b.height;
        // Rusticated stone ground floor, brick above with a stone sill course at every floor and a
        // deep cornice, every edge softened.
        LoftSpec walls;
        walls.exponent = 36.0f;
        m.loft(LoftKind::Body, PartKind::Facade, b.x, b.z, hw, hd, -4.0f, 4.2f, {0.76f, 0.72f, 0.65f}, 2.0f, walls);
        m.loft(LoftKind::Band, PartKind::Stone, b.x, b.z, hw, hd, 4.0f, 4.5f, sandstone, 0.0f, walls, 0.2f);
        m.loft(LoftKind::Body, PartKind::Facade, b.x, b.z, hw * 0.94f, hd * 0.94f, 4.0f, wallTop, {0.86f, 0.46f, 0.34f}, 1.0f, walls).shades = true;
        for (float y = 4.5f + 3.5f; y < wallTop - 2.0f; y += 3.5f)
            m.loft(LoftKind::Band, PartKind::Stone, b.x, b.z, hw * 0.94f, hd * 0.94f, y - 0.12f, y + 0.08f, sandstone, 0.0f, walls, 0.08f);
        m.loft(LoftKind::Band, PartKind::Stone, b.x, b.z, hw * 0.94f, hd * 0.94f, wallTop - 1.1f, wallTop - 0.7f, sandstone, 0.0f, walls, 0.25f);
        m.loft(LoftKind::Band, PartKind::Stone, b.x, b.z, hw * 0.94f, hd * 0.94f, wallTop - 0.7f, wallTop + 0.1f, sandstone, 0.0f, walls, 0.55f);
        m.add(ArchShape::HipRoof, PartKind::Roof, b.x, b.z, hw * 0.98f, hd * 0.98f, wallTop - 0.1f, wallTop + 4.5f, 0.0f, {0.34f, 0.36f, 0.40f}).roof = true;
        const bool longX = hw > hd;
        for (float s : {-0.55f, 0.0f, 0.55f}) {
            const float cx = b.x + (longX ? s * hw : 0.0f), cz = b.z + (longX ? 0.0f : s * hd);
            m.add(ArchShape::BevelBox, PartKind::Facade, cx, cz, 0.9f, 0.6f, wallTop + 2.0f, wallTop + 6.4f, longX ? 0.0f : kHalfPi, {0.80f, 0.42f, 0.32f},
                  1.0f);
            m.add(ArchShape::BevelBox, PartKind::Stone, cx, cz, 1.05f, 0.75f, wallTop + 6.2f, wallTop + 6.6f, longX ? 0.0f : kHalfPi, sandstone);
        }
        if (!ruins) {
            const int floors = int((wallTop - 5.0f) / 3.5f);
            const float half = std::min(3.2f, faceHalf(2, hw, hd) * 0.4f);
            for (int k = 0; k < floors; ++k) {
                const float y = 4.6f + 3.5f * float(k);
                m.onFace(2, b.x, b.z, hw * 0.94f, hd * 0.94f, hd * 0.2f, 0.7f, ArchShape::Brace, PartKind::Metal, half, 0.65f, y, y + 3.5f, iron);
            }
        }
    } else if (b.style == 2) {
        // Hall under a copper dome on a drum, an arched entrance, corner pavilions, a lantern.
        const float hallTop = b.height * 0.78f;
        const float domeR = std::min(hw, hd) * 0.60f;
        const float drumH = std::clamp(domeR * 0.42f, 2.5f, 5.2f);
        const float domeH = domeR * 0.82f;
        LoftSpec walls;
        walls.exponent = 36.0f;
        m.loft(LoftKind::Body, PartKind::Facade, b.x, b.z, hw, hd, -4.0f, hallTop, {0.86f, 0.80f, 0.70f}, 2.0f, walls).shades = true;
        m.loft(LoftKind::Band, PartKind::Stone, b.x, b.z, hw, hd, 1.2f, 1.6f, sandstone, 0.0f, walls, 0.18f);
        m.loft(LoftKind::Band, PartKind::Stone, b.x, b.z, hw, hd, hallTop - 0.9f, hallTop, sandstone, 0.0f, walls, 0.5f);
        m.onFace(0, b.x, b.z, hw, hd, 0.0f, 0.0f, ArchShape::Arch, PartKind::Stone, hw * 0.55f, 1.4f, 0.0f, 7.5f, {0.80f, 0.75f, 0.66f});
        for (float sx : {-1.0f, 1.0f})
            for (float sz : {-1.0f, 1.0f}) {
                const float px = b.x + sx * (hw - 2.4f), pz = b.z + sz * (hd - 2.4f);
                m.add(ArchShape::BevelBox, PartKind::Facade, px, pz, 2.6f, 2.6f, -2.0f, hallTop + 3.0f, 0.0f, {0.84f, 0.78f, 0.68f}, 2.0f);
                m.add(ArchShape::HipRoof, PartKind::Roof, px, pz, 2.9f, 2.9f, hallTop + 2.9f, hallTop + 5.4f, 0.0f, {0.36f, 0.74f, 0.58f});
            }
        m.add(ArchShape::Cylinder, PartKind::Facade, b.x, b.z, domeR, domeR, hallTop - 0.3f, hallTop + drumH, 0.0f, {0.84f, 0.78f, 0.68f}, 2.0f);
        m.add(ArchShape::Dome, PartKind::Roof, b.x, b.z, domeR * 0.96f, domeR * 0.96f, hallTop + drumH - 0.2f, hallTop + drumH + domeH, 0.0f,
              {0.36f, 0.74f, 0.58f}).roof = true;
        const float lantern = hallTop + drumH + domeH - 0.4f;
        m.add(ArchShape::Cylinder, PartKind::Glass, b.x, b.z, domeR * 0.16f, domeR * 0.16f, lantern, lantern + 2.4f, 0.0f, {0.8f, 0.78f, 0.7f});
        m.add(ArchShape::Dome, PartKind::Roof, b.x, b.z, domeR * 0.2f, domeR * 0.2f, lantern + 2.3f, lantern + 3.4f, 0.0f, {0.36f, 0.74f, 0.58f});
        m.add(ArchShape::Cylinder, PartKind::Metal, b.x, b.z, 0.12f, 0.12f, lantern + 3.3f, lantern + 5.0f, 0.0f, {0.55f, 0.50f, 0.40f});
    } else {
        // Gas holder in its iron guide frame: columns, ring girders, braced bays; a chimney beside.
        const float rad = std::min(hw, hd) * 0.72f;
        const float cylTop = b.height * 0.82f;
        const float capH = rad * 0.34f;
        m.add(ArchShape::Cylinder, PartKind::Metal, b.x, b.z, rad, rad, -4.0f, cylTop, 0.0f, {0.38f, 0.42f, 0.46f}).shades = true;
        m.add(ArchShape::Dome, PartKind::Metal, b.x, b.z, rad * 0.96f, rad * 0.96f, cylTop - 0.2f, cylTop + capH, 0.0f, {0.42f, 0.45f, 0.50f}).roof = true;
        constexpr int kColumns = 8;
        const float frameR = rad * 1.04f, frameTop = cylTop + 1.8f;
        for (int k = 0; k < kColumns; ++k) {
            const float a = float(2.0 * kPi * k / kColumns);
            m.add(ArchShape::BevelBox, PartKind::Metal, b.x + frameR * std::cos(a), b.z + frameR * std::sin(a), 0.45f, 0.45f, 0.0f, frameTop, a, iron);
            if (ruins) continue;
            const float am = a + float(kPi / kColumns), half = frameR * float(std::sin(kPi / kColumns)) * 0.98f;
            const float mr = frameR * float(std::cos(kPi / kColumns));
            const float levels = 3.0f, step = frameTop / levels;
            for (int l = 1; l < int(levels); ++l)
                m.add(ArchShape::Brace, PartKind::Metal, b.x + mr * std::cos(am), b.z + mr * std::sin(am), half, 0.1f, step * float(l), step * float(l + 1),
                      am + kHalfPi, iron);
        }
        for (float f : {0.34f, 0.67f, 1.0f})
            m.add(ArchShape::Cylinder, PartKind::Metal, b.x, b.z, frameR + 0.3f, frameR + 0.3f, frameTop * f - 0.35f, frameTop * f, 0.0f, iron);
        chimney(b.x + hw * 0.78f, b.z - hd * 0.78f, 1.3f, -2.0f, b.height * 1.15f);
    }
    (void)style;
}

// ---------------------------------------------------------------------------------------------
// Prehistoric: round huts of wattle and daub under layered thatch inside palisades, longhouses with
// carved posts, circles of standing stones with lintels, barrows.

void prehistoricBuilding(Maker& m, const Building& b, bool ruins) {
    Rng rng(hashCombine(uint64_t(b.seed), 0x54494552ull));
    const float seed = float(b.seed % 4096) / 4096.0f;
    const float yawCardinal = float(rng.rangeInt(0, 3)) * kHalfPi;
    const float rBase = std::min(b.halfW, b.halfD);
    const Rgb wood{0.46f, 0.32f, 0.20f}, thatch{0.86f, 0.68f, 0.38f};

    auto hut = [&](float hx, float hz, float r, float h) {
        const float wallH = std::clamp(h * 0.42f, 1.8f, 3.0f);
        m.add(ArchShape::Cylinder, PartKind::Facade, hx, hz, r, r, -2.0f, wallH, 0.0f, {0.76f, 0.58f, 0.40f}).shades = true;
        m.add(ArchShape::Cone, PartKind::Roof, hx, hz, r * 1.22f, r * 1.22f, wallH - 0.35f, h, 0.0f, thatch).roof = true;
        // A second layer of thatch and the smoke hole's cap.
        m.add(ArchShape::Cone, PartKind::Roof, hx, hz, r * 0.72f, r * 0.72f, wallH + (h - wallH) * 0.42f, h + 0.5f, 0.0f, {0.80f, 0.62f, 0.34f});
        m.add(ArchShape::Cone, PartKind::Roof, hx, hz, r * 0.22f, r * 0.22f, h + 0.25f, h + 1.1f, 0.0f, {0.62f, 0.48f, 0.28f});
        // The doorway, facing south.
        m.add(ArchShape::BevelBox, PartKind::Stone, hx, hz - r - 0.05f, 0.55f, 0.18f, 0.0f, std::min(1.8f, wallH - 0.1f), 0.0f, {0.18f, 0.13f, 0.09f});
    };
    // A palisade round three sides of the lot, open to the south.
    auto palisade = [&](float h) {
        const float pw = b.halfW * 0.94f, pd = b.halfD * 0.94f;
        for (int f = 1; f < 4; ++f) {
            const float side = faceHalf(f, pw, pd);
            const int n = std::max(2, int(std::lround(side / 1.6f)));
            const float half = side / float(n);
            for (int k = 0; k < n; ++k) {
                const float along = -side + half * float(2 * k + 1);
                m.onFace(f, b.x, b.z, pw, pd, along, -0.25f, ArchShape::Palisade, PartKind::Stone, half, 0.25f, -0.5f,
                         h * float(0.92 + 0.12 * rng.uniform()), wood);
            }
        }
    };
    auto tree = [&](float tx, float tz, float s) {
        m.add(ArchShape::TaperBox, PartKind::Stone, tx, tz, 0.42f * s, 0.42f * s, -1.0f, 3.8f * s, 0.0f, wood);
        m.add(ArchShape::Foliage, PartKind::Foliage, tx, tz, 2.8f * s, 2.8f * s, 3.0f * s, 7.2f * s, yawCardinal, {0.90f, 1.0f, 0.88f});
    };

    if (b.style == 0) {
        // Two huts, a fire pit, a palisade.
        const float r1 = std::max(2.8f, rBase * 0.42f);
        const float r2 = r1 * 0.66f;
        hut(b.x - rBase * 0.18f, b.z + rBase * 0.1f, r1, b.height);
        const float a = yawCardinal + 1.2f;
        const float off = std::min(r1 + r2 + 1.2f, rBase * 0.92f - r2 * 1.22f);
        hut(b.x - rBase * 0.18f + off * std::cos(a), b.z + rBase * 0.1f + off * std::sin(a), r2, b.height * 0.72f);
        if (!ruins) {
            const float fx = b.x + rBase * 0.45f, fz = b.z - rBase * 0.55f;
            m.add(ArchShape::Cylinder, PartKind::Stone, fx, fz, 1.05f, 1.05f, -0.5f, 0.35f, 0.0f, {0.52f, 0.48f, 0.44f});
            m.add(ArchShape::Cone, PartKind::Beacon, fx, fz, 0.52f, 0.52f, 0.25f, 1.40f, 0.0f, {1.0f, 0.52f, 0.14f});
        }
        palisade(2.6f);
    } else if (b.style == 1) {
        // Longhouse: low walls, a steep thatched roof with its ridge pole, carved posts at the gables.
        const float w = std::min(b.halfW, b.halfD) * 0.60f;
        const float d = std::max(b.halfW, b.halfD) * 0.80f;
        const float wallH = std::clamp(b.height * 0.38f, 1.6f, 2.8f);
        m.add(ArchShape::BevelBox, PartKind::Facade, b.x, b.z, w, d, -2.0f, wallH, yawCardinal, {0.68f, 0.52f, 0.36f}).shades = true;
        m.add(ArchShape::GableRoof, PartKind::Roof, b.x, b.z, w * 1.22f, d * 1.06f, wallH - 0.2f, b.height, yawCardinal, {0.82f, 0.64f, 0.34f}).roof =
            true;
        m.addIn(b.x, b.z, yawCardinal, 0.0f, 0.0f, ArchShape::BevelBox, PartKind::Stone, 0.25f, d * 1.1f, b.height - 0.2f, b.height + 0.25f, 0.0f, wood);
        for (float s : {-1.0f, 1.0f}) {
            m.addIn(b.x, b.z, yawCardinal, 0.0f, s * d * 1.02f, ArchShape::TaperBox, PartKind::Stone, 0.3f, 0.3f, -0.5f, b.height + 1.6f, 0.0f, wood);
            m.addIn(b.x, b.z, yawCardinal, 0.0f, s * d * 1.02f, ArchShape::Cone, PartKind::Stone, 0.42f, 0.42f, b.height + 1.4f, b.height + 2.4f, 0.0f,
                    {0.36f, 0.24f, 0.15f});
        }
        palisade(2.4f);
    } else if (b.style == 2) {
        // A ring of standing stones, lintels on every other pair, an altar stone.
        m.add(ArchShape::BevelBox, PartKind::Stone, b.x, b.z, rBase * 0.32f, rBase * 0.24f, -1.0f, 0.9f, yawCardinal, {0.58f, 0.55f, 0.50f}).roof = true;
        constexpr int kStones = 8;
        const float rad = std::max(3.5f, rBase * 0.66f);
        std::vector<float> heights;
        for (int k = 0; k < kStones; ++k) {
            const float a = float(2.0 * kPi * k / kStones) + seed * 3.0f;
            const float sh = b.height * float(rng.range(0.70, 1.0));
            heights.push_back(sh);
            m.add(ArchShape::TaperBox, PartKind::Stone, b.x + rad * std::cos(a), b.z + rad * std::sin(a), 0.85f, 0.55f, -1.0f, sh, a + kHalfPi,
                  {0.60f, 0.58f, 0.54f}).shades = true;
        }
        if (!ruins)
            for (int k = 0; k < kStones; k += 2) {
                const float a0 = float(2.0 * kPi * k / kStones) + seed * 3.0f, a1 = float(2.0 * kPi * (k + 1) / kStones) + seed * 3.0f;
                const float am = 0.5f * (a0 + a1), span = rad * float(std::sin(kPi / kStones)) + 0.7f;
                const float top = std::min(heights[size_t(k)], heights[size_t(k) + 1]) - 0.1f;
                m.add(ArchShape::BevelBox, PartKind::Stone, b.x + rad * std::cos(am) * 0.98f, b.z + rad * std::sin(am) * 0.98f, span, 0.5f, top - 0.2f,
                      top + 0.9f, am + kHalfPi, {0.56f, 0.54f, 0.50f});
            }
    } else {
        // A barrow with a carved post on top and a ring of stakes round it.
        const float rMound = std::max(3.2f, rBase * 0.70f);
        const float moundH = std::max(1.8f, b.height * 0.42f);
        m.add(ArchShape::TaperBox, PartKind::Stone, b.x, b.z, rMound, rMound, -2.0f, moundH, yawCardinal, {0.62f, 0.52f, 0.38f}).shades = true;
        m.add(ArchShape::Dome, PartKind::Foliage, b.x, b.z, rMound * 0.66f, rMound * 0.66f, moundH - 0.2f, moundH + 1.2f, 0.0f, {0.85f, 0.95f, 0.8f});
        m.add(ArchShape::Cylinder, PartKind::Stone, b.x, b.z, 0.65f, 0.65f, moundH - 0.3f, b.height * 1.15f, 0.0f, {0.56f, 0.38f, 0.24f});
        m.add(ArchShape::Cone, PartKind::Stone, b.x, b.z, 0.9f, 0.9f, b.height * 1.15f - 0.2f, b.height * 1.15f + 1.0f, 0.0f, {0.40f, 0.26f, 0.16f});
        palisade(2.0f);
    }
    if (rng.uniform() < 0.75 && b.style != 2) tree(b.x + b.halfW * 0.72f, b.z + b.halfD * 0.72f, float(rng.range(0.85, 1.25)));
}

// ---------------------------------------------------------------------------------------------
// The plaza: channels of water in granite kerbs, raised planters with shrubs and benches, lamp posts.

void plazaFurniture(std::vector<ArchPart>& out, const Site& site, [[maybe_unused]] bool near) {
    Maker m(out, -1, 0.37f);
    const CivilizationEra era = site.era;
    const bool scifi = era == CivilizationEra::SciFi || era == CivilizationEra::None;
    const bool medieval = era == CivilizationEra::Medieval;
    const Rgb kerb = scifi ? Rgb{0.58f, 0.61f, 0.66f} : (medieval ? Rgb{0.74f, 0.68f, 0.56f} : Rgb{0.50f, 0.50f, 0.52f});
    const Rgb planter = scifi ? Rgb{0.86f, 0.88f, 0.92f} : kerb;
    const Rgb seat = scifi ? Rgb{0.80f, 0.85f, 0.92f} : Rgb{0.52f, 0.38f, 0.24f};
    const Rgb pole = scifi ? Rgb{0.82f, 0.86f, 0.92f} : Rgb{0.16f, 0.16f, 0.17f};
    for (const PlazaThing& t : plazaThings()) {
        const float co = std::cos(t.yaw), si = std::sin(t.yaw);
        auto at = [&](float u, float v, ArchShape shape, PartKind kind, float hw, float hd, float bottom, float top, Rgb c) -> ArchPart& {
            return m.add(shape, kind, t.x + u * co - v * si, t.z + u * si + v * co, hw, hd, bottom, top, t.yaw, c);
        };
        switch (t.kind) {
        case PlazaThingKind::Channel: {
            const float k = 0.5f;
            for (float s : {-1.0f, 1.0f}) {
                at(s * (t.halfW - k * 0.5f), 0.0f, ArchShape::BevelBox, PartKind::Stone, k * 0.5f, t.halfD, -0.6f, t.height, kerb);
                at(0.0f, s * (t.halfD - k * 0.5f), ArchShape::BevelBox, PartKind::Stone, t.halfW - k, k * 0.5f, -0.6f, t.height, kerb);
            }
            at(0.0f, 0.0f, ArchShape::BevelBox, PartKind::Water, t.halfW - k + 0.02f, t.halfD - k + 0.02f, -0.6f, t.height - 0.18f, {1, 1, 1});
            // Low weirs across the channel every few metres.
            for (float v = -t.halfD + 7.0f; v < t.halfD - 3.0f; v += 7.0f)
                at(0.0f, v, ArchShape::BevelBox, PartKind::Stone, t.halfW - k, 0.18f, -0.6f, t.height - 0.24f, kerb);
            break;
        }
        case PlazaThingKind::Planter:
            at(0.0f, 0.0f, ArchShape::BevelBox, PartKind::Stone, t.halfW, t.halfD, -0.3f, t.height, planter);
            at(0.0f, 0.0f, ArchShape::BevelBox, PartKind::Stone, t.halfW + 0.08f, t.halfD + 0.08f, t.height - 0.12f, t.height + 0.04f, kerb);
            // The soil; the shrubs on it are drawn by the plaza's life (plaza_life_renderer.cpp).
            at(0.0f, 0.0f, ArchShape::BevelBox, PartKind::Foliage, t.halfW * 0.92f, t.halfD * 0.95f, t.height - 0.1f, t.height + 0.07f, {0.9f, 1.0f, 0.85f});
            break;
        case PlazaThingKind::Bench:
            for (float v : {-0.75f, 0.75f})
                at(0.0f, v * t.halfD, ArchShape::BevelBox, PartKind::Stone, t.halfW * 0.85f, 0.14f, -0.1f, t.height - 0.08f, kerb);
            at(0.0f, 0.0f, ArchShape::BevelBox, scifi ? PartKind::Metal : PartKind::Stone, t.halfW, t.halfD, t.height - 0.09f, t.height, seat);
            break;
        case PlazaThingKind::Lamp:
            if (alienPeople(site.people)) break;   // another people sets its own lights there (alienLights)
            m.add(ArchShape::BevelBox, PartKind::Stone, t.x, t.z, 0.22f, 0.22f, -0.2f, 0.5f, 0.0f, kerb);
            if (scifi) {
                m.add(ArchShape::Cylinder, PartKind::Metal, t.x, t.z, 0.09f, 0.09f, 0.4f, 6.2f, 0.0f, pole);
                m.add(ArchShape::BevelBox, PartKind::Metal, t.x, t.z, 0.16f, 0.16f, 6.1f, 6.5f, 0.0f, pole);
                m.add(ArchShape::Cylinder, PartKind::Lamp, t.x, t.z, 0.13f, 0.13f, 4.6f, 6.1f, 0.0f, {0.55f, 0.90f, 1.0f});
            } else if (medieval) {
                m.add(ArchShape::Cylinder, PartKind::Metal, t.x, t.z, 0.08f, 0.08f, 0.4f, 3.7f, 0.0f, pole);
                m.add(ArchShape::BevelBox, PartKind::Lamp, t.x, t.z, 0.22f, 0.22f, 3.7f, 4.25f, 0.0f, {1.0f, 0.66f, 0.30f});
                m.add(ArchShape::Cone, PartKind::Metal, t.x, t.z, 0.32f, 0.32f, 4.2f, 4.6f, 0.0f, pole);
            } else {
                m.add(ArchShape::Cylinder, PartKind::Metal, t.x, t.z, 0.1f, 0.1f, 0.4f, 4.4f, 0.0f, pole);
                m.add(ArchShape::BevelBox, PartKind::Metal, t.x, t.z, 0.7f, 0.06f, 4.3f, 4.42f, t.yaw, pole);
                for (float s : {-0.62f, 0.62f})
                    m.add(ArchShape::Cylinder, PartKind::Lamp, t.x + s * std::cos(t.yaw), t.z + s * std::sin(t.yaw), 0.17f, 0.17f, 3.9f, 4.35f, 0.0f,
                          {1.0f, 0.78f, 0.45f});
            }
            break;
        default:
            break;
        }
    }
}

}  // namespace

std::vector<ArchPart> cityParts(const Site& site, const model::SiteDressing* dressing) {
    std::vector<ArchPart> parts;
    if (!site.city) return parts;
    parts.reserve(site.buildings.size() * 40);
    const bool ruins = site.state == SettlementState::Ruins;
    for (size_t i = 0; i < site.buildings.size(); ++i) {
        if (dressing && dressing->of(i)) continue;
        const Building& b = site.buildings[i];
        Maker m(parts, int(i), float(b.seed % 4096) / 4096.0f);
        const bool near = std::hypot(b.x, b.z) < kNearM;
        const size_t first = parts.size();
        if (alienPeople(site.people)) alienBuildingParts(parts, site, b, int(i), ruins);
        else switch (site.era) {
        case CivilizationEra::Prehistoric: prehistoricBuilding(m, b, ruins); break;
        case CivilizationEra::Medieval: medievalBuilding(m, b, ruins); break;
        case CivilizationEra::Industrial: industrialBuilding(m, b, ruins); break;
        case CivilizationEra::SciFi:
        case CivilizationEra::None: sciFiBuilding(m, b, ruins, near); break;
        }
        if (b.yaw != 0.0f) {
            // A turned building: its parts, made as if it were not, turned about its centre.
            const float c = std::cos(b.yaw), sn = std::sin(b.yaw);
            for (size_t k = first; k < parts.size(); ++k) {
                ArchPart& p = parts[k];
                const float dx = p.x - b.x, dz = p.z - b.z;
                p.x = b.x + dx * c - dz * sn;
                p.z = b.z + dx * sn + dz * c;
                p.yaw += b.yaw;
            }
        }
    }
    if ((site.era == CivilizationEra::SciFi || site.era == CivilizationEra::None) && !ruins && !alienPeople(site.people)) sciFiSkybridges(parts, site, dressing);
    if (hasFormalPlaza(site)) plazaFurniture(parts, site, true);
    if (alienPeople(site.people)) alienLightParts(parts, site, alienLights(site));
    return parts;
}

}  // namespace wx
