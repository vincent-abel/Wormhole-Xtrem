// Draws a gate site: its paved ground, the ring gate on its platform with the signs of the addresses,
// the dialling console, the surface of an open gate, and, on worlds with a city, the streets, the
// buildings, the people who walk there and the aircars that fly over them.
#pragma once
#include <epoxy/gl.h>
#include <vector>

#include "core/math.h"
#include "planet/site.h"

namespace wx {

struct SiteView {
    dvec3 originKm;           // the ground at the gate, relative to the camera
    dvec3 east, up, north;    // the site's axes in world space
    Mat4 viewProj;
    dvec3 sunDir;
    float sunColor[3];
    float skyColor[3];        // colour of the air, for ambient light and haze (black without air)
    double time;
    double gateOpen;          // 0 closed .. 1 open
    int locks;                // lamps lit on the ring, 0..7
    dvec3 cameraM;            // camera position in the site's own metres (x east, y up, z north)
    double planetRadiusM = 6.0e6;   // so the paving follows the curve of the ground
    double dial = 0;          // 1 while the gate is dialling
    double lockFlash = 0;     // 1 when a lamp has just locked, fading to 0
    int dialled[kGateLength] = {-1, -1, -1, -1, -1, -1, -1};   // signs to light on the ring
    float lawn[3] = {0.16f, 0.30f, 0.10f};   // colour of the planted lots
    dvec3 shipM;              // where the ship is, in the site's metres, and the way it points
    dvec3 shipDir{0, 0, 1};
    double shipShadow = 0;    // 0 = no shadow of the ship on the ground .. 1 = the ship stands on it
};

class SiteRenderer {
public:
    SiteRenderer();
    ~SiteRenderer();
    SiteRenderer(const SiteRenderer&) = delete;
    SiteRenderer& operator=(const SiteRenderer&) = delete;

    void setSite(const Site& site);
    void draw(const SiteView& view);

private:
    void setCommon(GLuint program, const SiteView& view) const;

    Site site_;
    GLuint groundProgram_ = 0, buildingProgram_ = 0, propProgram_ = 0, surfaceProgram_ = 0, peopleProgram_ = 0, craftProgram_ = 0, noise_ = 0;
    GLuint groundVao_ = 0, groundVbo_ = 0;
    GLuint craftVao_ = 0, craftVbo_ = 0, craftInstanceVbo_ = 0;
    GLuint cubeVao_ = 0, cubeVbo_ = 0, buildingVbo_ = 0;
    GLuint propVao_ = 0, propVbo_ = 0;
    GLuint surfaceVao_ = 0, surfaceVbo_ = 0;
    GLuint figureVao_ = 0, figureVbo_ = 0, peopleVbo_ = 0;
    GLsizei propCount_ = 0, figureCount_ = 0, surfaceCount_ = 0, groundCount_ = 0, craftCount_ = 0, boxCount_ = 0;
};

}  // namespace wx
