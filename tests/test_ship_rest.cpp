// Where the ship comes to rest: on its legs on land and in shallow water, on its hull in deep water.
#include <cmath>
#include <cstdio>

#include "game/ship_rest.h"

using namespace wx;

static int failures = 0;
#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);          \
            ++failures;                                                          \
        }                                                                        \
    } while (0)

// Water whose surface is at 0 over a bed `bedM` under or over it.
static GroundAt over(double bedM) { return {std::fmax(bedM, 0.0), std::fmax(-bedM, 0.0)}; }

int main() {
    // On land it stands on its legs, whatever the height.
    const ShipRest land = shipRest([](double, double) { return GroundAt{12.0, 0.0}; });
    CHECK(land.centreM == kShipStandM && !land.afloat && land.depthM == 0);

    // From the dry shore to the deep the hull comes down little by little, never through the bed.
    double before = kShipStandM;
    for (double depth = 0.0; depth < 20.0; depth += 0.05) {
        const ShipRest r = shipRest([&](double, double) { return over(-depth); });
        CHECK(r.centreM <= before + 1e-9 && before - r.centreM < 0.051);
        CHECK(r.centreM + depth >= kShipStandM - 1e-9 || r.afloat);
        CHECK(r.centreM >= -kShipDraughtM);
        CHECK(!r.afloat || depth - kShipDraughtM >= kShipStandM - 1e-6);
        CHECK(r.offRight == 0 || std::fabs(r.offRight) < 1e-9);
        before = r.centreM;
    }
    CHECK(before == -kShipDraughtM);

    // A bank on the right sends it to the left; between two banks it stays where it is.
    const ShipRest bank = shipRest([](double right, double) { return over(right > 7.0 ? 2.0 : -5.0); });
    CHECK(bank.afloat && bank.offRight < -0.3 && std::fabs(bank.offAft) < 0.6);
    const ShipRest river = shipRest([](double right, double) { return over(std::fabs(right) > 7.0 ? 2.0 : -5.0); });
    CHECK(river.afloat && std::fabs(river.offRight) < 1e-9);
    const ShipRest open = shipRest([](double, double) { return over(-30.0); });
    CHECK(open.offRight == 0 && open.offAft == 0);

    // Berths: level ground and open water are good ones, a dune is not, and half on a bank is the worst.
    const double level = berthUnevenM([](double, double) { return GroundAt{3.0, 0.0}; }), sea = berthUnevenM([](double, double) { return over(-9.0); });
    const double dune = berthUnevenM([](double right, double aft) { return GroundAt{3.0 + 2.0 * std::sin(right * 0.1) + 0.1 * aft, 0.0}; });
    const double shore = berthUnevenM([](double right, double) { return over(right * 0.5); });
    CHECK(level == 0 && sea == 0);
    CHECK(dune > kBerthSlackM && shore > dune);

    if (failures) {
        std::printf("%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("all ship rest tests passed\n");
    return 0;
}
