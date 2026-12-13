#include "net/interpolator.h"

#include <algorithm>
#include <cmath>

namespace wx::net {

namespace {

constexpr size_t kMaxSamplesPerPlayer = 16;

Quat safeNormalize(const Quat& q) {
    const double len2 = q.w * q.w + q.x * q.x + q.y * q.y + q.z * q.z;
    if (len2 <= 1e-18 || !std::isfinite(len2)) return Quat{};
    const double inv = 1.0 / std::sqrt(len2);
    return {q.w * inv, q.x * inv, q.y * inv, q.z * inv};
}

Quat slerpQuat(const Quat& qa, const Quat& qb, double t) {
    Quat a = safeNormalize(qa);
    Quat b = safeNormalize(qb);
    double d = a.w * b.w + a.x * b.x + a.y * b.y + a.z * b.z;
    if (d < 0.0) {
        b = {-b.w, -b.x, -b.y, -b.z};
        d = -d;
    }
    if (d > 0.9995) {
        return safeNormalize({lerp(a.w, b.w, t), lerp(a.x, b.x, t), lerp(a.y, b.y, t), lerp(a.z, b.z, t)});
    }
    const double theta0 = std::acos(clampd(d, -1.0, 1.0));
    const double sin0 = std::sin(theta0);
    if (sin0 <= 1e-12) return a;
    const double theta = theta0 * t;
    const double s1 = std::sin(theta) / sin0;
    const double s0 = std::cos(theta) - d * s1;
    return safeNormalize({s0 * a.w + s1 * b.w, s0 * a.x + s1 * b.x, s0 * a.y + s1 * b.y, s0 * a.z + s1 * b.z});
}

}  // namespace

void PlayerInterpolator::pushSnapshot(const RemotePlayerState& state, double localNowSec) {
    const double serverSec = double(state.serverTimeMs) * 0.001;
    auto& track = tracks_[state.id];
    const bool freshTrack = track.samples.empty() || track.samples.back().state.zone != state.zone;
    if (freshTrack) {
        track.samples.clear();
        track.anchorOffsetSec = localNowSec - serverSec;
        track.lastHeardLocalSec = localNowSec;
        track.samples.push_back({state, localNowSec});
        return;
    }

    if (state.serverTimeMs <= track.samples.back().state.serverTimeMs) {
        return;
    }

    const double observedOffset = localNowSec - serverSec;
    if (observedOffset < track.anchorOffsetSec) {
        track.anchorOffsetSec = observedOffset;
    } else {
        track.anchorOffsetSec = lerp(track.anchorOffsetSec, observedOffset, 0.05);
    }

    double mappedSec = serverSec + track.anchorOffsetSec;
    const double prevMapped = track.samples.back().mappedLocalSec;
    if (mappedSec <= prevMapped) mappedSec = prevMapped + 1e-6;

    track.lastHeardLocalSec = localNowSec;
    track.samples.push_back({state, mappedSec});
    while (track.samples.size() > kMaxSamplesPerPlayer) track.samples.pop_front();
}

void PlayerInterpolator::removePlayer(PlayerId id) { tracks_.erase(id); }

void PlayerInterpolator::clear() { tracks_.clear(); }

void PlayerInterpolator::pruneStale(double localNowSec) {
    for (auto it = tracks_.begin(); it != tracks_.end();) {
        if (localNowSec - it->second.lastHeardLocalSec > cfg_.staleTimeoutSec) {
            it = tracks_.erase(it);
        } else {
            ++it;
        }
    }
}

std::vector<RemotePlayerState> PlayerInterpolator::sampleAll(double localNowSec) const {
    std::vector<RemotePlayerState> out;
    out.reserve(tracks_.size());
    const double targetSec = localNowSec - cfg_.interpDelaySec;

    for (const auto& [id, track] : tracks_) {
        (void)id;
        if (track.samples.empty()) continue;

        if (track.samples.size() == 1 || targetSec <= track.samples.front().mappedLocalSec) {
            RemotePlayerState s = track.samples.front().state;
            s.rot = safeNormalize(s.rot);
            if (track.samples.size() == 1 && targetSec > track.samples.front().mappedLocalSec) {
                const double dt = clampd(targetSec - track.samples.front().mappedLocalSec, 0.0, cfg_.maxExtrapSec);
                s.posKm = s.posKm + s.velKmS * dt;
            }
            out.push_back(s);
            continue;
        }

        if (targetSec >= track.samples.back().mappedLocalSec) {
            RemotePlayerState s = track.samples.back().state;
            s.rot = safeNormalize(s.rot);
            const double dt = clampd(targetSec - track.samples.back().mappedLocalSec, 0.0, cfg_.maxExtrapSec);
            s.posKm = s.posKm + s.velKmS * dt;
            out.push_back(s);
            continue;
        }

        for (size_t i = 0; i + 1 < track.samples.size(); ++i) {
            const Sample& a = track.samples[i];
            const Sample& b = track.samples[i + 1];
            if (targetSec <= b.mappedLocalSec) {
                const double span = std::max(1e-9, b.mappedLocalSec - a.mappedLocalSec);
                const double u = clampd((targetSec - a.mappedLocalSec) / span, 0.0, 1.0);
                RemotePlayerState s = b.state;
                s.onFoot = u < 0.5 ? a.state.onFoot : b.state.onFoot;
                s.posKm = a.state.posKm + (b.state.posKm - a.state.posKm) * u;
                s.velKmS = a.state.velKmS + (b.state.velKmS - a.state.velKmS) * u;
                s.rot = slerpQuat(a.state.rot, b.state.rot, u);
                s.thrust = float(lerp(a.state.thrust, b.state.thrust, u));
                s.gear = float(lerp(a.state.gear, b.state.gear, u));
                for (int k = 0; k < kNetShipFeet; ++k) s.legM[k] = float(lerp(a.state.legM[k], b.state.legM[k], u));
                s.walked = float(lerp(a.state.walked, b.state.walked, u));
                out.push_back(s);
                break;
            }
        }
    }

    return out;
}

}  // namespace wx::net
