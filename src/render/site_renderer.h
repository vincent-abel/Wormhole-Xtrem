// Draws what stands on a gate site: the ring gate on its platform, the dialling console, the surface
// of an open gate, and, on worlds with a city, the buildings and the people in the streets.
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
    GLuint buildingProgram_ = 0, propProgram_ = 0, surfaceProgram_ = 0, peopleProgram_ = 0, noise_ = 0;
    GLuint cubeVao_ = 0, cubeVbo_ = 0, buildingVbo_ = 0;
    GLuint propVao_ = 0, propVbo_ = 0;
    GLuint surfaceVao_ = 0, surfaceVbo_ = 0;
    GLuint figureVao_ = 0, figureVbo_ = 0, peopleVbo_ = 0;
    GLsizei propCount_ = 0, figureCount_ = 0, surfaceCount_ = 0;
};

}  // namespace wx
