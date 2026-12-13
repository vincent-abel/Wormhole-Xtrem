// All the sound of the game, synthesised sample by sample: a slow ambient music of pads and bells,
// the continuous sounds that follow the flight (engines, hyperspace, wind, black holes, gates) and
// short effects. No audio files, and no dependency: render() fills a buffer, whoever owns the sound
// card plays it.
#pragma once
#include <cstdint>
#include <mutex>
#include <vector>

#include "core/hash.h"

namespace wx {

// What the continuous sounds follow; the game refreshes it every frame. All values in 0..1.
struct AudioState {
    float thrust = 0;      // engines
    float charge = 0;      // hyperdrive charging
    float tunnel = 0;      // inside hyperspace
    float wind = 0;        // air rushing past
    float danger = 0;      // closeness of a black hole
    float gate = 0;        // an open gate nearby
    float gateTurn = 0;    // the band of signs of a gate turning
    float water = 0;       // water lapping round a walker who stands or swims in it
    float under = 0;       // the ears under water: everything is muffled
    float music = 1;       // music level
    float effects = 1;     // level of everything that is not music (the player's setting)
    float master = 1;      // level of the whole (the player's setting)
};

enum class Sound { Click, Target, JumpStart, JumpEnd, Land, Step, Board, GateLock, GateOpen, GateFail, GateTravel, Capture, Warning, GateClose, Ping,
                   Wade, Stroke, Splash, Drip,     // of a walker in the water
                   FolkOomri, FolkVessik, FolkTaluun };   // the soft calls of the folk of another people

// How a sound at some place is heard: from which side (-1 left .. 1 right), how loud (1 within refM, then
// falling as one over the distance, and to nothing at rangeM), and how dull (0 .. 1: the air takes the
// high notes of a far sound, the head those of one behind). `right`, `up`, `ahead`: where it is from the
// ears, in metres along the listener's right, up and forward.
// `delay`: seconds by which the far ear hears it after the near one (positive: the left ear is the far
// one), at most the width of a head. `echo`: 0 .. 1, how much of it the walls round the listener
// send back, as a short ringing tail (heardAt leaves it at 0: only the caller knows where it is).
struct HeardAt {
    float pan = 0, level = 1, dull = 0;
    float delay = 0, echo = 0;
};
constexpr double kEarsDelayS = 0.00066;   // a sound straight from one side reaches the other ear this much later
HeardAt heardAt(double right, double up, double ahead, double refM, double rangeM);

class Synth {
public:
    explicit Synth(uint64_t seed, int sampleRate = 48000);

    void setState(const AudioState& state);
    void trigger(Sound sound, float level = 1);
    // The same at a pitch of its own: 1 as usual, higher for a startled call.
    void trigger(Sound sound, float level, float pitch);
    // The same from a place: on the side it is heard from, dulled as it says.
    void trigger(Sound sound, float pitch, const HeardAt& at);
    // Writes `frames` stereo frames (left, right, left, ...) in -1..1. Called from the audio thread.
    void render(float* out, int frames);
    int sampleRate() const { return rate_; }

private:
    // The air that water closes over rings as small bubbles, each a note that rises a little and dies
    // within some hundredths of a second; what is heard of a splash is a crowd of them, no two alike.
    struct Bubble {
        double turns = 0, hz = 0, risePerS = 0;
        float level = 0, keep = 0;       // and how much of the level is left one sample later
    };
    struct Bubbles {
        Bubble all[20];
        uint32_t random = 1;
        float chance();                  // 0..1
        // Lets on average `perSecond` bubbles of `small` to `large` millimetres go in this sample.
        void pour(double perSecond, double small, double large, float level, double dt);
        float sound(double dt);
    };
    struct Voice {
        Sound sound;
        double time = 0;
        float pan = 0;
        float pitch = 1;
        float level = 1;
        float dull = 0;            // 0 .. 1: how much of its high notes the distance takes
        float air[2] = {};         // the memories of that filter
        float low[4] = {};         // filter memories of its own
        float vary[4] = {};        // -1..1, what makes it differ from the others of its kind
        float lag = 0;             // samples by which the far ear hears it later (positive: the left)
        float echo = 0;            // how much of it goes to the walls' echo
        static constexpr uint32_t kPast = 48;
        float past[kPast] = {};    // its last samples, for the far ear
        uint32_t at = 0;
        Bubbles bubbles;
    };
    struct Bell {
        double freq, time, pan;
    };
    static Voice voice(Sound sound, float pan, float pitch, float level, float dull);
    float noise();
    float oneShot(Voice& v, bool& alive);
    void music(float& left, float& right);

    const int rate_;
    const double dt_;
    std::mutex mutex_;
    AudioState target_, state_;
    std::vector<Voice> voices_;
    std::vector<Bell> bells_;
    Rng rng_;
    uint32_t noiseState_ = 0x12345678u;
    double time_ = 0, nextBell_ = 3.0;
    double phase_[16] = {};          // oscillators of the continuous sounds
    float filter_[16] = {};          // one-pole filter memories
    Bubbles lapBubbles_, deepBubbles_;
    float muffle_[4] = {};           // those of the water over the ears, two for each side
    std::vector<float> delayL_, delayR_;
    size_t delayPos_ = 0;
    // The echo of the walls round the listener (Schroeder's reverberator): a first reflection, four
    // combs that ring for under a second, two all-passes that diffuse them.
    struct Line {
        std::vector<float> data;
        size_t at = 0;
        float memory = 0;          // of the damping in a comb
    };
    Line early_, combs_[4], passes_[2];
    float echoes(float in, float& left, float& right);
};

}  // namespace wx
