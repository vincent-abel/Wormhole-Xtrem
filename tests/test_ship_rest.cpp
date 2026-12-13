// Where the ship comes to rest: on its legs on land and in shallow water, on its hull in deep water;
// on a gentle slope leaning along it with every foot on the ground, on a steep one level.
#include <cmath>
#include <cstdio>

#include "core/math.h"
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
    const double dune = berthUnevenM([](double right, double aft) { return GroundAt{3.0 + 2.0 * std::sin(right * 0.3) + 0.1 * aft, 0.0}; });
    const double shore = berthUnevenM([](double right, double) { return over(right * 0.5); });
    CHECK(level == 0 && sea == 0);
    CHECK(dune > kBerthSlackM && shore > dune);
    // An even slope it can lie along is as good as level ground; a steep one is not.
    const double gentle = berthUnevenM([](double right, double aft) { return GroundAt{3.0 + 0.12 * right - 0.05 * aft, 0.0}; });
    const double cliff = berthUnevenM([](double right, double) { return GroundAt{3.0 + 0.45 * right, 0.0}; });
    CHECK(gentle < 1e-6 && cliff > kBerthSlackM);

    // On a slope, each design leans along it with every foot on the ground, whichever way it faces.
    for (int d = 0; d < kShipDesignCount; ++d) {
        const ShipDesign design = ShipDesign(d);
        const ShipFeet feet = shipFeet(design);
        for (double degrees : {0.0, 3.0, 6.0, 9.5}) {
            for (double facing = 0.0; facing < 6.28; facing += 0.7) {
                const double rise = std::tan(degrees * kPi / 180.0), a = rise * std::cos(facing), b = rise * std::sin(facing);
                auto height = [&](double right, double aft) { return 40.0 + a * right + b * aft; };
                const ShipRest r = shipRest([&](double right, double aft) { return GroundAt{height(right, aft), 0.0}; }, design);
                CHECK(!r.steep && !r.afloat);
                // The level ship's axes: right, up, and the bow towards -aft.
                const dvec3 right(1, 0, 0), up(0, 1, 0), fwd(0, 0, -1);
                const Quat lean = Quat::axisAngle(fwd, r.roll) * Quat::axisAngle(right, r.pitch);
                const dvec3 centre(0, height(0, 0) + r.centreM, 0);
                double worst = 0;
                for (int i = 0; i < feet.count; ++i) {
                    const dvec3 sole = centre + lean.rotate(dvec3(feet.foot[i].x, -kShipStandM, feet.foot[i].z));
                    worst = std::max(worst, std::fabs(sole.y - height(sole.x, sole.z)));
                }
                CHECK(worst < 0.01);
                // Its up is square to the ground.
                const dvec3 normal = normalize(dvec3(-a, 1.0, -b));
                CHECK(dot(lean.rotate(up), normal) > 1.0 - 1e-9);
                if (degrees == 0.0) CHECK(r.pitch == 0 && r.roll == 0 && std::fabs(r.centreM - kShipStandM) < 1e-9);
            }
        }
        // Too steep, or a hump under the hull: it stands level on its centre, as before.
        const ShipRest steep = shipRest([](double right, double aft) { return GroundAt{40.0 + 0.3 * right + 0.1 * aft, 0.0}; }, design);
        CHECK(steep.steep && steep.pitch == 0 && steep.roll == 0 && steep.centreM == kShipStandM);
        const ShipRest hump = shipRest([](double right, double aft) { return GroundAt{40.0 + 2.5 * std::exp(-(right * right + aft * aft) / 30.0), 0.0}; }, design);
        CHECK(hump.steep && hump.pitch == 0 && hump.roll == 0);
        // On a sloping bed under shallow water it leans too; afloat it does not.
        const ShipRest wading = shipRest([](double right, double aft) { return over(-0.4 + 0.08 * right + 0.02 * aft); }, design);
        CHECK(!wading.afloat && wading.roll < -0.03 && std::fabs(wading.pitch) > 0.005);
        const ShipRest floating = shipRest([](double right, double) { return over(-9.0 + 0.1 * right); }, design);
        CHECK(floating.afloat && floating.roll == 0 && floating.pitch == 0);
    }

    if (failures) {
        std::printf("%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("all ship rest tests passed\n");
    return 0;
}
