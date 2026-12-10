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
// The motion in r and that in angle do not depend on each other. The angles are followed as the unit
// vector n = (sin theta cos phi0, sin theta sin phi0, mu), where phi0 takes the last term of phi' alone:
// n moves on the sphere as a point would under the potential -a^2 mu^2 / 2, with angular momentum L
// round the axis,
//     n'' = -(Q + L^2 + 2 a^2 mu^2) n + a^2 mu z,
// and phi = phi0 + psi, the space dragged round by the hole turning it on by psi' = a (r^2 + a^2 - a L)
// / Delta - a. Unlike phi, which turns by half a turn in a moment as the ray goes close over a pole, n
// goes over it as smoothly as anywhere. All is integrated with fourth-order Runge-Kutta steps of about
// `h` radians of the orbit.
struct KerrRay {
    double a = 0.0, m = 1.0;          // spin parameter a (in the units of m) and the mass
    double L = 0.0, Q = 0.0;          // constants of the motion, for an energy of 1
    double nu = 1.0;                  // energy the camera (at rest against the turning space) gives it
    double r = 0.0, rd = 0.0, psi = 0.0;
    dvec3 n, v;                       // the direction from the centre and dn / dlambda
};

// Positions in the frame of the hole (z along its axis) from the coordinates of Boyer and Lindquist:
// x = sqrt(r^2 + a^2) sin theta cos phi, y = ... sin phi, z = r cos theta.
inline dvec3 kerrCartesian(const KerrRay& k) {
    const double c = std::cos(k.psi), s = std::sin(k.psi), w = std::sqrt(k.r * k.r + k.a * k.a);
    return {w * (c * k.n.x - s * k.n.y), w * (s * k.n.x + c * k.n.y), k.r * k.n.z};
}

// The ray that leaves `pos` along `dir` (unit), seen by an observer whose angular velocity is that of
// the space round it (the zero angular momentum observer, at rest far from the hole).
inline KerrRay kerrStart(double a, double m, const dvec3& pos, const dvec3& dir) {
    KerrRay k;
    k.a = a;
    k.m = m;
    const double rho2 = dot(pos, pos), a2 = a * a;
    const double r2 = 0.5 * ((rho2 - a2) + std::sqrt((rho2 - a2) * (rho2 - a2) + 4.0 * a2 * pos.z * pos.z));
    const double r = std::sqrt(r2), mu = std::clamp(pos.z / r, -1.0, 1.0), s = std::sqrt(std::max(1.0 - mu * mu, 0.0));
    const double phi = pos.x == 0.0 && pos.y == 0.0 ? 0.0 : std::atan2(pos.y, pos.x), ra = std::sqrt(r2 + a2);
    const dvec3 radial{std::cos(phi), std::sin(phi), 0.0};
    const dvec3 er = normalize(radial * (r / ra * s) + dvec3(0, 0, mu));
    const dvec3 et = normalize(radial * (ra * mu) - dvec3(0, 0, r * s));
    const dvec3 ep{-std::sin(phi), std::cos(phi), 0.0};
    const double nr = dot(dir, er), nt = dot(dir, et), np = dot(dir, ep);
    const double sigma = r2 + a2 * mu * mu, delta = r2 - 2.0 * m * r + a2;
    const double A = (r2 + a2) * (r2 + a2) - a2 * delta * s * s;
    const double alpha = std::sqrt(sigma * delta / A), omega = 2.0 * m * a * r / A;
    const double ls = np * std::sqrt(A / sigma);     // L / sin theta, for an energy of 1 at the camera
    k.nu = 1.0 / (alpha + omega * ls * s);
    k.L = k.nu * ls * s;
    const double ptheta = k.nu * nt * std::sqrt(sigma);
    k.Q = ptheta * ptheta + mu * mu * (k.nu * k.nu * ls * ls - a2);
    k.r = r;
    k.rd = k.nu * nr * std::sqrt(sigma * delta);
    k.n = {s * radial.x, s * radial.y, mu};
    k.v = dvec3(mu * radial.x, mu * radial.y, -s) * ptheta + ep * (k.nu * ls);
    return k;
}

// One step of Mino time `dl`.
inline void kerrStep(KerrRay& k, double dl) {
    const double a = k.a, a2 = a * a, m = k.m, L = k.L;
    const double K = k.Q + (L - a) * (L - a), B2 = k.Q + L * L;
    auto radial = [&](const double y[3], double d[3]) {
        const double r = y[0], P = r * r + a2 - a * L;
        d[0] = y[1];
        d[1] = 2.0 * r * P - (r - m) * K;
        d[2] = a * P / (r * r - 2.0 * m * r + a2) - a;
    };
    auto turn = [&](const dvec3& n) { return dvec3(0.0, 0.0, a2 * n.z) - n * (B2 + 2.0 * a2 * n.z * n.z); };
    const double y[3] = {k.r, k.rd, k.psi};
    double k1[3], k2[3], k3[3], k4[3], t[3];
    radial(y, k1);
    for (int i = 0; i < 3; ++i) t[i] = y[i] + 0.5 * dl * k1[i];
    radial(t, k2);
    for (int i = 0; i < 3; ++i) t[i] = y[i] + 0.5 * dl * k2[i];
    radial(t, k3);
    for (int i = 0; i < 3; ++i) t[i] = y[i] + dl * k3[i];
    radial(t, k4);
    k.r += dl / 6.0 * (k1[0] + 2.0 * k2[0] + 2.0 * k3[0] + k4[0]);
    k.rd += dl / 6.0 * (k1[1] + 2.0 * k2[1] + 2.0 * k3[1] + k4[1]);
    k.psi += dl / 6.0 * (k1[2] + 2.0 * k2[2] + 2.0 * k3[2] + k4[2]);
    const dvec3 n = k.n, v1 = k.v, a1 = turn(n);
    const dvec3 v2 = v1 + a1 * (0.5 * dl), a2v = turn(n + v1 * (0.5 * dl));
    const dvec3 v3 = v1 + a2v * (0.5 * dl), a3 = turn(n + v2 * (0.5 * dl));
    const dvec3 v4 = v1 + a3 * dl, a4 = turn(n + v3 * dl);
    // Kept on the sphere, its speed along it.
    k.n = normalize(n + (v1 + v2 * 2.0 + v3 * 2.0 + v4) * (dl / 6.0));
    k.v = v1 + (a1 + a2v * 2.0 + a3 * 2.0 + a4) * (dl / 6.0);
    k.v = k.v - k.n * dot(k.v, k.n);
    // The second-order form drifts off the ray: on the way in, a small error grows into a turn back that
    // the ray does not take. Away from its turning points, r' is set back to the square root of the
    // radial potential R(r) = (r^2 + a^2 - a L)^2 - Delta (Q + (L - a)^2), with its sign.
    const double r = k.r, P = r * r + a2 - a * L, R = P * P - (r * r - 2.0 * m * r + a2) * K, scale = r * r + a2;
    if (R > 0.0025 * scale * scale) k.rd = std::copysign(std::sqrt(R), k.rd);
}

// The step of Mino time for about `h` radians of the orbit: the angle a ray sweeps grows as
// sqrt(Q + L^2) in Mino time. Far out, where the ray is nearly straight, r grows as r^2 on its way, and
// steps of kKerrRadialStep times h of its logarithm are enough.
constexpr double kKerrRadialStep = 2.0;
inline double kerrStepSize(const KerrRay& k, double h) {
    const double b = std::sqrt(std::max(k.Q + k.L * k.L, 0.0));
    return h / std::max(b, k.r / kKerrRadialStep);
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
        const dvec3 p0 = kerrCartesian(k);
        const double dl = kerrStepSize(k, h);
        kerrStep(k, dl);
        swept += dl * b;
        if (k.r < horizon * 1.01) return true;
        if (k.rd > 0.0 && k.r > escape) {
            const dvec3 p = kerrCartesian(k);
            if (out) *out = kerrWeakFieldExit(p, normalize(p - p0), k.m, b);
            return false;
        }
        if (swept > 4.0 * 3.14159265358979) return true;
    }
    return true;
}

}  // namespace wx
