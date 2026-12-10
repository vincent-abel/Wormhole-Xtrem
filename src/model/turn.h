// Cosine and sine of a turn, the same to the last bit on every machine: exact for quarter turns, and
// otherwise computed here with + - * / only, because the C library's own differ between systems and the
// dressing of a city compares what comes out of them with limits.
#pragma once
#include <cmath>
#include <numbers>

namespace wx::model {

inline void cosSin(float yaw, double& c, double& s) {
    // Whole quarters, and what is left of the turn within an eighth of a turn. (fmod and round are exact.)
    constexpr double kQuarter = std::numbers::pi / 2.0;
    const double q = std::fmod(double(yaw) / kQuarter, 4.0);
    const double whole = std::round(q);
    double cr = 1.0, sr = 0.0;
    if (std::fabs(q - whole) >= 1e-6) {
        // Taylor's series, far enough for the last bit of a double.
        const double x = (q - whole) * kQuarter, x2 = x * x;
        double a = 1.0, b = 1.0;
        for (int k = 16; k >= 2; k -= 2) a = 1.0 - x2 / double(k * (k - 1)) * a;
        for (int k = 17; k >= 3; k -= 2) b = 1.0 - x2 / double(k * (k - 1)) * b;
        cr = a;
        sr = x * b;
    }
    switch ((int(whole) % 4 + 4) % 4) {
    case 0: c = cr; s = sr; break;
    case 1: c = -sr; s = cr; break;
    case 2: c = -cr; s = -sr; break;
    default: c = sr; s = -cr; break;
    }
    c += 0.0;   // never a negative zero
    s += 0.0;
}

}  // namespace wx::model
