#include "model/site_dressing.h"

#include <algorithm>
#include <cmath>

#include "core/hash.h"

namespace wx::model {

namespace {

constexpr float kQuarter[4][2] = {{1, 0}, {0, 1}, {-1, 0}, {0, -1}};   // cos, sin of q quarter turns
constexpr float kFootprintSlackM = 0.5f;

// What every draw about a building starts from.
uint64_t lotKey(const Building& b) { return hashCombine(0x4D4F444Cull /* "MODL" */, uint64_t(b.seed)); }

// The quarter turns that put the front towards the gate (at the origin).
uint8_t facingGate(const Building& b) {
    const float dx = -b.x, dz = -b.z;
    if (std::fabs(dz) >= std::fabs(dx)) return dz < 0 ? 2 : 0;
    return dx > 0 ? 1 : 3;
}

}  // namespace

void dressedPoint(const DressedBuilding& d, const float p[3], float out[3]) {
    const float c = kQuarter[d.quarterTurns & 3][0], s = kQuarter[d.quarterTurns & 3][1];
    const float x = p[0] * d.scale, y = p[1] * d.scale, z = p[2] * d.scale;
    float dx = c * x + s * z, dz = -s * x + c * z;
    if (d.yaw != 0.0f) {
        const float cy = std::cos(d.yaw), sy = std::sin(d.yaw), rx = dx * cy - dz * sy;
        dz = dx * sy + dz * cy;
        dx = rx;
    }
    out[0] = d.x + dx;
    out[1] = y;
    out[2] = d.z + dz;
}

void placeDressed(DressedBuilding& d) {
    d.solids.clear();
    const bool odd = (d.quarterTurns & 1) != 0;
    for (const Box& b : d.composed.solids) {
        float c[3];
        const float p[3] = {b.cx, 0.0f, b.cz};
        dressedPoint(d, p, c);
        Box q;
        q.cx = c[0];
        q.cz = c[2];
        q.halfW = (odd ? b.halfD : b.halfW) * d.scale;
        q.halfD = (odd ? b.halfW : b.halfD) * d.scale;
        q.bottom = b.bottom * d.scale;
        q.top = b.top * d.scale;
        q.yaw = d.yaw;
        d.solids.push_back(q);
    }
    d.top = d.composed.hi[1] * d.scale;
}

LotFit fitOnLot(const Site& site, size_t building, const ModelCatalog& cat, int prefab, DressedBuilding& d) {
    const Building& b = site.buildings[building];
    const Prefab& P = cat.prefabs[size_t(prefab)];
    d = DressedBuilding();
    d.building = int(building);
    d.prefab = prefab;
    d.choice = chooseInstance(P, cat, hashCombine(lotKey(b), nameHash(P.name)));
    if (!composePrefab(P, cat, d.choice, d.composed) || d.composed.placed.empty()) return LotFit::Nothing;
    // A turned house (of a village's lanes) faces its lane, which is along its own +z.
    d.quarterTurns = P.facingGate ? (b.yaw != 0.0f ? 0 : facingGate(b)) : 2;
    d.x = b.x;
    d.z = b.z;
    const Composed& c = d.composed;
    float hx = std::max(std::fabs(c.lo[0]), std::fabs(c.hi[0]));
    float hz = std::max(std::fabs(c.lo[2]), std::fabs(c.hi[2]));
    if (d.quarterTurns & 1) std::swap(hx, hz);
    if (!(hx > 0.0f) || !(hz > 0.0f) || !(c.hi[1] > 0.0f)) return LotFit::Nothing;
    d.scale = P.fitFootprint ? std::min(b.halfW / hx, b.halfD / hz) * d.choice.extraScale : d.choice.extraScale;
    if (d.scale < P.scaleMin || d.scale > P.scaleMax) return LotFit::Scale;
    const float h = c.hi[1] * d.scale;
    if (h < P.hRelMin * b.height || h > P.hRelMax * b.height || h < P.hAbsMin || h > P.hAbsMax) return LotFit::Height;
    placeDressed(d);
    for (const Box& s : d.solids)
        if (s.cx - s.halfW < b.x - (b.halfW + kFootprintSlackM) || s.cx + s.halfW > b.x + (b.halfW + kFootprintSlackM) ||
            s.cz - s.halfD < b.z - (b.halfD + kFootprintSlackM) || s.cz + s.halfD > b.z + (b.halfD + kFootprintSlackM))
            return LotFit::Outside;
    if (b.yaw != 0.0f) {
        // Fitted as if the building were not turned, then turned with it.
        d.yaw = b.yaw;
        placeDressed(d);
    }
    return LotFit::Fits;
}

SiteDressing dressSite(const Site& site, const ModelCatalog& cat) {
    SiteDressing out;
    // The models are of human buildings: another people builds its own (alien_parts.h).
    if (!site.city || site.state == SettlementState::Ruins || site.era == CivilizationEra::None || alienPeople(site.people) || cat.empty()) return out;
    const uint8_t eraBit = uint8_t(1u << unsigned(site.era));
    std::vector<int> cityPrefabs;
    for (size_t i = 0; i < cat.prefabs.size(); ++i)
        if (cat.prefabs[i].use == Use::City && (cat.prefabs[i].eraMask & eraBit)) cityPrefabs.push_back(int(i));
    if (cityPrefabs.empty()) return out;
    out.byBuilding.assign(site.buildings.size(), -1);
    for (size_t bi = 0; bi < site.buildings.size(); ++bi) {
        const Building& lot = site.buildings[bi];
        const uint64_t K = lotKey(lot);
        // The church or the castle on the square of an old place is what one knows it by from afar: it
        // takes the tallest model that fits, not any house.
        const bool landmark = site.era == CivilizationEra::Medieval && !site.lanes.empty() && lot.style >= 2;
        bool found = false;
        uint64_t bestKey = 0;
        DressedBuilding best;
        for (int pi : cityPrefabs) {
            const Prefab& P = cat.prefabs[size_t(pi)];
            DressedBuilding d;
            if (fitOnLot(site, bi, cat, pi, d) != LotFit::Fits) continue;
            if (landmark) {
                if (!found || d.top > best.top) best = d;
                found = true;
                continue;
            }
            // Weighted rendezvous among the eligible prefabs (taken in name order: ties to the first).
            for (uint8_t k = 0; k < std::max<uint8_t>(P.weight, 1); ++k) {
                const uint64_t key = hashCombine(K, nameHash(P.name), uint64_t(k));
                if (!found || key > bestKey) {
                    found = true;
                    bestKey = key;
                    best = d;
                }
            }
        }
        if (!found) continue;
        const Prefab& winner = cat.prefabs[size_t(best.prefab)];
        if (hashCombine(K, nameHash(winner.name), 0x5348415245ull /* "SHARE" */) % 1000 >= winner.sharePermille) continue;
        out.byBuilding[bi] = int(out.dressed.size());
        out.dressed.push_back(std::move(best));
    }
    if (out.dressed.empty()) out.byBuilding.clear();
    return out;
}

}  // namespace wx::model
