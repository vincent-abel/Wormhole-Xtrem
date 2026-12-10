#include "render/prop_models.h"

#include <cstring>
#include <fstream>
#include <sstream>

#include "render/figure_assets.h"
#include "core/paths.h"

namespace wx {

namespace {

struct Reader {
    const std::vector<uint8_t>& bytes;
    size_t at = 0;
    bool ok = true;
    bool take(void* to, size_t n) {
        if (!ok || at + n > bytes.size()) return ok = false;
        std::memcpy(to, bytes.data() + at, n);
        at += n;
        return true;
    }
    uint32_t u32() {
        uint32_t v = 0;
        take(&v, 4);
        return v;
    }
};

}  // namespace

bool loadPropModel(const std::string& path, PropModel& out, std::string& error) {
    std::vector<uint8_t> bytes;
    if (!readWholeFile(path, bytes)) {
        error = "cannot read " + path;
        return false;
    }
    Reader r{bytes};
    char magic[4] = {};
    r.take(magic, 4);
    if (!r.ok || std::memcmp(magic, "WXM1", 4) != 0) {
        error = path + " is not a model";
        return false;
    }
    const uint32_t parts = r.u32(), lods = r.u32();
    r.take(out.lo, sizeof(out.lo));
    r.take(out.hi, sizeof(out.hi));
    if (!r.ok || parts == 0 || parts > 64 || lods == 0 || lods > 8) {
        error = path + " is damaged";
        return false;
    }
    out.parts.assign(parts, {});
    for (PropPart& part : out.parts) {
        part.leaf = r.u32() != 0;
        const uint32_t length = r.u32();
        if (!r.ok || length > 256) break;
        part.picture.resize(length);
        r.take(part.picture.data(), length);
    }
    out.lods.assign(lods, std::vector<PropMesh>(parts));
    for (auto& lod : out.lods)
        for (PropMesh& mesh : lod) {
            const uint32_t vertices = r.u32(), indices = r.u32();
            if (!r.ok || size_t(vertices) * sizeof(PropVertex) > bytes.size() || size_t(indices) * 4 > bytes.size()) {
                r.ok = false;
                break;
            }
            mesh.vertices.resize(vertices);
            mesh.indices.resize(indices);
            r.take(mesh.vertices.data(), vertices * sizeof(PropVertex));
            r.take(mesh.indices.data(), indices * sizeof(uint32_t));
            for (uint32_t i : mesh.indices)
                if (i >= vertices) r.ok = false;
        }
    if (!r.ok || out.hi[1] <= out.lo[1]) {
        error = path + " is damaged";
        return false;
    }
    return true;
}

bool loadPropSet(const std::string& directory, std::vector<PropModel>& out, std::string& error) {
    std::ifstream list(fsPath(directory + "/props.txt"));
    if (!list) {
        error = "no " + directory + "/props.txt";
        return false;
    }
    std::string line;
    while (std::getline(list, line)) {
        if (line.empty() || line[0] == '#') continue;
        std::istringstream words(line);
        std::string kind, file, asset, source;
        words >> kind >> file >> asset >> source;
        PropModel model;
        model.kind = kind == "rock" ? PropKind::Rock : (kind == "shrub" ? PropKind::Shrub : PropKind::Tree);
        model.file = file;
        model.source = source;
        if (!loadPropModel(directory + "/" + file, model, error)) return false;
        out.push_back(std::move(model));
    }
    if (out.empty()) error = directory + "/props.txt lists no model";
    return !out.empty();
}

}  // namespace wx
