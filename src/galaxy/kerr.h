// A black hole that turns (Kerr): the radii of its horizon, of the circular orbits of light and of the
// innermost stable orbit of gas, and the path of light round it. Lengths here are in units of M = G M / c^2
// (half a Schwarzschild radius) unless the name says Rs; `a` is the spin, a = J / (M c), from 0 (no
// turn) to 1 (the fastest a hole can turn). The tracer is the same as the one of the lensing shader
// (src/render/black_hole.cpp), in double precision, so that the tests check what is drawn.
#pragma once
#include <algorithm>
#include <cmath>

#include "core/math.h"

namespace wx {

// The outer horizon: M (1 + sqrt(1 - a^2)); 2M without spin.
inline double kerrHorizon(double a) { return 1.0 + std::sqrt(std::max(1.0 - a * a, 0.0)); }

// The circular orbit of light in the plane of the equator, along the turn (prograde) or against it:
// 2M (1 + cos(2/3 acos(-+a))). 3M without spin; from M to 4M at the fastest turn.
inline double kerrPhotonOrbit(double a, bool prograde) {
    return 2.0 * (1.0 + std::cos(2.0 / 3.0 * std::acos(prograde ? -a : a)));
}

// The innermost stable circular orbit (Bardeen, Press and Teukolsky 1972): 6M without spin, M at the
// fastest prograde turn, 9M against it.
inline double kerrIsco(double a, bool prograde = true) {
    const double z1 = 1.0 + std::cbrt(1.0 - a * a) * (std::cbrt(1.0 + a) + std::cbrt(1.0 - a));
    const double z2 = std::sqrt(3.0 * a * a + z1 * z1);
    const double root = std::sqrt(std::max((3.0 - z1) * (3.0 + z1 + 2.0 * z2), 0.0));
    return 3.0 + z2 + (prograde ? -root : root);
}

// The angular momentum L (per unit energy) of the light that circles the hole at radius r of the
// photon region, along the turn when positive (Bardeen 1973). In the plane of the equator, the edges of
// the shadow seen from far away along the equator are at these impact parameters.
inline double kerrCriticalL(double a, double r) { return (r * r * (3.0 - r) - a * a * (r + 1.0)) / (a * (r - 1.0)); }

// Half-widths of the shadow seen from far away in the plane of the equator: from its centre to its edge
// on the side that turns towards the viewer (the narrower) and on the other side. 3 sqrt(3) M both
// without spin.
inline double kerrCriticalLMin(double a) { return a < 1e-6 ? 3.0 * std::sqrt(3.0) : kerrCriticalL(a, kerrPhotonOrbit(a, true)); }
inline double kerrCriticalLMax(double a) { return a < 1e-6 ? 3.0 * std::sqrt(3.0) : -kerrCriticalL(a, kerrPhotonOrbit(a, false)); }

// The path of a ray of light. Coordinates of Boyer and Lindquist (r, mu = cos theta, phi round the
// axis z), with the constants of the motion: energy 1, angular momentum L round the axis, and Carter's
// constant Q. With Mino's time lambda (d lambda = d tau / Sigma) the motion obeys, without the signs of
// the square roots that a first-order form would have to flip at each turning point:
//     r''  = 2 r (r^2 + a^2 - a L) - (r - M) (Q + (L - a)^2)
//     mu'' = -(Q + L^2 - a^2) mu - 2 a^2 mu^3
//     phi' = a (r^2 + a^2 - a L) / Delta - a + L / (1 - mu^2)
// integrated with fourth-order Runge-Kutta steps of about `h` radians of the orbit.
struct KerrRay {
    double a = 0.0, m = 1.0;          // spin parameter a (in the units of m) and the mass
    double L = 0.0, Q = 0.0;          // constants of the motion, for an energy of 1
    double Lround = 0.0;              // L in the turn round the pole, 0 when the ray goes straight over it (see kerrPole)
    double nu = 1.0;                  // energy the camera (at rest against the turning space) gives it
    double r = 0.0, rd = 0.0, mu = 0.0, mud = 0.0, phi = 0.0;
};

// A ray whose angular momentum round the axis is next to nothing goes over a pole, where phi jumps by
// half a turn in a moment no step can follow: its L / (1 - mu^2) is left out, and phi is turned by pi
// where mu turns back at the pole instead.
inline bool kerrPole(double L, double Q) { return std::abs(L) < 1e-2 * std::sqrt(std::max(Q + L * L, 0.0)); }

// Positions in the frame of the hole (z along its axis) from the coordinates of Boyer and Lindquist:
// x = sqrt(r^2 + a^2) sin theta cos phi, y = ... sin phi, z = r cos theta.
inline dvec3 kerrCartesian(double a, double r, double mu, double phi) {
    const double s = std::sqrt(std::max(1.0 - mu * mu, 0.0)) * std::sqrt(r * r + a * a);
    return {s * std::cos(phi), s * std::sin(phi), r * mu};
}

// The ray that leaves `pos` along `dir` (unit), seen by an observer whose angular velocity is that of
// the space round it (the zero angular momentum observer, at rest far from the hole).
inline KerrRay kerrStart(double a, double m, const dvec3& pos, const dvec3& dir) {
    KerrRay k;
    k.a = a;
    k.m = m;
    const double rho2 = dot(pos, pos), a2 = a * a;
    const double r2 = 0.5 * ((rho2 - a2) + std::sqrt((rho2 - a2) * (rho2 - a2) + 4.0 * a2 * pos.z * pos.z));
    const double r = std::sqrt(r2), mu = std::clamp(pos.z / r, -1.0, 1.0), s = std::max(std::sqrt(1.0 - mu * mu), 1e-6);
    const double phi = std::atan2(pos.y, pos.x), ra = std::sqrt(r2 + a2);
    const dvec3 radial{std::cos(phi), std::sin(phi), 0.0};
    const dvec3 er = normalize(radial * (r / ra * s) + dvec3(0, 0, mu));
    const dvec3 et = normalize(radial * (ra * mu) - dvec3(0, 0, r * s));
    const dvec3 ep{-std::sin(phi), std::cos(phi), 0.0};
    const double nr = dot(dir, er), nt = dot(dir, et), np = dot(dir, ep);
    const double sigma = r2 + a2 * mu * mu, delta = r2 - 2.0 * m * r + a2;
    const double A = (r2 + a2) * (r2 + a2) - a2 * delta * s * s;
    const double alpha = std::sqrt(sigma * delta / A), omega = 2.0 * m * a * r / A;
    const double lt = np * std::sqrt(A / sigma) * s;
    k.nu = 1.0 / (alpha + omega * lt);
    k.L = k.nu * lt;
    const double ptheta = k.nu * nt * std::sqrt(sigma);
    k.Q = ptheta * ptheta + mu * mu * (k.L * k.L / (s * s) - a2);
    k.r = r;
    k.rd = k.nu * nr * std::sqrt(sigma * delta);
    k.mu = mu;
    k.mud = -s * ptheta;
    k.phi = phi;
    k.Lround = kerrPole(k.L, k.Q) ? 0.0 : k.L;
    return k;
}

// One step of Mino time `dl`.
inline void kerrStep(KerrRay& k, double dl) {
    const double a = k.a, a2 = a * a, m = k.m, L = k.L;
    const double K = k.Q + (L - a) * (L - a), C = k.Q + L * L - a2;
    auto deriv = [&](const double y[5], double d[5]) {
        const double r = y[0], mu = y[2];
        const double P = r * r + a2 - a * L, delta = r * r - 2.0 * m * r + a2;
        d[0] = y[1];
        d[1] = 2.0 * r * P - (r - m) * K;
        d[2] = y[3];
        d[3] = -C * mu - 2.0 * a2 * mu * mu * mu;
        d[4] = a * P / delta - a + k.Lround / std::max(1.0 - mu * mu, 1e-6);
    };
    const double y[5] = {k.r, k.rd, k.mu, k.mud, k.phi};
    const double mud0 = k.mud;
    double k1[5], k2[5], k3[5], k4[5], t[5];
    deriv(y, k1);
    for (int i = 0; i < 5; ++i) t[i] = y[i] + 0.5 * dl * k1[i];
    deriv(t, k2);
    for (int i = 0; i < 5; ++i) t[i] = y[i] + 0.5 * dl * k2[i];
    deriv(t, k3);
    for (int i = 0; i < 5; ++i) t[i] = y[i] + dl * k3[i];
    deriv(t, k4);
    double out[5];
    for (int i = 0; i < 5; ++i) out[i] = y[i] + dl / 6.0 * (k1[i] + 2.0 * k2[i] + 2.0 * k3[i] + k4[i]);
    k.r = out[0];
    k.rd = out[1];
    k.mu = out[2];
    k.mud = out[3];
    k.phi = out[4];
    // The second-order form drifts off the ray: on the way in, a small error grows into a turn back that
    // the ray does not take. Away from its turning points, r' is set back to the square root of the
    // radial potential R(r) = (r^2 + a^2 - a L)^2 - Delta (Q + (L - a)^2), with its sign.
    const double r = k.r, P = r * r + a2 - a * L, R = P * P - (r * r - 2.0 * m * r + a2) * K, scale = r * r + a2;
    if (R > 0.0025 * scale * scale) k.rd = std::copysign(std::sqrt(R), k.rd);
    if (k.Lround == 0.0 && mud0 * k.mud < 0.0 && std::abs(k.mu) > 0.9) k.phi += 3.14159265358979;
}

// The step of Mino time for about `h` radians of the orbit: the angle a ray sweeps grows as
// sqrt(Q + L^2) in Mino time. Far out, where the ray is nearly straight, r grows as r^2 on its way, and
// steps of kKerrRadialStep times h of its logarithm are enough. A ray that passes close over a pole turns
// there quickly round the axis, by L / (1 - mu^2): half a turn in a moment as it goes past it.
constexpr double kKerrRadialStep = 2.0;
inline double kerrStepSize(const KerrRay& k, double h) {
    const double b = std::sqrt(std::max(k.Q + k.L * k.L, 0.0)), round = std::abs(k.Lround) / std::max(1.0 - k.mu * k.mu, 1e-6);
    return h / std::max(std::max(b, k.r / kKerrRadialStep), round);
}

// Once a ray is on its way out, kEscapeImpact times its impact parameter away, what is left of its bending
// is that of the weak field: it turns towards the hole by (1 - cos alpha) / b (r_s = 2M = 1 there), alpha
// being the angle between its way and the way out from the hole, with the next order (15 pi / 64) / b^2.
constexpr double kKerrEscapeImpact = 20.0;
inline dvec3 kerrWeakFieldExit(const dvec3& p, const dvec3& d, double m, double b) {
    const double rs = 2.0 * m, bs = std::max(b / rs, 1e-6);
    const double along = 1.0 - dot(d, normalize(p));
    const dvec3 nearest = p - d * dot(p, d);
    if (dot(nearest, nearest) < 1e-30) return d;
    return normalize(d - normalize(nearest) * (along / bs + 0.7363 * 0.5 * along / (bs * bs)));
}

// Follows the ray: true if it falls into the hole (or circles it more than twice), false if it
// escapes, then with `out` its direction far away.
inline bool kerrCaptured(KerrRay k, double h, dvec3* out = nullptr, int* steps = nullptr) {
    const double r0 = k.r, horizon = k.m * kerrHorizon(k.a / k.m);
    const double b = std::sqrt(std::max(k.Q + k.L * k.L, 0.0));
    const double escape = std::max(kKerrEscapeImpact * b, 2.0 * r0);
    double swept = 0.0;
    for (int i = 0; i < 20000; ++i) {
        if (steps) *steps = i + 1;
        const dvec3 p0 = kerrCartesian(k.a, k.r, k.mu, k.phi);
        const double dl = kerrStepSize(k, h);
        kerrStep(k, dl);
        swept += dl * b;
        if (k.r < horizon * 1.01) return true;
        if (k.rd > 0.0 && k.r > escape) {
            const dvec3 p = kerrCartesian(k.a, k.r, k.mu, k.phi);
            if (out) *out = kerrWeakFieldExit(p, normalize(p - p0), k.m, b);
            return false;
        }
        if (swept > 4.0 * 3.14159265358979) return true;
    }
    return true;
}

}  // namespace wx
