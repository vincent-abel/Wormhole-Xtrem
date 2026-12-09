// The other galaxies of the universe, seen from afar.
// Each galaxy around the ship is drawn as a small cloud of soft sprites generated from its own density,
// so its shape, colour and orientation are the real ones. Clouds are generated on worker threads.
#pragma once
#include <epoxy/gl.h>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "core/jobs.h"
#include "galaxy/universe.h"
#include "render/starfield.h"

namespace wx {

struct GalaxyHit {
    GalaxyDesc desc;
    dvec3 center;       // in the current galaxy's frame, light-years
    double distance;    // light-years from the ship
};

class FarGalaxies {
public:
    FarGalaxies(const Universe& universe, JobSystem& jobs);
    ~FarGalaxies();
    FarGalaxies(const FarGalaxies&) = delete;
    FarGalaxies& operator=(const FarGalaxies&) = delete;

    // `frame` is the galaxy whose frame the ship position is expressed in; it is not drawn here.
    void update(const GalaxyDesc& frame, const dvec3& ship);
    // `gain` scales their light (1 = seen with eyes used to the dark).
    void draw(const GalaxyDesc& frame, const dvec3& ship, const Mat4& viewProj, double pixelsPerRadian, double gain = 1.0);
    bool pick(const GalaxyDesc& frame, const dvec3& ship, const dvec3& ray, double pixelsPerRadian, GalaxyHit& out) const;
    // The galaxy, other than `frame`, whose body contains the ship.
    bool containing(const GalaxyDesc& frame, const dvec3& ship, GalaxyHit& out) const;
    bool idle() const;
    size_t count() const { return galaxies_.size(); }

private:
    struct Impostor {
        GalaxyDesc desc;
        GLuint vao = 0, vbo = 0;
        GLsizei count = 0;
        bool detailed = false, detailRequested = false;
    };
    struct Shared {
        std::mutex mutex;
        struct Result {
            GalaxyCell cell;
            bool detailed;
            std::vector<GlowVertex> vertices;
        };
        std::vector<Result> done;
    };
    void request(const GalaxyCell& cell, const GalaxyParams& params, bool detailed);
    static void upload(Impostor& g, const std::vector<GlowVertex>& verts);
    static dvec3 centerInFrame(const GalaxyDesc& frame, const GalaxyDesc& other, const dvec3& ship);

    const Universe& universe_;
    JobSystem& jobs_;
    std::shared_ptr<Shared> shared_ = std::make_shared<Shared>();
    std::unordered_map<GalaxyCell, Impostor, GalaxyCellHash> galaxies_;
    std::unordered_map<GalaxyCell, GalaxyDesc, GalaxyCellHash> pending_;
    std::unordered_set<GalaxyCell, GalaxyCellHash> empty_;
    GLuint cloudProgram_ = 0, dotProgram_ = 0, emptyVao_ = 0;
    GLint cloudRotLoc_ = -1, cloudOffsetLoc_ = -1, dotPosLoc_ = -1, dotColorLoc_ = -1;   // set for each galaxy
};

}  // namespace wx
