// The frame pacer, fed frame times from a fake clock: with vertical sync it must give the world
// steady steps of whole beats while the game's clock keeps to the real one; without it, or for a
// frame off the beat, it must give the time as measured.
#include <cmath>
#include <cstdio>
#include <random>

#include "game/frame_pacer.h"

using namespace wx;

static int failures = 0;
#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);          \
            ++failures;                                                          \
        }                                                                        \
    } while (0)

namespace {

// A display whose beat is `beat` seconds, seen through a clock read a little early or late each
// frame (normal noise of `noise` seconds on each reading): a frame time is a whole number of beats
// plus the difference of two readings, so the errors do not add up.
struct FakeVsync {
    double beat, noise;
    std::mt19937 rng{7};
    double lastError = 0.0;
    double frame(int beats = 1) {
        std::normal_distribution<double> error(0.0, noise);
        const double e = error(rng);
        const double t = beats * beat + e - lastError;
        lastError = e;
        return t;
    }
};

struct Run {
    double worstStep = 0.0;       // the largest gap between a step and the beat, once settled
    double worstClockGap = 0.0;   // the largest gap between the game's clock and the real one, once settled
    double finalClockGap = 0.0;
};

Run fly(FramePacer& pacer, FakeVsync& display, int frames, int settle) {
    Run r;
    double real = 0.0, game = 0.0;
    for (int i = 0; i < frames; ++i) {
        const double measured = display.frame();
        const double dt = pacer.step(measured);
        real += measured;
        game += dt;
        if (i >= settle) {
            r.worstStep = std::max(r.worstStep, std::fabs(dt - display.beat));
            r.worstClockGap = std::max(r.worstClockGap, std::fabs(game - real));
        }
    }
    r.finalClockGap = std::fabs(game - real);
    return r;
}

}  // namespace

int main() {
    // No vertical sync: every frame time is passed on as it is.
    {
        FramePacer pacer(0.0);
        for (double t : {0.003, 0.0167, 0.5, 0.0})
            CHECK(pacer.step(t) == t);
    }

    // A 60 Hz display read with a clock that wobbles by half a millisecond: once the pacer has
    // settled, every step is the beat within a few hundredths of a millisecond, and the game's clock
    // stays within a beat of the real one.
    {
        FramePacer pacer(1.0 / 60.0);
        FakeVsync display{1.0 / 60.0, 0.0005};
        const Run r = fly(pacer, display, 20000, 600);
        std::printf("60 Hz: worst step %.4f ms off the beat, clock within %.3f ms\n", r.worstStep * 1e3, r.worstClockGap * 1e3);
        CHECK(r.worstStep < 0.0002);
        CHECK(r.worstClockGap < 1.0 / 60.0);
        CHECK(std::fabs(pacer.period() - 1.0 / 60.0) < 2e-5);
    }

    // A "60 Hz" display that really runs at 59.94 Hz: the beat is learned.
    {
        FramePacer pacer(1.0 / 60.0);
        FakeVsync display{1.0 / 59.94, 0.0005};
        const Run r = fly(pacer, display, 20000, 1200);
        std::printf("59.94 Hz: beat learned %.4f ms (true %.4f), worst step %.4f ms, clock within %.3f ms\n", pacer.period() * 1e3,
                    1e3 / 59.94, r.worstStep * 1e3, r.worstClockGap * 1e3);
        CHECK(std::fabs(pacer.period() - 1.0 / 59.94) < 2e-5);
        CHECK(r.worstStep < 0.0002);
        CHECK(r.worstClockGap < 1.0 / 60.0);
    }

    // A display said to run at 60 Hz that runs at 75 Hz: the frame times are at the edge of what is
    // taken as one beat. Some frames are taken as measured while the beat is learned; the game's
    // clock must still keep to the real one (it once ran ahead for good: a frame off the beat paid
    // back a debt larger than itself, and the rest was dropped).
    {
        FramePacer pacer(1.0 / 60.0);
        FakeVsync display{1.0 / 75.0, 0.0007};
        const Run r = fly(pacer, display, 20000, 3000);
        std::printf("75 Hz said 60: beat learned %.4f ms, clock within %.3f ms at the end\n", pacer.period() * 1e3, r.finalClockGap * 1e3);
        CHECK(std::fabs(pacer.period() - 1.0 / 75.0) < 5e-5);
        CHECK(r.worstClockGap < 0.01);
        CHECK(r.finalClockGap < 0.01);
    }

    // A frame that misses a beat moves the world by two beats, not by one or by the wobble.
    {
        FramePacer pacer(1.0 / 60.0);
        FakeVsync display{1.0 / 60.0, 0.0003};
        fly(pacer, display, 600, 0);
        const double dt = pacer.step(display.frame(2));
        CHECK(std::fabs(dt - 2.0 / 60.0) < 0.0005);
    }

    // A long stall (loading, a window being dragged) is off the beat: it is passed on as measured, with
    // what was owed, and the caller clamps it.
    {
        FramePacer pacer(1.0 / 60.0);
        FakeVsync display{1.0 / 60.0, 0.0005};
        fly(pacer, display, 600, 0);
        const double owed = pacer.debt();
        CHECK(std::fabs(pacer.step(2.0) - (2.0 + owed)) < 1e-12);
        CHECK(std::fabs(pacer.debt()) < 1e-12);
    }

    // A frame much shorter than what was given ahead of time does not move the world backwards, and
    // what it could not pay back is still owed.
    {
        FramePacer pacer(1.0 / 60.0);
        for (int i = 0; i < 50; ++i) pacer.step(1.0 / 60.0 * 0.85);   // each frame taken as a whole beat: ahead of time
        const double ahead = pacer.debt();
        CHECK(ahead < -0.005);
        const double dt = pacer.step(0.001);                       // off the beat
        CHECK(dt == 0.0);
        CHECK(std::fabs(pacer.debt() - (ahead + 0.001)) < 1e-12);
    }

    // Frames without vsync on a display paced at 60 Hz (vsync turned off by the driver): off the beat,
    // taken as measured.
    {
        FramePacer pacer(1.0 / 60.0);
        for (int i = 0; i < 100; ++i) CHECK(std::fabs(pacer.step(0.003) - 0.003) < 1e-12);
    }

    // After a pause (a minimised window) the pacer starts again owing nothing, with the beat it had
    // learned: the first frame back is a plain beat.
    {
        FramePacer pacer(1.0 / 60.0);
        FakeVsync display{1.0 / 59.94, 0.0005};
        fly(pacer, display, 3000, 0);
        const double beat = pacer.period();
        pacer.restart();
        CHECK(pacer.debt() == 0.0);
        CHECK(pacer.period() == beat);
        CHECK(std::fabs(pacer.step(beat) - beat) < 1e-12);
    }

    if (failures) {
        std::printf("%d failure(s)\n", failures);
        return 1;
    }
    std::printf("frame pacer: all checks passed\n");
    return 0;
}
