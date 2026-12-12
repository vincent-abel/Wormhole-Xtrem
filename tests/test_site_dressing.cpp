// Checks of the cities drawn from models: without models nothing changes anywhere (parts and
// collisions); with a tower that fits the lots, some buildings take it, turned to the gate and within
// their lot, solid where the model is, without skybridges reaching them; twice the same.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

#include "model/site_dressing.h"
#include "model/turn.h"
#include "model_fakes.h"
#include "planet/city_parts.h"
#include "planet/collision.h"
#include "planet/site.h"

using namespace wx;
using namespace wx::model;

static int failures = 0;
#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #cond);        \
            ++failures;                                                          \
        }                                                                        \
    } while (0)

namespace {

Site metropolis(CivilizationEra era) {
    Planet p{};
    p.type = PlanetType::Terran;
    p.seed = 0x5EEDBEEFull;
    p.radiusKm = 6371.0;
    p.gravity = 1.0;
    p.atmosphere = p.gate = p.city = true;
    const CivilizationProfile civ = civilizationProfile(p, era, SettlementState::Metropolis);
    return generateSite(p, &civ);
}

bool sameParts(const std::vector<ArchPart>& a, const std::vector<ArchPart>& b) {
    if (a.size() != b.size()) return false;
    auto loft = [](const LoftSpec& p, const LoftSpec& q) {
        return p.kind == q.kind && p.exponent == q.exponent && p.taper == q.taper && p.bulge == q.bulge && p.twist == q.twist && p.loftBottom == q.loftBottom &&
               p.loftTop == q.loftTop && p.out == q.out;
    };
    for (size_t i = 0; i < a.size(); ++i) {
        const ArchPart &p = a[i], &q = b[i];
        if (p.shape != q.shape || p.kind != q.kind || p.x != q.x || p.z != q.z || p.halfW != q.halfW || p.halfD != q.halfD || p.bottom != q.bottom ||
            p.top != q.top || p.yaw != q.yaw || p.style != q.style || p.seed != q.seed || p.roof != q.roof || p.round != q.round || p.r != q.r || p.g != q.g ||
            p.b != q.b || p.building != q.building || p.shades != q.shades || !loft(p.loft, q.loft))
            return false;
    }
    return true;
}

bool sameCollision(const SiteCollision& a, const SiteCollision& b, double reach) {
    for (double x = -reach; x <= reach; x += 37.0)
        for (double z = -reach; z <= reach; z += 41.0) {
            if (a.floorUnder(x, z, 400.0) != b.floorUnder(x, z, 400.0) || a.highestWithin(x, z, 10.0) != b.highestWithin(x, z, 10.0)) return false;
            const dvec3 p = a.pushWalkerOut({x, 0.0, z}, 0.4), q = b.pushWalkerOut({x, 0.0, z}, 0.4);
            if (p.x != q.x || p.z != q.z) return false;
        }
    return true;
}

}  // namespace

int main() {
    // The turns, computed without the C library: the right ones, exact for quarters.
    for (int i = -2000; i <= 2000; ++i) {
        const float yaw = float(i) * 0.013f;
        double c = 0, s = 0;
        cosSin(yaw, c, s);
        CHECK(std::fabs(c - std::cos(double(yaw))) < 1e-14 && std::fabs(s - std::sin(double(yaw))) < 1e-14);
        cosSin(float(i) * 1.57079632679f, c, s);
        static const double quarters[4][2] = {{1, 0}, {0, 1}, {-1, 0}, {0, -1}};
        if (std::abs(i) < 20) CHECK(c == quarters[((i % 4) + 4) % 4][0] && s == quarters[((i % 4) + 4) % 4][1]);
    }

    const Site site = metropolis(CivilizationEra::SciFi);
    CHECK(site.buildings.size() > 100);
    const std::vector<ArchPart> plain = cityParts(site);

    // No models: everything as it was.
    {
        const ModelCatalog none;
        const SiteDressing empty = dressSite(site, none);
        CHECK(empty.empty() && empty.byBuilding.empty());
        CHECK(sameParts(plain, cityParts(site, &empty)));
        CHECK(sameParts(plain, cityParts(site, nullptr)));
        CHECK(sameCollision(SiteCollision(site, true), SiteCollision(site, true, &empty), site.cityRadius));
    }
    // Models, but none for this era, or none that fits a lot.
    {
        const Site medieval = metropolis(CivilizationEra::Medieval);
        CHECK(!medieval.buildings.empty());
        const Building& lot = medieval.buildings[medieval.buildings.size() / 2];
        fake::FileMaker m;
        fake::addTower(m, "medieval_house", std::min(lot.halfW, lot.halfD), lot.height, std::min(lot.halfW, lot.halfD));
        fake::addTower(m, "scifi_lamp", 0.2f, 4, 0.2f);
        fake::addTower(m, "scifi_wall", 30, 1, 0.5f);
        const ModelCatalog cat = fake::catalogue({{"m.glb", m.f}});
        CHECK(cat.prefab("city:medieval_house") && cat.prefab("city:scifi_lamp") && cat.prefab("city:scifi_wall"));
        const SiteDressing d = dressSite(site, cat);
        // And why not: too small for the lots, too low for them.
        for (size_t i = 0; i < site.buildings.size(); ++i) {
            DressedBuilding q;
            CHECK(fitOnLot(site, i, cat, cat.prefabIndex("city:scifi_lamp"), q) == LotFit::Scale && q.scale > 1.25f);
        }
        CHECK(d.empty() && sameParts(plain, cityParts(site, &d)));
        CHECK(!dressSite(medieval, cat).empty());
        Site ruins = site;
        ruins.state = SettlementState::Ruins;
        CHECK(dressSite(ruins, cat).empty());
    }
    // On the square of a medieval village stands a long church, which takes the tallest model that fits
    // it, however rare; the houses round it choose as ever.
    {
        Planet p{};
        p.type = PlanetType::Terran;
        p.radiusKm = 6371.0;
        p.atmosphere = p.city = true;
        int churches = 0, tallest = 0;
        for (uint64_t seed = 1; seed <= 20; ++seed) {
            p.seed = seed * 7919;
            SiteShape shape;
            shape.seed = seed;
            const CivilizationProfile civ = civilizationProfile(p, CivilizationEra::Medieval, SettlementState::Outpost);
            const Site village = generateSite(p, &civ, &shape);
            for (size_t i = 0; i < village.buildings.size(); ++i) {
                const Building& lot = village.buildings[i];
                if (lot.style != 3) continue;
                ++churches;
                CHECK(lot.halfD > lot.halfW * 1.4f);
                fake::FileMaker c;
                fake::addTower(c, "medieval_hall", lot.halfW * 0.95f, lot.height, lot.halfD * 0.95f);
                fake::addTower(c, "medieval_spire", lot.halfW * 0.95f, lot.height * 1.2f, lot.halfD * 0.95f);
                const ModelCatalog pair = fake::catalogue({{"c.glb", c.f}}, {
                    "wxprefab 1\nprefab city:medieval_hall\n  use city medieval\n  share 1000\n  weight 9\n  scale 0.8 1.25\n  height 0.5 2\n  part medieval_hall\nend\n",
                    "wxprefab 1\nprefab city:medieval_spire\n  use city medieval\n  share 1000\n  weight 1\n  scale 0.8 1.25\n  height 0.5 2\n  part medieval_spire\nend\n"});
                const SiteDressing d = dressSite(village, pair);
                const int at = d.empty() ? -1 : d.byBuilding[i];
                tallest += at >= 0 && pair.prefabs[size_t(d.dressed[size_t(at)].prefab)].name == "city:medieval_spire";
            }
        }
        std::printf("%d churches, %d with the spire\n", churches, tallest);
        CHECK(churches > 5 && tallest == churches);
    }
    // A tower 30 x 60 x 24 m: wider than deep, to see its turn.
    fake::FileMaker m;
    const int root = m.node("scifi_tower", -1, 0, 0, 0, m.boxMesh(15, 30, 12, 30));
    m.node("sock_pad", root, 0, 60, 0);
    const std::string prefab = "wxprefab 1\nprefab city:scifi_tower\n  use city scifi\n  share 1000\n  scale 0.6 1.4\n  height 0.5 2\n  part scifi_tower\nend\n";
    const ModelCatalog cat = fake::catalogue({{"t.glb", m.f}}, {prefab});
    CHECK(cat.warnings.empty());
    const SiteDressing d = dressSite(site, cat);
    CHECK(d.dressed.size() > 20 && d.byBuilding.size() == site.buildings.size());
    size_t referenced = 0;
    for (size_t i = 0; i < site.buildings.size(); ++i) {
        const DressedBuilding* q = d.of(i);
        if (!q) continue;
        ++referenced;
        const Building& b = site.buildings[i];
        CHECK(q->building == int(i) && q->x == b.x && q->z == b.z);
        CHECK(q->scale >= 0.6f && q->scale <= 1.4f);
        CHECK(std::fabs(q->top - 60.0f * q->scale) < 1e-3f && q->top >= 0.5f * b.height && q->top <= 2.0f * b.height);
        // Facing the gate: the front (+z of the model) points along the longer of the two axes to it.
        static const int dirs[4][2] = {{0, 1}, {1, 0}, {0, -1}, {-1, 0}};
        const int* dir = dirs[q->quarterTurns];
        const float toGate = float(dir[0]) * -b.x + float(dir[1]) * -b.z;
        CHECK(toGate >= std::max(std::fabs(b.x), std::fabs(b.z)) - 1e-3f);
        CHECK(q->solids.size() == 8);
        for (const Box& s : q->solids) {
            CHECK(std::fabs(s.cx - b.x) + s.halfW <= b.halfW + 0.501f && std::fabs(s.cz - b.z) + s.halfD <= b.halfD + 0.501f);
            const bool turned = q->quarterTurns & 1;
            CHECK(std::fabs((turned ? s.halfD : s.halfW) - 15.0f * q->scale) < 0.11f && std::fabs((turned ? s.halfW : s.halfD) - 12.0f * q->scale) < 0.11f);
        }
    }
    CHECK(referenced == d.dressed.size());
    // Solid where the model stands: a walker at its centre is moved out, its roof carries him, and the
    // ground just outside the lot is free of it.
    const SiteCollision solid(site, false, &d);
    for (size_t k = 0; k < std::min<size_t>(10, d.dressed.size()); ++k) {
        const DressedBuilding& q = d.dressed[k];
        const dvec3 out = solid.pushWalkerOut({double(q.x), 0.0, double(q.z)}, 0.4);
        const Box& s = q.solids.front();
        CHECK(std::fabs(out.x - s.cx) >= s.halfW + 0.39 || std::fabs(out.z - s.cz) >= s.halfD + 0.39);
        CHECK(std::fabs(solid.floorUnder(q.x, q.z, 500.0) - q.top) < 1e-3);
        CHECK(solid.floorUnder(q.x, q.z, 0.0) == gatePlatformHeightM(q.x, q.z));
    }
    // Raised boxes keep their bottom in a city, scaled and turned: from a .wxprefab file, from col_ objects, and
    // worked out from the triangles. Three times a gate of two legs 10 m wide and a deck from 20 m up.
    {
        fake::FileMaker bare, boxed;
        for (fake::FileMaker* f : {&bare, &boxed}) {
            const int gate = f->node("scifi_gate", -1, 0, 0, 0, f->boxMesh(15, 5, 12, 25));
            f->node("left", gate, -10, 0, 0, f->boxMesh(5, 10, 12, 10));
            f->node("right", gate, 10, 0, 0, f->boxMesh(5, 10, 12, 10));
            if (f != &boxed) continue;
            f->node("col_deck", gate, 0, 25, 0, f->boxMesh(15, 5, 12));
            f->node("col_left", gate, -10, 10, 0, f->boxMesh(5, 10, 12));
            f->node("col_right", gate, 10, 10, 0, f->boxMesh(5, 10, 12));
        }
        const std::string head = "wxprefab 1\nprefab city:scifi_gate\n use city scifi\n share 1000\n scale 0.6 1.4\n height 0.1 9\n part scifi_gate\n";
        const ModelCatalog kinds[3] = {fake::catalogue({{"g.glb", bare.f}}, {head + " collide 0 0 20 30 15 12\n collide -10 0 0 20 5 12\n collide 10 0 0 20 5 12\nend\n"}),
                                       fake::catalogue({{"g.glb", boxed.f}}, {head + "end\n"}), fake::catalogue({{"g.glb", bare.f}}, {head + "end\n"})};
        for (const ModelCatalog& kind : kinds) {
            const SiteDressing gates = dressSite(site, kind);
            CHECK(gates.dressed.size() > 20);
            const SiteCollision city(site, false, &gates);
            for (const DressedBuilding& q : gates.dressed) {
                // Through the middle, from front to back, then into a leg and onto the deck.
                for (float z = -11; z <= 11; z += 1) {
                    const float p[3] = {0, 0, z};
                    float at[3];
                    dressedPoint(q, p, at);
                    const dvec3 in(at[0], 0.0, at[2]), out = city.pushWalkerOut(in, 0.4);
                    CHECK(out.x == in.x && out.z == in.z);
                    dvec3 ball(at[0], 8.0 * q.scale, at[2]);
                    CHECK(!city.pushBallOut(ball, 2.0));
                }
                const float leg[3] = {10, 0, 0};
                float at[3];
                dressedPoint(q, leg, at);
                const dvec3 out = city.pushWalkerOut({at[0], 0.0, at[2]}, 0.4);
                CHECK(out.x != at[0] || out.z != at[2]);
                CHECK(std::fabs(city.floorUnder(q.x, q.z, 500.0) - 30.0 * q.scale) < 1e-3);
                dvec3 below(q.x, 19.0 * q.scale, q.z), normal;
                CHECK(city.pushBallOut(below, 2.0, &normal) && normal.y == -1.0);
            }
        }
    }
    // The procedural parts of those buildings are gone, and the skybridges that reached them.
    const std::vector<ArchPart> dressedParts = cityParts(site, &d);
    for (const ArchPart& p : dressedParts) CHECK(p.building < 0 || !d.of(size_t(p.building)));
    size_t bridgesBefore = 0, bridgesAfter = 0;
    for (const ArchPart& p : plain) bridgesBefore += p.building < 0 && p.kind == ::wx::PartKind::Glass;
    for (const ArchPart& p : dressedParts) bridgesAfter += p.building < 0 && p.kind == ::wx::PartKind::Glass;
    CHECK(bridgesAfter <= bridgesBefore);
    // Twice the same.
    const SiteDressing again = dressSite(site, cat);
    CHECK(again.byBuilding == d.byBuilding && again.dressed.size() == d.dressed.size());
    for (size_t k = 0; k < d.dressed.size(); ++k)
        CHECK(again.dressed[k].scale == d.dressed[k].scale && again.dressed[k].choice.seed == d.dressed[k].choice.seed);
    // With the default share, about a quarter of the lots that could take it do.
    fake::FileMaker plainTower;
    plainTower.node("scifi_tower", -1, 0, 0, 0, plainTower.boxMesh(15, 30, 12, 30));
    const ModelCatalog quarter = fake::catalogue({{"t.glb", plainTower.f}});
    const size_t some = dressSite(site, quarter).dressed.size();
    const size_t most = dressSite(site, fake::catalogue({{"t.glb", plainTower.f}}, {"wxprefab 1\nprefab city:scifi_tower\n use city scifi\n share 1000\n part scifi_tower\nend\n"})).dressed.size();
    std::printf("%zu buildings, %zu lots fit the tower, %zu take it with the default share\n", site.buildings.size(), most, some);
    CHECK(most > 30 && some > most / 8 && some < most / 2);
    if (failures) {
        std::printf("%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("all site dressing tests passed\n");
    return 0;
}
