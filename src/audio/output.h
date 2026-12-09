// Plays a Synth on the sound card: on Linux through the PulseAudio client library (also provided by
// PipeWire), loaded at run time so the game builds and runs without it, silently; on Windows through
// the system's waveOut interface.
#pragma once
#include <atomic>
#include <thread>

#include "audio/synth.h"

namespace wx {

class AudioOutput {
public:
    explicit AudioOutput(Synth& synth);
    ~AudioOutput();
    AudioOutput(const AudioOutput&) = delete;
    AudioOutput& operator=(const AudioOutput&) = delete;

private:
    void run();
    Synth& synth_;
    void* library_ = nullptr;
    void* stream_ = nullptr;
    std::atomic<bool> stop_{false};
    std::thread thread_;
};

}  // namespace wx
