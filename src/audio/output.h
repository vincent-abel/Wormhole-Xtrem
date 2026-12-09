// Plays a Synth on the sound card through the PulseAudio client library (also provided by PipeWire),
// loaded at run time: the game builds and runs without it, silently.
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
    // False when no sound library was found or the sound server refused the stream.
    bool playing() const { return playing_; }

private:
    void run();
    Synth& synth_;
    void* library_ = nullptr;
    void* stream_ = nullptr;
    std::atomic<bool> stop_{false};
    bool playing_ = false;
    std::thread thread_;
};

}  // namespace wx
