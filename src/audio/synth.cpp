#include "audio/synth.h"

#include <algorithm>
#include <cmath>

#include "core/math.h"

namespace wx {

namespace {

constexpr double kTau = 2.0 * kPi;
constexpr double kChordSeconds = 22.0, kChordFade = 9.0;
// Four slow chords, as MIDI notes: Dm9, Bbmaj9, Fmaj9, C6/9.
constexpr int kChords[4][5] = {{38, 45, 53, 60, 64}, {34, 41, 50, 57, 60}, {41, 48, 57, 64, 67}, {36, 43, 52, 57, 62}};
// D minor pentatonic for the bells.
constexpr int kBellNotes[8] = {62, 65, 67, 69, 72, 74, 77, 81};

double midiHz(int note) { return 440.0 * std::pow(2.0, (note - 69) / 12.0); }
float softClip(float x) { return std::tanh(x); }
// One-pole low-pass: `memory` follows `in`, faster for a higher cutoff.
float lowpass(float& memory, float in, double cutoffHz, double dt) {
    memory += float(1.0 - std::exp(-kTau * cutoffHz * dt)) * (in - memory);
    return memory;
}

}  // namespace

Synth::Synth(uint64_t seed, int sampleRate) : rate_(sampleRate), dt_(1.0 / sampleRate), rng_(hashCombine(seed, 0x534F554Eull)) {
    delayL_.assign(size_t(sampleRate * 0.47), 0.0f);
    delayR_.assign(size_t(sampleRate * 0.61), 0.0f);
    // Mutually prime lengths, so that the combs do not ring on one note.
    early_.data.assign(size_t(sampleRate * 0.0213), 0.0f);
    const double combs[4] = {0.0297, 0.0371, 0.0411, 0.0437}, passes[2] = {0.0050, 0.0017};
    for (int i = 0; i < 4; ++i) combs_[i].data.assign(size_t(sampleRate * combs[i]), 0.0f);
    for (int i = 0; i < 2; ++i) passes_[i].data.assign(size_t(sampleRate * passes[i]), 0.0f);
}

// One sample of the echo of what was sent to it; adds it to both sides, a little differently to each.
float Synth::echoes(float in, float& left, float& right) {
    auto tap = [](Line& l) -> float& { return l.data[l.at % l.data.size()]; };
    float& first = tap(early_);
    const float reflected = first;
    first = in;
    ++early_.at;
    float c[4];
    for (int i = 0; i < 4; ++i) {
        float& slot = tap(combs_[i]);
        c[i] = slot;
        // Each pass round loses some of its high notes, as sound does on plaster and stone.
        combs_[i].memory = lowpass(combs_[i].memory, c[i], 3200.0, dt_);
        slot = in + combs_[i].memory * 0.72f;
        ++combs_[i].at;
    }
    float wet = (c[0] + c[1] + c[2] + c[3]) * 0.25f;
    for (Line& p : passes_) {
        float& slot = tap(p);
        const float held = slot, out = held - 0.6f * wet;
        slot = wet + 0.6f * out;
        ++p.at;
        wet = out;
    }
    const float spread = (c[0] - c[3]) * 0.15f;
    left += reflected * 0.35f + wet + spread;
    right += reflected * 0.30f + wet - spread;
    return wet;
}

void Synth::setState(const AudioState& state) {
    std::lock_guard<std::mutex> lock(mutex_);
    target_ = state;
}

Synth::Voice Synth::voice(Sound sound, float pan, float pitch, float level, float dull) {
    Voice v{};
    v.sound = sound;
    v.pan = pan;
    v.pitch = pitch;
    v.level = level;
    v.dull = dull;
    return v;
}

void Synth::trigger(Sound sound, float level) { trigger(sound, level, 1.0f); }

void Synth::trigger(Sound sound, float level, float pitch) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (voices_.size() >= 32) return;
    const float pan = float(rng_.range(-0.3, 0.3));
    Voice v = voice(sound, pan, float(rng_.range(0.92, 1.08)) * pitch, level, 0.0f);
    v.bubbles.random = uint32_t(rng_.range(1.0, 4.0e9));
    for (float& x : v.vary) x = v.bubbles.chance() * 2.0f - 1.0f;
    voices_.push_back(v);
}

void Synth::trigger(Sound sound, float pitch, const HeardAt& at) {
    if (at.level <= 1e-4f) return;
    std::lock_guard<std::mutex> lock(mutex_);
    if (voices_.size() >= 32) return;
    Voice v = voice(sound, std::clamp(at.pan, -1.0f, 1.0f), float(rng_.range(0.92, 1.08)) * pitch, at.level, std::clamp(at.dull, 0.0f, 1.0f));
    v.lag = float(std::clamp(double(at.delay), -kEarsDelayS, kEarsDelayS) * rate_);
    v.echo = std::clamp(at.echo, 0.0f, 1.0f);
    v.bubbles.random = uint32_t(rng_.range(1.0, 4.0e9));
    for (float& x : v.vary) x = v.bubbles.chance() * 2.0f - 1.0f;
    voices_.push_back(v);
}

HeardAt heardAt(double right, double up, double ahead, double refM, double rangeM) {
    HeardAt h;
    const double d = std::sqrt(right * right + up * up + ahead * ahead);
    if (d >= rangeM) {
        h.level = 0.0f;
        h.dull = 1.0f;
        return h;
    }
    // Both ears hear it, the nearer more: never wholly on one side; and the far one a little later.
    h.pan = d > 1e-6 ? float(0.8 * right / std::max(d, 0.5)) : 0.0f;
    h.delay = d > 1e-6 ? float(kEarsDelayS * std::clamp(right / std::max(d, 0.5), -1.0, 1.0)) : 0.0f;
    const double fade = 1.0 - std::clamp((d - 0.7 * rangeM) / (0.3 * rangeM), 0.0, 1.0);
    h.level = float(refM / std::max(d, refM) * fade * fade * (3.0 - 2.0 * fade));
    const double far = std::clamp((d - refM) / std::max(rangeM - refM, 1e-6), 0.0, 1.0);
    const double behind = d > 1e-6 ? std::max(0.0, -ahead / d) : 0.0;
    h.dull = float(std::min(1.0, 0.75 * far + 0.3 * behind));
    return h;
}

float Synth::Bubbles::chance() {
    random = random * 1664525u + 1013904223u;
    return float(random >> 8) / 16777216.0f;
}

void Synth::Bubbles::pour(double perSecond, double small, double large, float level, double dt) {
    if (double(chance()) >= perSecond * dt) return;
    for (Bubble& b : all) {
        if (b.level > 1e-4f) continue;
        // A bubble in water: its note goes as one over its radius, and the smaller it is the sooner it
        // dies; as it nears the surface the note rises (Minnaert; van den Doel's sounds of liquids).
        const double mm = small * std::pow(large / small, std::pow(double(chance()), 1.5)), m = mm / 1000.0;
        const double dies = 0.13 / m + 0.0072 * std::pow(m, -1.5);
        b.turns = 0;
        b.hz = 3.26 / m;
        b.risePerS = dies * (0.04 + 0.16 * chance());
        b.level = level * float(0.25 + 0.75 * std::pow(double(chance()), 2.0)) * float(std::sqrt(mm / 3.0));
        b.keep = float(std::exp(-dies * dt));
        return;
    }
}

float Synth::Bubbles::sound(double dt) {
    float sum = 0;
    for (Bubble& b : all) {
        if (b.level <= 1e-4f) continue;
        sum += b.level * float(std::sin(kTau * b.turns) * smoothstep(0.0, 1.2, b.turns));      // it swells over its first turn, or it would click
        b.turns += b.hz * dt;
        b.hz *= 1.0 + b.risePerS * dt;
        b.level *= b.keep;
    }
    return sum;
}

float Synth::noise() {
    noiseState_ = noiseState_ * 1664525u + 1013904223u;
    return float(noiseState_ >> 8) * (2.0f / 16777216.0f) - 1.0f;
}

// One sample of a short effect; clears `alive` when it has finished.
float Synth::oneShot(Voice& v, bool& alive) {
    const double t = v.time;
    v.time += dt_;
    auto sine = [&](double hz) { return float(std::sin(kTau * hz * v.pitch * t)); };
    auto decay = [&](double seconds) { return float(std::exp(-t / seconds)); };
    // Noise between two pitches, the rush of every sound of water: it falls off above like that of
    // torn water, and is ragged, as no sheet of water breaks evenly.
    auto water = [&](double top, double bottom) {
        const float body = lowpass(v.low[3], lowpass(v.low[0], noise(), top * v.pitch, dt_), top * 1.8 * v.pitch, dt_);
        const float ragged = std::fabs(lowpass(v.low[2], noise(), 22.0, dt_)) * 42.0f;
        return (body - lowpass(v.low[1], body, bottom, dt_)) * (0.45f + std::min(ragged, 1.6f));
    };
    auto hump = [&](double at, double wide) { return float(std::exp(-std::pow((t - at) / wide, 2.0))); };
    alive = true;
    switch (v.sound) {
        case Sound::Click:
            alive = t < 0.08;
            return sine(1250) * decay(0.012) * 0.25f;
        case Sound::Target:
            alive = t < 0.22;
            return (t < 0.07 ? sine(880) : sine(1320)) * decay(0.07) * 0.22f;
        case Sound::JumpStart: {
            alive = t < 1.4;
            float sweep = float(std::sin(kTau * (90.0 * t + 420.0 * t * t)));    // rising whine
            return (sweep * 0.20f + noise() * 0.10f * float(saturate(t / 1.2))) * float(saturate(t * 6.0)) * float(saturate((1.4 - t) * 4.0));
        }
        case Sound::JumpEnd:
            alive = t < 1.6;
            return float(std::sin(kTau * (70.0 * t - 14.0 * t * t))) * decay(0.45) * 0.55f + noise() * decay(0.12) * 0.18f;
        case Sound::Land:
            alive = t < 0.6;
            return float(std::sin(kTau * 62.0 * t)) * decay(0.12) * 0.5f + noise() * decay(0.03) * 0.2f;
        case Sound::Step:
            alive = t < 0.12;
            return noise() * decay(0.018) * 0.16f * v.pitch + sine(95) * decay(0.03) * 0.12f;
        case Sound::Board:
            alive = t < 0.7;
            return sine(140) * decay(0.08) * 0.3f + noise() * decay(0.25) * 0.08f;
        case Sound::GateLock: {
            // A lock closing: the short whine of the jaws, the thud of the bolt, and the ring of the metal.
            alive = t < 1.6;
            const float whine = float(std::sin(kTau * (180.0 + 260.0 * t) * t)) * float(saturate(t * 30.0)) * float(saturate((0.16 - t) * 20.0)) * 0.10f;
            const double hit = std::max(t - 0.15, 0.0);
            const float struck = t > 0.15 ? 1.0f : 0.0f;
            const float thud = float(std::sin(kTau * (72.0 * hit - 38.0 * hit * hit))) * float(std::exp(-hit / 0.14)) * 0.55f;
            const float clack = noise() * float(std::exp(-hit / 0.014)) * 0.42f;
            const float ring = float(std::sin(kTau * 523.3 * hit) + 0.6 * std::sin(kTau * 784.9 * hit) + 0.35 * std::sin(kTau * 1318.5 * hit)) * float(std::exp(-hit / 0.55)) * 0.045f;
            return whine + (thud + clack + ring) * struck;
        }
        case Sound::GateOpen: {
            // The surface closes in with a hiss, bursts out with a roar and a deep boom, then falls
            // back into a watery shimmer.
            alive = t < 4.4;
            const float hiss = noise() * float(saturate(t / 0.25)) * float(std::exp(-std::pow((t - 0.22) / 0.16, 2.0))) * 0.22f;
            const float roar = noise() * float(std::exp(-std::pow((t - 0.50) / 0.24, 2.0))) * 0.55f;
            const float boom = float(std::sin(kTau * (46.0 * t - 3.0 * t * t))) * float(std::exp(-std::pow((t - 0.55) / 0.42, 2.0))) * 0.55f;
            const float fall = noise() * float(t > 0.6 ? std::exp(-(t - 0.6) / 0.65) : 0.0) * float(0.6 + 0.4 * std::sin(kTau * 9.0 * t)) * 0.24f;
            const float shimmer = float(std::sin(kTau * 587.3 * t) + 0.7 * std::sin(kTau * 880.0 * t + 1.0) + 0.5 * std::sin(kTau * 1174.7 * t + 2.0)) *
                                  float(saturate((t - 0.8) / 0.8)) * float(std::exp(-std::max(t - 1.6, 0.0) / 0.9)) * float(0.5 + 0.5 * std::sin(kTau * 3.3 * t)) * 0.035f;
            return hiss + roar + boom + fall + shimmer;
        }
        case Sound::GateClose: {
            // The surface is drawn back into the ring: a falling tone, a rush of air, a soft thump.
            alive = t < 1.7;
            const float drawn = float(std::sin(kTau * (330.0 * t - 105.0 * t * t))) * float(saturate(t * 8.0)) * float(saturate((1.2 - t) * 2.0)) * 0.16f;
            const float air = noise() * float(std::exp(-std::pow((t - 0.95) / 0.28, 2.0))) * 0.30f;
            const double hit = std::max(t - 1.2, 0.0);
            const float thump = t > 1.2 ? float(std::sin(kTau * (58.0 * hit - 30.0 * hit * hit))) * float(std::exp(-hit / 0.12)) * 0.45f : 0.0f;
            return drawn + air + thump;
        }
        case Sound::Ping: {
            // The probes' ping: a clear sonar note, then its fainter echo coming back.
            alive = t < 1.6;
            const float note = sine(1480) * decay(0.22) * 0.20f;
            const double back = std::max(t - 0.55, 0.0);
            const float echo = t > 0.55 ? float(std::sin(kTau * 1480.0 * back)) * float(std::exp(-back / 0.30)) * 0.07f : 0.0f;
            return note + echo;
        }
        case Sound::GateFail:
            alive = t < 0.7;
            return (t < 0.3 ? sine(220) : sine(155)) * (0.5f + 0.5f * float(std::sin(kTau * 38.0 * t))) * float(saturate((0.7 - t) * 5.0)) * 0.22f;
        case Sound::GateTravel:
            alive = t < 1.8;
            return noise() * float(std::exp(-std::pow((t - 0.6) / 0.45, 2.0))) * 0.35f +
                   float(std::sin(kTau * (160.0 * t + 300.0 * t * t))) * float(std::exp(-std::pow((t - 0.7) / 0.5, 2.0))) * 0.20f;
        case Sound::Capture:
            alive = t < 5.5;
            return float(std::sin(kTau * (48.0 * t - 2.5 * t * t))) * float(saturate(t * 2.0)) * float(saturate((5.5 - t) * 0.6)) * 0.4f *
                   (0.7f + 0.3f * float(std::sin(kTau * 6.0 * t)));
        case Sound::Wade: {
            // A leg drawn through shallow water: it parts with a slosh, runs off and closes again over
            // the air it dragged in.
            alive = t < 0.95;
            const double later = 0.34 + 0.07 * v.vary[0];
            const float push = hump(0.10 + 0.02 * v.vary[1], 0.065 + 0.018 * v.vary[2]), close = hump(later, 0.12 + 0.03 * v.vary[1]) * (0.8f + 0.35f * v.vary[3]);
            v.bubbles.pour(40.0 * push + 85.0 * close, 1.1, 5.5, 0.13f, dt_);
            return water(800.0 + 1500.0 * push + 300.0 * close, 240.0) * (push * 0.46f + close * 0.27f) + v.bubbles.sound(dt_) * 0.60f;
        }
        case Sound::Stroke: {
            // A hand that enters the water, pulls through it, and the bubbles it dragged down.
            alive = t < 1.2;
            const double pullAt = 0.31 + 0.06 * v.vary[0];
            const float entry = decay(0.045 + 0.015 * v.vary[1]) * float(saturate(t * 120.0)), pull = hump(pullAt, 0.16 + 0.035 * v.vary[2]) * (0.85f + 0.3f * v.vary[3]);
            v.bubbles.pour(70.0 * hump(0.07, 0.05) + 75.0 * hump(pullAt + 0.06, 0.15) + 14.0 * hump(0.70, 0.18), 1.2, 6.5, 0.13f, dt_);
            return water(650.0 + 2000.0 * entry + 350.0 * pull, 170.0) * (entry * 0.50f + pull * 0.46f) + v.bubbles.sound(dt_) * 0.70f;
        }
        case Sound::Splash: {
            // A body falls in: the crash of the water thrown up, the hollow that closes with the gulp of
            // a few large bubbles, and the drops that rain back.
            alive = t < 2.6;
            const double closes = 0.20 + 0.05 * v.vary[0];
            const float crash = decay(0.15 + 0.03 * v.vary[1]) * float(saturate(t * 140.0)), back = hump(0.46 + 0.08 * v.vary[2], 0.22);
            const float rain = float(saturate((t - 0.3) * 4.0) * std::exp(-std::max(t - 0.5, 0.0) / 0.42));
            v.bubbles.pour(55.0 * hump(closes, 0.07) + 10.0 * back, 6.0, 15.0, 0.16f, dt_);
            v.bubbles.pour(90.0 * crash + 60.0 * back + 130.0 * rain, 1.0, 4.5, 0.11f, dt_);
            return water(800.0 + 3400.0 * crash + 900.0 * rain, 110.0) * (crash * 0.95f + back * 0.48f + rain * 0.13f) + v.bubbles.sound(dt_) * 0.75f;
        }
        case Sound::Drip: {
            // Out of the water: it streams off him, then drips.
            alive = t < 2.0;
            const float stream = decay(0.34 + 0.08 * v.vary[0]) * float(saturate(t * 12.0));
            v.bubbles.pour(95.0 * stream + (t < 1.75 ? 7.0 : 0.0), 1.05, 2.9, 0.11f, dt_);
            return water(1700.0, 420.0) * stream * 0.50f + v.bubbles.sound(dt_) * 0.60f;
        }
        case Sound::FolkOomri: {
            // A low warbling coo that rises, and the breath behind it.
            alive = t < 0.8;
            const double f = 190.0 * v.pitch, phase = kTau * (f * t + 0.55 * f * t * t) + 0.7 * std::sin(kTau * (7.5 + v.vary[0]) * t);
            const float env = float(saturate(t * 25.0)) * decay(0.20 + 0.05 * v.vary[1]);
            const float voice = float(std::sin(phase) + 0.30 * std::sin(2.0 * phase) + 0.12 * std::sin(3.0 * phase));
            const float breath = lowpass(v.low[0], noise(), 900.0, dt_);
            return (voice * 0.16f + breath * 0.5f) * env;
        }
        case Sound::FolkVessik: {
            // Two strokes on a crystal: clear partials that are not a chord, ringing out.
            alive = t < 1.3;
            const double f = 880.0 * v.pitch * (1.0 + 0.03 * v.vary[0]);
            auto struck = [&](double at, double hz, float level) {
                if (t < at) return 0.0f;
                const double u = t - at;
                return level * float(std::sin(kTau * hz * u) * std::exp(-u / 0.45) + 0.45 * std::sin(kTau * hz * 2.76 * u) * std::exp(-u / 0.22) +
                                     0.20 * std::sin(kTau * hz * 5.40 * u) * std::exp(-u / 0.10)) * float(saturate(u * 400.0));
            };
            return (struck(0.0, f, 1.0f) + struck(0.09 + 0.02 * v.vary[1], f * 1.5, 0.6f)) * 0.07f;
        }
        case Sound::FolkTaluun: {
            // A breathy hum that swells and sinks, two voices beating against each other.
            alive = t < 1.2;
            const double f = 250.0 * v.pitch;
            const float swell = hump(0.34 + 0.05 * v.vary[0], 0.20);
            const double glide = f * t - 18.0 * t * t;
            const float hum = float(std::sin(kTau * glide) + 0.8 * std::sin(kTau * (glide + 3.1 * t)) + 0.25 * std::sin(kTau * 2.0 * glide));
            const float airIn = lowpass(v.low[0], noise(), 1300.0, dt_);
            const float air = airIn - lowpass(v.low[1], airIn, 380.0, dt_);
            return (hum * 0.06f + air * 0.35f) * swell;
        }
        case Sound::Warning:
            alive = t < 0.5;
            return sine(660) * ((t < 0.14 || (t > 0.24 && t < 0.38)) ? 0.20f : 0.0f);
    }
    alive = false;
    return 0.0f;
}

// One stereo sample of the music: two chords cross-fading, and bells falling into an echo.
void Synth::music(float& left, float& right) {
    const double position = time_ / kChordSeconds;
    const int index = int(position);
    const double within = (position - index) * kChordSeconds;
    const double fade = saturate((within - (kChordSeconds - kChordFade)) / kChordFade);    // towards the next chord
    float padL = 0, padR = 0;
    for (int layer = 0; layer < 2; ++layer) {
        const int* chord = kChords[(index + layer) % 4];
        const double level = layer == 0 ? std::cos(fade * kPi / 2) : std::sin(fade * kPi / 2);
        if (level < 1e-4) continue;
        for (int n = 0; n < 5; ++n) {
            const double hz = midiHz(chord[n]);
            // Two slightly detuned sines per note, breathing slowly and placed across the stereo field.
            const double breathe = 0.6 + 0.4 * std::sin(kTau * (0.031 + 0.011 * n) * time_ + n * 1.7);
            const double a = std::sin(kTau * hz * time_), b = std::sin(kTau * hz * 1.0035 * time_ + 0.9);
            const double tone = (a + b) * 0.5 * breathe * level / (1.0 + n * 0.35);
            const double pan = 0.5 + 0.35 * std::sin(n * 2.4);
            padL += float(tone * (1.0 - pan));
            padR += float(tone * pan);
        }
    }

    if (time_ >= nextBell_) {
        bells_.push_back({midiHz(kBellNotes[rng_.rangeInt(0, 7)]), 0.0, rng_.range(0.2, 0.8)});
        nextBell_ = time_ + rng_.range(2.5, 7.5);
    }
    float bellL = 0, bellR = 0;
    for (Bell& bell : bells_) {
        const double env = std::exp(-bell.time / 1.6) * saturate(bell.time * 200.0);
        const double tone = (std::sin(kTau * bell.freq * bell.time) + 0.3 * std::sin(kTau * bell.freq * 2.76 * bell.time) * std::exp(-bell.time / 0.4)) * env;
        bellL += float(tone * (1.0 - bell.pan));
        bellR += float(tone * bell.pan);
        bell.time += dt_;
    }
    std::erase_if(bells_, [](const Bell& b) { return b.time > 9.0; });

    // Echo: each side feeds the other, so the bells drift across.
    const float echoL = delayL_[delayPos_ % delayL_.size()], echoR = delayR_[delayPos_ % delayR_.size()];
    const float dryL = padL * 0.10f + bellL * 0.07f, dryR = padR * 0.10f + bellR * 0.07f;
    delayL_[delayPos_ % delayL_.size()] = dryL * 0.6f + echoR * 0.52f;
    delayR_[delayPos_ % delayR_.size()] = dryR * 0.6f + echoL * 0.52f;
    ++delayPos_;
    left = lowpass(filter_[8], dryL + echoL * 0.8f, 2400.0, dt_);
    right = lowpass(filter_[9], dryR + echoR * 0.8f, 2400.0, dt_);
}

void Synth::render(float* out, int frames) {
    std::vector<Voice> voices;
    AudioState target;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        voices.swap(voices_);
        target = target_;
    }
    const float ease = float(1.0 - std::exp(-dt_ / 0.08));     // continuous sounds follow the game smoothly
    for (int i = 0; i < frames; ++i) {
        state_.thrust += (target.thrust - state_.thrust) * ease;
        state_.charge += (target.charge - state_.charge) * ease;
        state_.tunnel += (target.tunnel - state_.tunnel) * ease;
        state_.wind += (target.wind - state_.wind) * ease;
        state_.danger += (target.danger - state_.danger) * ease;
        state_.gate += (target.gate - state_.gate) * ease;
        state_.gateTurn += (target.gateTurn - state_.gateTurn) * ease;
        state_.water += (target.water - state_.water) * ease;
        state_.under += (target.under - state_.under) * ease;
        state_.music += (target.music - state_.music) * ease;
        state_.effects += (target.effects - state_.effects) * ease;
        state_.master += (target.master - state_.master) * ease;

        float left = 0, right = 0;
        music(left, right);
        left *= state_.music;
        right *= state_.music;

        const float white = noise();
        // Engines: a low drone that rises with the thrust, and the hiss of the exhaust.
        phase_[0] += dt_ * (46.0 + 30.0 * state_.thrust);
        const float drone = float(2.0 * (phase_[0] - std::floor(phase_[0])) - 1.0);
        float engine = lowpass(filter_[0], drone, 180.0 + 500.0 * state_.thrust, dt_) * 0.30f + lowpass(filter_[1], white, 900.0, dt_) * 0.18f;
        engine *= state_.thrust * state_.thrust;

        // Hyperdrive: a rising tone while it charges, then the wash of the tunnel.
        phase_[1] += dt_ * (70.0 + 520.0 * state_.charge * state_.charge);
        float hyper = float(std::sin(kTau * phase_[1])) * state_.charge * 0.16f;
        const float wash = lowpass(filter_[2], white, 500.0 + 350.0 * std::sin(kTau * 0.21 * time_), dt_);
        phase_[2] += dt_ * 311.0; phase_[3] += dt_ * 466.5; phase_[4] += dt_ * 622.0;
        const float shimmer = float(std::sin(kTau * phase_[2]) + std::sin(kTau * phase_[3] + 1.0) + std::sin(kTau * phase_[4] + 2.0)) *
                              float(0.5 + 0.5 * std::sin(kTau * 0.4 * time_));
        hyper += (wash * 0.9f + shimmer * 0.035f) * state_.tunnel * 0.5f;

        // Air, black hole and gate.
        const float wind = lowpass(filter_[3], white, 700.0 + 900.0 * state_.wind, dt_) * state_.wind * 0.45f;
        phase_[5] += dt_ * 33.0;
        const float rumble = float(std::sin(kTau * phase_[5])) * float(0.7 + 0.3 * std::sin(kTau * 3.1 * time_)) * state_.danger * 0.35f;
        phase_[6] += dt_ * 98.0; phase_[7] += dt_ * 147.0;
        const float gate = (float(std::sin(kTau * phase_[6]) + 0.6 * std::sin(kTau * phase_[7])) * float(0.75 + 0.25 * std::sin(kTau * 1.3 * time_)) * 0.10f +
                            lowpass(filter_[4], white, 420.0, dt_) * 0.25f) * state_.gate;

        // The band of a gate turning: stone grinding on metal, and the tick of each plate passing a lock.
        phase_[10] += dt_ * (31.0 + 22.0 * state_.gateTurn);
        phase_[11] += dt_ * 26.0 * state_.gateTurn;
        const float tick = phase_[11] - std::floor(phase_[11]) < 0.07 ? white * 0.30f : 0.0f;
        const float grind = (lowpass(filter_[10], white, 240.0, dt_) * 0.55f + float(std::sin(kTau * phase_[10])) * 0.10f + lowpass(filter_[11], tick, 2600.0, dt_)) *
                            state_.gateTurn;

        // Water lapping round the body, in slow uneven waves; under it, a dull roar and a few bubbles.
        const float swell = float(0.52 + 0.22 * std::sin(kTau * 0.43 * time_) + 0.14 * std::sin(kTau * 0.31 * time_ + 1.3) + 0.12 * std::sin(kTau * 0.713 * time_ + 2.2));
        const float lap = lowpass(filter_[12], white, 380.0 + 620.0 * swell, dt_);
        if (state_.under > 1e-4f) deepBubbles_.pour(16.0 * swell, 4.0, 14.0, 0.07f, dt_);
        const float deep = lowpass(filter_[13], white, 130.0, dt_) * 0.95f + deepBubbles_.sound(dt_);
        if (state_.water > 1e-3f) lapBubbles_.pour(26.0 * swell * swell * state_.water, 1.3, 6.0, 0.035f, dt_);
        const float lapping = (lap - lowpass(filter_[14], lap, 150.0, dt_)) * swell * swell * state_.water * 0.50f + lapBubbles_.sound(dt_);

        const float centre = (engine + hyper + wind + rumble + gate + grind + lapping) * state_.effects;
        left += centre;
        right += centre;

        float sent = 0;
        for (size_t v = 0; v < voices.size();) {
            Voice& voice = voices[v];
            bool alive = false;
            float s = oneShot(voice, alive) * voice.level;
            if (voice.dull > 0.0f) {
                // The far and the behind lose their high notes: from about 12 kHz to a few hundred hertz.
                const double cut = 12000.0 * std::pow(0.04, double(voice.dull));
                s = lowpass(voice.air[1], lowpass(voice.air[0], s, cut, dt_), cut, dt_);
            }
            float sL = s, sR = s;
            if (voice.lag != 0.0f) {
                // The far ear hears what the near one heard `lag` samples ago (between two samples).
                constexpr uint32_t kPast = Voice::kPast;
                voice.past[voice.at % kPast] = s;
                const float back = std::fabs(voice.lag);
                const uint32_t whole = uint32_t(back);
                const float part = back - float(whole);
                auto ago = [&](uint32_t n) { return n <= voice.at && n < kPast ? voice.past[(voice.at - n) % kPast] : 0.0f; };
                const float late = ago(whole) * (1.0f - part) + ago(whole + 1) * part;
                ++voice.at;
                (voice.lag > 0.0f ? sL : sR) = late;
            }
            left += sL * (0.5f - 0.5f * voice.pan) * 2.0f * state_.effects;
            right += sR * (0.5f + 0.5f * voice.pan) * 2.0f * state_.effects;
            sent += s * voice.echo;
            if (alive) ++v;
            else voices.erase(voices.begin() + long(v));
        }
        // The walls send back what was called among them.
        echoes(sent * state_.effects, left, right);
        // Only the low notes of it all come through the water over the ears.
        const float dullL = lowpass(muffle_[1], lowpass(muffle_[0], left, 420.0, dt_), 420.0, dt_), dullR = lowpass(muffle_[3], lowpass(muffle_[2], right, 420.0, dt_), 420.0, dt_);
        if (state_.under > 1e-4f) {
            left += (dullL - left) * state_.under + deep * state_.under * state_.effects;
            right += (dullR - right) * state_.under + deep * state_.under * state_.effects;
        }
        left *= state_.master;
        right *= state_.master;
        out[i * 2] = softClip(left * 0.9f);
        out[i * 2 + 1] = softClip(right * 0.9f);
        time_ += dt_;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    voices_.insert(voices_.end(), voices.begin(), voices.end());
}

}  // namespace wx
