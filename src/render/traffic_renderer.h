// The aircars of a city. Some fly round the blocks along the streets, each lane at its own height,
// leaning into the corners and slowing down for them; others are taxis that lift off from a roof,
// follow the streets to another roof, set down there, wait, and come back.
#pragma once
#include <epoxy/gl.h>

#include <vector>

#include "render/site_common.h"

namespace wx {

class TrafficRenderer {
public:
    TrafficRenderer();
    ~TrafficRenderer();
    TrafficRenderer(const TrafficRenderer&) = delete;
    TrafficRenderer& operator=(const TrafficRenderer&) = delete;

    void setSite(const Site& site);
    // The cars themselves, or the shadows they throw on the ground.
    void draw(const SiteView& view, bool shadows);

    // Where a car is along its route.
    struct Sample {
        float x, y, z;
        float heading;      // radians from north towards east
        float bank;         // radians, positive leaning to the right
        float pitch;        // radians, positive nose up
        float hover;        // 1 where the car hangs on its lifters (roofs), 0 in flight
        double time;        // seconds from the start of the route
    };
    struct Route {
        std::vector<Sample> samples;
        double period = 1, offset = 0;
        float paint[3] = {0.5f, 0.5f, 0.5f};
    };
    const std::vector<Route>& routes() const { return routes_; }
    static Sample at(const Route& route, double time);

private:
    std::vector<Route> routes_;
    GLuint program_ = 0, noise_ = 0;
    GLuint vao_[2] = {0, 0}, vbo_[2] = {0, 0}, instanceVbo_[2] = {0, 0};
    GLsizei count_[2] = {0, 0};
};

}  // namespace wx
