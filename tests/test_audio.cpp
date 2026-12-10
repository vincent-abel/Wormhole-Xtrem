// The synthesiser must stay within range, stay finite, be audible and be repeatable.
#include <cmath>
#include <cstdio>
#include <vector>

#include "audio/synth.h"

using namespace wx;

static int failures = 0;
#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);          \
            ++failures;                                                          \
        }                                                                        \
    } while (0)

struct Level {
    double peak = 0, rms = 0;
    bool finite = true;
};

static Level measure(const std::vector<float>& buf) {
    Level l;
    double sum = 0;
    for (float s : buf) {
        if (!std::isfinite(s)) l.finite = false;
        l.peak = std::fmax(l.peak, std::fabs(double(s)));
        sum += double(s) * s;
    }
    l.rms = std::sqrt(sum / double(buf.size()));
    return l;
}

static std::vector<float> renderSeconds(Synth& synth, double seconds) {
    std::vector<float> out(size_t(seconds * synth.sampleRate()) * 2);
    for (size_t done = 0; done < out.size(); done += 960) synth.render(out.data() + done, int(std::min<size_t>(480, (out.size() - done) / 2)));
    return out;
}

int main() {
    // Music alone: soft, never silent.
    Synth music(42);
    Level m = measure(renderSeconds(music, 30.0));
    std::printf("music: peak %.3f rms %.4f\n", m.peak, m.rms);
    CHECK(m.finite && m.peak < 0.6 && m.rms > 0.01 && m.rms < 0.15);

    // Same seed, same sound.
    Synth a(7), b(7), c(8);
    auto ra = renderSeconds(a, 12.0), rb = renderSeconds(b, 12.0), rc = renderSeconds(c, 12.0);
    CHECK(ra == rb);
    CHECK(ra != rc);

    // Everything at once stays inside the range.
    Synth loud(42);
    AudioState s;
    s.thrust = s.charge = s.tunnel = s.wind = s.danger = s.gate = s.gateTurn = 1.0f;
    loud.setState(s);
    for (Sound sound : {Sound::Click, Sound::Target, Sound::JumpStart, Sound::JumpEnd, Sound::Land, Sound::Step, Sound::Board, Sound::GateLock,
                        Sound::GateOpen, Sound::GateClose, Sound::GateFail, Sound::GateTravel, Sound::Capture, Sound::Warning, Sound::Ping})
        loud.trigger(sound);
    Level l = measure(renderSeconds(loud, 8.0));
    std::printf("everything: peak %.3f rms %.4f\n", l.peak, l.rms);
    CHECK(l.finite && l.peak <= 1.0 && l.rms > m.rms);

    // Each effect makes a sound and ends.
    for (Sound sound : {Sound::Click, Sound::Target, Sound::JumpStart, Sound::JumpEnd, Sound::Land, Sound::Step, Sound::Board, Sound::GateLock,
                        Sound::GateOpen, Sound::GateClose, Sound::GateFail, Sound::GateTravel, Sound::Capture, Sound::Warning, Sound::Ping}) {
        Synth quiet(1);
        AudioState off;
        off.music = 0;
        quiet.setState(off);
        renderSeconds(quiet, 1.0);            // let the music fade out
        Level before = measure(renderSeconds(quiet, 0.5));
        quiet.trigger(sound);
        Level during = measure(renderSeconds(quiet, 1.0));
        renderSeconds(quiet, 6.0);
        Level after = measure(renderSeconds(quiet, 0.5));
        CHECK(during.peak > before.peak + 0.02);
        CHECK(after.peak < 0.01);
    }
    if (failures) {
        std::printf("%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("all audio tests passed\n");
    return 0;
}
