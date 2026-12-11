#include "game/gate_ring.h"

#include <algorithm>
#include <cmath>

#include "core/math.h"
#include "world/address.h"

namespace wx {

double gateTransitSeconds(const Galaxy& galaxy, const dvec3& fromStarLy, const GateWorld& dest) {
    const double ly = length(Galaxy::starPosition(dest.star.cell, dest.starData) - fromStarLy);
    const double reach = std::log(std::max(ly, 64.0) / 64.0) / std::log(std::max(2.0 * galaxy.radius(), 128.0) / 64.0);
    return clampd(kTransitMinSeconds + kTransitSpanSeconds * reach, kTransitMinSeconds, kTransitMaxSeconds);
}

bool GateRing::dial(int symbol, const GateSituation& at) {
    if (state_ != State::Idle || int(dialled_.size()) >= kGateLength) return false;
    dialled_.push_back(uint8_t(symbol));
    host_.sound(Sound::Click);
    if (int(dialled_.size()) < kGateLength) return false;
    // Seven symbols: the gate starts locking them one by one.
    state_ = State::Dialling;
    shownAddress_ = dialled_;
    locks_ = 0;
    dialTarget_.reset();
    {
        GateAddress address;
        for (int i = 0; i < kGateLength; ++i) address.symbol[size_t(i)] = dialled_[size_t(i)];
        CellKey cell;
        GateWorld world;
        if (decodeGateAddress(address, cell) && gateWorldOfCell(*at.galaxy, cell, world) && !(world.star == at.system))
            dialTarget_ = PlanetKey{at.galaxyCell, world.star, world.planet};
    }
    startBandTurn();
    return true;
}

void GateRing::send(net::GateEventKind kind) {
    if (dialTarget_) host_.sendEvent(*dialTarget_, kind, locks_);
}

void GateRing::receive(net::GateEventKind kind, int locks) {
    if (state_ == State::Dialling || (state_ == State::Open && !incoming_)) return;   // busy dialling out
    switch (kind) {
        case net::GateEventKind::Lock:
            state_ = State::Idle;
            locks_ = std::clamp(locks, 1, kGateLength);
            clamping_ = true;
            lockFlash_ = 1.0;
            shownAddress_.clear();
            host_.sound(Sound::GateLock);
            break;
        case net::GateEventKind::Open:
            state_ = State::Open;
            incoming_ = true;
            closing_ = false;
            open_ = 0;
            age_ = 0;
            hold_ = kGateOpenSeconds + 5.0;     // the far side closes it
            locks_ = kGateLength;
            host_.sound(Sound::GateOpen);
            break;
        case net::GateEventKind::Close:
            if (state_ == State::Open) {
                state_ = State::Idle;
                closing_ = true;
                host_.sound(Sound::GateClose);
            }
            locks_ = 0;
            break;
    }
}

// Sets the band turning to bring the next sign of the address under the next lock.
void GateRing::startBandTurn() {
    bandFrom_ = bandTurn_ - std::floor(bandTurn_);
    bandTurn_ = bandFrom_;
    bandTravel_ = gateBandTravel(bandFrom_, shownAddress_[size_t(locks_)], locks_);
    turnSeconds_ = 1.1 + 1.8 * std::fabs(bandTravel_);
    clamping_ = false;
    timer_ = 0;
}

// In the tunnel between two gates: the far side is reached half-way, and the traveller steps out of
// it at the end, which sends a ring across the surface.
void GateRing::updateTunnel(double dt, double time) {
    if (transit_ <= 0) return;
    const double before = transit_;
    transit_ = std::max(0.0, transit_ - dt);
    if (before > transitSeconds_ * 0.5 && transit_ <= transitSeconds_ * 0.5) host_.arrive(dest_);
    if (transit_ <= 0) {
        exitTime_ = time;
        rippleAge_ = 0;
        rippleAt_[0] = 0;
        rippleAt_[1] = float(kGatePlatformM + 1.0 - kGateCentreHeightM);
    }
}

void GateRing::update(double dt, const GateSituation& at) {
    age_ += dt;
    rippleAge_ += dt;
    const double bandBefore = bandTurn_;
    if (state_ == State::Dialling) {
        timer_ += dt;
        if (!clamping_) {
            // The band starts slowly, runs, and slows down to stop with the sign under its lock.
            const double u = saturate(timer_ / turnSeconds_);
            bandTurn_ = bandFrom_ + bandTravel_ * (u * u * u * (u * (u * 6.0 - 15.0) + 10.0));
            if (u >= 1.0) {
                clamping_ = true;
                timer_ = 0;
                ++locks_;
                lockFlash_ = 1.0;
                host_.sound(Sound::GateLock);
                send(net::GateEventKind::Lock);
            }
        } else if (timer_ >= kClampSeconds) {
            if (locks_ < kGateLength) {
                startBandTurn();
            } else {
                GateAddress address;
                for (int i = 0; i < kGateLength; ++i) address.symbol[size_t(i)] = dialled_[size_t(i)];
                CellKey cell;
                const bool valid = decodeGateAddress(address, cell) && gateWorldOfCell(*at.galaxy, cell, dest_) && !(dest_.star == at.system);
                if (valid && host_.answers(dest_)) {
                    host_.opened(dest_);
                    state_ = State::Open;
                    incoming_ = false;
                    closing_ = false;
                    open_ = 0;
                    age_ = 0;
                    hold_ = kGateOpenSeconds;
                    host_.sound(Sound::GateOpen);
                    send(net::GateEventKind::Open);
                } else {
                    state_ = State::Idle;
                    locks_ = 0;
                    host_.message(valid ? "No answer: the gate of that world is dormant" : "No lock: this address leads nowhere");
                    host_.sound(Sound::GateFail);
                }
                dialled_.clear();
            }
        }
    } else if (state_ == State::Open) {
        hold_ -= dt;
        if (hold_ <= 0) {
            if (!incoming_) send(net::GateEventKind::Close);
            state_ = State::Idle;
            locks_ = 0;
            closing_ = true;
            host_.sound(Sound::GateClose);
        }
    }
    // The surface takes a little over three seconds to form, erupt and settle, and one to tear up.
    if (state_ == State::Open) open_ = std::min(1.0, open_ + dt / kGateSettleSeconds);
    else open_ = std::max(0.0, open_ - dt / 1.3);
    if (open_ <= 0) closing_ = false;
    lockFlash_ = std::max(0.0, lockFlash_ - dt * 2.5);
    // A lock bites on its sign to read it, then eases off so that the band can turn again; when the
    // seventh has read its sign, all seven clamp down and stay so while the gate is open.
    for (int i = 0; i < kGateLength; ++i) {
        const bool biting = state_ == State::Open || (clamping_ && i == locks_ - 1);
        const float wanted = i >= locks_ ? 0.0f : biting ? 1.0f : 0.3f;
        lockMove_[size_t(i)] += float(clampd(double(wanted) - lockMove_[size_t(i)], -dt / 0.6, dt / (kClampSeconds * 0.7)));
    }
    bandSpeed_ = dt > 0 ? std::fabs(bandTurn_ - bandBefore) / dt : 0.0;
}

void GateRing::enter(double seconds, float rippleX, float rippleY) {
    transitSeconds_ = seconds;
    transit_ = seconds;
    rippleAge_ = 0;
    rippleAt_[0] = rippleX;
    rippleAt_[1] = rippleY;
    host_.sound(Sound::GateTravel);
}

void GateRing::arrived() {
    state_ = State::Open;
    incoming_ = true;
    closing_ = false;
    shownAddress_.clear();      // an incoming traveller dialled from the other side
    open_ = 1.0;
    age_ = 1e3;                 // long open: no eruption on this side
    hold_ = 4.0 + transitSeconds_ * 0.5;
    locks_ = kGateLength;
    lockMove_.fill(1.0f);
}

void GateRing::reset() {
    state_ = State::Idle;
    open_ = 0;
    locks_ = 0;
    dialled_.clear();
}

}  // namespace wx
