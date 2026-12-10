// Checks of the deterministic choices: the same whatever the order the files came in, the same after
// unrelated additions, moved only where a new variant wins; fixed seeds give the outcomes written here
// (a change of the hash or of the rules would change every city, and every ghost); and a ghost and its
// placed structure look alike.
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "model/build_dress.h"
#include "model/choose.h"
#include "model/compose.h"
#include "model_fakes.h"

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

const char* const kPrefabs =
    "wxprefab 1\n"
    "prefab block\n  fit none\n  scale 0.9 1.1\n  mirror x\n  tint #ff0000 #00ff00 #0000ff\n"
    "  part hut at 0 0 0\n  part tree at 5 0 0 optional 400\n  part lamp at -5 0 0 group light\n  part torch at -5 0 0 group light weight 3\nend\n"
    "prefab tower-a\n  use build 7\n  part hut\nend\nprefab tower-b\n  use build 7\n  weight 2\n  part hut\nend\n";

std::vector<std::pair<std::string, GltfFile>> files(bool shuffled, bool extra) {
    std::vector<std::pair<std::string, GltfFile>> out;
    auto add = [&](const std::string& file, std::initializer_list<const char*> names) {
        fake::FileMaker m;
        float x = 0;
        for (const char* n : names) {
            const int root = m.node(n, -1, x, 0, 0, m.boxMesh(1, 1, 1, 1));
            m.node("opt_antenna_p30", root, 0, 2, 0, m.boxMesh(0.1f, 0.5f, 0.1f, 0.5f));
            m.node("one_roof_flat", root, 0, 2, 0, m.boxMesh(1, 0.1f, 1, 0.1f));
            m.node("one_roof_dome_w2", root, 0, 2, 0, m.boxMesh(1, 0.5f, 1, 0.5f));
            x += 10;
        }
        out.emplace_back(file, m.f);
    };
    if (shuffled) {
        add("z.glb", {"torch", "lamp"});
        add("y.glb", {"hut-c", "tree", "hut-a"});
        add("x.glb", {"hut-b"});
    } else {
        add("a.glb", {"hut-a", "hut-b", "hut-c"});
        add("b.glb", {"tree", "lamp", "torch"});
    }
    if (extra) add("extra.glb", {"shed", "scifi_house"});
    return out;
}

// What an instance is, as text: the variant of each reference, the kept parts, the scale and the tint.
std::string outcome(const ModelCatalog& cat, uint64_t seed) {
    const Prefab& p = *cat.prefab("block");
    const Choice c = chooseInstance(p, cat, seed);
    Composed composed;
    CHECK(composePrefab(p, cat, c, composed));
    std::string s;
    for (int m : c.refModel) s += (m < 0 ? std::string("-") : cat.models[size_t(m)].name) + " ";
    for (const Placed& placed : composed.placed) {
        s += "[";
        for (int part : placed.parts) s += cat.models[size_t(placed.model)].parts[size_t(part)].name + ",";
        s += "]";
    }
    char buf[64];
    std::snprintf(buf, sizeof buf, " x%.4f %s #%08x", double(c.extraScale), c.mirror ? "mirror" : "plain", c.tint);
    return s + buf;
}

constexpr uint64_t kSeeds[8] = {0, 1, 2, 3, 42, 1234567, 0xDEADBEEFull, 0xFFFFFFFFFFFFFFFFull};
const char* const kGolden[8] = {
    "hut-a tree - torch [hut-a,antenna,dome,][tree,dome,][torch,antenna,dome,] x1.0188 plain #ff0000ff",
    "hut-b tree lamp - [hut-b,dome,][tree,dome,][lamp,antenna,dome,] x0.9391 mirror #ff0000ff",
    "hut-a - - torch [hut-a,dome,][torch,antenna,flat,] x0.9176 plain #0000ffff",
    "hut-c tree - torch [hut-c,antenna,flat,][tree,dome,][torch,dome,] x1.0191 plain #ff0000ff",
    "hut-c tree - torch [hut-c,dome,][tree,flat,][torch,antenna,flat,] x1.0233 mirror #0000ffff",
    "hut-c tree - torch [hut-c,dome,][tree,dome,][torch,dome,] x0.9133 plain #ff0000ff",
    "hut-c tree - torch [hut-c,dome,][tree,dome,][torch,flat,] x1.0178 mirror #0000ffff",
    "hut-c tree - torch [hut-c,antenna,dome,][tree,flat,][torch,antenna,flat,] x1.0039 plain #0000ffff",
};

// Prefabs inside prefabs: each place makes its own choices, and an optional or one-of prefab comes or
// goes as a whole, with its boxes and its sockets.
void nestedPrefabs() {
    fake::FileMaker m;
    float x = 0;
    for (const char* n : {"house", "wing", "flat", "dome"}) fake::addTower(m, n, 2, 6, 2, x += 10);
    const ModelCatalog cat = fake::catalogue(
        {{"n.glb", m.f}},
        {"wxprefab 1\n"
         "prefab cottage\n part house\n part flat at 0 6 0 group roof\n part dome at 0 6 0 group roof\nend\n"
         "prefab street\n part pf_cottage at -10 0 0\n part pf_cottage at 10 0 0\nend\n"
         "prefab manor\n part house\n part wing at 5 0 0\n part wing at -5 0 0\n collide 0 0 0 9 8 3\n socket door 0 0 3\nend\n"
         "prefab estate\n part wing at 30 0 0\n part pf_manor at 0 0 10 yaw 90 optional 500\nend\n"
         "prefab choice\n part pf_manor group g\n part house group g\nend\n"
         "prefab county\n part pf_estate at 100 0 0 optional 500\n part house\nend\n"
         "prefab walled\n part pf_manor\n collide 0 0 0 1 20 20\nend\n"});
    CHECK(cat.warnings.empty());
    for (const std::string& w : cat.warnings) std::printf("  %s\n", w.c_str());
    auto compose = [&](const char* name, uint64_t seed) {
        Composed c;
        CHECK(composePrefab(*cat.prefab(name), cat, chooseInstance(*cat.prefab(name), cat, seed), c));
        return c;
    };
    auto count = [&](const Composed& c, const char* model) {
        int n = 0;
        for (const Placed& p : c.placed) n += cat.models[size_t(p.model)].name == model;
        return n;
    };
    int unlike = 0, manors = 0, chosen = 0, estates = 0;
    for (uint64_t seed = 0; seed < 1000; ++seed) {
        const Composed street = compose("street", seed);
        CHECK(count(street, "house") == 2 && count(street, "flat") + count(street, "dome") == 2);
        for (float side : {-10.0f, 10.0f}) {
            int roofs = 0;
            for (const Placed& p : street.placed) roofs += p.xform[3] == side && p.xform[7] == 6.0f;
            CHECK(roofs == 1);
        }
        unlike += count(street, "flat") == 1;

        // All of the manor or none of it; its box is for it only, and the wing beside it keeps its own.
        const Composed estate = compose("estate", seed);
        const bool manor = count(estate, "house") == 1;
        manors += manor;
        CHECK(estate.placed.size() == (manor ? 4u : 1u) && estate.sockets.size() == (manor ? 1u : 0u));
        int manorBoxes = 0, wingBoxes = 0;
        for (const Box& b : estate.solids) {
            manorBoxes += b.cx == 0.0f && b.cz == 10.0f && b.halfW == 3.0f && b.halfD == 8.0f && b.top == 9.0f;
            wingBoxes += b.cx == 30.0f;
        }
        CHECK(manorBoxes == (manor ? 1 : 0) && wingBoxes == 8 && estate.solids.size() == size_t(manorBoxes + wingBoxes));

        const Composed choice = compose("choice", seed);
        CHECK(choice.placed.size() == 3 || choice.placed.size() == 1);
        chosen += choice.placed.size() == 3;

        const Composed county = compose("county", seed);
        const bool there = count(county, "wing") > 0;
        estates += there;
        CHECK(there || (county.placed.size() == 1 && county.sockets.empty() && county.solids.size() == 8));
        // The outermost boxes stand in for everything inside.
        const Composed walled = compose("walled", seed);
        CHECK(walled.placed.size() == 3 && walled.solids.size() == 1 && walled.solids[0].halfW == 20.0f);
    }
    CHECK(unlike > 400 && unlike < 600 && manors > 430 && manors < 570 && chosen > 430 && chosen < 570 && estates > 430 && estates < 570);
}

// Parts inside parts: what stands in a part that is left out is left out with it, and the groups of two
// parts do not mix.
void nestedParts() {
    fake::FileMaker m;
    const int body = m.node("keep", -1, 0, 0, 0, m.boxMesh(2, 2, 2, 2));
    const int tower = m.node("opt_tower_p50", body, 0, 4, 0, m.boxMesh(1, 2, 1, 2));
    m.node("opt_flag_p50", tower, 0, 4, 0, m.boxMesh(0.1f, 1, 0.1f, 1));
    m.node("one_roof_flat", tower, 0, 4, 0, m.boxMesh(1, 0.1f, 1));
    m.node("one_roof_dome", tower, 0, 4, 0, m.boxMesh(1, 0.5f, 1));
    m.node("one_roof_flat", body, 0, 4, 0, m.boxMesh(1, 0.1f, 1));
    m.node("one_roof_dome", body, 0, 4, 0, m.boxMesh(1, 0.5f, 1));
    const ModelCatalog cat = fake::catalogue({{"k.glb", m.f}});
    CHECK(cat.models.size() == 1 && cat.warnings.empty());
    if (cat.models.size() != 1) return;
    const Model& k = cat.models[0];
    int towers = 0, flags = 0, unlike = 0;
    for (uint64_t seed = 0; seed < 1000; ++seed) {
        bool hasTower = false, hasFlag = false;
        std::string roofs[2];
        for (int i : keptParts(k, seed)) {
            const ModelPart& p = k.parts[size_t(i)];
            hasTower = hasTower || p.name == "tower";
            hasFlag = hasFlag || p.name == "flag";
            if (p.group == "roof") roofs[p.scope.empty() ? 0 : 1] += p.name;
        }
        CHECK(!hasFlag || hasTower);
        CHECK(roofs[0] == "flat" || roofs[0] == "dome");
        CHECK(hasTower ? roofs[1] == "flat" || roofs[1] == "dome" : roofs[1].empty());
        towers += hasTower;
        flags += hasFlag;
        unlike += hasTower && roofs[0] != roofs[1];
    }
    CHECK(towers > 430 && towers < 570 && flags > 190 && flags < 310 && unlike > 190 && unlike < 310);
}

}  // namespace

int main(int argc, char** argv) {
    const ModelCatalog cat = fake::catalogue(files(false, false), {kPrefabs});
    CHECK(cat.warnings.empty());
    for (const std::string& w : cat.warnings) std::printf("  %s\n", w.c_str());
    if (argc > 1 && std::strcmp(argv[1], "--print-golden") == 0) {
        for (uint64_t s : kSeeds) std::printf("    \"%s\",\n", outcome(cat, s).c_str());
        return 0;
    }
    for (int i = 0; i < 8; ++i) {
        const std::string got = outcome(cat, kSeeds[i]);
        if (got != kGolden[i]) std::printf("  seed %llu: got '%s'\n", (unsigned long long)kSeeds[i], got.c_str());
        CHECK(got == kGolden[i]);
    }
    // The order of the files changes nothing.
    const ModelCatalog other = fake::catalogue(files(true, false), {kPrefabs});
    CHECK(cat.fingerprint == other.fingerprint);
    // Neither do models and prefabs that have nothing to do with it.
    const ModelCatalog more = fake::catalogue(files(false, true), {kPrefabs, "wxprefab 1\nprefab aaa\n part shed\nend\n"});
    CHECK(cat.fingerprint != more.fingerprint);
    // A new variant moves only the instances it wins.
    std::vector<std::pair<std::string, GltfFile>> plus = files(false, false);
    {
        fake::FileMaker m;
        m.node("hut-d", -1, 0, 0, 0, m.boxMesh(1, 1, 1, 1));
        plus.emplace_back("plus.glb", m.f);
    }
    const ModelCatalog grown = fake::catalogue(plus, {kPrefabs});
    int moved = 0, won = 0, different = 0;
    for (uint64_t s = 0; s < 400; ++s) {
        const std::string before = outcome(cat, s), sameOrder = outcome(other, s), unrelated = outcome(more, s);
        CHECK(before == sameOrder);
        CHECK(before == unrelated);
        const Choice a = chooseInstance(*cat.prefab("block"), cat, s), b = chooseInstance(*grown.prefab("block"), grown, s);
        const std::string va = cat.models[size_t(a.refModel[0])].name, vb = grown.models[size_t(b.refModel[0])].name;
        moved += va != vb;
        won += vb == "hut-d";
        different += before != outcome(cat, s + 1);
        // Every other choice stays.
        CHECK(a.extraScale == b.extraScale && a.mirror == b.mirror && a.tint == b.tint);
        for (size_t r = 1; r < a.refModel.size(); ++r) CHECK((a.refModel[r] < 0) == (b.refModel[r] < 0));
    }
    CHECK(moved == won && won > 60 && won < 140);    // about one in four
    CHECK(different > 300);                          // seeds do differ
    // Over many seeds, each variant, one-of member and optional is taken about as often as it should.
    int variant[3] = {}, light[2] = {}, tree = 0, dome = 0, huts = 0;
    for (uint64_t s = 0; s < 3000; ++s) {
        const Prefab& p = *cat.prefab("block");
        const Choice c = chooseInstance(p, cat, s * 7919 + 5);
        const std::string& v = cat.models[size_t(c.refModel[0])].variant;
        ++variant[v == "a" ? 0 : v == "b" ? 1 : 2];
        tree += c.refModel[1] >= 0;
        light[0] += c.refModel[2] >= 0;
        light[1] += c.refModel[3] >= 0;
        CHECK((c.refModel[2] >= 0) != (c.refModel[3] >= 0));   // exactly one of the group
        CHECK(c.extraScale >= 0.9f && c.extraScale <= 1.1f);
        Composed composed;
        composePrefab(p, cat, c, composed);
        for (const Placed& placed : composed.placed)
            if (cat.models[size_t(placed.model)].family == "hut") {
                ++huts;
                int roofs = 0;
                for (int part : placed.parts) {
                    const ModelPart& q = cat.models[size_t(placed.model)].parts[size_t(part)];
                    roofs += q.group == "roof";
                    dome += q.name == "dome";
                }
                CHECK(roofs == 1);
            }
    }
    for (int v : variant) CHECK(v > 850 && v < 1150);
    CHECK(tree > 1050 && tree < 1350);
    CHECK(light[1] > 2050 && light[1] < 2450);
    CHECK(dome > int(0.6 * huts) && dome < int(0.73 * huts));

    nestedPrefabs();
    nestedParts();

    // Structures: the looks depend on where and how it stands, not on who built it.
    StructureRecord ghost;
    ghost.id = 0;
    ghost.parcelId = 12;
    ghost.prefabId = 7;
    ghost.x = 10.49f;
    ghost.y = 0.0f;
    ghost.z = -4.0f;
    ghost.yaw = 0.52f;
    StructureRecord placed = ghost;
    placed.id = 991;
    placed.ownerId = 4;
    placed.colorRgba = 0x112233FFu;
    placed.material = 5;
    CHECK(structureSeed(ghost) == structureSeed(placed));
    placed.x = 10.51f;   // the same half metre
    CHECK(structureSeed(ghost) == structureSeed(placed));
    placed.x = 11.0f;
    CHECK(structureSeed(ghost) != structureSeed(placed));
    placed = ghost;
    placed.yaw = 0.52f + 2.0f * 3.14159265f;   // the same turn
    CHECK(structureSeed(ghost) == structureSeed(placed));
    CHECK(buildPrefabFor(cat, 3, 1) == -1);
    int b = 0, total = 400;
    for (int i = 0; i < total; ++i) {
        const int chosen = buildPrefabFor(cat, 7, uint64_t(i) * 104729);
        CHECK(chosen >= 0 && cat.prefabs[size_t(chosen)].buildId == 7);
        if (chosen >= 0) b += cat.prefabs[size_t(chosen)].name == "tower-b";
    }
    CHECK(b > 225 && b < 310);   // weight 2 against 1
    if (failures) {
        std::printf("%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("all model choice tests passed\n");
    return 0;
}
