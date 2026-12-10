// Checks of the model preview: the empty SciFi plaza, the one instance placed 120 m north of the gate
// with its front to the south, the default camera that frames it, the camera given by hand, and the
// targets it understands (a file, a model, a prefab) or refuses.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <numbers>

#include "game/model_preview.h"
#include "model_fakes.h"
#include "planet/collision.h"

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

// A point of the site as the preview camera sees it: how far it is ahead, and its place on the screen
// in half heights of the view (x to the right, y up), for a view `aspect` times wider than high.
static void project(const PreviewCamera& c, float x, float y, float z, float& depth, float& sx, float& sy) {
    const double yaw = c.yaw * std::numbers::pi / 180.0, pitch = c.pitch * std::numbers::pi / 180.0;
    // Looking north (+z) at yaw 0, east (+x) at 90; on screen, right of north is east.
    const double f[3] = {std::sin(yaw) * std::cos(pitch), std::sin(pitch), std::cos(yaw) * std::cos(pitch)};
    const double r[3] = {std::cos(yaw), 0, -std::sin(yaw)};
    const double u[3] = {-std::sin(yaw) * std::sin(pitch), std::cos(pitch), -std::cos(yaw) * std::sin(pitch)};
    const double d[3] = {x - c.x, y - c.y, z - c.z};
    depth = float(d[0] * f[0] + d[1] * f[1] + d[2] * f[2]);
    const double t = std::tan(c.fovDeg * std::numbers::pi / 360.0);
    sx = float((d[0] * r[0] + d[1] * r[1] + d[2] * r[2]) / depth / t);
    sy = float((d[0] * u[0] + d[1] * u[1] + d[2] * u[2]) / depth / t);
}

int main() {
    fake::FileMaker m;
    m.node("booth", -1, 0, 0, 0, m.boxMesh(5, 10, 5, 10));   // 10 x 20 x 10 m
    fake::FileMaker two;
    fake::addTower(two, "pair-a", 2, 6, 2);
    fake::addTower(two, "pair-b", 2, 6, 2, 10);
    // A file with a prefab, the meshes of that prefab and a city model.
    fake::FileMaker yard;
    const int pf = yard.node("pf_lab_yard", -1, 0, 0, 0);
    yard.node("a_paving", pf, 0, 0, 0, yard.boxMesh(9, 0.1f, 9));
    yard.node("ref_pair", pf, 0, 0, 0);
    fake::addTower(yard, "scifi_lab", 5, 9, 5, 30);
    const ModelCatalog cat = fake::catalogue({{"/models/booth.glb", m.f}, {"pair.glb", two.f}, {"yard.glb", yard.f}}, {"wxprefab 1\nprefab duo\n part pair\nend\n"});

    const ModelPreview byFile(cat, "/models/booth.glb"), byName(cat, "Booth"), byPrefab(cat, "duo"), wrong(cat, "nothing");
    CHECK(byFile.valid() && byFile.prefabName() == "booth" && byName.valid() && byPrefab.valid() && byPrefab.prefabName() == "duo");
    CHECK(!wrong.valid() && wrong.error().find("nothing") != std::string::npos && wrong.dressing().empty());

    // The prefab of a file first, and what else there is; the name with or without "pf_"; a family by draws.
    const ModelPreview ofYard(cat, "yard.glb"), asInBlender(cat, "pf_Lab_Yard"), ofText(cat, "test.wxprefab");
    CHECK(ofYard.prefabName() == "lab_yard" && ofYard.others() == std::vector<std::string>{"scifi_lab"} && asInBlender.prefabName() == "lab_yard");
    CHECK(ofText.prefabName() == "duo" && byFile.others().empty());
    CHECK(ModelPreview(cat, "pair", 0).prefabName() == "pair-a" && ModelPreview(cat, "pair", 1).prefabName() == "pair-b");
    std::string draws;
    for (uint64_t seed = 0; seed < 20; ++seed) draws += std::to_string(ModelPreview(cat, "duo", seed).dressing().dressed[0].composed.placed[0].model);
    CHECK(draws.find_first_not_of(draws[0]) != std::string::npos);

    const Site site = byFile.site();
    CHECK(site.city && site.era == CivilizationEra::SciFi && site.state == SettlementState::Metropolis && site.buildings.empty());
    const SiteDressing d = byFile.dressing();
    CHECK(d.dressed.size() == 1 && d.byBuilding.empty());
    if (d.dressed.empty()) return 1;
    const DressedBuilding& b = d.dressed[0];
    CHECK(b.building == -1 && b.quarterTurns == 2 && b.x == 0 && b.z == 120 && b.scale == 1 && b.top == 20);
    CHECK(!b.solids.empty());
    for (const Box& s : b.solids) CHECK(std::fabs(s.cz - 120) <= 5.0f && s.halfW <= 5.1f);
    const SiteCollision solid(site, false, &d);   // the instance has no building: it is drawn, not solid
    CHECK(solid.floorUnder(0.0, 120.0, 500.0) == 0.0);

    // The default camera: south of it, looking north, the whole model in view.
    PreviewCamera c = byFile.camera();
    CHECK(c.z < 115 && c.yaw == 0 && c.fovDeg == 60);
    for (int corner = 0; corner < 8; ++corner) {
        const float x = corner & 1 ? 5.0f : -5.0f, y = corner & 2 ? 20.0f : 0.0f, z = 120.0f + (corner & 4 ? 5.0f : -5.0f);
        float depth = 0, sx = 0, sy = 0;
        project(c, x, y, z, depth, sx, sy);
        CHECK(depth > 1.0f && std::fabs(sx) <= 16.0f / 9.0f && std::fabs(sy) <= 1.0f);
    }
    // One given by hand.
    ModelPreview mine(cat, "booth");
    PreviewCamera given;
    CHECK(parsePreviewCamera("1,2.5,-30,10,-5,45", given) && given.y == 2.5f && given.yaw == 10 && given.fovDeg == 45);
    CHECK(!parsePreviewCamera("1,2,3,4,5", given) && !parsePreviewCamera("1,2,3,4,5,x", given) && !parsePreviewCamera("1,2,3,4,5,200", given));
    mine.setCamera(given);
    CHECK(mine.camera().x == 1 && mine.camera().z == -30 && mine.camera().pitch == -5);
    if (failures) {
        std::printf("%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("all model preview tests passed\n");
    return 0;
}
