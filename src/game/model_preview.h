// The model preview (--model FILE, --prefab NAME): an empty SciFi plaza with the gate, and one model or
// prefab standing 120 m north of the gate with its front to the south, framed by a camera between them
// (or by the one given with --model-camera). The preview keeps its own state; the game asks it for the
// site, the dressing that places the instance and the camera. No graphics dependency (wx_core).
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "model/site_dressing.h"
#include "planet/site.h"

namespace wx {

// A camera in the site's metres: yaw from north towards east, pitch up, vertical field, all in degrees.
struct PreviewCamera {
    float x = 0, y = 0, z = 0, yaw = 0, pitch = 0, fovDeg = 60;
};
// Parses "x,y,z,yaw,pitch,fov"; false when it is not six finite numbers (fov in 5..150).
bool parsePreviewCamera(const std::string& text, PreviewCamera& out);

constexpr float kPreviewDistanceM = 120.0f;   // from the gate to the instance

class ModelPreview {
public:
    // `target`: a file loaded into the catalogue (its first prefab, or its first model when it holds
    // none), or the name of a prefab (with or without its "pf_"), of a model or of a family. `seed` draws
    // what is left to chance: the variant, the optional and the one-of parts, the tint.
    ModelPreview(const model::ModelCatalog& catalog, const std::string& target, uint64_t seed = 0);

    bool valid() const { return prefab_ >= 0; }
    const std::string& error() const { return error_; }
    const std::string& prefabName() const { return prefabName_; }
    // What else the file holds, by the names `target` takes.
    const std::vector<std::string>& others() const { return others_; }

    Site site() const;
    model::SiteDressing dressing() const;
    PreviewCamera camera() const { return camera_; }
    void setCamera(const PreviewCamera& camera) { camera_ = camera; }

private:
    // The name of what a target stands for, among the prefabs of the catalogue; -1: nothing.
    int findInFile(const std::string& file);
    int findByName(const std::string& name, uint64_t seed) const;

    const model::ModelCatalog& catalog_;
    int prefab_ = -1;
    std::string prefabName_, error_;
    std::vector<std::string> others_;
    model::DressedBuilding instance_;
    PreviewCamera camera_;
};

}  // namespace wx
