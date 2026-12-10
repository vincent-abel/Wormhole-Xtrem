// Checks of the reader of the props' models (tools/fetch_props.py writes them): a sound file is read
// back as written, a damaged one is refused, and the models in assets/props, when fetched, are sound.
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "core/paths.h"
#include "render/figure_assets.h"
#include "render/prop_models.h"

using namespace wx;

static int failures = 0;
#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #cond);        \
            ++failures;                                                          \
        }                                                                        \
    } while (0)

template <typename T>
static void put(std::vector<uint8_t>& out, const T& value) {
    const auto* p = reinterpret_cast<const uint8_t*>(&value);
    out.insert(out.end(), p, p + sizeof(T));
}

int main() {
    // One leaf part, two LODs, a triangle each.
    std::vector<uint8_t> bytes = {'W', 'X', 'M', '1'};
    put(bytes, uint32_t(1));
    put(bytes, uint32_t(2));
    for (float f : {-1.0f, 0.0f, -1.0f, 1.0f, 3.0f, 1.0f}) put(bytes, f);
    put(bytes, uint32_t(1));
    const std::string picture = "leaves.qoi";
    put(bytes, uint32_t(picture.size()));
    bytes.insert(bytes.end(), picture.begin(), picture.end());
    for (int lod = 0; lod < 2; ++lod) {
        put(bytes, uint32_t(3));
        put(bytes, uint32_t(3));
        for (int i = 0; i < 3; ++i) put(bytes, PropVertex{float(i), float(i), 0.0f, {0, 127, 0, 0}, 0, 0});
        for (uint32_t i : {0u, 1u, 2u}) put(bytes, i);
    }
    const auto dir = std::filesystem::temp_directory_path() / fsPath("wx_test_props-José-ж");
    std::filesystem::create_directories(dir);
    const std::string path = utf8Path(dir / "tree_0.wxm");
    std::ofstream(fsPath(path), std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
    PropModel model;
    std::string error;
    CHECK(loadPropModel(path, model, error));
    CHECK(model.parts.size() == 1 && model.parts[0].leaf && model.parts[0].picture == picture);
    CHECK(model.lods.size() == 2 && model.lods[1][0].vertices.size() == 3 && model.lods[1][0].indices[2] == 2);
    CHECK(model.hi[1] == 3.0f);
    // An index past the vertices, and a file cut short, are refused.
    std::vector<uint8_t> bad = bytes;
    bad[bad.size() - 4] = 9;
    std::ofstream(fsPath(path), std::ios::binary).write(reinterpret_cast<const char*>(bad.data()), std::streamsize(bad.size()));
    CHECK(!loadPropModel(path, model, error));
    std::ofstream(fsPath(path), std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size() - 7));
    CHECK(!loadPropModel(path, model, error));
    // A set listed in props.txt, in a directory named with accents (an install folder on Windows), found
    // as the assets directory when given, or through $WORMHOLE_ASSETS.
    std::ofstream(fsPath(path), std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
    std::ofstream(dir / "props.txt") << "# kind file asset source\ntree tree_0.wxm example_tree example\n";
    std::vector<PropModel> set;
    CHECK(loadPropSet(utf8Path(dir), set, error) && set.size() == 1 && set[0].source == "example");
    CHECK(findAssetsDirectory(utf8Path(dir)) == utf8Path(dir));
    CHECK(findAssetsDirectory(utf8Path(dir / "missing")).empty());
    CHECK(setEnvironment("WORMHOLE_ASSETS", utf8Path(dir)) && findAssetsDirectory("") == utf8Path(dir));
    std::filesystem::remove_all(dir);

    // The fetched models, if any.
    std::vector<PropModel> models;
    if (loadPropSet(std::string(WX_ASSETS_DIR) + "/props", models, error)) {
        for (const PropModel& m : models) {
            CHECK(m.hi[1] > 0.05f && m.lods.size() >= 2);
            for (size_t lod = 1; lod < m.lods.size(); ++lod) {
                size_t fine = 0, coarse = 0;
                for (const PropMesh& mesh : m.lods[lod - 1]) fine += mesh.indices.size();
                for (const PropMesh& mesh : m.lods[lod]) coarse += mesh.indices.size();
                CHECK(coarse <= fine);
            }
        }
        std::printf("%zu fetched models checked\n", models.size());
    }
    if (failures) return 1;
    std::printf("props: all checks passed\n");
    return 0;
}
