#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <sstream>
#include <string>
#include <vector>

#include "build/prefabs.h"
#include "core/paths.h"

#include "galaxy/universe.h"
#include "game/app.h"
#include "game/model_preview.h"
#include "game/settings.h"
#include "planet/civilization.h"

namespace {
void usage() {
    std::puts(
        "Relays of Dawn - an infinite procedural universe to explore and rebuild\n"
        "\n"
        "  --seed N            galaxy seed (default 42); the same seed always gives the same galaxy\n"
        "  --size WxH          window size (default 1600x900)\n"
        "  --fullscreen        use the whole primary monitor\n"
        "  --mute              no music and no sound effects\n"
        "  --no-shadows        no shadow maps of the sun (the city keeps its coarse shadows)\n"
        "  --no-ssao           no darkening of corners (screen-space ambient occlusion)\n"
        "  --no-bloom          no glow round bright lights\n"
        "  --no-taa            no temporal antialiasing (the far city and its edges shimmer more as the view moves)\n"
        "  --aa N              antialiasing samples per pixel: 1 (off), 2, 4 or 8 (default: the settings, 4)\n"
        "  --ship DESIGN       the ship's design for this run, modern, classic or runic (default: the settings, modern)\n"
        "  --cockpit           start in the cockpit view instead of the chase view\n"
        "  --look YAW,PITCH    for scripted checks: turn the view YAW degrees to the left and PITCH degrees up\n"
        "  --scene NAME        start at: far, disk, system, star, orbit, surface, tour, city, gate, gatetour,\n"
        "                      ship, portrait, settlement, bridge-call (--settlement bridge-call), lake, river, sea, outpost,\n"
        "                      outpost-night, resource, resource-ore, resource-debris,\n"
        "                      nebula, blackhole, stellarhole, activehole,\n"
        "                      capture or intergalactic (stellarhole: the nearest stellar black hole; activehole:\n"
        "                      the central hole if it blows jets, else the nearest stellar hole that does)\n"
        "                      (portrait: on foot, facing four passers-by from close)\n"
        "                      (resource: on foot, 8 m from energy cores on a world of a dormant gate's system;\n"
        "                      resource-ore: from a deposit; resource-debris: in a dead city. They are played\n"
        "                      by the rules, as with --play-rules; --planet TYPE asks for a kind of world)\n"
        "                      (settlement: the ship hovers by the settlement of a city world nearest to its gate\n"
        "                      of the kind given with --settlement; lake, river, sea: on foot on the bank)\n"
        "                      (wild-forest, wild-mountain, wild-meadow, wild-desert, wild-coast, wild-alien, wild-night,\n"
        "                      wild-herd, wild-birds, wild-fish: on foot in the open country among its plants or animals)\n"
        "  --from-height KM    the lake, river and sea scenes start in the ship instead, KM kilometres over the water\n"
        "  --slope DEG[,M]     for scripted checks: the surface scene lands near the landing place on ground that slopes\n"
        "                      about DEG degrees under the ship (up to 10, beyond which it stands level), so rough that\n"
        "                      a leg stretches or shortens by M metres or more if M is given\n"
        "                      (tour: a demonstration from interstellar space down to a city, then\n"
        "                      on foot through its gate)\n"
        "  --planet TYPE       planet used by the system, orbit, surface and tour scenes:\n"
        "                      lava, barren, desert, terran, ocean, ice, gas, icegiant, ringed, city, nightcity or gate;\n"
        "                      in the Milky Way also a planet of the Solar System by its name, mercury to neptune\n"
        "  --orbit-view AZ,EL,D  in the orbit scene, look at the planet from AZ degrees round its axis from\n"
        "                      the sun, EL degrees above its equator and D radii from its centre\n"
        "  --star-radii N      in the star scene, the distance to the star's centre, in radii of the star (default 10)\n"
        "  --star NAME         in the star scene, this famous star of the Milky Way instead of the Sun (e.g. Betelgeuse)\n"
        "  --bh-radii N        in the blackhole, stellarhole and activehole scenes, the distance to the hole, in Schwarzschild\n"
        "                      radii (default: where a jump to it ends, 20 for the Milky Way's)\n"
"  --bh-spin A         for checks: give every black hole the spin A, from 0 (Schwarzschild) to 0.998\n"
        "                      (default: its own, a half to nine tenths for the Milky Way's)\n"
        "  --ship-view E,N     where the ship scene stands, in metres east and north of the ship\n"
        "  --load              start from the saved position, in the universe of its seed\n"
        "  --lost-earth        start the 'Find Earth' quest stranded on the Milky Way outer arm\n"
        "  --save-file PATH    file where F5 saves the position and F9 or --load reads it\n"
        "                      (default: wormhole-xtrem/position.txt in your data directory)\n"
        "  --save-at S         for scripted checks: save the position S seconds after the start\n"
        "  --walk SPEED        for scripted checks: on foot, walk straight ahead at SPEED metres per second\n"
        "  --settings-file PATH  file where the sound levels and the keys are kept\n"
        "  --bookmarks-file PATH file where the bookmarked places are kept\n"
        "  --known-file PATH     file where the places found with the probes are kept\n"
        "  --probes N[,STEP]     for scripted checks: launch the probes and scan N times from radius step STEP,\n"
        "                        each time centred on the best signature one step tighter\n"
        "  --progress-file PATH  file where the fuel, the cores, the materials, the gates lit and the names are kept\n"
        "  --press LIST          for scripted checks: keys pressed by themselves, as in interact@5,jump@8 or interact@3+20 (held);\n"
        "                      also click, enter and key:X, for a digit or a capital letter\n"
        "  --play-rules          for scripted checks: a scene plays by the rules (dormant gates, fuel, materials)\n"
        "  --fog                 for scripted checks: a scene knows only what a pilot would (its cities unscanned)\n"
        "  --assets DIR          where the game's files are (default: $WORMHOLE_ASSETS, or assets near the program)\n"
        "  --model FILE        look at this model (.glb or .gltf), alone on the plaza of a city: its prefab\n"
        "                      when it holds one, else its first model\n"
        "  --prefab NAME       the same with a prefab or a model of the library (assets/models)\n"
        "  --model-camera X,Y,Z,YAW,PITCH,FOV  where that is seen from: metres east, up and north of the gate\n"
        "                      (the model stands 120 m north of it), degrees east of north and up, field of view\n"
        "  --model-seed N      which draw of its variants, optional parts and tints is shown (default 0)\n"
        "  --model-texture-size N  halve the pictures of the models down to N pixels a side (default 2048)\n"
        "  --no-models         do not use the models of the library: every building in its built-in shapes\n"
        "  --era ERA             on the world of the gate, show this era instead of its own:\n"
        "                        prehistoric, medieval, industrial or scifi\n"
        "  --state STATE         and this state: wild, ruins, outpost or metropolis\n"
        "  --gate-style STYLE    override portal architecture: arch or relay\n"
        "  --outpost-style STYLE outpost architectural style: orbital, frontier or monolith (default orbital)\n"
        "  --people NAME         every world with a civilization built by this people: human, oomri (shell domes,\n"
        "                        six legs), vessik (crystal, three legs) or taluun (terraces and floating platforms)\n"
        "  --settlement KIND     the settlement scene's kind: hamlet, village, town, city or metropolis (default village),\n"
        "                        cluster: the place with the most others near it, gate: the gate city, or bridge\n"
        "                        or bridge-foot: the bridge nearest to the gate city, bridge-call: on foot beside\n"
        "                        a ramp of the bridge whose banks are flattest and clearest, calling the ship\n"
        "                        parked on the other side of it, shore: low over the water a settlement looks\n"
        "                        down on, facing it\n"
        "  --settlement-view D,H the settlement scene's camera: D metres from the settlement's centre, H metres up\n"
        "  --portrait-first N    in the portrait scene, the figure of the cast that stands first in the row\n"
        "                      (default: wormhole-xtrem/settings.txt in your configuration directory)\n"
        "  --lesson N          play lesson N of the tutorial (1 to 6)\n"
        "  --menu NAME         for scripted checks: start with a menu open (title, main, audio, keys, galaxy, multiplayer, bookmarks, tutorial, guide or guide:N;\n"
        "                      hud-bookmarks: the bookmarks list of the HUD)\n"
        "  --panels LIST       for scripted checks: start with these panels shown, separated by commas:\n"
        "                      help, details, directory, chat (a sample conversation), console (on foot),\n"
        "                      dscan (the directional scanner), discoverers (the directory's second tab),\n"
        "                      naming (the field that names the world the ship is near)\n"
        "  --portrait-view WHO,D  in the portrait scene, stand D metres in front of figure WHO (0 to 3)\n"
        "  --fly SPEED         for scripted checks: the ship flies straight ahead at SPEED metres per second\n"
        "  --gate-view E,N,YAW,PITCH  in the scenes on foot, stand E metres east and N metres north of the\n"
        "                      gate, looking YAW degrees east of north and PITCH degrees up\n"
        "  --record DIR        save every frame into DIR as PPM images, 30 per simulated second\n"
        "  --record-seconds S  length of a recording (default 40)\n"
        "  --frame-log FILE    write the time of every frame and of its slowest parts to FILE\n"
        "                      (also $WORMHOLE_FRAME_LOG)\n"
        "                      ($WORMHOLE_GL_DEBUG set: a debug context, its errors and warnings on stderr)\n"
        "  --galaxy X,Y,Z      start in the galaxy of this universe cell instead of the home galaxy\n"
        "  --jump-galaxy X,Y,Z start with a hyperspace jump to the galaxy of this universe cell\n"
        "  --list-galaxies     print the galaxies around the home galaxy and quit\n"
        "  --pos X,Y,Z         start at these galactic coordinates, in light-years\n"
        "  --jump X,Y,Z        start with a hyperspace jump to these galactic coordinates\n"
        "  --time-of-day H     start a scene at this hour by the sun at its place (0 to 24; 12 is noon)\n"
        "  --time-scale X      game seconds per second: planets turn X times faster than real ones\n"
        "                      (default 60: a 24-hour day lasts 24 minutes; 0 stops the clock, which is\n"
        "                      also the default for a --screenshot taken once loaded)\n"
        "  --clock S           the world's clock at the start, in game seconds (default 0)\n"
        "  --trace-place       for scripted checks: print every second where the pilot and the parked ship\n"
        "                      stand on the ground of the nearest planet, which turns\n"
        "  --screenshot-at S   with --screenshot: take it after S seconds instead of when loaded\n"
        "  --screenshot FILE   save a PPM image once loaded, then quit (the same command always gives\n"
        "                      the same picture: the world steps a sixtieth of a second a frame;\n"
        "                      in the capture scene, 1.25 s into the five-second fall into the hole)\n"
        "  --hidden            do not show the window (with --screenshot)\n"
        "  --no-hud            for scripted checks: draw no HUD, so that a place is seen without its\n"
        "                      reticle and instruments over it (with --screenshot)\n"
        "  --precompile        make the textures and shaders kept in the cache directory, then quit\n"
        "  --mouse X,Y         pretend the cursor is at this pixel (with --screenshot)\n"
        "  --server HOST[:PORT]  connect to a persistent multiplayer server (default port 7777)\n"
        "  --name PSEUDO         player display name for multiplayer (default Pilot)\n"
        "  --offline             stay offline (ignore --server)\n"
        "  --help              this text");
}
}  // namespace

int main(int argc, char** argv) {
    wx::Options opt;
    bool listGalaxies = false;
    // The arguments in UTF-8, so that the paths given on the command line survive on Windows.
    const std::vector<std::string> args = wx::utf8Arguments(argc, argv);
    const int count = int(args.size());
    for (int i = 1; i < count; ++i) {
        const std::string a = args[i];
        auto value = [&]() -> std::string {
            if (i + 1 >= count) {
                std::fprintf(stderr, "missing value after %s\n", a.c_str());
                std::exit(2);
            }
            return args[++i];
        };
        if (a == "--help" || a == "-h") { usage(); return 0; }
        else if (a == "--seed") opt.seed = std::strtoull(value().c_str(), nullptr, 0);
        else if (a == "--size") { if (std::sscanf(value().c_str(), "%dx%d", &opt.width, &opt.height) != 2) { usage(); return 2; } }
        else if (a == "--fullscreen") opt.fullscreen = true;
        else if (a == "--cockpit") opt.cockpit = true;
        else if (a == "--look") { if (std::sscanf(value().c_str(), "%lf,%lf", &opt.lookYaw, &opt.lookPitch) != 2) { usage(); return 2; } }
        else if (a == "--mute") opt.mute = true;
        else if (a == "--hidden") opt.hidden = true;
        else if (a == "--no-hud") opt.noHud = true;
        else if (a == "--precompile") { opt.precompile = opt.hidden = opt.mute = true; if (opt.scene.empty()) opt.scene = "city"; }
        else if (a == "--no-shadows") opt.noShadows = true;
        else if (a == "--no-ssao") opt.noAmbientOcclusion = true;
        else if (a == "--no-bloom") opt.noBloom = true;
        else if (a == "--no-taa") opt.noTemporalAA = true;
        else if (a == "--aa") { const int n = std::atoi(value().c_str()); opt.antialiasing = n >= 8 ? 8 : (n >= 4 ? 4 : (n >= 2 ? 2 : 1)); }
        else if (a == "--ship") {
            opt.ship = value();
            wx::ShipDesign design;
            if (!wx::parseShipDesign(opt.ship, design)) {
                std::fprintf(stderr, "unknown ship design '%s' (expected modern, classic or runic)\n", opt.ship.c_str());
                return 2;
            }
        }
        else if (a == "--scene") {
            opt.scene = value();
            // The scene that checks a called ship's way over a bridge is a settlement scene of its own.
            if (opt.scene == "bridge-call") opt.scene = "settlement", opt.settlement = "bridge-call";
        }
        else if (a == "--pos") { if (std::sscanf(value().c_str(), "%lf,%lf,%lf", &opt.posX, &opt.posY, &opt.posZ) != 3) { usage(); return 2; } opt.hasPosition = true; }
        else if (a == "--jump") { if (std::sscanf(value().c_str(), "%lf,%lf,%lf", &opt.jumpX, &opt.jumpY, &opt.jumpZ) != 3) { usage(); return 2; } opt.hasJump = true; }
        else if (a == "--galaxy") { if (std::sscanf(value().c_str(), "%lld,%lld,%lld", &opt.galaxyX, &opt.galaxyY, &opt.galaxyZ) != 3) { usage(); return 2; } opt.hasGalaxy = true; }
        else if (a == "--jump-galaxy") { if (std::sscanf(value().c_str(), "%lld,%lld,%lld", &opt.jumpGalaxyX, &opt.jumpGalaxyY, &opt.jumpGalaxyZ) != 3) { usage(); return 2; } opt.hasJumpGalaxy = true; }
        else if (a == "--list-galaxies") listGalaxies = true;
        else if (a == "--planet") opt.planetType = value();
        else if (a == "--settlement") opt.settlement = value();
        else if (a == "--settlement-view") { if (std::sscanf(value().c_str(), "%lf,%lf", &opt.settlementViewM, &opt.settlementViewHeightM) != 2) { usage(); return 2; } }
        else if (a == "--orbit-view") { if (std::sscanf(value().c_str(), "%lf,%lf,%lf", &opt.orbitViewAzimuth, &opt.orbitViewElevation, &opt.orbitViewDistance) != 3) { usage(); return 2; } opt.hasOrbitView = true; }
        else if (a == "--star") opt.starName = value();
        else if (a == "--star-radii") opt.starRadii = std::atof(value().c_str());
        else if (a == "--bh-radii") opt.bhRadii = std::atof(value().c_str());
        else if (a == "--bh-spin") opt.bhSpin = std::clamp(std::atof(value().c_str()), 0.0, 0.998);
        else if (a == "--load") opt.load = true;
        else if (a == "--lost-earth") opt.lostEarth = true;
        else if (a == "--save-file") opt.saveFile = value();
        else if (a == "--save-at") opt.saveAt = std::atof(value().c_str());
        else if (a == "--from-height") opt.fromHeightKm = std::atof(value().c_str());
        else if (a == "--slope") {
            if (std::sscanf(value().c_str(), "%lf,%lf", &opt.slopeDeg, &opt.roughM) < 1) { usage(); return 2; }
            opt.slopeDeg = std::clamp(opt.slopeDeg, 0.0, 10.0);
        }
        else if (a == "--walk") opt.walkMS = std::atof(value().c_str());
        else if (a == "--menu") opt.menu = value();
        else if (a == "--lesson") opt.lesson = std::atoi(value().c_str());
        else if (a == "--panels") opt.panels = value();
        else if (a == "--settings-file") opt.settingsFile = value();
        else if (a == "--bookmarks-file") opt.bookmarksFile = value();
        else if (a == "--known-file") opt.knownFile = value();
        else if (a == "--progress-file") opt.progressFile = value();
        else if (a == "--press") {
            // "interact@5,fast@2+3": the action, when, and how long it stays down.
            std::istringstream list(value());
            for (std::string one; std::getline(list, one, ',');) {
                wx::Options::KeyPress press;
                const size_t at = one.find('@'), plus = one.find('+', at == std::string::npos ? 0 : at);
                press.action = one.substr(0, at);
                bool known = press.action == "click" || press.action == "enter" || (press.action.rfind("key:", 0) == 0 && press.action.size() == 5);
                for (int i = 0; i < wx::kActionCount; ++i) known = known || press.action == wx::actionInfo(wx::Action(i)).id;
                if (at == std::string::npos || !known) { std::fprintf(stderr, "--press expects action@seconds[+held], with the actions of the settings file: '%s'\n", one.c_str()); return 2; }
                press.at = std::atof(one.c_str() + at + 1);
                if (plus != std::string::npos) press.seconds = std::atof(one.c_str() + plus + 1);
                opt.presses.push_back(press);
            }
        }
        else if (a == "--play-rules") opt.playRules = true;
        else if (a == "--fog") opt.fog = true;
        else if (a == "--probes") { if (std::sscanf(value().c_str(), "%d,%d", &opt.probeScans, &opt.probeStep) < 1 || opt.probeScans < 0) { usage(); return 2; } }
        else if (a == "--assets") opt.assetsDir = value();
        else if (a == "--model") { opt.modelFile = value(); opt.scene = "model"; }
        else if (a == "--prefab") { opt.prefab = value(); opt.scene = "model"; }
        else if (a == "--model-camera") {
            wx::PreviewCamera camera;
            opt.modelCamera = value();
            if (!wx::parsePreviewCamera(opt.modelCamera, camera)) { std::fprintf(stderr, "--model-camera expects x,y,z,yaw,pitch,fov (fov 5 to 150)\n"); return 2; }
        }
        else if (a == "--model-seed") opt.modelSeed = std::strtoull(value().c_str(), nullptr, 10);
        else if (a == "--model-texture-size") opt.modelTextureSize = std::clamp(std::atoi(value().c_str()), 16, 16384);
        else if (a == "--no-models") opt.noModels = true;
        else if (a == "--era" || a == "--state") {
            const std::string v = value();
            wx::CivilizationEra era;
            wx::SettlementState state;
            if (a == "--era" ? !wx::parseCivilizationEra(v.c_str(), era) : !wx::parseSettlementState(v.c_str(), state)) {
                std::fprintf(stderr, "unknown %s '%s' (expected %s)\n", a.c_str() + 2, v.c_str(),
                             a == "--era" ? "prehistoric, medieval, industrial or scifi" : "wild, ruins, outpost or metropolis");
                return 2;
            }
            (a == "--era" ? opt.era : opt.state) = v;
        }
        else if (a == "--people") {
            const std::string v = value();
            wx::People people;
            if (!wx::parsePeople(v.c_str(), people)) {
                std::fprintf(stderr, "unknown people '%s' (expected human, oomri, vessik or taluun)\n", v.c_str());
                return 2;
            }
            opt.people = v;
        }
        else if (a == "--portrait-first") opt.portraitFirst = std::atoi(value().c_str());
        else if (a == "--portrait-view") { if (std::sscanf(value().c_str(), "%d,%lf", &opt.portraitWho, &opt.portraitDistance) != 2) { usage(); return 2; } }
        else if (a == "--fly") opt.flyMS = std::atof(value().c_str());
        else if (a == "--gate-style") {
            const std::string v = value();
            if (v != "arch" && v != "relay") {
                std::fprintf(stderr, "unknown gate-style '%s' (expected arch or relay)\n", v.c_str());
                return 2;
            }
            opt.gateStyle = v;
        }
        else if (a == "--outpost-style") {
            const std::string v = value();
            wx::build::OutpostStyle style;
            if (!wx::build::parseOutpostStyle(v.c_str(), style)) {
                std::fprintf(stderr, "unknown outpost-style '%s' (expected orbital, frontier or monolith)\n", v.c_str());
                return 2;
            }
            opt.outpostStyle = v;
        }
        else if (a == "--gate-view") { if (std::sscanf(value().c_str(), "%lf,%lf,%lf,%lf", &opt.gateViewEast, &opt.gateViewNorth, &opt.gateViewYaw, &opt.gateViewPitch) != 4) { usage(); return 2; } opt.hasGateView = true; }
        else if (a == "--ship-view") { if (std::sscanf(value().c_str(), "%lf,%lf", &opt.shipViewEast, &opt.shipViewNorth) != 2) { usage(); return 2; } }
        else if (a == "--record") opt.record = value();
        else if (a == "--frame-log") opt.frameLog = value();
        else if (a == "--record-seconds") opt.recordSeconds = std::atof(value().c_str());
        else if (a == "--time-of-day") opt.timeOfDay = std::atof(value().c_str());
        else if (a == "--time-scale") opt.timeScale = std::max(std::atof(value().c_str()), 0.0);
        else if (a == "--trace-place") opt.tracePlace = true;
        else if (a == "--clock") opt.clock = std::max(std::atof(value().c_str()), 0.0);
        else if (a == "--screenshot-at") opt.screenshotAt = std::atof(value().c_str());
        else if (a == "--screenshot") opt.screenshot = value();
        else if (a == "--mouse") { if (std::sscanf(value().c_str(), "%lf,%lf", &opt.mouseX, &opt.mouseY) != 2) { usage(); return 2; } }
        else if (a == "--server") {
            const std::string v = value();
            const size_t colon = v.rfind(':');
            if (colon == std::string::npos) {
                opt.serverHost = v;
                opt.serverPort = 7777;
            } else {
                opt.serverHost = v.substr(0, colon);
                const std::string portStr = v.substr(colon + 1);
                char* end = nullptr;
                const long port = std::strtol(portStr.c_str(), &end, 10);
                if (opt.serverHost.empty() || portStr.empty() || !end || *end != '\0' || port < 1 || port > 65535) {
                    usage();
                    return 2;
                }
                opt.serverPort = uint16_t(port);
            }
        }
        else if (a == "--name") opt.playerName = value();
        else if (a == "--offline") opt.offline = true;
        else { std::fprintf(stderr, "unknown option %s\n\n", a.c_str()); usage(); return 2; }
    }
    if (listGalaxies) {
        wx::Universe universe(opt.seed);
        const wx::GalaxyDesc home = universe.home();
        std::puts("cell (x,y,z)      distance      diameter  type");
        for (long long x = -2; x <= 2; ++x)
            for (long long y = -2; y <= 2; ++y)
                for (long long z = -2; z <= 2; ++z) {
                    auto g = universe.galaxyAt({x, y, z});
                    if (!g) continue;
                    std::printf("%3lld,%3lld,%3lld  %9.0f ly  %7.0f ly  %-26s %-6s %s\n", x, y, z, wx::length(wx::Universe::separation(home, *g)),
                                2.0 * g->params.radius, wx::galaxyTypeName(g->params.type), g->classLabel.c_str(), g->name.c_str());
                }
        return 0;
    }
    try {
        return wx::runGame(opt);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "fatal: %s\n", e.what());
        return 1;
    }
}
