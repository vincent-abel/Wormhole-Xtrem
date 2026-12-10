// wx_model_check <file|folder> [--city SEED [--era ERA]] [--decode]: reads models as the game does and says what it
// found: models, their parts and materials with their factors and pictures, prefabs, warnings. With
// --decode it also decodes every picture; with --city it dresses the gate city of a planet seed (a SciFi
// metropolis, or one of the era given), says on how many lots each city prefab fits and what is in the
// way on the others, and lists the buildings drawn from models. Exit status 1 when nothing could be read.
#include <algorithm>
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

namespace {

const char* const kUsage = "usage: wx_model_check <file.glb|file.gltf|file.wxprefab|folder> [--decode] [--city SEED [--era prehistoric|medieval|industrial|scifi]]\n";
const char* const kEraNames[5] = {"", "prehistoric", "medieval", "industrial", "scifi"};

// On how many lots each prefab of the era may stand, and why not on the others.
void printFits(const Site& site, const model::ModelCatalog& cat) {
    bool any = false;
    for (size_t pi = 0; pi < cat.prefabs.size(); ++pi) {
        const model::Prefab& p = cat.prefabs[pi];
        if (p.use != model::Use::City || !(p.eraMask & (1u << unsigned(site.era)))) continue;
        any = true;
        size_t count[5] = {};
        float scale[2] = {1e30f, 0.0f}, height[2] = {1e30f, 0.0f};
        for (size_t b = 0; b < site.buildings.size(); ++b) {
            model::DressedBuilding d;
            const model::LotFit fit = model::fitOnLot(site, b, cat, int(pi), d);
            ++count[size_t(fit)];
            if (fit == model::LotFit::Nothing) continue;
            scale[0] = std::min(scale[0], d.scale);
            scale[1] = std::max(scale[1], d.scale);
            if (fit == model::LotFit::Scale) continue;
            const float relative = d.composed.hi[1] * d.scale / site.buildings[b].height;
            height[0] = std::min(height[0], relative);
            height[1] = std::max(height[1], relative);
        }
        std::printf("  %s: fits %zu of %zu lots, %d in 1000 of those take it\n", p.name.c_str(), count[0], site.buildings.size(), p.sharePermille);
        if (count[size_t(model::LotFit::Scale)])
            std::printf("    %zu need another scale: the lots ask for %.2f to %.2f, 'scale' allows %.2f to %.2f\n", count[size_t(model::LotFit::Scale)], double(scale[0]),
                        double(scale[1]), double(p.scaleMin), double(p.scaleMax));
        if (count[size_t(model::LotFit::Height)])
            std::printf("    %zu are for another height: it would stand %.2f to %.2f times as high as the building there, 'height' allows %.2f to %.2f%s\n",
                        count[size_t(model::LotFit::Height)], double(height[0]), double(height[1]), double(p.hRelMin), double(p.hRelMax),
                        p.hAbsMin > 0.0f || p.hAbsMax < 1e9f ? " (and there is a 'height-m')" : "");
        if (count[size_t(model::LotFit::Outside)]) std::printf("    %zu have a solid box reach beyond the lot\n", count[size_t(model::LotFit::Outside)]);
        if (count[size_t(model::LotFit::Nothing)]) std::printf("    %zu would show nothing (every part left out)\n", count[size_t(model::LotFit::Nothing)]);
    }
    if (!any) std::printf("  no prefab is for the cities of this era\n");
}

}  // namespace

int main(int argc, char** argv) {
    const std::vector<std::string> args = utf8Arguments(argc, argv);
    std::string target;
    bool decode = false, haveCity = false;
    unsigned long long citySeed = 0;
    int era = 4;
    for (size_t i = 1; i < args.size(); ++i) {
        if (args[i] == "--decode") decode = true;
        else if (args[i] == "--city" && i + 1 < args.size()) {
            haveCity = true;
            citySeed = std::strtoull(args[++i].c_str(), nullptr, 0);
        } else if (args[i] == "--era" && i + 1 < args.size()) {
            era = int(std::find(kEraNames + 1, kEraNames + 5, args[++i]) - kEraNames);
            if (era > 4) {
                std::fputs(kUsage, stderr);
                return 2;
            }
        } else if (args[i] == "--help" || args[i] == "-h") {
            std::fputs(kUsage, stdout);
            return 0;
        } else target = args[i];
    }
    if (target.empty()) {
        std::fputs(kUsage, stderr);
        return 2;
    }
    std::error_code ec;
    const bool folder = std::filesystem::is_directory(fsPath(target), ec);
    const model::ModelCatalog cat = folder ? model::loadModelCatalog(target) : model::loadModelCatalog(std::string(), {target});
    std::fputs(model::describeCatalog(cat, true).c_str(), stdout);
    if (!folder)
        for (const std::string& w : cat.warnings)
            if (w.find(": no model '") != std::string::npos || w.find(": no prefab '") != std::string::npos) {
                std::printf("note: only this file was read; a prefab that uses models of other files must be checked with the whole folder\n");
                break;
            }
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
        const CivilizationProfile civ = civilizationProfile(p, CivilizationEra(era), SettlementState::Metropolis);
        const Site site = generateSite(p, &civ);
        const model::SiteDressing d = model::dressSite(site, cat);
        std::printf("city of seed %llu (%s metropolis): %zu buildings, %zu drawn from models\n", citySeed, kEraNames[era], site.buildings.size(), d.dressed.size());
        printFits(site, cat);
        for (const model::DressedBuilding& b : d.dressed)
            std::printf("  building %d at (%.0f, %.0f): %s, %d quarter turns, scale %.2f, top %.1f m, %zu solid boxes\n", b.building, double(b.x), double(b.z),
                        cat.prefabs[size_t(b.prefab)].name.c_str(), b.quarterTurns, double(b.scale), double(b.top), b.solids.size());
    }
    return cat.models.empty() && cat.prefabs.empty() ? 1 : 0;
}
