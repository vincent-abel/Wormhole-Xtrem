#include <cstdio>
#include <cstdlib>
#include <exception>
#include <string>

#include "game/app.h"

namespace {
void usage() {
    std::puts(
        "Wormhole Xtrem - a procedural galaxy to fly through\n"
        "\n"
        "  --seed N            galaxy seed (default 42); the same seed always gives the same galaxy\n"
        "  --size WxH          window size (default 1600x900)\n"
        "  --fullscreen        use the whole primary monitor\n"
        "  --scene NAME        start at: far, disk, system, orbit or surface\n"
        "  --pos X,Y,Z         start at these galactic coordinates, in light-years\n"
        "  --jump X,Y,Z        start with a hyperspace jump to these galactic coordinates\n"
        "  --screenshot-at S   with --screenshot: take it after S seconds instead of when loaded\n"
        "  --screenshot FILE   save a PPM image once loaded, then quit\n"
        "  --hidden            do not show the window (with --screenshot)\n"
        "  --mouse X,Y         pretend the cursor is at this pixel (with --screenshot)\n"
        "  --help              this text");
}
}  // namespace

int main(int argc, char** argv) {
    wx::Options opt;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        auto value = [&]() -> std::string {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "missing value after %s\n", a.c_str());
                std::exit(2);
            }
            return argv[++i];
        };
        if (a == "--help" || a == "-h") { usage(); return 0; }
        else if (a == "--seed") opt.seed = std::strtoull(value().c_str(), nullptr, 0);
        else if (a == "--size") { if (std::sscanf(value().c_str(), "%dx%d", &opt.width, &opt.height) != 2) { usage(); return 2; } }
        else if (a == "--fullscreen") opt.fullscreen = true;
        else if (a == "--hidden") opt.hidden = true;
        else if (a == "--scene") opt.scene = value();
        else if (a == "--pos") { if (std::sscanf(value().c_str(), "%lf,%lf,%lf", &opt.posX, &opt.posY, &opt.posZ) != 3) { usage(); return 2; } opt.hasPosition = true; }
        else if (a == "--jump") { if (std::sscanf(value().c_str(), "%lf,%lf,%lf", &opt.jumpX, &opt.jumpY, &opt.jumpZ) != 3) { usage(); return 2; } opt.hasJump = true; }
        else if (a == "--screenshot-at") opt.screenshotAt = std::atof(value().c_str());
        else if (a == "--screenshot") opt.screenshot = value();
        else if (a == "--mouse") { if (std::sscanf(value().c_str(), "%lf,%lf", &opt.mouseX, &opt.mouseY) != 2) { usage(); return 2; } }
        else { std::fprintf(stderr, "unknown option %s\n\n", a.c_str()); usage(); return 2; }
    }
    try {
        return wx::runGame(opt);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "fatal: %s\n", e.what());
        return 1;
    }
}
