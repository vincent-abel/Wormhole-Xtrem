// The species of the plants by climate, the colours of the worlds, the meshes of the plants and the
// animals, and the animals themselves: the same for the same seed, kept off the water, and running from
// what comes close.
#include <chrono>
#include <cmath>
#include <cstdio>
#include <vector>

#include "planet/fauna.h"
#include "planet/flora.h"
#include "planet/sward.h"
#include "planet/terrain.h"
#include "render/wild_life_meshes.h"

using namespace wx;

static int failures = 0;
#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);          \
            ++failures;                                                          \
        }                                                                        \
    } while (0)

namespace {

// How often each species comes out of many rolls at a place.
std::vector<int> census(const FloraLook& look, FloraSize size, const FloraPlace& place) {
    std::vector<int> n(kSpeciesCount, 0);
    for (int i = 0; i < 1000; ++i) ++n[int(pickSpecies(look, size, place, (i + 0.5) / 1000.0))];
    return n;
}

// A world of that kind whose plants are usual (strange: of its own).
uint64_t seedOf(PlanetType type, bool strange) {
    for (uint64_t s = 1;; ++s)
        if ((floraLook(s, type).alien > 0) == strange) return s;
}

}  // namespace

int main() {
    const FloraLook usual = floraLook(seedOf(PlanetType::Terran, false), PlanetType::Terran);
    CHECK(usual.alien == 0);
    // Lowland plains: broad-leaved trees, a few conifers, grass and flowers; no strange species.
    FloraPlace plain;
    plain.heightKm = 0.2;
    plain.aboveWaterM = 200;
    plain.latitude = 0.3;
    plain.patch = 0.8;
    std::vector<int> n = census(usual, FloraSize::Tree, plain);
    CHECK(n[int(Species::Broadleaf)] > 600);
    CHECK(n[int(Species::Conifer)] < 200);
    n = census(usual, FloraSize::Cover, plain);
    CHECK(n[int(Species::Flowers)] > 100 && n[int(Species::Grass)] > 100);
    for (int s = 0; s < kSpeciesCount; ++s)
        if (speciesAlien(Species(s))) CHECK(n[s] == 0);
    // High up a mountain or near a pole: conifers.
    FloraPlace high = plain;
    high.heightKm = 2.0;
    n = census(usual, FloraSize::Tree, high);
    CHECK(n[int(Species::Conifer)] > 900);
    FloraPlace polar = plain;
    polar.latitude = 0.8;
    CHECK(census(usual, FloraSize::Tree, polar)[int(Species::Conifer)] > 900);
    // A warm sea shore: palms.
    FloraPlace shore = plain;
    shore.latitude = 0.1;
    shore.heightKm = 0.01;
    shore.aboveWaterM = 8;
    CHECK(census(usual, FloraSize::Tree, shore)[int(Species::Palm)] > 700);
    // By fresh water, its feet nearly in it: reeds.
    FloraPlace bank = plain;
    bank.fresh = true;
    bank.aboveWaterM = 0.5;
    CHECK(census(usual, FloraSize::Cover, bank)[int(Species::Reeds)] == 1000);
    // A desert: cacti and the trees of dry ground, succulents and dry grass; palms at an oasis.
    const FloraLook sand = floraLook(seedOf(PlanetType::Desert, false), PlanetType::Desert);
    FloraPlace desert = plain;
    desert.type = PlanetType::Desert;
    desert.dry = 0.8;
    n = census(sand, FloraSize::Tree, desert);
    CHECK(n[int(Species::Cactus)] > 400 && n[int(Species::Cactus)] + n[int(Species::AridTree)] == 1000);
    n = census(sand, FloraSize::Cover, desert);
    CHECK(n[int(Species::DryGrass)] + n[int(Species::Succulent)] == 1000);
    CHECK(census(sand, FloraSize::Small, desert)[int(Species::Shrub)] == 0);
    FloraPlace oasis = desert;
    oasis.fresh = true;
    oasis.aboveWaterM = 4;
    CHECK(census(sand, FloraSize::Tree, oasis)[int(Species::Palm)] == 1000);
    // A strange world: most of its trees are of its own species, and its colours are its own.
    const FloraLook strange = floraLook(seedOf(PlanetType::Terran, true), PlanetType::Terran);
    n = census(strange, FloraSize::Tree, plain);
    int alien = 0;
    for (int s = 0; s < kSpeciesCount; ++s)
        if (speciesAlien(Species(s))) alien += n[s];
    CHECK(alien > 500 && alien < 1000);
    // The same seed, the same look; two worlds, two looks.
    const FloraLook again = floraLook(seedOf(PlanetType::Terran, false), PlanetType::Terran);
    CHECK(again.leaf[0] == usual.leaf[0] && again.bloom[1][2] == usual.bloom[1][2]);
    CHECK(floraLook(12345, PlanetType::Terran).leaf[1] != floraLook(54321, PlanetType::Terran).leaf[1]);

    // Every species built from code and every animal has a mesh at both levels of detail, the coarse
    // one lighter.
    for (int s = 0; s < kSpeciesCount; ++s) {
        if (speciesFromFiles(Species(s))) continue;
        float r0 = 0, r1 = 0;
        const size_t a = plantMesh(Species(s), 0, r0).size(), b = plantMesh(Species(s), 1, r1).size();
        CHECK(a > 0 && b > 0 && b <= a && a % 3 == 0);
        CHECK(r0 > 0.2f && r0 < 2.5f);
        // The trees of the far forest have a far mesh of their own, a few dozen triangles; the other
        // plants give their coarse one.
        float r2 = 0;
        const size_t c = plantMesh(Species(s), 2, r2).size();
        if (plantHasFarMesh(Species(s))) CHECK(c > 0 && c % 3 == 0 && c * 2 <= b && c / 3 <= 120 && r2 > 0.5f * r1);
        else CHECK(c == b);
    }
    for (int k = 0; k < kCreatureCount; ++k) {
        float r0 = 0, r1 = 0;
        const size_t a = animalMesh(Creature(k), 0, r0).size(), b = animalMesh(Creature(k), 1, r1).size();
        CHECK(a > 0 && b > 0 && b < a);
    }

    // The kinds of animals by place.
    FaunaPlace meadow;
    CHECK(herdKind(meadow, 0.5) == Creature::Grazer);
    FaunaPlace dry = meadow;
    dry.dry = 0.8;
    CHECK(herdKind(dry, 0.5) == Creature::Strider);
    FaunaPlace wet = meadow;
    wet.waterDepthM = 3;
    CHECK(herdKind(wet, 0.5) == Creature::Count);
    FaunaPlace airless = meadow;
    airless.atmosphere = false;
    CHECK(herdKind(airless, 0.5) == Creature::Count && flockKind(airless, 0.5) == Creature::Count);
    FaunaPlace odd = meadow;
    odd.strange = true;
    CHECK(herdKind(odd, 0.1) == Creature::Crawler && flockKind(odd, 0.1) == Creature::Floater);
    FaunaPlace ice = meadow;
    ice.type = PlanetType::Ice;
    CHECK(herdKind(ice, 0.5) == Creature::Count);

    // The animals of a green world: the same twice over, none of the walkers in the water, birds aloft,
    // fish under the surface.
    Planet p;
    p.type = PlanetType::Terran;
    p.radiusKm = 3000;
    p.seed = seedOf(PlanetType::Terran, false);
    p.atmosphere = true;
    const Terrain t(p);
    dvec3 here = normalize(dvec3(0.31, 0.22, 0.9));
    // Somewhere with a herd near.
    for (int k = 0; k < 40; ++k) {
        Fauna a(t, p.seed);
        a.update(here * (t.radiusKm() + t.surfaceHeight(here)), 0.0, 0.0, {}, 100000);
        bool herd = false;
        for (const Animal& an : a.animals()) herd = herd || an.kind == Creature::Grazer || an.kind == Creature::Strider;
        if (herd) break;
        here = normalize(here + dvec3(0.013 * std::sin(k * 1.7), 0.011 * std::cos(k * 2.3), 0.012));
    }
    const dvec3 camera = here * (t.radiusKm() + t.surfaceHeight(here));
    Fauna a(t, p.seed), b(t, p.seed);
    for (int step = 0; step < 120; ++step) {
        a.update(camera, step / 30.0, 1.0 / 30.0, {});
        b.update(camera, step / 30.0, 1.0 / 30.0, {});
    }
    CHECK(!a.animals().empty());
    CHECK(a.animals().size() == b.animals().size());
    bool same = true, herd = false;
    for (size_t i = 0; i < a.animals().size() && i < b.animals().size(); ++i) {
        const Animal& x = a.animals()[i];
        same = same && x.kind == b.animals()[i].kind && length(x.posKm - b.animals()[i].posKm) < 1e-9;
        double water;
        const double ground = t.rawHeight(x.up, kMaxOctaves, water);
        const double above = (length(x.posKm) - t.radiusKm() - ground) * 1000.0;
        if (x.kind == Creature::Grazer || x.kind == Creature::Strider) {
            herd = true;
            CHECK(ground > water);
            CHECK(std::fabs(above) < 1.0);
            if (std::fabs(above) >= 1.0) std::printf("  walker %.2f m off the ground\n", above);
            // Near the eye a walker stands on the ground itself, wherever it has walked to.
            if (length(x.posKm - camera) * 1000.0 < 200.0) {
                CHECK(above > -0.02 && above < 0.4);
                if (above <= -0.02 || above >= 0.4) std::printf("  near walker %.2f m off the ground\n", above);
            }
        }
        if (x.kind == Creature::Bird) CHECK(above > 5.0);
        if (x.kind == Creature::Fish) {
            CHECK(length(x.posKm) < t.radiusKm() + water && x.belowM > 0.04f);
            // A fish that shows swims over water deep enough to hold it, and above the bed.
            if (x.shown > 0.5f) CHECK((water - ground) * 1000.0 > 0.8 && length(x.posKm) > t.radiusKm() + ground);
        }
    }
    CHECK(same);
    CHECK(herd);
    // A walker comes up to the herd: it runs away from him.
    const Animal* grazer = nullptr;
    for (const Animal& an : a.animals())
        if (an.kind == Creature::Grazer || an.kind == Creature::Strider) grazer = &an;
    if (grazer) {
        const dvec3 walker = grazer->posKm + normalize(cross(grazer->up, dvec3(0, 1, 0))) * 0.012;
        const dvec3 start = grazer->posKm;
        const float seed = grazer->seed;
        for (int step = 120; step < 240; ++step) a.update(camera, step / 30.0, 1.0 / 30.0, {{walker, 32.0}});
        for (const Animal& an : a.animals())
            if (an.seed == seed) {
                CHECK(length(an.posKm - walker) > length(start - walker) + 0.012);
                CHECK(an.alarm > 0.5f);
            }
    }
    // The sward: dense round the walker on a green world, never on steep ground nor where the ground is
    // drawn as rock, sand or snow, nor in the water; none on a desert.
    {
        const auto start = std::chrono::steady_clock::now();
        Sward sward(t, p.seed);
        int rounds = 0;
        while (!sward.update(here, 16)) ++rounds;
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        std::printf("  sward: %zu tufts in %d rounds, %.0f ms\n", sward.tufts(), rounds + 1, ms);
        int steep = 0, wrong = 0, wet = 0;
        sward.visit([&](const SwardTuft& tuft) {
            const dvec3 dir = normalize(tuft.posKm);
            if (1.0 - dot(tuft.normal, dir) > 0.6) ++steep;
            double water;
            const double h = t.rawHeight(dir, kMaxOctaves, water);
            if (h < water) ++wet;
            const Terrain::Cover c = t.cover(dir, h);
            if (Sward::mainGround(t, p.seed, dir, h, water, 0.0, c.dry, c.bare) < 0.2) ++wrong;
            CHECK(tuft.heightM > 0.0f && tuft.heightM < 0.6f);
        });
        CHECK(steep == 0 && wrong == 0 && wet == 0);
        CHECK(sward.tufts() > 300);
        Planet dune = p;
        dune.type = PlanetType::Desert;
        const Terrain td(dune);
        Sward sand(td, dune.seed);
        sand.update(here, 1000);
        CHECK(!sand.grows() && sand.tufts() == 0);
        // Rock and sand are not grass.
        CHECK(Sward::mainGround(t, p.seed, here, 0.3, 0.0, 0.9, 0.0, 0.0) < 0.05);
        CHECK(Sward::mainGround(t, p.seed, here, 0.3, 0.0, 0.0, 0.0, 1.0) < 0.05);
        CHECK(Sward::mainGround(t, p.seed, here, 0.3, 0.0, 0.0, 1.0, 0.0) < 0.05);
    }

    // Nothing lives on a world without air.
    Planet bare = p;
    bare.type = PlanetType::Barren;
    bare.atmosphere = false;
    const Terrain tb(bare);
    Fauna none(tb, bare.seed, false);
    none.update(camera, 0.0, 0.0, {}, 100000);
    CHECK(none.animals().empty());

    if (failures == 0) std::printf("flora_fauna: all checks passed\n");
    return failures == 0 ? 0 : 1;
}
