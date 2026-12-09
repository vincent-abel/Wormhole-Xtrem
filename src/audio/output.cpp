#include "audio/output.h"

#include <dlfcn.h>

#include <cstdint>
#include <cstdio>
#include <vector>

namespace wx {

namespace {

// The few declarations of <pulse/simple.h> that are needed, so its headers are not a build dependency.
struct SampleSpec {
    int format;
    uint32_t rate;
    uint8_t channels;
};
struct BufferAttr {
    uint32_t maxlength, tlength, prebuf, minreq, fragsize;
};
constexpr int kStreamPlayback = 1, kFormatS16LE = 3;
using NewFn = void* (*)(const char*, const char*, int, const char*, const char*, const SampleSpec*, const void*, const BufferAttr*, int*);
using WriteFn = int (*)(void*, const void*, size_t, int*);
using FreeFn = void (*)(void*);
constexpr int kBlockFrames = 480;   // 10 ms

}  // namespace

AudioOutput::AudioOutput(Synth& synth) : synth_(synth) {
    library_ = dlopen("libpulse-simple.so.0", RTLD_NOW | RTLD_LOCAL);
    if (!library_) {
        std::fprintf(stderr, "sound off: the PulseAudio client library (libpulse-simple.so.0) was not found\n");
        return;
    }
    auto create = reinterpret_cast<NewFn>(dlsym(library_, "pa_simple_new"));
    if (!create || !dlsym(library_, "pa_simple_write") || !dlsym(library_, "pa_simple_free")) {
        std::fprintf(stderr, "sound off: libpulse-simple.so.0 lacks the expected functions\n");
        return;
    }
    const SampleSpec spec{kFormatS16LE, uint32_t(synth_.sampleRate()), 2};
    // Ask for about 60 ms of buffering, so sounds follow the action closely.
    const BufferAttr attr{uint32_t(-1), uint32_t(synth_.sampleRate() * 4 * 60 / 1000), uint32_t(-1), uint32_t(-1), uint32_t(-1)};
    int error = 0;
    stream_ = create(nullptr, "Wormhole Xtrem", kStreamPlayback, nullptr, "game", &spec, nullptr, &attr, &error);
    if (!stream_) {
        std::fprintf(stderr, "sound off: the sound server refused the stream (error %d)\n", error);
        return;
    }
    playing_ = true;
    thread_ = std::thread([this] { run(); });
}

AudioOutput::~AudioOutput() {
    stop_ = true;
    if (thread_.joinable()) thread_.join();
    if (stream_) reinterpret_cast<FreeFn>(dlsym(library_, "pa_simple_free"))(stream_);
    if (library_) dlclose(library_);
}

void AudioOutput::run() {
    auto write = reinterpret_cast<WriteFn>(dlsym(library_, "pa_simple_write"));
    std::vector<float> mix(size_t(kBlockFrames) * 2);
    std::vector<int16_t> pcm(size_t(kBlockFrames) * 2);
    while (!stop_) {
        synth_.render(mix.data(), kBlockFrames);
        for (size_t i = 0; i < mix.size(); ++i) pcm[i] = int16_t(mix[i] * 32000.0f);
        int error = 0;
        if (write(stream_, pcm.data(), pcm.size() * sizeof(int16_t), &error) < 0) {
            std::fprintf(stderr, "sound stopped: the sound server closed the stream (error %d)\n", error);
            return;
        }
    }
}

}  // namespace wx
