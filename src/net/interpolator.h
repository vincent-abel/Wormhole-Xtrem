// Snapshot buffer and interpolation for remote ships and walkers.
// Pure C++20 (lives in wx_core) so it can be unit-tested without OpenGL or sockets.
#pragma once
#include <deque>
#include <unordered_map>
#include <vector>

#include "world/types.h"

namespace wx::net {

struct InterpConfig {
    double interpDelaySec = 0.100;
    double maxExtrapSec = 0.150;
    double staleTimeoutSec = 5.0;
};

class PlayerInterpolator {
public:
    explicit PlayerInterpolator(InterpConfig cfg = {}) : cfg_(cfg) {}

    void pushSnapshot(const RemotePlayerState& state, double localNowSec);
    void removePlayer(PlayerId id);
    void clear();
    void pruneStale(double localNowSec);

    std::vector<RemotePlayerState> sampleAll(double localNowSec) const;
    size_t playerCount() const { return tracks_.size(); }

private:
    struct Sample {
        RemotePlayerState state;
        double mappedLocalSec = 0.0;
    };
    struct Track {
        double anchorOffsetSec = 0.0;
        double lastHeardLocalSec = 0.0;
        std::deque<Sample> samples;
    };

    InterpConfig cfg_;
    std::unordered_map<PlayerId, Track> tracks_;
};

}  // namespace wx::net
