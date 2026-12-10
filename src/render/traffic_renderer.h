// The aircars of a city. Some fly round the blocks along the streets, each lane at its own height,
// leaning into the corners and slowing down for them; others are taxis that lift off from a roof,
// follow the streets to another roof, set down there, wait, and come back.
#pragma once
#include <epoxy/gl.h>

#include <vector>

#include "model/site_dressing.h"
#include "render/site_common.h"

namespace wx {

class TrafficRenderer {
public:
    TrafficRenderer();
    ~TrafficRenderer();
    TrafficRenderer(const TrafficRenderer&) = delete;
    TrafficRenderer& operator=(const TrafficRenderer&) = delete;

    // A building drawn from a model is landed on only where the model has a `pad` socket.
    void setSite(const Site& site, const model::SiteDressing& dressing = {});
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
    static Sample at(const Route& route, double time);

private:
    // Moves every car along its route for `dt` seconds. A car that would come too close to another
    // one slows down and lets it pass, or follows it; `yield` false makes them ignore each other.
    void advance(double dt, bool yield = true);

    std::vector<Route> routes_;
    std::vector<double> clock_;     // each car's own time along its route
    std::vector<double> pace_;      // 0..1, how fast that time runs: 1 unless the car is giving way
    std::vector<double> waited_;    // seconds it has stood still giving way
    double lastTime_ = -1;          // the site's time at the last advance
    GLuint program_ = 0, noise_ = 0;
    GLuint vao_[2] = {0, 0}, vbo_[2] = {0, 0}, instanceVbo_[2] = {0, 0};
    GLsizei count_[2] = {0, 0};
};

}  // namespace wx
