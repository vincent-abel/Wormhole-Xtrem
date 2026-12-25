// Black hole: a full-screen pass that follows, for each pixel, the path of light round a hole that
// does not turn (Schwarzschild) or that turns (Kerr: the shadow is then flattened on the side that
// turns towards the viewer, and the disc, in the plane of its equator, comes closer in). It gives the shadow and its thin photon ring, the sky bent round the
// hole (sampled from a cube map of the background drawn round the camera), the accretion disc with the
// colours of its heat, brighter and bluer on the side that comes towards the viewer and reddened by the
// pull of the hole, its far side lifted over and under the shadow, and the jets of an active hole.
#pragma once
#include <epoxy/gl.h>

#include <functional>

#include "core/math.h"

namespace wx {

struct BlackHoleView {
    dvec3 camRs;            // camera position relative to the hole, in Schwarzschild radii
    Basis basis;
    double tanHalfFovY;
    double aspect;
    double pixelsPerRadian;
    dvec3 diskNormal;       // axis of the accretion disc; the gas turns counter-clockwise round it
    double discInner, discOuter;   // edges of the disc, in Schwarzschild radii
    double discTemp;        // kelvin, its hottest ring
    bool jets;
    double spin;            // a = J / (M c), 0 to 1, round diskNormal: the disc turns the same way
    double discTime;        // animates the gas, in units of r_s / c
    double fallSpeed;       // 0 hovering; else the camera's inward speed, as a fraction of c, past an observer at rest
    double whiteout;        // 0..1, the flash at the end of a fall
    double foregroundKm;    // scene pixels nearer than this, along their ray, are in front of the hole and kept
    double nearKm;          // near plane of the reversed depth of the scene
    bool cityWormhole = false;  // stabilized low-orbit city wormhole: luminous blue-gold photon-ringed lensing sphere
};

class BlackHoleRenderer {
public:
    BlackHoleRenderer();
    ~BlackHoleRenderer();
    BlackHoleRenderer(const BlackHoleRenderer&) = delete;
    BlackHoleRenderer& operator=(const BlackHoleRenderer&) = delete;

    // Draws the background (whatever `paint` draws, with the face's axes, view-projection, tangent of
    // its half angle, pixels per radian and size in pixels) into the cube map that the lensing samples,
    // and takes its stars out of it to be drawn as points. Each face is drawn a little wider than the
    // face, so that the stars on its edges are seen whole. All six faces when `all` or when the size changes, otherwise the next face in
    // turn (and only its mipmaps): the far sky hardly moves. Leaves the cube's framebuffer bound; the caller binds its own again.
    using SkyPainter = std::function<void(const Basis& face, const Mat4& viewProj, double tanHalf, double pixelsPerRadian, int size)>;
    void updateSky(int size, bool all, const SkyPainter& paint);

    // Reads the scene (colour and reversed depth, single-sampled) and draws the lensed result into the
    // bound framebuffer.
    void apply(GLuint sceneTexture, GLuint sceneDepth, const BlackHoleView& view);

    // Texels across a face of the sky cube for a view of `pixelsPerRadian`: as sharp as the screen.
    static int skySizeFor(double pixelsPerRadian);

private:
    void extractStars(int face);

    GLuint program_ = 0, vao_ = 0, noise_ = 0;
    GLuint starProgram_ = 0, diffuseProgram_ = 0;
    GLuint sky_ = 0, skyFbo_ = 0, skyDepth_ = 0;
    GLuint raw_ = 0;           // the face being drawn, with a margin of its neighbours round it
    GLuint rawStars_ = 0;      // the stars found in it, margin included
    GLuint skyDiffuse_ = 0;    // the sky without its stars
    GLuint stars_ = 0;         // the stars, one texel each, six layers
    GLuint starFbo_ = 0;
    GLuint faceViews_[12] = {};   // each face of the sky and of the sky without stars, to make its mipmaps alone
    int skySize_ = 0, nextFace_ = 0;
};

}  // namespace wx
