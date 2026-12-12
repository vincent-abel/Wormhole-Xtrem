// A walker in the water: when he wades and when he swims, what is heard of him, and how he comes up again.
#include <cmath>
#include <cstdio>
#include <map>

#include "game/wading.h"

using namespace wx;

static int failures = 0;
#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);          \
            ++failures;                                                          \
        }                                                                        \
    } while (0)

using Kind = WaterBeat::Kind;

// Moves him on for some seconds at a depth and a speed; counts what happened.
static std::map<Kind, int> live(Wader& w, double seconds, double depthM, double speedMS, double fellMS = 0) {
    std::map<Kind, int> beats;
    const double dt = 1.0 / 60.0;
    for (double t = 0; t < seconds; t += dt) {
        for (const WaterBeat& b : w.update({depthM, speedMS * dt, fellMS, dt})) {
            CHECK(b.strength > 0 && b.strength <= 1 && (b.side == 1 || b.side == -1));
            ++beats[b.kind];
        }
        fellMS = 0;
        CHECK(std::isfinite(w.bobM()) && std::fabs(w.rollRad()) < 0.2);
    }
    return beats;
}

int main() {
    // Dry ground makes no sound of water.
    Wader w;
    CHECK(live(w, 3, 0, 1.5).empty() && w.footing() == Footing::Dry && w.bobM() == 0 && w.underM() < 0);

    // Knee deep: steps, and no swimming.
    auto beats = live(w, 4, 0.5, 1.5);
    CHECK(w.footing() == Footing::Wading && beats[Kind::Step] >= 6 && beats[Kind::Stroke] == 0 && beats[Kind::Splash] == 0);
    CHECK(live(w, 4, 0.5, 0).empty());                        // who stands still is silent

    // Out of his depth he swims, his hands in turn, his head over the water.
    beats = live(w, 10, 3.0, 1.8);
    CHECK(w.footing() == Footing::Swimming && beats[Kind::Splash] == 1 && beats[Kind::Stroke] >= 8 && beats[Kind::Step] == 0);
    CHECK(w.swimming() > 0.95 && w.stroking() > 0.95 && w.underM() < 0 && std::fabs(w.sunkM() - kFloatM) < 1e-9);
    beats = live(w, 6, 3.0, 0);
    CHECK(beats[Kind::Stroke] == 0 && beats[Kind::Tread] >= 2 && w.stroking() < 0.05);

    // Between the two depths he goes on as he was, so that he does not change at every wave.
    live(w, 1, 0.5 * (kFloatM + kFootholdM), 1.0);
    CHECK(w.footing() == Footing::Swimming);
    live(w, 1, kFootholdM - 0.05, 1.0);
    CHECK(w.footing() == Footing::Wading);
    live(w, 1, 0.5 * (kFloatM + kFootholdM), 1.0);
    CHECK(w.footing() == Footing::Wading);

    // Out on the bank, dripping, once.
    beats = live(w, 2, 0, 1.5);
    CHECK(w.footing() == Footing::Dry && beats[Kind::Leave] == 1 && w.swimming() < 0.05);

    // A fall into deep water takes the head under, and the water brings it up again.
    w.reset();
    beats = live(w, 0.4, 8.0, 0, 7.0);
    CHECK(beats[Kind::Splash] == 1 && w.underM() > 0.2);
    live(w, 5, 8.0, 0);
    CHECK(w.underM() < 0);
    // Never through the bottom.
    w.reset();
    live(w, 0.4, 1.5, 0, 14.0);
    CHECK(w.bobM() > -1.0);

    if (failures) {
        std::printf("%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("all wading tests passed\n");
    return 0;
}
