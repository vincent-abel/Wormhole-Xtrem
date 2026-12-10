#include "model/build_catalog.h"

#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <set>

#include "model/prefab_text.h"

namespace wx::model {

namespace {

// PrefabDesc names are C strings that live as long as the program.
const char* intern(const std::string& s) {
    static std::mutex mutex;
    static std::set<std::string> pool;
    std::lock_guard<std::mutex> lock(mutex);
    return pool.insert(s).first->c_str();
}

[[noreturn]] void broken(const std::string& what) {
    std::fprintf(stderr, "construction catalogue: %s\n", what.c_str());
    std::abort();
}

}  // namespace

std::vector<build::PrefabDesc> parseBuildCatalog(std::string_view text) {
    std::vector<Prefab> prefabs;
    std::vector<std::string> warnings;
    parsePrefabText(text, "build.wxprefab", prefabs, warnings);
    if (!warnings.empty()) broken(warnings.front());
    std::vector<build::PrefabDesc> out(kPrefabCount);
    std::vector<bool> seen(kPrefabCount, false);
    for (const Prefab& p : prefabs) {
        if (p.buildId < 0 || p.buildId >= kPrefabCount) broken("prefab '" + p.name + "' has no id in 0.." + std::to_string(kPrefabCount - 1));
        if (seen[size_t(p.buildId)]) broken("id " + std::to_string(p.buildId) + " given twice");
        if (!p.build.present || p.boxes.empty()) broken("prefab '" + p.name + "' lacks its name, size or boxes");
        seen[size_t(p.buildId)] = true;
        build::PrefabDesc& d = out[size_t(p.buildId)];
        d.id = uint16_t(p.buildId);
        d.name = intern(p.build.name);
        d.category = intern(p.build.category);
        d.halfW = p.build.halfW;
        d.halfD = p.build.halfD;
        d.height = p.build.height;
        d.defaultMaterial = p.build.material;
        d.emissive = p.build.emissive;
        d.boxes = p.boxes;
    }
    for (int i = 0; i < kPrefabCount; ++i)
        if (!seen[size_t(i)]) broken("no piece with id " + std::to_string(i));
    return out;
}

int buildIdForSlug(std::string_view slug) {
    static const std::vector<std::pair<std::string, int>> slugs = [] {
        std::vector<Prefab> prefabs;
        std::vector<std::string> warnings;
        parsePrefabText(kBuildPrefabText, "build.wxprefab", prefabs, warnings);
        std::vector<std::pair<std::string, int>> out;
        for (const Prefab& p : prefabs) out.emplace_back(p.name, p.buildId);
        return out;
    }();
    for (const auto& [name, id] : slugs)
        if (name == slug) return id;
    return -1;
}

}  // namespace wx::model
