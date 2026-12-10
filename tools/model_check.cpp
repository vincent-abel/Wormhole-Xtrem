// wx_model_check <file|folder> [--city SEED] [--decode]: reads models as the game does and says what it
// found: models, their parts and materials with their factors and pictures, prefabs, warnings. With
// --decode it also decodes every picture; with --city it dresses the gate city of a planet seed and lists
// the buildings drawn from models. Exit status 1 when nothing could be read.
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

#include "core/paths.h"
#include "image/image_decode.h"
#include "model/model_catalog.h"
#include "model/site_dressing.h"
#include "planet/civilization.h"
#include "planet/site.h"

using namespace wx;

int main(int argc, char** argv) {
    const std::vector<std::string> args = utf8Arguments(argc, argv);
    std::string target;
    bool decode = false, haveCity = false;
    unsigned long long citySeed = 0;
    for (size_t i = 1; i < args.size(); ++i) {
        if (args[i] == "--decode") decode = true;
        else if (args[i] == "--city" && i + 1 < args.size()) {
            haveCity = true;
            citySeed = std::strtoull(args[++i].c_str(), nullptr, 0);
        } else if (args[i] == "--help" || args[i] == "-h") {
            std::printf("usage: wx_model_check <file.glb|file.gltf|file.wxprefab|folder> [--decode] [--city SEED]\n");
            return 0;
        } else target = args[i];
    }
    if (target.empty()) {
        std::fprintf(stderr, "usage: wx_model_check <file.glb|file.gltf|file.wxprefab|folder> [--decode] [--city SEED]\n");
        return 2;
    }
    std::error_code ec;
    const bool folder = std::filesystem::is_directory(fsPath(target), ec);
    const model::ModelCatalog cat = folder ? model::loadModelCatalog(target) : model::loadModelCatalog(std::string(), {target});
    std::fputs(model::describeCatalog(cat, true).c_str(), stdout);
    if (decode)
        for (size_t i = 0; i < cat.images.size(); ++i) {
            Image im;
            std::string error;
            if (decodeImage(cat.images[i].bytes, cat.images[i].mime, im, error))
                std::printf("image %zu '%s': %dx%d decoded\n", i, cat.images[i].name.c_str(), im.width, im.height);
            else
                std::printf("image %zu '%s': %s\n", i, cat.images[i].name.c_str(), error.c_str());
        }
    if (haveCity) {
        Planet p{};
        p.type = PlanetType::Terran;
        p.seed = citySeed;
        p.radiusKm = 6371.0;
        p.gravity = 1.0;
        p.atmosphere = p.gate = p.city = true;
        const CivilizationProfile civ = civilizationProfile(p, CivilizationEra::SciFi, SettlementState::Metropolis);
        const Site site = generateSite(p, &civ);
        const model::SiteDressing d = model::dressSite(site, cat);
        std::printf("city of seed %llu (SciFi metropolis): %zu buildings, %zu drawn from models\n", citySeed, site.buildings.size(), d.dressed.size());
        for (const model::DressedBuilding& b : d.dressed)
            std::printf("  building %d at (%.0f, %.0f): %s, %d quarter turns, scale %.2f, top %.1f m, %zu solid boxes\n", b.building, double(b.x), double(b.z),
                        cat.prefabs[size_t(b.prefab)].name.c_str(), b.quarterTurns, double(b.scale), double(b.top), b.solids.size());
    }
    return cat.models.empty() && cat.prefabs.empty() ? 1 : 0;
}
