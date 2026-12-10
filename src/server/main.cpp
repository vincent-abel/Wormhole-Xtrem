#include "server/server.h"

#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "core/paths.h"

namespace {

volatile std::sig_atomic_t gRunning = 1;

void onSignal(int) { gRunning = 0; }

void printUsage(const char* argv0) {
    std::printf("Usage: %s [--host ADDR] [--port PORT] [--seed N] [--db PATH]\n", argv0);
}

}  // namespace

int main(int argc, char** argv) {
    wx::server::ServerConfig cfg;

    // The arguments in UTF-8, so that a --db path named with accents survives on Windows.
    const std::vector<std::string> args = wx::utf8Arguments(argc, argv);
    const int count = int(args.size());
    for (int i = 1; i < count; ++i) {
        const std::string& arg = args[i];
        auto nextArg = [&](const char* flag) -> const char* {
            if (i + 1 >= count) {
                std::fprintf(stderr, "Missing value for %s\n", flag);
                return nullptr;
            }
            return args[++i].c_str();
        };
        if (arg == "--host") {
            const char* v = nextArg("--host");
            if (!v) return 1;
            cfg.bindHost = v;
        } else if (arg == "--port") {
            const char* v = nextArg("--port");
            if (!v) return 1;
            cfg.port = uint16_t(std::strtoul(v, nullptr, 10));
        } else if (arg == "--seed") {
            const char* v = nextArg("--seed");
            if (!v) return 1;
            cfg.seed = std::strtoull(v, nullptr, 10);
        } else if (arg == "--db") {
            const char* v = nextArg("--db");
            if (!v) return 1;
            cfg.dbPath = v;
        } else if (arg == "--help" || arg == "-h") {
            printUsage(argv[0]);
            return 0;
        } else {
            std::fprintf(stderr, "Unknown option: %s\n", arg.c_str());
            printUsage(argv[0]);
            return 1;
        }
    }

    std::signal(SIGINT, onSignal);
    std::signal(SIGTERM, onSignal);

    wx::server::GameServer server;
    std::string error;
    if (!server.start(cfg, error)) {
        std::fprintf(stderr, "Failed to start server: %s\n", error.c_str());
        return 1;
    }

    const wx::PlanetKey& hub = server.hubPlanet();
    std::printf("wormhole-server listening on %s:%u (seed=%llu, db=%s, hub cell=%d,%d,%d planet=%d)\n",
                cfg.bindHost.c_str(), server.localPort(), static_cast<unsigned long long>(cfg.seed), cfg.dbPath.c_str(),
                hub.star.cell.x, hub.star.cell.y, hub.star.cell.z, hub.planet);
    std::fflush(stdout);

    while (gRunning) server.step(20);

    std::printf("Shutting down wormhole-server...\n");
    server.stop();
    return 0;
}
