// The ring gate of the system the traveller is in: its console's dialled signs, the band of signs
// turning under the seven locks, the surface that forms, holds and tears up, a call coming in from
// another gate, and the tunnel between two gates.
//
// The ring keeps its own state. It is told where it stands with each call (GateSituation) and
// reports through a few calls (GateHost).
#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "audio/synth.h"
#include "galaxy/galaxy.h"
#include "net/protocol.h"
#include "planet/site.h"
#include "world/types.h"

namespace wx {

// How long an opened gate stays open.
inline constexpr double kGateOpenSeconds = 38.0;
// A lock: the band turns for 1.1 to 2.0 s according to the way to go, then the jaws take 0.8 s to
// close.
inline constexpr double kClampSeconds = 0.8;
// Crossing a gate takes from 3 s in its tunnel, to a neighbouring cell, to 13 s across the galaxy;
// the far side is reached half-way. The light of the surface fades in the first seconds, and the
// window on the far world opens in the last ones.
inline constexpr double kTransitMinSeconds = 3.0, kTransitSpanSeconds = 10.0, kTransitMaxSeconds = 15.0;
inline constexpr double kTransitEnterSeconds = 0.55, kTransitExitSeconds = 1.1;

// How long the tunnel from a star to a gate world takes. The longer the way between the two stars,
// the longer the tunnel: the time grows with the logarithm of the distance, from the 64 light-years
// between neighbouring cells to the galaxy's diameter.
double gateTransitSeconds(const Galaxy& galaxy, const dvec3& fromStarLy, const GateWorld& dest);

// Where the ring stands.
struct GateSituation {
    const Galaxy* galaxy = nullptr;    // to read where an address leads
    GalaxyCell galaxyCell;             // the galaxy it is in
    StarId system;                     // the system it is in
    double time = 0;                   // seconds of game time
};

// What the ring tells the game.
class GateHost {
public:
    virtual void sound(Sound sound) = 0;
    virtual bool answers(const GateWorld& dest) const = 0;  // whether the gate of that world is lit
    // A lock, the surface forming or closing, sent to the dialled gate through the server.
    virtual void sendEvent(const PlanetKey& to, net::GateEventKind kind, int locks) = 0;
    virtual void message(const std::string& text) = 0;      // shown to the traveller at the gate
    virtual void opened(const GateWorld& dest) = 0;         // the surface formed towards this world
    virtual void arrive(const GateWorld& dest) = 0;         // half-way through the tunnel: the far side

protected:
    ~GateHost() = default;
};

class GateRing {
public:
    enum class State { Idle, Dialling, Open };

    explicit GateRing(GateHost& host) : host_(host) {}

    // Each frame. The tunnel first, the whole of the time; the ring itself only while the system
    // has a gate.
    void updateTunnel(double dt, double time);
    void update(double dt, const GateSituation& at);

    // The console. A sign is taken only while the ring is idle; the seventh starts the dialling,
    // and then dial returns true.
    bool dial(int symbol, const GateSituation& at);
    void clearDialled() { dialled_.clear(); }
    void eraseLastSign() {
        if (!dialled_.empty()) dialled_.pop_back();
    }
    void presetDialled(const std::vector<uint8_t>& signs) { dialled_ = signs; }   // for scripted views

    // A call from another gate to this one: its locks close one by one as the far side's do, then
    // the surface forms. It only receives: nobody can go back through it.
    void receive(net::GateEventKind kind, int locks);

    // The traveller walks into the open surface: the tunnel of `seconds`, entered at a point of the
    // surface (across, up from the ring's centre, in metres).
    void enter(double seconds, float rippleX, float rippleY);
    // On the far side: the gate behind, open a moment, then closing.
    void arrived();
    // Entering another system: the ring there is idle.
    void reset();

    State state() const { return state_; }
    double open() const { return open_; }                 // 0 closed .. 1 settled, can be crossed
    double age() const { return age_; }                   // seconds since the surface formed
    bool closing() const { return closing_; }             // the surface is tearing up
    bool incoming() const { return incoming_; }           // the open gate only receives
    int locks() const { return locks_; }
    double lockFlash() const { return lockFlash_; }       // 1 when a lamp has just locked, fading to 0
    const std::array<float, kGateLength>& lockMove() const { return lockMove_; }   // each lock: 0 released .. 1 clamped
    double bandTurn() const { return bandTurn_; }         // the band of signs, in turns
    double bandSpeed() const { return bandSpeed_; }       // in turns a second
    const std::vector<uint8_t>& dialled() const { return dialled_; }        // signs entered so far
    const std::vector<uint8_t>& shownAddress() const { return shownAddress_; }   // signs lit on the ring
    const GateWorld& dest() const { return dest_; }
    double transit() const { return transit_; }           // seconds left in the tunnel (0: not in it)
    double transitSeconds() const { return transitSeconds_; }
    double exitTime() const { return exitTime_; }         // when the traveller last stepped out of a gate
    double rippleAge() const { return rippleAge_; }       // seconds since something crossed the surface
    const float* rippleAt() const { return rippleAt_; }

private:
    void startBandTurn();
    void send(net::GateEventKind kind);

    GateHost& host_;
    State state_ = State::Idle;
    std::vector<uint8_t> dialled_, shownAddress_;
    double lockFlash_ = 0;
    int locks_ = 0;
    double timer_ = 0, open_ = 0, hold_ = 0;
    double bandTurn_ = 0, bandFrom_ = 0, bandTravel_ = 0;
    double turnSeconds_ = 1, bandSpeed_ = 0;
    bool clamping_ = false;               // dialling: the band has stopped and the lock is closing on its sign
    std::array<float, kGateLength> lockMove_{};
    double age_ = 1e9;
    bool closing_ = false;
    bool incoming_ = false;
    double transit_ = 0, exitTime_ = -1e9, transitSeconds_ = kTransitMinSeconds;
    double rippleAge_ = 1e9;
    float rippleAt_[2] = {0, 0};
    GateWorld dest_;
    // The world being dialled, known from the moment the seven signs are in, so that its gate can be
    // told of each lock.
    std::optional<PlanetKey> dialTarget_;
};

}  // namespace wx
