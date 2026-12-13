// What is done to the picture between drawing the scene and toning it down for the screen:
//  - ambient occlusion: corners, the feet of walls and the ground under things get less of the sky's
//    light. Measured at half resolution from the scene's depth, blurred without crossing edges, and kept
//    as a factor the picture is multiplied by, strong in the shade and light in the sun;
//  - bloom: the glow round bright lights (windows at night, lamps, the gate), from the brightest pixels,
//    spread over a chain of ever smaller pictures and added back by the tone mapping;
//  - temporal antialiasing: the scene is drawn each frame a fraction of a pixel aside, and each picture
//    is averaged with the pictures before it, followed to where they show the same ground. A house a
//    pixel wide far away no longer comes and goes as the camera moves.
#pragma once
#include <epoxy/gl.h>

#include <vector>

#include "core/math.h"

namespace wx {

class AmbientOcclusion {
public:
    AmbientOcclusion();
    ~AmbientOcclusion();
    AmbientOcclusion(const AmbientOcclusion&) = delete;
    AmbientOcclusion& operator=(const AmbientOcclusion&) = delete;

    struct View {
        Basis camera;
        double tanHalf = 0.5, aspect = 1.0;   // of the vertical field of view
        double nearKm = 0.0005;               // the projection's near plane (reversed, infinite depth)
        dvec3 sunDir{0, 1, 0};
        double day = 1.0;                     // 0 at night .. 1 by day: how much of the light is the sun's
        double strength = 1.0;
    };
    // Measures the occlusion of the picture whose depth is `depth` (full resolution w x h). Leaves the
    // framebuffer and viewport to the caller.
    void compute(GLuint depth, int width, int height, const View& view);
    // Multiplies the picture `color` (full resolution, its depth `depth`) by the occlusion just measured,
    // taking of the four half-resolution values round each pixel those at its own distance.
    void apply(GLuint color, GLuint depth, int width, int height);
    size_t bytes() const { return size_t(w_) * size_t(h_) * 4u * 2u; }

private:
    void resize(int width, int height);
    int w_ = 0, h_ = 0;
    double nearM_ = 0.5;
    GLuint texA_ = 0, texB_ = 0, fboA_ = 0, fboB_ = 0;
    GLuint aoProgram_ = 0, blurProgram_ = 0, applyProgram_ = 0, vao_ = 0;
    GLuint applyFbo_ = 0, applyTarget_ = 0;
};

class Bloom {
public:
    Bloom();
    ~Bloom();
    Bloom(const Bloom&) = delete;
    Bloom& operator=(const Bloom&) = delete;

    // Builds the glow of the HDR picture `scene` (w x h): what is brighter than `threshold` spreads.
    void compute(GLuint scene, int width, int height, double threshold);
    GLuint result() const { return levels_.empty() ? 0 : levels_[0].tex; }
    size_t bytes() const;

private:
    struct Level {
        GLuint tex = 0, fbo = 0;
        int w = 0, h = 0;
    };
    void resize(int width, int height);
    int w_ = 0, h_ = 0;
    std::vector<Level> levels_;
    GLuint prefilterProgram_ = 0, downProgram_ = 0, upProgram_ = 0, vao_ = 0;
};

// Temporal antialiasing. The scene is drawn through a view moved by jitter(frame) (applyJitter), then
// resolve() blends it with what the frames before made of the same place: each pixel is followed back
// through the depth to where it was seen in the last frame, and that history is kept within the colours
// round the pixel now, and dropped where it showed something else (a nearer thing, or the sky), so that
// what moves leaves no trail. The picture now is taken at the pixels' centres, filtered from where the
// jitter put its samples, so that a still view settles; what is near and moves fast keeps more of the
// frame now and is sharpened more. What is drawn after the resolve (the ships, the HUD) is not in it.
class TemporalAntialiasing {
public:
    TemporalAntialiasing();
    ~TemporalAntialiasing();
    TemporalAntialiasing(const TemporalAntialiasing&) = delete;
    TemporalAntialiasing& operator=(const TemporalAntialiasing&) = delete;

    // The offset of the view at a frame, in pixels, each coordinate within half a pixel of the centre
    // (the Halton sequence of bases 2 and 3, eight frames long).
    static dvec3 jitter(uint64_t frame);
    // Moves the picture drawn by `viewProj` by `pixels` (x right, y up) of a picture of w x h.
    static Mat4 applyJitter(const Mat4& viewProj, const dvec3& pixels, int width, int height);

    struct View {
        Basis camera;
        double tanHalf = 0.5, aspect = 1.0;   // of the vertical field of view
        double nearKm = 0.0005;               // the projection's near plane (reversed, infinite depth)
        // A point relative to the camera now (metres, in the frame of the system) as it was relative to
        // the camera at the last frame: turn * p + shiftM. Points at infinity are turned only by
        // skyTurn (the sky does not turn with the ground the camera stands on).
        double turn[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};    // rows
        dvec3 shiftM;
        Mat4 previousViewProj;                // the last frame's, without its jitter
        bool reset = false;                   // the history shows nothing of this view
        dvec3 jitter;                         // the picture's jitter this frame, in pixels (jitter())
        GLuint objectMotion = 0;              // how far what moves of itself moved on the picture since the last
                                              // frame (two channels, normalized device coordinates); 0: nothing does
    };
    // Blends the picture `color` (its depth `depth`, w x h) with its history; the result is result().
    void resolve(GLuint color, GLuint depth, int width, int height, const View& view);
    GLuint result() const { return tex_[current_]; }
    // Draws the result, sharpened by `amount` (0 none .. 1), into the framebuffer bound, over all of it:
    // more where the picture moves and has been resampled from the frames before, less where it is still.
    void present(double amount);
    size_t bytes() const { return size_t(w_) * size_t(h_) * (8u * 2u + 1u); }

private:
    void resize(int width, int height);
    int w_ = 0, h_ = 0, current_ = 0;
    bool fresh_ = true;
    GLuint tex_[2] = {0, 0}, fbo_[2] = {0, 0}, motion_ = 0;
    GLuint program_ = 0, sharpenProgram_ = 0, vao_ = 0;
};

}  // namespace wx
