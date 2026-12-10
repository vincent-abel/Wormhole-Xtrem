#include "game/model_preview.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <numbers>

namespace wx {

bool parsePreviewCamera(const std::string& text, PreviewCamera& out) {
    float v[6];
    size_t at = 0;
    for (int i = 0; i < 6; ++i) {
        const size_t end = i < 5 ? text.find(',', at) : text.size();
        if (end == std::string::npos) return false;
        std::string_view part(text.data() + at, end - at);
        while (!part.empty() && part.front() == ' ') part.remove_prefix(1);
        if (!part.empty() && part.front() == '+') part.remove_prefix(1);
        const auto r = std::from_chars(part.data(), part.data() + part.size(), v[i]);
        if (r.ec != std::errc() || r.ptr != part.data() + part.size() || !std::isfinite(v[i])) return false;
        at = end + 1;
    }
    if (v[5] < 5.0f || v[5] > 150.0f) return false;
    out = {v[0], v[1], v[2], v[3], v[4], v[5]};
    return true;
}

int ModelPreview::findInFile(const std::string& file) {
    // The prefabs written in the file come first, then its models by themselves; the meshes of a prefab
    // and the city versions of the models are not things to look at on their own.
    std::vector<int> found;
    for (bool implicit : {false, true})
        for (size_t i = 0; i < catalog_.prefabs.size(); ++i) {
            const model::Prefab& p = catalog_.prefabs[i];
            const bool from = p.origin == file || (p.origin.size() > file.size() && p.origin.rfind(file + ":", 0) == 0);
            if (from && p.implicit == implicit && !(implicit && p.use == model::Use::City)) found.push_back(int(i));
        }
    for (size_t i = 1; i < found.size(); ++i) others_.push_back(catalog_.prefabs[size_t(found[i])].name);
    return found.empty() ? -1 : found.front();
}

int ModelPreview::findByName(const std::string& name, uint64_t seed) const {
    for (const std::string& n : {name, model::prefabName(name), model::normName(name)})
        if (const int i = catalog_.prefabIndex(n); i >= 0) return i;
    const std::vector<int> family = catalog_.family(model::normName(name));
    return family.empty() ? -1 : catalog_.prefabIndex(catalog_.models[size_t(family[size_t(seed % family.size())])].name);
}

ModelPreview::ModelPreview(const model::ModelCatalog& catalog, const std::string& target, uint64_t seed) : catalog_(catalog) {
    if (!target.empty()) prefab_ = findInFile(target);
    if (prefab_ < 0) prefab_ = findByName(target, seed);
    if (prefab_ < 0) {
        error_ = "no model or prefab '" + target + "'";
        return;
    }
    const model::Prefab& p = catalog.prefabs[size_t(prefab_)];
    prefabName_ = p.name;
    instance_.building = -1;
    instance_.prefab = prefab_;
    instance_.choice = model::chooseInstance(p, catalog, seed);
    if (!model::composePrefab(p, catalog, instance_.choice, instance_.composed) || instance_.composed.placed.empty()) {
        error_ = "prefab '" + p.name + "' has nothing to show";
        prefab_ = -1;
        return;
    }
    instance_.quarterTurns = 2;   // front to the south, towards the gate and the camera
    instance_.x = 0.0f;
    instance_.z = kPreviewDistanceM;
    instance_.scale = instance_.choice.extraScale;
    model::placeDressed(instance_);

    // The default camera: on the axis, south of the instance, far enough for the whole of it to fit in
    // a 60 degree view, a little above the ground and looking at its middle.
    const model::Composed& c = instance_.composed;
    const float s = instance_.scale;
    const float halfW = std::max(std::fabs(c.lo[0]), std::fabs(c.hi[0])) * s;
    const float height = c.hi[1] * s;
    const float depth = std::max(std::fabs(c.lo[2]), std::fabs(c.hi[2])) * s;
    const float radius = std::sqrt(halfW * halfW + 0.25f * height * height);
    const float fov = 60.0f;
    const float distance = std::max(6.0f, radius / std::tan(0.5f * fov * float(std::numbers::pi) / 180.0f) * 1.15f) + depth;
    camera_.fovDeg = fov;
    camera_.x = 0.0f;
    camera_.y = std::max(1.7f, height * 0.2f);
    camera_.z = kPreviewDistanceM - distance;
    camera_.yaw = 0.0f;   // looking north
    camera_.pitch = float(std::atan2(double(height * 0.5f - camera_.y), double(distance)) * 180.0 / std::numbers::pi);
}

Site ModelPreview::site() const {
    Site s;
    s.city = true;
    s.era = CivilizationEra::SciFi;
    s.state = SettlementState::Metropolis;
    s.seed = 0x4D4F44454C5056ull;   // "MODELPV"
    return s;
}

model::SiteDressing ModelPreview::dressing() const {
    model::SiteDressing d;
    if (valid()) d.dressed.push_back(instance_);
    return d;
}

}  // namespace wx
