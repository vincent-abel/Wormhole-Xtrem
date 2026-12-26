// Draws the star and planets of the current stellar system.
// Planets are cube-spheres split into a quadtree of terrain chunks, generated on worker threads and
// refined around the ship, so the same code serves from orbit down to the ground.
#pragma once
#include <epoxy/gl.h>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "core/jobs.h"
#include "galaxy/system.h"
#include "planet/spun_terrain.h"
#include "planet/terrain.h"
#include "render/ground_textures.h"
#include "render/water_lights.h"

namespace wx {

struct FrameView {
    dvec3 camKm;            // camera position relative to the star, km
    Basis basis;
    Mat4 viewProj;
    double tanHalfFovY;
    double aspect;
    double pixelsPerRadian;
    double time;            // seconds, animates water and clouds
};

class PlanetRenderer {
public:
    explicit PlanetRenderer(JobSystem& jobs);
    ~PlanetRenderer();
    PlanetRenderer(const PlanetRenderer&) = delete;
    PlanetRenderer& operator=(const PlanetRenderer&) = delete;

    // Switches to another system (or to none), dropping every chunk of the previous one.
    void setSystem(const StarSystem* system);
    // The world's clock (see galaxy/spin.h): every planet is drawn, and answers, turned as far as
    // its spin has it at that time.
    void setClock(double clock);
    void draw(const FrameView& view);
    // The lamps mirrored in the water of a planet this frame, and the decks that hide them (none for -1).
    void setWaterLights(int planet, WaterLights lights);
    bool idle() const;
    // Takes the chunks the workers have made and uploads them, without drawing: what keeps the ground
    // coming in while the picture waits (Game::holdForGround).
    void pump();

    // Height of a point above the ground (or the cloud tops of a giant), in km. `posKm` is in the
    // frame of the system, like everything asked of the renderer.
    double altitude(int planet, const dvec3& posKm) const;
    // How far (km) the ground is drawn above the real one under a point (system frame) near a planet:
    // until the finer chunks under it come in, a coarse one stands for them, and may pass over a
    // valley by metres or more. 0 where the finest level is drawn, or nothing yet.
    double drawnAboveKm(int planet, const dvec3& posKm) const;
    // A planet's terrain in its own frame, which turns with it; null without one.
    const Terrain* terrain(int planet) const;
    // The same turned as it stands now, for questions asked with directions of the system frame.
    SpunTerrain ground(int planet) const;
    // The rotation from a planet's own frame to the frame of the system, now.
    Quat spin(int planet) const;

private:
    struct ChunkKey {
        int planet, face, level, i, j;
        bool operator==(const ChunkKey& o) const {
            return planet == o.planet && face == o.face && level == o.level && i == o.i && j == o.j;
        }
    };
    struct ChunkKeyHash {
        size_t operator()(const ChunkKey& k) const;
    };
    struct Chunk {
        dvec3 center;
        double radius = 0;
        GLuint vao = 0, vbo = 0;
        uint64_t lastUsed = 0;
    };
    struct Result {
        uint64_t generation;
        ChunkKey key;
        ChunkMesh mesh;
    };
    struct Shared {
        std::mutex mutex;
        std::vector<Result> done;
    };

    Chunk* lookup(const ChunkKey& key);
    // `first`: before the chunks already asked for (those under the camera).
    void request(const ChunkKey& key, bool first = false);
    // Whether a chunk covers the point of the ground under the camera (nadir_).
    bool underCamera(const ChunkKey& key) const;
    // The line of chunks the ground under the eye is drawn from, from its face down, asked for all at
    // once and ahead of the rest (see planet_renderer.cpp). `altKm`: the eye's height above the ground.
    void refineUnderCamera(int index, const Terrain& terrain, double altKm);
    void collectResults();
    void evict();
    void clearChunks();
    // The buffers of a chunk no longer drawn are kept for the next one (every chunk has the same
    // size): changing system or dropping far chunks then costs no driver work, and an upload only
    // fills a buffer that is already there.
    void recycle(Chunk& chunk);
    void trimPool();
    bool select(const ChunkKey& key, const Terrain& terrain, const dvec3& camRel, const FrameView& view,
                double horizonAngle, std::vector<const Chunk*>& out);
    void drawPlanet(int index, const FrameView& view);
    void drawStar(const FrameView& view);
    void drawRings(int index, const FrameView& view);
    // A ringed planet seen as a point: the point with a tiny ring round it.
    void drawRingDot(int index, const FrameView& view, const float rgb[3]);
    // The rocks of the rings round a camera flying through them (instanced, made on the GPU).
    void drawRingRocks(int index, const FrameView& view);
    void clearRingTextures();

    JobSystem& jobs_;
    std::shared_ptr<Shared> shared_ = std::make_shared<Shared>();
    bool hasSystem_ = false;
    StarSystem system_;
    std::vector<std::shared_ptr<Terrain>> terrains_;
    std::vector<Quat> spins_;        // of each planet at clock_
    double clock_ = 0;
    int lightsPlanet_ = -1;
    WaterLights waterLights_;
    std::unordered_map<ChunkKey, Chunk, ChunkKeyHash> chunks_;
    std::unordered_set<ChunkKey, ChunkKeyHash> pending_;
    uint64_t generation_ = 0, frame_ = 0;
    struct Nadir {
        int planet = -1, face = 0;
        double u = 0, v = 0;     // on the face, -1 .. 1
    } nadir_;                    // the ground under the camera, of the planet being drawn
    GLuint terrainProgram_ = 0, skyProgram_ = 0, auroraProgram_ = 0, starProgram_ = 0, dotProgram_ = 0, ringProgram_ = 0;
    GLuint ringVao_ = 0, ringVbo_ = 0;
    GLuint plumeProgram_ = 0;     // the smoke of volcanoes
    GLuint ringDotProgram_ = 0, rockProgram_ = 0, rockVao_ = 0, rockVbo_ = 0;
    GLsizei rockVertexCount_ = 0;
    std::vector<GLuint> ringTex_;   // profile of each planet's rings, 0 for a planet without
    GLuint noise_ = 0;
    GroundTextures ground_;
    struct ChunkBuffers {
        GLuint vao = 0, vbo = 0;
    };
    std::vector<ChunkBuffers> pool_;
    GLuint chunkIbo_ = 0, emptyVao_ = 0;
    GLsizei chunkIndexCount_ = 0;
};

}  // namespace wx
