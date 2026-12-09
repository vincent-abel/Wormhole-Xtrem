#include "audio/output.h"

#include <cstdint>
#include <cstdio>
#include <vector>

#ifdef _WIN32

#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmsystem.h>

namespace wx {

namespace {
constexpr int kBlockFrames = 480;   // 10 ms
constexpr int kBlocks = 6;          // about 60 ms queued, as on Linux
}  // namespace

// Windows: the waveOut interface of the system, which every Windows has; library_ holds the event
// the system signals when a block has been played, stream_ the device.
AudioOutput::AudioOutput(Synth& synth) : synth_(synth) {
    WAVEFORMATEX format{};
    format.wFormatTag = WAVE_FORMAT_PCM;
    format.nChannels = 2;
    format.nSamplesPerSec = DWORD(synth_.sampleRate());
    format.wBitsPerSample = 16;
    format.nBlockAlign = 4;
    format.nAvgBytesPerSec = format.nSamplesPerSec * 4;
    HANDLE done = CreateEventA(nullptr, FALSE, FALSE, nullptr);
    HWAVEOUT device = nullptr;
    if (!done || waveOutOpen(&device, WAVE_MAPPER, &format, DWORD_PTR(done), 0, CALLBACK_EVENT) != MMSYSERR_NOERROR) {
        std::fprintf(stderr, "sound off: no sound device could be opened\n");
        if (done) CloseHandle(done);
        return;
    }
    library_ = done;
    stream_ = device;
    playing_ = true;
    thread_ = std::thread([this] { run(); });
}

AudioOutput::~AudioOutput() {
    stop_ = true;
    if (thread_.joinable()) thread_.join();
    if (stream_) waveOutClose(static_cast<HWAVEOUT>(stream_));
    if (library_) CloseHandle(static_cast<HANDLE>(library_));
}

void AudioOutput::run() {
    const HWAVEOUT device = static_cast<HWAVEOUT>(stream_);
    std::vector<float> mix(size_t(kBlockFrames) * 2);
    std::vector<std::vector<int16_t>> pcm(kBlocks, std::vector<int16_t>(size_t(kBlockFrames) * 2));
    WAVEHDR headers[kBlocks] = {};
    for (int i = 0; i < kBlocks; ++i) {
        headers[i].lpData = reinterpret_cast<LPSTR>(pcm[size_t(i)].data());
        headers[i].dwBufferLength = DWORD(pcm[size_t(i)].size() * sizeof(int16_t));
        waveOutPrepareHeader(device, &headers[i], sizeof(WAVEHDR));
        headers[i].dwFlags |= WHDR_DONE;   // free to fill
    }
    while (!stop_) {
        for (int i = 0; i < kBlocks && !stop_; ++i) {
            if (!(headers[i].dwFlags & WHDR_DONE)) continue;
            synth_.render(mix.data(), kBlockFrames);
            for (size_t k = 0; k < mix.size(); ++k) pcm[size_t(i)][k] = int16_t(mix[k] * 32000.0f);
            headers[i].dwFlags &= ~DWORD(WHDR_DONE);
            if (waveOutWrite(device, &headers[i], sizeof(WAVEHDR)) != MMSYSERR_NOERROR) {
                std::fprintf(stderr, "sound stopped: the sound device refused a block\n");
                stop_ = true;
            }
        }
        WaitForSingleObject(static_cast<HANDLE>(library_), 20);
    }
    waveOutReset(device);
    for (int i = 0; i < kBlocks; ++i) waveOutUnprepareHeader(device, &headers[i], sizeof(WAVEHDR));
}

}  // namespace wx

#else

#include <dlfcn.h>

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

#endif
