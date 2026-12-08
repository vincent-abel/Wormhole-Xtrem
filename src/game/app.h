// The game: window, ship controls, travel between the galaxy, stellar systems and planet surfaces.
#pragma once
#include <cstdint>
#include <string>

namespace wx {

struct Options {
    uint64_t seed = 42;
    int width = 1600, height = 900;
    bool fullscreen = false;
    bool hidden = false;          // no visible window (for screenshots)
    std::string scene;            // optional starting point: far, disk, system, orbit, surface
    bool hasPosition = false;     // start at these galactic coordinates (light-years)
    double posX = 0, posY = 0, posZ = 0;
    std::string screenshot;       // write a PPM image once everything is loaded, then quit
    double mouseX = -1, mouseY = -1;   // pretend the cursor is here (screenshots of the info bubble)
};

// Runs the game until the window is closed. Returns a process exit code.
int runGame(const Options& options);

}  // namespace wx
