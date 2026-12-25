#include "render/black_hole.h"

#include <algorithm>
#include <cmath>
#include <string>

#include "galaxy/black_hole.h"
#include "render/gl_util.h"

namespace wx {

namespace {

const char* kVs = R"(#version 450 core
out vec2 vNdc;
void main() {
    vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2)) * 2.0 - 1.0;
    vNdc = p;
    gl_Position = vec4(p, 0.0, 1.0);
})";

// Lengths are in Schwarzschild radii: the horizon is the unit sphere. A ray of light stays in the plane
// of its start and direction; with u = 1/r and the angle phi in that plane its path obeys
//     d2u/dphi2 = 1.5 u^2 - u,
// integrated here with fourth-order Runge-Kutta steps in phi. Where it crosses the plane of the disc
// is found exactly from the angle at which that plane cuts the plane of the ray.
// Round a hole that turns (uSpin > 0) the rays leave their planes: they follow the null geodesics of
// the Kerr metric in the coordinates of Boyer and Lindquist, with Carter's constant (see kerr.h, which
// holds the same tracer for the tests). The disc then lies in the plane of the equator and turns with
// the hole.
const char* kFs = R"(#version 450 core
in vec2 vNdc;
uniform sampler2D uScene;
uniform sampler2D uDepth;
uniform samplerCube uSky;               // the background as drawn, with its mipmaps
uniform samplerCube uSkyDiffuse;        // the same without its stars, full size only
uniform usampler2DArray uStars;          // the stars taken out of it, one texel each (see kStarFs)
uniform sampler3D uNoise;
uniform vec3 uCam, uRight, uUp, uFwd;
uniform vec3 uDiskN, uDiskA, uDiskB;     // axis of the disc and two axes in its plane
uniform vec2 uTan;
uniform float uPixel;                    // radians per pixel
uniform float uStep;                     // integration step, radians of the orbit
uniform float uDiscIn, uDiscOut, uDiscTemp, uDiscTime;
uniform float uJets;
uniform float uSpin;                     // a = J / (M c), in Schwarzschild radii (half the spin); 0: Schwarzschild
uniform float uFall;                     // the camera's inward speed past an observer at rest, / c
uniform float uWhiteout;
uniform float uSkySize;
uniform float uForegroundKm, uNearKm;
uniform float uCityWormhole;
out vec4 oCol;

const float kPi = 3.14159265;
const float kCritical = 2.5980762;       // impact parameter of the rays that graze the photon sphere
const float kMaxTurn = 4.0 * kPi;        // rays that wind further are taken as lost in the photon ring
const float kLayer = 36.0;               // life of one layer of the gas pattern, in r_s / c

float noiseAt(vec3 q, float lod) { return textureLod(uNoise, q, lod).r; }

// The two jets of an active hole, along the axis of its disc: plasma thrown out at nearly the speed of
// light (Lorentz factor 3) from a couple of radii above the hole, narrow at its foot and widening as a
// paraboloid, with bright knots, shocks that run outwards, and twisted filaments. The light of a jet
// coming towards the viewer is beamed (as the Doppler factor to the power 2.5), that of the other one
// is all but lost. `toCam` is the way its light leaves `p` towards the camera; returns light per r_s.
const float kJetReach = 420.0;
const float kJetBeta = 0.943;
const float kJetGamma = 3.0;
float jetWidth(float az) { return 0.45 + 0.42 * sqrt(az) + 0.012 * az; }
vec3 jetLight(vec3 p, vec3 toCam, float lod) {
    float z = dot(p, uDiskN);
    float az = abs(z);
    if (az < 1.6 || az > kJetReach) return vec3(0.0);
    float w = jetWidth(az);
    vec3 across = p - uDiskN * z;
    float rho2 = dot(across, across) / (w * w);
    if (rho2 > 6.0) return vec3(0.0);
    float side = z > 0.0 ? 0.0 : 1.0;
    float lz = log(az);
    // A bright spine in a fainter sheath; light spreads as the jet widens.
    float body = exp(-3.2 * rho2) + 0.35 * exp(-1.1 * rho2);
    // Knots, spaced by the logarithm of the height and moving out, each of its own strength, sharper
    // on their outer side like the shocks they are.
    float phase = 2.1 * lz - 0.035 * uDiscTime + 0.37 * side;
    float cell = floor(phase);
    float strength = fract(sin(cell * 12.9898 + side * 78.233) * 43758.5453);
    float f = fract(phase);
    float knot = exp(-f * 7.0) + exp(-(1.0 - f) * 30.0);
    knot = 0.3 + 2.4 * knot * (0.25 + 0.75 * strength);
    // Filaments twisted round the axis: the noise is read at the place of `p` across the jet, in its
    // widths, turned by the twist. Read at its angle round the axis alone, it had no value on the axis
    // itself, where the spine is brightest, and every ray through the axis saw a seam there.
    vec2 xy = vec2(dot(across, uDiskA), dot(across, uDiskB));
    vec2 tw = vec2(cos(1.7 * lz), sin(1.7 * lz));
    xy = vec2(tw.x * xy.x - tw.y * xy.y, tw.y * xy.x + tw.x * xy.y);
    vec2 cs = xy / w;
    float fil = noiseAt(vec3(cs * 0.35 + side * 5.0, lz * 1.4 - 0.012 * uDiscTime), lod);
    fil = 0.45 + 1.2 * smoothstep(0.3, 0.75, fil);
    float rise = smoothstep(1.6, 4.5, az) * (1.0 - smoothstep(kJetReach * 0.5, kJetReach, az));
    float cosA = dot(sign(z) * uDiskN, toCam);
    float delta = 1.0 / (kJetGamma * (1.0 - kJetBeta * cosA));
    float beam = pow(delta * kJetGamma, 2.5);       // 1 seen side-on
    // Seen from in front, the light of the moving gas is bluer; from behind, redder.
    vec3 tint = mix(vec3(0.78, 0.62, 1.0), vec3(0.58, 0.76, 1.0), smoothstep(0.25, 2.0, delta));
    return tint * (0.32 * body * knot * fil * rise * beam / w);
}

struct Ray {
    vec3 dir;            // direction it leaves in, when it escapes
    bool lost;           // fell through the horizon, or circles for ever
    int hits;            // crossings of the disc, nearest first
    vec3 pos[3];
    float g[3];          // received over emitted frequency at each crossing
    vec3 jet[2];         // light of the jets met before the first crossing of the disc, and after it
    float nu;            // frequency the camera sees over that at infinity, for the light of the sky
};

float lapseAtCam;

// Frequency shift of light from the gas at `p` (radius r, u = 1/r), travelling against `ephi` (the
// direction of the traced ray round the hole) with impact parameter b: the gas orbits at
// beta = sqrt(1 / (2 (r - 1))) past an observer at rest there, and climbs out of the hole's pull.
float discShift(vec3 p, float r, float u, vec3 ephi, float b) {
    vec3 orbit = normalize(cross(uDiskN, p));
    float beta = sqrt(0.5 / max(r - 1.0, 0.5));
    float gamma = inversesqrt(1.0 - beta * beta);
    float across = clamp(b * u * sqrt(max(1.0 - u, 0.0)), -1.0, 1.0);
    float cosA = -across * dot(ephi, orbit);
    return sqrt(max(1.0 - u, 0.0)) / lapseAtCam / (gamma * (1.0 - beta * cosA));
}

vec2 deriv(vec2 y) { return vec2(y.y, 1.5 * y.x * y.x - y.x); }

// Light of the jets along the straight line from `ro` along `rd`, up to `tMax`.
vec3 jetsStraight(vec3 ro, vec3 rd, float tMax, float jitter) {
    float bq = dot(ro, rd), cq = dot(ro, ro) - kJetReach * kJetReach;
    float disc = bq * bq - cq;
    if (disc <= 0.0) return vec3(0.0);
    float t0 = max(-bq - sqrt(disc), 0.0), t1 = min(-bq + sqrt(disc), tMax);
    if (t1 <= t0) return vec3(0.0);
    const int kSteps = 64;
    float dt = (t1 - t0) / float(kSteps);
    vec3 sum = vec3(0.0);
    for (int i = 0; i < kSteps; ++i) {
        vec3 p = ro + rd * (t0 + (float(i) + jitter) * dt);
        sum += jetLight(p, -rd, 1.0) * dt;
    }
    return sum;
}

// ---- Kerr. M = 1/2 here. The ray is followed from the camera backwards in time, which is to follow it
// forwards round a hole that turns the other way: the tracer's spin is -uSpin.
// In Mino's time the way the ray goes round the hole (its direction n from the centre, a unit vector)
// does not depend on r: n moves on the unit sphere as a point would under the potential -a^2 mu^2 / 2,
// mu = cos theta = n.z, turning round the axis with angular momentum L. The space dragged round by the
// hole adds a turn psi round the axis that depends on r alone. n is followed as a vector, which goes
// over a pole as smoothly as anywhere: in theta and phi a ray that passes close to the axis would turn
// round it by half a turn in a moment no step can follow.
const float kM = 0.5;
struct Kerr {
    float L, Q;          // angular momentum round the axis and Carter's constant, for an energy of 1
    float nu;            // energy the camera gives it, for an energy of 1 far away
    vec2 y;              // r, dr/dlambda (lambda: Mino's time)
    vec3 n, v;           // direction from the centre, in uDiskA, uDiskB, uDiskN, and dn/dlambda
};
float kerrHorizon(float a) { return kM + sqrt(max(kM * kM - a * a, 0.0)); }
// x = sqrt(r^2 + a^2) sin theta cos phi, y = ... sin phi, z = r cos theta, phi turned on by psi.
vec3 kerrPos(float r, vec3 n, float psi, float a) {
    vec2 cs = vec2(cos(psi), sin(psi));
    vec2 t = sqrt(r * r + a * a) * vec2(cs.x * n.x - cs.y * n.y, cs.y * n.x + cs.x * n.y);
    return t.x * uDiskA + t.y * uDiskB + r * n.z * uDiskN;
}
// The ray that leaves `ro` along `rd`, as seen by an observer that turns with the space round it.
Kerr kerrStart(vec3 ro, vec3 rd, float a) {
    Kerr k;
    vec3 c = vec3(dot(ro, uDiskA), dot(ro, uDiskB), dot(ro, uDiskN));
    vec3 n = vec3(dot(rd, uDiskA), dot(rd, uDiskB), dot(rd, uDiskN));
    float a2 = a * a, rho2 = dot(c, c);
    float r2 = 0.5 * ((rho2 - a2) + sqrt((rho2 - a2) * (rho2 - a2) + 4.0 * a2 * c.z * c.z));
    float r = sqrt(r2), mu = clamp(c.z / r, -1.0, 1.0), s = sqrt(max(1.0 - mu * mu, 0.0));
    float phi = c.x == 0.0 && c.y == 0.0 ? 0.0 : atan(c.y, c.x), ra = sqrt(r2 + a2);
    vec3 radial = vec3(cos(phi), sin(phi), 0.0);
    vec3 er = normalize(radial * (r / ra * s) + vec3(0.0, 0.0, mu));
    vec3 et = normalize(radial * (ra * mu) - vec3(0.0, 0.0, r * s));
    vec3 ep = vec3(-sin(phi), cos(phi), 0.0);
    float nr = dot(n, er), nt = dot(n, et), np = dot(n, ep);
    float sigma = r2 + a2 * mu * mu, delta = r2 - 2.0 * kM * r + a2;
    float A = (r2 + a2) * (r2 + a2) - a2 * delta * s * s;
    float alpha = sqrt(max(sigma * delta / A, 1e-8)), omega = 2.0 * kM * a * r / A;
    float ls = np * sqrt(A / sigma);     // L / sin theta, for an energy of 1 at the camera
    k.nu = 1.0 / (alpha + omega * ls * s);
    k.L = k.nu * ls * s;
    float ptheta = k.nu * nt * sqrt(sigma);
    k.Q = ptheta * ptheta + mu * mu * (k.nu * k.nu * ls * ls - a2);
    k.y = vec2(r, k.nu * nr * sqrt(max(sigma * delta, 0.0)));
    k.n = vec3(s * radial.xy, mu);
    k.v = ptheta * vec3(mu * radial.xy, -s) + k.nu * ls * ep;
    return k;
}
// d/dlambda of r, r' and psi.
vec3 kerrRadial(vec2 y, float a, float L, float K) {
    float r = y.x, P = r * r + a * a - a * L;
    return vec3(y.y, 2.0 * r * P - (r - kM) * K, a * P / (r * r - 2.0 * kM * r + a * a) - a);
}
// n'' = -(Q + L^2 + 2 a^2 mu^2) n + a^2 mu z: mu'' = -(Q + L^2 - a^2) mu - 2 a^2 mu^3, and round the
// axis n turns with n.x n.y' - n.y n.x' = L.
vec3 kerrTurn(vec3 n, float a, float B2) { return vec3(0.0, 0.0, a * a * n.z) - (B2 + 2.0 * a * a * n.z * n.z) * n; }
// Received over emitted frequency of the light of the gas at radius r of the disc, on its prograde
// circular orbit of angular velocity sqrt(M) / (r^1.5 + a sqrt(M)), for a ray of energy 1 at infinity
// whose angular momentum, followed backwards, is L; the camera gives it nu.
float kerrDiscShift(float r, float nu, float L) {
    const float sm = 0.70710678;
    float r15 = r * sqrt(r);
    float ut = (r15 + uSpin * sm) / (pow(r, 0.75) * sqrt(max(r15 - 3.0 * kM * sqrt(r) + 2.0 * uSpin * sm, 1e-4)));
    float omega = sm / (r15 + uSpin * sm);
    return nu / (ut * (1.0 + omega * L));
}
// How near the ray of constants L, Q passes to the edge of the shadow: the least, over the photon
// region, of the radial potential R(r) over (r^2 + a^2)^2: 0 at the edge, 1 - (b / b_c)^2 without spin.
float kerrEdge(float L, float Q, float a) {
    float K = Q + (L - a) * (L - a), lo = kerrHorizon(a) * 1.02, least = 1e9;
    for (int i = 0; i < 24; ++i) {
        float r = mix(lo, 2.2, float(i) / 23.0);
        float P = r * r + a * a - a * L, w = r * r + a * a;
        least = min(least, (P * P - (r * r - 2.0 * kM * r + a * a) * K) / (w * w));
    }
    return least;
}
Ray traceKerr(Ray R, vec3 ro, vec3 rd, float step, bool jets, float jitter) {
    float a = -uSpin;
    Kerr k = kerrStart(ro, rd, a);
    R.nu = k.nu;
    float B2 = max(k.Q + k.L * k.L, 0.0), b = sqrt(B2);
    float horizon = kerrHorizon(a);
    // Once on its way out this far, what is left of the bending is that of the weak field (see kerr.h).
    float escape = max(20.0 * b, 2.0 * length(ro));
    float K = k.Q + (k.L - a) * (k.L - a);
    vec2 y = k.y;
    vec3 n = k.n, v = k.v;
    float psi = 0.0, swept = 0.0;
    vec3 p = ro;
    bool escaped = false;
    for (int i = 0; i < 600; ++i) {
        // About `step` radians of the orbit, twice that of the logarithm of r far out where the ray is
        // nearly straight.
        float dl = step / max(b, 0.5 * y.x);
        vec3 k1 = kerrRadial(y, a, k.L, K);
        vec3 k2 = kerrRadial(y + 0.5 * dl * k1.xy, a, k.L, K);
        vec3 k3 = kerrRadial(y + 0.5 * dl * k2.xy, a, k.L, K);
        vec3 k4 = kerrRadial(y + dl * k3.xy, a, k.L, K);
        vec3 dr = dl / 6.0 * (k1 + 2.0 * k2 + 2.0 * k3 + k4);
        vec2 yn = y + dr.xy;
        float psin = psi + dr.z;
        vec3 a1 = kerrTurn(n, a, B2);
        vec3 v2 = v + 0.5 * dl * a1, a2 = kerrTurn(n + 0.5 * dl * v, a, B2);
        vec3 v3 = v + 0.5 * dl * a2, a3 = kerrTurn(n + 0.5 * dl * v2, a, B2);
        vec3 v4 = v + dl * a3, a4 = kerrTurn(n + dl * v3, a, B2);
        vec3 nn = n + dl / 6.0 * (v + 2.0 * v2 + 2.0 * v3 + v4);
        vec3 vn = v + dl / 6.0 * (a1 + 2.0 * a2 + 2.0 * a3 + a4);
        // Kept on the sphere, its speed along it.
        nn = normalize(nn);
        vn -= nn * dot(vn, nn);
        // Away from its turning points, r' is set back on the radial potential: the second-order form
        // would otherwise drift into a turn the ray does not take.
        float P = yn.x * yn.x + a * a - a * k.L, w = yn.x * yn.x + a * a;
        float Rr = P * P - (yn.x * yn.x - 2.0 * kM * yn.x + a * a) * K;
        if (Rr > 0.0025 * w * w) yn.y = sign(yn.y) * sqrt(Rr);
        vec3 pn = kerrPos(yn.x, nn, psin, a);
        // The plane of the disc is the equator, mu = 0.
        if (n.z * nn.z <= 0.0 && n.z != nn.z && R.hits < 3) {
            float t = n.z / (n.z - nn.z), t2 = t * t, t3 = t2 * t;
            float rx = (2.0 * t3 - 3.0 * t2 + 1.0) * y.x + (t3 - 2.0 * t2 + t) * dl * y.y + (-2.0 * t3 + 3.0 * t2) * yn.x + (t3 - t2) * dl * yn.y;
            if (rx > uDiscIn * 0.92 && rx < uDiscOut && rx > horizon) {
                vec3 nx = vec3(normalize(mix(n.xy, nn.xy, t)), 0.0);
                R.pos[R.hits] = kerrPos(rx, nx, mix(psi, psin, t), a);
                R.g[R.hits] = kerrDiscShift(rx, k.nu, k.L);
                R.hits++;
            }
        }
        vec3 seg = pn - p;
        float len = length(seg);
        if (jets && len > 0.0) R.jet[min(R.hits, 1)] += jetLight(mix(p, pn, jitter), -seg / len, 0.0) * len;
        y = yn;
        n = nn;
        v = vn;
        psi = psin;
        p = pn;
        swept += dl * b;
        if (y.x < horizon * 1.01) { R.lost = true; return R; }
        if (y.y > 0.0 && y.x > escape) {
            escaped = true;
            if (len > 0.0) {
                vec3 d = seg / len, nearest = p - d * dot(p, d);
                float along = 1.0 - dot(d, normalize(p));
                R.dir = dot(nearest, nearest) > 1e-12 ? normalize(d - normalize(nearest) * (along / b + 0.7363 * 0.5 * along / (b * b))) : d;
            }
            break;
        }
        if (swept > kMaxTurn) break;
    }
    if (!escaped) { R.lost = true; return R; }
    if (jets && y.x < kJetReach) R.jet[min(R.hits, 1)] += jetsStraight(p, R.dir, 1e9, jitter);
    return R;
}

// `jitter` (0..1) staggers the samples of the jets from pixel to pixel; negative, the jets are not
// followed.
Ray trace(vec3 ro, vec3 rd, float step, float strongReach, float jitter) {
    Ray R;
    R.dir = rd;
    R.lost = false;
    R.hits = 0;
    R.jet[0] = R.jet[1] = vec3(0.0);
    R.nu = 1.0 / lapseAtCam;
    bool jets = uJets > 0.0 && jitter >= 0.0;
    for (int i = 0; i < 3; ++i) { R.pos[i] = vec3(0.0); R.g[i] = 1.0; }
    float r0 = length(ro);
    vec3 e1 = ro / r0;
    float c = dot(rd, e1);
    vec3 side = rd - c * e1;
    float s = length(side);
    if (s < 1e-6) {                      // straight at the hole or straight away from it
        R.lost = c < 0.0;
        return R;
    }
    vec3 e2 = side / s;
    float u = 1.0 / r0;
    float lapse = sqrt(max(1.0 - u, 1e-6));
    float b = r0 * s / lapse;            // impact parameter, kept along the path
    // Far from the hole and from its disc, the weak-field bending is exact enough: (1 + cos) / b towards
    // the hole, with the next order (15 pi / 64) / b^2.
    if (r0 > strongReach && (b > strongReach || c > 0.0)) {
        float tca = -dot(ro, rd);
        vec3 nearest = ro + rd * tca;
        float along = 1.0 + tca / r0;
        float bend = along / b + 0.7363 * 0.5 * along / (b * b);
        R.dir = normalize(rd - normalize(nearest) * bend);
        if (jets) R.jet[0] = jetsStraight(ro, rd, 1e9, jitter);
        return R;
    }
    if (uSpin != 0.0) return traceKerr(R, ro, rd, step, jets, jitter);
    vec2 y = vec2(u, -u * lapse * c / s);
    float n1 = dot(e1, uDiskN), n2 = dot(e2, uDiskN);
    // The disc's plane cuts the ray's plane at phi = cross0 + k pi.
    float cross0 = atan(-n1, n2);
    float phi = 0.0;
    float uEscape = min(0.02 / b, 0.5 * u);
    bool escaped = false;
    for (int i = 0; i < 400; ++i) {
        vec2 k1 = deriv(y);
        vec2 k2 = deriv(y + 0.5 * step * k1);
        vec2 k3 = deriv(y + 0.5 * step * k2);
        vec2 k4 = deriv(y + step * k3);
        vec2 yn = y + step / 6.0 * (k1 + 2.0 * k2 + 2.0 * k3 + k4);
        float phin = phi + step;
        float k = ceil((phi - cross0) / kPi);
        float phiX = cross0 + k * kPi;
        if (phiX >= phi && phiX < phin && R.hits < 3) {
            // Hermite interpolation of u inside the step.
            float t = (phiX - phi) / step, t2 = t * t, t3 = t2 * t;
            float ux = (2.0 * t3 - 3.0 * t2 + 1.0) * y.x + (t3 - 2.0 * t2 + t) * step * y.y + (-2.0 * t3 + 3.0 * t2) * yn.x + (t3 - t2) * step * yn.y;
            float rx = 1.0 / max(ux, 1e-6);
            if (ux > 0.0 && rx > uDiscIn * 0.92 && rx < uDiscOut) {
                vec3 er = cos(phiX) * e1 + sin(phiX) * e2;
                vec3 ephi = -sin(phiX) * e1 + cos(phiX) * e2;
                vec3 p = er * rx;
                R.pos[R.hits] = p;
                R.g[R.hits] = discShift(p, rx, ux, ephi, b);
                R.hits++;
            }
        }
        if (jets) {
            // The jets along the bent path: a sample within the step, where the light at that point
            // travels back along the path to the camera.
            float pm = phi + jitter * step;
            vec2 ym = mix(y, yn, jitter);
            if (ym.x > 0.0 && ym.x < 1.0) {
                vec3 er = cos(pm) * e1 + sin(pm) * e2;
                vec3 ephi = -sin(pm) * e1 + cos(pm) * e2;
                vec3 tangent = -ym.y * er + ym.x * ephi;
                float len = length(tangent);
                float ds = len / (ym.x * ym.x) * step;
                R.jet[min(R.hits, 1)] += jetLight(er / ym.x, -tangent / len, 0.0) * ds;
            }
        }
        y = yn;
        phi = phin;
        if (y.x >= 1.0) { R.lost = true; return R; }
        if (y.x <= 0.0 || (y.y < 0.0 && y.x < uEscape)) { escaped = true; break; }
        if (phi > kMaxTurn) break;
    }
    if (!escaped) { R.lost = true; return R; }
    vec3 er = cos(phi) * e1 + sin(phi) * e2;
    vec3 ephi = -sin(phi) * e1 + cos(phi) * e2;
    // Past that point the path is a straight line, whose direction is its tangent; that holds also
    // when the last step went past infinity (u < 0), along the same line.
    R.dir = normalize(-y.y * er + y.x * ephi);
    // The rest of the jets, along the straight line the light follows from there.
    if (jets && y.x > 1.0 / kJetReach) R.jet[min(R.hits, 1)] += jetsStraight(er / y.x, R.dir, 1e9, jitter);
    return R;
}

// Linear colour of a black body, normalised to unit luminance (fit of the Planckian locus in sRGB).
vec3 blackbody(float t) {
    t = clamp(t, 800.0, 40000.0) / 100.0;
    vec3 c;
    c.r = t <= 66.0 ? 1.0 : 1.292936 * pow(t - 60.0, -0.1332047);
    c.g = t <= 66.0 ? 0.3900816 * log(t) - 0.6318414 : 1.129891 * pow(t - 60.0, -0.0755148);
    c.b = t >= 66.0 ? 1.0 : (t <= 19.0 ? 0.0 : 0.5432068 * log(t - 10.0) - 1.1962541);
    c = pow(clamp(c, 0.0, 1.0), vec3(2.2));
    // Seen against the black of space the eye takes the hot gas for more coloured than a white-balanced
    // fit says: the colour is pushed further from grey.
    float y = dot(c, vec3(0.2126, 0.7152, 0.0722));
    c = max(mix(vec3(y), c, 2.2), 0.0);
    return c / max(dot(c, vec3(0.2126, 0.7152, 0.0722)), 1e-4);
}

float discFlux(float r) { return r <= uDiscIn ? 0.0 : (1.0 - sqrt(uDiscIn / r)) / (r * r * r); }


// The gas: streaks drawn out along the orbits at three scales, turning at the Keplerian speed of their
// radius. The shear would wind them ever tighter, so two layers live in turn, each fading in and out.
float gas(float r, float ang, float footprint) {
    float lr = log(r);
    float sum = 0.0;
    for (int l = 0; l < 2; ++l) {
        float age = fract(uDiscTime / kLayer + 0.5 * float(l));
        float weight = sin(kPi * age);
        weight *= weight;
        float omega = uSpin == 0.0 ? sqrt(0.5 / (r * r * r)) : 0.70710678 / (r * sqrt(r) + uSpin * 0.70710678);
        float a = ang - omega * age * kLayer + 2.1 * float(l);
        vec2 cs = vec2(cos(a), sin(a));
        float base = 64.0 * footprint / r;
        float big = noiseAt(vec3(cs * 0.45, lr * 1.2 + 0.31 * float(l)), log2(max(base * 1.2, 1e-4)));
        float mid = noiseAt(vec3(cs * 1.1 + 3.7, lr * 4.5 + 0.7 * float(l)), log2(max(base * 4.5, 1e-4)));
        float fine = noiseAt(vec3(cs * 2.3 + 7.1, lr * 14.0 + 0.2), log2(max(base * 14.0, 1e-4)));
        float v = 0.55 * big + 0.30 * mid + 0.15 * fine;
        sum += weight * v;
    }
    return sum;
}

// Light and opacity of the disc where the ray crosses it at `p`, with frequency shift g.
vec4 discLight(vec3 p, float g, float footprint) {
    float r = length(p);
    float ang = atan(dot(p, uDiskB), dot(p, uDiskA));
    const float hot = 49.0 / 36.0;
    float flux = discFlux(r) / discFlux(uDiscIn * hot);
    float temp = uDiscTemp * pow(max(flux, 1e-6), 0.25);
    float n = gas(r, ang, footprint);
    float lanes = smoothstep(0.30, 0.75, n);
    float inner = smoothstep(uDiscIn * 0.92, uDiscIn * 1.15, r);
    float outer = 1.0 - smoothstep(uDiscOut * 0.45, uDiscOut, r);
    float density = inner * outer * (0.55 + 1.3 * lanes);
    float alpha = clamp(density * mix(1.1, 0.2, smoothstep(uDiscIn, uDiscOut * 0.6, r)), 0.0, 0.97);
    // The eye cannot take in the whole range of the light (the outer rim gives a ten-thousandth of the
    // inner one): its square root is drawn, so the cool outer gas still glows red.
    g = clamp(g, 0.05, 6.0);
    // Received light grows as g^4 and its colour is that of a body g times hotter.
    vec3 col = blackbody(temp * g) * (0.9 * pow(max(flux, 0.0), 0.9) * g * g * g * g);
    // Close to the hole the inner disc is many times brighter than white, and every channel of it would
    // end up white. Like the eye adapting to it, the smooth light of the gas is brought down to a range
    // that keeps its colour (its brightest channel rolls off gently past a half), and only then are the
    // bright lanes of the gas laid on it: they keep their contrast, and their peaks still overflow into
    // the glow.
    float peak = max(max(col.r, col.g), col.b);
    float knee = 0.42;
    float kept = peak <= knee ? peak : knee + 0.32 * log(1.0 + (peak - knee) / 0.32);
    col *= kept / max(peak, 1e-6) * (0.30 + 1.4 * lanes);
    return vec4(col * alpha, alpha);
}

CUBE_COORDS
// The sky seen along `d` by a pixel spanning 2^lod texels of the cube there, without its stars, which
// pointStars draws. Only where the sky is squeezed every way, so much that a pixel takes in several
// texels across its narrowest (`squeeze` 1), is it read with its stars from the mipmaps.
vec3 sky(vec3 d, float lod, float squeeze) {
    vec3 diffuse = textureLod(uSkyDiffuse, d, lod).rgb;
    return squeeze <= 0.0 ? diffuse : mix(diffuse, textureLod(uSky, d, lod).rgb, squeeze);
}

// The stars near `d`, each drawn as a point of light where its light lands on the screen, however the
// hole has stretched the sky there: `jx` and `jy` are how far the direction of the light moves from one
// pixel to the next. A star is found again by every pixel whose ray leaves towards it, so it shows as
// many times as the light can reach the camera round the hole, each image brighter by how much the
// light is focused there (the ratio of the solid angles of a pixel and of the sky it sees).
vec3 pointStars(vec3 d, vec3 jx, vec3 jy, float weight) {
    if (weight <= 0.0) return vec3(0.0);
    float a = dot(jx, jx), bb = dot(jx, jy), cc = dot(jy, jy);
    float det = a * cc - bb * bb;
    if (det <= 1e-30) return vec3(0.0);
    float area = max(length(cross(jx, jy)), uPixel * uPixel / 40.0);
    int face;
    vec2 st;
    cubeCoord(d, face, st);
    float n = uSkySize;
    ivec2 c0 = ivec2(floor(st * n));
    const float sigma2 = 0.5 * 0.5;
    vec3 sum = vec3(0.0);
    // A neighbour beyond the edge of the face is the texel of the next face in that direction; near a
    // corner two of them can be the same texel, which is counted once.
    ivec3 seen[9];
    int nSeen = 0;
    for (int dy = -1; dy <= 1; ++dy) {
        for (int dx = -1; dx <= 1; ++dx) {
            ivec2 q = c0 + ivec2(dx, dy);
            int f = face;
            if (any(lessThan(q, ivec2(0))) || any(greaterThanEqual(q, ivec2(int(n))))) {
                vec2 st2;
                cubeCoord(cubeDir(face, (vec2(q) + 0.5) / n), f, st2);
                q = clamp(ivec2(floor(st2 * n)), ivec2(0), ivec2(int(n) - 1));
            }
            bool again = false;
            for (int i = 0; i < nSeen; ++i) again = again || seen[i] == ivec3(q, f);
            if (again) continue;
            seen[nSeen++] = ivec3(q, f);
            uvec2 v = texelFetch(uStars, ivec3(q, f), 0).xy;
            if (v.x == 0u && (v.y & 0xFFFFu) == 0u) continue;
            vec3 flux = vec3(unpackHalf2x16(v.x), unpackHalf2x16(v.y).x);
            vec2 off = (vec2(float((v.y >> 16) & 0xFFu), float(v.y >> 24)) - 128.0) / 127.0;
            vec2 sq = (vec2(q) + 0.5 + off) / n;
            vec3 del = cubeDir(f, sq) - d;
            del -= d * dot(del, d);
            vec2 r = vec2(dot(jx, del), dot(jy, del));
            vec2 px = vec2(cc * r.x - bb * r.y, a * r.y - bb * r.x) / det;   // in pixels
            float e = dot(px, px) / (2.0 * sigma2);
            if (e > 9.0) continue;
            vec2 cq = sq * 2.0 - 1.0;
            float texel = 4.0 / (n * n) * pow(1.0 + dot(cq, cq), -1.5);   // solid angle of the texel
            sum += flux * (texel / area * exp(-e) / (2.0 * kPi * sigma2));
        }
    }
    return sum * weight;
}

float hash12(vec2 p) {
    vec3 p3 = fract(vec3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}

// Static-frame direction of the light seen along `look` by a camera falling inwards at uFall.
vec3 aberrate(vec3 look, out float shift) {
    shift = 1.0;
    if (uFall <= 0.0) return look;
    vec3 v = -normalize(uCam);
    float gamma = inversesqrt(1.0 - uFall * uFall);
    float c1 = dot(look, v);
    float c0 = (c1 - uFall) / (1.0 - uFall * c1);
    vec3 side = look - v * c1;
    float sl = length(side);
    shift = 1.0 / (gamma * (1.0 - uFall * c1));
    if (sl < 1e-6) return look;
    return normalize(v * c0 + side / sl * sqrt(max(1.0 - c0 * c0, 0.0)));
}

void main() {
    vec2 uv = vNdc * 0.5 + 0.5;
    vec3 look = normalize(uRight * (vNdc.x * uTan.x) + uUp * (vNdc.y * uTan.y) + uFwd);
    vec3 scene = texture(uScene, uv).rgb;
    float r0 = length(uCam);
    lapseAtCam = sqrt(max(1.0 - 1.0 / r0, 1e-4));
    // Something drawn in front of the hole (a planet, the ground) stays as it is.
    float depth = texture(uDepth, uv).r;
    bool front = depth > 0.0 && uNearKm / depth / max(dot(look, uFwd), 1e-3) < uForegroundKm;

    if (uCityWormhole > 0.5) {
        if (front) { oCol = vec4(scene, 1.0); return; }
        vec3 toCenter = normalize(-uCam);
        float fwdDot = dot(look, toCenter);
        if (fwdDot <= 0.0) { oCol = vec4(scene, 1.0); return; }
        vec3 perp = look - toCenter * fwdDot;
        float sinAng = length(perp);
        float lapse = max(lapseAtCam, 0.2);
        float rho = (r0 * sinAng / lapse) / kCritical;
        if (rho > 2.6) { oCol = vec4(scene, 1.0); return; }

        vec3 refUp = abs(dot(toCenter, uDiskN)) < 0.92 ? uDiskN : uDiskA;
        vec3 eA = normalize(cross(refUp, toCenter));
        vec3 eB = cross(toCenter, eA);
        vec2 q = vec2(dot(perp, eA), dot(perp, eB)) * (r0 / (lapse * kCritical));
        float ang = atan(q.y, q.x);
        float pxRho = max(uPixel * r0 / (lapse * kCritical), 1e-4);

        // Interior: deep-space gravitational lensing aperture with starry galaxy band and bright star glint.
        float rClamped = min(rho, 0.999);
        float zSph = sqrt(max(1.0 - rClamped * rClamped, 0.0));
        vec2 gq = vec2(q.x * 0.848 + q.y * 0.530, -q.x * 0.530 + q.y * 0.848);
        vec2 warpQ = gq * (1.0 + 0.55 * rClamped * rClamped);
        float bandNoise = noiseAt(vec3(warpQ * 1.6, 0.15 + uDiscTime * 0.002), 0.0);
        float band = exp(-warpQ.y * warpQ.y * 14.0) * (0.45 + 0.55 * bandNoise);
        float neb = noiseAt(vec3(warpQ * 2.8 + 3.1, 0.4), 0.0);
        vec3 galaxyBand = mix(vec3(0.06, 0.14, 0.34), vec3(0.24, 0.48, 0.88), neb) * band * 0.90;

        vec3 lensedDir = normalize(toCenter * zSph + (eA * q.x + eB * q.y) * (1.5 + 1.8 * rClamped * rClamped));
        vec3 skyTap = textureLod(uSky, lensedDir, 0.5).rgb * 1.2;

        // Crisp procedural distant stars visible inside the dark aperture even in bright daylight.
        vec3 procStars = vec3(0.0);
        for (int layer = 0; layer < 2; ++layer) {
            float scale = layer == 0 ? 22.0 : 38.0;
            vec2 sp = warpQ * scale + vec2(float(layer) * 13.7, float(layer) * 7.3);
            vec2 cell = floor(sp);
            vec2 f = fract(sp) - 0.5;
            float h = hash12(cell + float(layer) * 41.0);
            if (h > 0.72) {
                vec2 off = vec2(hash12(cell + 17.3) - 0.5, hash12(cell + 53.1) - 0.5) * 0.65;
                float d2 = dot(f - off, f - off);
                float mag = pow((h - 0.72) / 0.28, 2.2);
                vec3 sCol = mix(vec3(0.75, 0.88, 1.0), vec3(1.0, 0.92, 0.76), hash12(cell + 91.7));
                procStars += sCol * (exp(-d2 * 52.0) * mag * 1.8);
            }
        }
        vec2 glintPos = vec2(0.56, 0.30);
        float gd = length(q - glintPos);
        vec3 starGlint = vec3(0.92, 0.97, 1.0) * (exp(-gd * gd * 380.0) * 3.2 + exp(-gd * 15.0) * 0.24);
        float innerRim = pow(smoothstep(0.58, 0.99, rClamped), 2.6);
        vec3 innerGlow = vec3(0.20, 0.56, 1.32) * innerRim * 0.95;
        vec3 interior = vec3(0.010, 0.020, 0.048) + galaxyBand + skyTap * 0.55 + procStars + starGlint + innerGlow;

        // Luminous blue-gold photon ring and swirling outer gravitational plasma tendrils.
        float dr = rho - 1.0;
        float coreW = max(0.020, 1.35 * pxRho);
        float photonCore = exp(-(dr * dr) / (2.0 * coreW * coreW));
        float ringMid = exp(-(dr * dr) / (2.0 * 0.072 * 0.072));

        float swirl1 = ang - log(max(rho, 0.25)) * 3.2 - uDiscTime * 0.08;
        float swirl2 = ang + log(max(rho, 0.25)) * 2.1 - uDiscTime * 0.05;
        float n1 = noiseAt(vec3(cos(swirl1) * 0.75, sin(swirl1) * 0.75, rho * 1.4 - uDiscTime * 0.03), 0.0);
        float n2 = noiseAt(vec3(cos(swirl2) * 1.3 + 2.7, sin(swirl2) * 1.3 + 1.1, rho * 2.6 + 0.5), 0.0);
        float wisps = smoothstep(0.28, 0.82, 0.62 * n1 + 0.38 * n2);
        float outerEnv = smoothstep(0.86, 1.02, rho) * exp(-max(rho - 1.0, 0.0) * 3.0) * (1.0 - smoothstep(1.9, 2.5, rho));

        float goldArc1 = pow(0.5 + 0.5 * cos(ang + 2.35), 2.0);
        float goldArc2 = pow(0.5 + 0.5 * cos(ang - 0.55), 2.4);
        float goldWeight = clamp(0.95 * goldArc1 + 0.80 * goldArc2, 0.0, 1.0);

        vec3 coreCol = mix(vec3(0.42, 0.82, 1.55), vec3(1.85, 1.04, 0.24), goldWeight * 0.88);
        vec3 midCol = mix(vec3(0.18, 0.60, 1.48), vec3(1.55, 0.82, 0.16), goldWeight * 0.85);
        vec3 wispCol = mix(vec3(0.32, 0.74, 1.38), vec3(1.32, 0.88, 0.36), goldWeight * 0.62);
        vec3 ringLight = coreCol * (photonCore * 2.1) + midCol * (ringMid * (0.72 + 0.50 * n1)) +
                         wispCol * (outerEnv * (0.24 + 0.85 * wisps));

        float edgeW = max(0.025, 1.2 * pxRho);
        float sphereMask = 1.0 - smoothstep(1.0 - edgeW, 1.0 + edgeW, rho);
        vec3 col = mix(scene, interior + scene * 0.05, sphereMask) + ringLight;
        oCol = vec4(col, 1.0);
        return;
    }

    float camShift;
    vec3 rd = aberrate(look, camShift);
    float strongReach = max(uDiscOut * 1.1, 40.0);
    float jitter = hash12(gl_FragCoord.xy);
    Ray R = trace(uCam, rd, uStep, strongReach, jitter);

    // How wide a pixel is where the ray lands, for filtering what it sees there: the sky by the spread
    // of the directions the rays leave in, the disc by the spread of the points they cross it at.
    vec3 dd = fwidth(R.dir);
    float spread = max(length(dd), uPixel);
    float skyLod = log2(max(spread * uSkySize * 0.6366, 1e-4));
    vec3 jx = dFdx(R.dir), jy = dFdy(R.dir);
    // The narrowest way across of the patch of sky a pixel sees (the smaller singular value of jx, jy).
    float ja = dot(jx, jx), jb = dot(jx, jy), jc = dot(jy, jy);
    float narrow = sqrt(max(0.5 * (ja + jc) - sqrt(0.25 * (ja - jc) * (ja - jc) + jb * jb), 0.0));
    float squeeze = clamp(log2(max(max(narrow, uPixel * 0.5) * uSkySize * 0.6366, 1e-4)) - 0.5, 0.0, 1.0);
    float foot0 = length(fwidth(R.pos[0]));
    float foot1 = length(fwidth(R.pos[1]));

    // Near the edge of the shadow everything changes within a pixel: four more rays there.
    float s = length(cross(rd, normalize(uCam)));
    float b = r0 * s / lapseAtCam;
    float bPixel = r0 * abs(dot(rd, normalize(uCam))) * uPixel / lapseAtCam + 1e-6;
    bool edge;
    if (uSpin == 0.0) {
        edge = r0 > 1.6 && abs(b - kCritical) < 3.0 * bPixel + 0.004 * kCritical && !front;
    } else {
        Kerr kc = kerrStart(uCam, rd, -uSpin);
        float f = kerrEdge(kc.L, kc.Q, -uSpin);
        edge = r0 > 1.6 && abs(f) < 3.0 * fwidth(f) + 0.008 && !front;
    }

    vec3 sum = vec3(0.0), points = vec3(0.0), jetCol = vec3(0.0);
    int samples = edge ? 5 : 1;
    for (int k = 0; k < samples; ++k) {
        Ray S = R;
        if (k > 0) {
            // A rotated grid of four, in pixels from the middle of this one.
            vec2 o = k == 1 ? vec2(0.125, 0.375) : k == 2 ? vec2(-0.375, 0.125) : k == 3 ? vec2(0.375, -0.125) : vec2(-0.125, -0.375);
            vec2 ndc = vNdc + o * uPixel / uTan;
            vec3 l2 = normalize(uRight * (ndc.x * uTan.x) + uUp * (ndc.y * uTan.y) + uFwd);
            float sh;
            S = trace(uCam, aberrate(l2, sh), uStep * 0.75, strongReach, -1.0);
        }
        vec3 col = vec3(0.0);
        float through = 1.0;
        for (int h = 0; h < 3; ++h) {
            if (h >= S.hits) break;
            vec4 d = discLight(S.pos[h], S.g[h] * camShift, h == 0 ? foot0 : (h == 1 ? foot1 : 0.5));
            col += through * d.rgb;
            through *= 1.0 - d.a;
            if (k == 0 && h == 0) jetCol = R.jet[0] + through * R.jet[1];
        }
        if (k == 0 && S.hits == 0) jetCol = R.jet[0];
        if (!S.lost) {
            float gain = through * min(uSpin == 0.0 ? camShift / lapseAtCam : camShift * S.nu, 3.0);
            col += gain * sky(S.dir, skyLod, squeeze);
            if (k == 0) points = gain * pointStars(S.dir, jx, jy, 1.0 - squeeze);
        }
        sum += col;
    }
    vec3 col = sum / float(samples) + points;

    // Where the light is hardly bent, the scene itself (sharper, and with the nearby worlds) shows.
    if (!R.lost && R.hits == 0 && !edge && uFall <= 0.0) {
        float bent = length(R.dir - rd) / uPixel;
        col = mix(scene, col, smoothstep(0.25, 1.0, bent));
    }
    col += jetCol;
    if (front) col = scene;
    oCol = vec4(mix(col, vec3(6.0), uWhiteout), 1.0);
})";

// Directions and the faces of a cube map, with the coordinates (0..1) across a face, as OpenGL lays them.
const char* kCubeGlsl = R"(
void cubeCoord(vec3 d, out int face, out vec2 st) {
    vec3 a = abs(d);
    if (a.x >= a.y && a.x >= a.z) {
        face = d.x > 0.0 ? 0 : 1;
        st = vec2(d.x > 0.0 ? -d.z : d.z, -d.y) / a.x;
    } else if (a.y >= a.z) {
        face = d.y > 0.0 ? 2 : 3;
        st = vec2(d.x, d.y > 0.0 ? d.z : -d.z) / a.y;
    } else {
        face = d.z > 0.0 ? 4 : 5;
        st = vec2(d.z > 0.0 ? d.x : -d.x, -d.y) / a.z;
    }
    st = st * 0.5 + 0.5;
}
vec3 cubeDir(int face, vec2 st) {
    vec2 c = st * 2.0 - 1.0;
    vec3 d = face == 0 ? vec3(1.0, -c.y, -c.x) : face == 1 ? vec3(-1.0, -c.y, c.x) : face == 2 ? vec3(c.x, 1.0, c.y)
           : face == 3 ? vec3(c.x, -1.0, -c.y) : face == 4 ? vec3(c.x, -c.y, 1.0) : vec3(-c.x, -c.y, -1.0);
    return normalize(d);
}
)";

// The stars are taken out of a face of the sky just drawn, so the lensing can draw them as points: a
// star is a texel brighter than its eight neighbours and well above the darkest light round it (a ring
// of texels just outside its sprite, colour by colour; the sprite of a brighter star is wider, as the
// starfield draws it). Its light above that is summed inside the ring, and its place is where that
// light is centred, within a texel. Both passes share these lines.
// The face is drawn with a margin of kSkyMargin texels of the neighbouring faces round it (the same
// pixels, the view only wider), so a star that lies on the edge of a face is seen whole: it is taken by
// the one face its brightest texel falls in, with all its light, and taken out of both.
const char* kExtractGlsl = R"(#version 450 core
uniform sampler2D uRaw;                  // the face with its margin
ivec2 size;
vec3 load(ivec2 q) { return texelFetch(uRaw, clamp(q, ivec2(0), size - 1), 0).rgb; }
float lum(vec3 c) { return dot(c, vec3(0.2126, 0.7152, 0.0722)); }
// Half the width, in whole texels, of the sprite of a star whose brightest texel is `peak`. The
// starfield draws a star of intensity I (see kStarVs there) as a sprite 1.4 + 1.15 ln(1 + I) pixels
// wide, at most 9, whose middle is 1.35 times its brightness, I below 1 and 1 + 0.8 ln I above: the
// intensity is found again from the peak, and from it the width. Taking the peak itself for the
// intensity made the sprite of a bright star look half as wide as it is, and its outer glow stayed in
// the sky without stars as a faint halo.
const int kMaxSpriteRadius = 5;
int spriteRadius(vec3 peak) {
    float b = min(max(max(peak.r, peak.g), peak.b) / 1.35, 12.0);
    float intensity = b < 1.0 ? b : exp((b - 1.0) / 0.8);
    float width = clamp(1.4 + 1.15 * log(1.0 + intensity), 1.5, 9.0);
    return clamp(int(ceil(0.5 * width)), 1, kMaxSpriteRadius);
}
vec3 ring(ivec2 p, int r) {
    vec3 m = vec3(1e9);
    for (int i = -r; i <= r; ++i) {
        m = min(m, min(load(p + ivec2(i, -r)), load(p + ivec2(i, r))));
        if (abs(i) < r) m = min(m, min(load(p + ivec2(-r, i)), load(p + ivec2(r, i))));
    }
    return m;
}
)";

// Packed: red and green as halves; blue as a half, and the place as two signed bytes.
const char* kStarFs = R"(
out uvec2 oStar;
void main() {
    size = textureSize(uRaw, 0);
    ivec2 p = ivec2(gl_FragCoord.xy);
    oStar = uvec2(0u);
    float lp = lum(load(p));
    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            if (x == 0 && y == 0) continue;
            float l = lum(load(p + ivec2(x, y)));
            if (l > lp || (l == lp && (y > 0 || (y == 0 && x > 0)))) return;
        }
    }
    int r = spriteRadius(load(p));
    vec3 bg = ring(p, r + 1);
    float lb = lum(bg);
    if (lp - lb < max(1.5 * lb, 2e-5)) return;
    // A star's sprite falls off fast; a far galaxy, a knot of a nebula, keep much of their light out to
    // the edge of the sprite, and are left in the sky with their shapes.
    vec3 edge = vec3(0.0);
    for (int i = -r; i <= r; ++i) {
        edge += max(load(p + ivec2(i, -r)) - bg, 0.0) + max(load(p + ivec2(i, r)) - bg, 0.0);
        if (abs(i) < r) edge += max(load(p + ivec2(-r, i)) - bg, 0.0) + max(load(p + ivec2(r, i)) - bg, 0.0);
    }
    if (lum(edge) / float(8 * r) > 0.22 * (lp - lb)) return;
    vec3 flux = vec3(0.0);
    vec2 at = vec2(0.0);
    float w = 0.0;
    for (int y = -r; y <= r; ++y) {
        for (int x = -r; x <= r; ++x) {
            vec3 e = max(load(p + ivec2(x, y)) - bg, 0.0);
            flux += e;
            // The place from the core only, which the light of a neighbour hardly moves.
            if (abs(x) <= 1 && abs(y) <= 1) {
                at += lum(e) * vec2(x, y);
                w += lum(e);
            }
        }
    }
    at = clamp(at / max(w, 1e-9), -1.0, 1.0);
    uvec2 o = uvec2(round(at * 127.0 + 128.0));
    oStar = uvec2(packHalf2x16(flux.rg), (packHalf2x16(vec2(flux.b, 0.0)) & 0xFFFFu) | (o.x << 16) | (o.y << 24));
    if (oStar.x == 0u && (oStar.y & 0xFFFFu) == 0u) oStar = uvec2(0u);
})";

// The same face without its stars: over the sprite of each, the light is brought down to what lies
// round it, drawn across from the ring of texels just outside the sprite, row by row and column by
// column (the lesser of the two, should another star sit on the ring). A flat fill at the darkest light
// of the ring showed, over the glow of the galaxy, as a dark square round every bright star.
const char* kDiffuseFs = R"(
uniform usampler2D uStars;               // the stars of the face and of its margin
uniform int uMargin;
out vec4 oCol;
vec3 fill(ivec2 q, ivec2 d, int r) {
    int k = r + 1;
    float t = 0.5 + 0.5 * float(d.x) / float(k), u = 0.5 + 0.5 * float(d.y) / float(k);
    vec3 across = mix(load(q + ivec2(-k, d.y)), load(q + ivec2(k, d.y)), t);
    vec3 down = mix(load(q + ivec2(d.x, -k)), load(q + ivec2(d.x, k)), u);
    return min(across, down);
}
void main() {
    size = textureSize(uRaw, 0);
    ivec2 p = ivec2(gl_FragCoord.xy) + uMargin;
    vec3 c = load(p);
    for (int y = -kMaxSpriteRadius; y <= kMaxSpriteRadius; ++y) {
        for (int x = -kMaxSpriteRadius; x <= kMaxSpriteRadius; ++x) {
            ivec2 q = p + ivec2(x, y);
            if (any(lessThan(q, ivec2(0))) || any(greaterThanEqual(q, size))) continue;
            uvec2 v = texelFetch(uStars, q, 0).xy;
            if (v.x == 0u && (v.y & 0xFFFFu) == 0u) continue;
            int r = spriteRadius(load(q));
            if (max(abs(x), abs(y)) <= r) c = min(c, fill(q, -ivec2(x, y), r));
        }
    }
    oCol = vec4(c, 1.0);
})";

// Texels of the neighbouring faces drawn round a face: enough for the widest sprite of a star beyond
// the edge (kMaxSpriteRadius) and the ring round it, by which it is found and taken out.
constexpr int kSkyMargin = 16;

// The axes of the six faces of a cube map, in the order of GL_TEXTURE_CUBE_MAP_POSITIVE_X + i: looking
// along the face's axis with the face's "up", the picture lands the right way in the texture.
const Basis kFaces[6] = {
    {{0, 0, -1}, {0, -1, 0}, {1, 0, 0}},
    {{0, 0, 1}, {0, -1, 0}, {-1, 0, 0}},
    {{1, 0, 0}, {0, 0, 1}, {0, 1, 0}},
    {{1, 0, 0}, {0, 0, -1}, {0, -1, 0}},
    {{1, 0, 0}, {0, -1, 0}, {0, 0, 1}},
    {{-1, 0, 0}, {0, -1, 0}, {0, 0, -1}},
};

}  // namespace

BlackHoleRenderer::BlackHoleRenderer() {
    std::string fs = kFs;
    fs.replace(fs.find("CUBE_COORDS"), 11, kCubeGlsl);
    program_ = makeProgram("black hole", kVs, fs.c_str());
    starProgram_ = makeProgram("black hole stars", kVs, (std::string(kExtractGlsl) + kStarFs).c_str());
    diffuseProgram_ = makeProgram("black hole diffuse sky", kVs, (std::string(kExtractGlsl) + kDiffuseFs).c_str());
    glGenVertexArrays(1, &vao_);
    noise_ = makeNoiseTexture3D();
}

BlackHoleRenderer::~BlackHoleRenderer() {
    glDeleteVertexArrays(1, &vao_);
    glDeleteProgram(program_);
    glDeleteProgram(starProgram_);
    glDeleteProgram(diffuseProgram_);
    glDeleteTextures(1, &noise_);
    glDeleteTextures(1, &sky_);
    glDeleteTextures(1, &raw_);
    glDeleteTextures(1, &rawStars_);
    glDeleteTextures(1, &skyDiffuse_);
    glDeleteTextures(1, &stars_);
    glDeleteFramebuffers(1, &starFbo_);
    glDeleteTextures(12, faceViews_);
    glDeleteRenderbuffers(1, &skyDepth_);
    glDeleteFramebuffers(1, &skyFbo_);
}

int BlackHoleRenderer::skySizeFor(double pixelsPerRadian) {
    // A face spans two radians' worth of tangent. The stars are drawn as points from where they lie
    // within their texel, so the cube need not be as sharp as the screen: 0.75 texel per screen pixel
    // at its middle is enough for the glow of the galaxy and the nebulae.
    const int wanted = int(std::ceil(pixelsPerRadian * 2.0 * 0.75 / 256.0)) * 256;
    return std::clamp(wanted, 512, 1536);
}

void BlackHoleRenderer::updateSky(int size, bool all, const SkyPainter& paint) {
    if (size != skySize_) {
        glDeleteTextures(1, &sky_);
        glDeleteTextures(1, &raw_);
        glDeleteTextures(1, &rawStars_);
        glDeleteTextures(1, &skyDiffuse_);
        glDeleteTextures(1, &stars_);
        glDeleteTextures(12, faceViews_);
        glDeleteRenderbuffers(1, &skyDepth_);
        if (!skyFbo_) glGenFramebuffers(1, &skyFbo_);
        if (!starFbo_) glGenFramebuffers(1, &starFbo_);
        glGenTextures(1, &sky_);
        glBindTexture(GL_TEXTURE_CUBE_MAP, sky_);
        const int levels = int(std::floor(std::log2(double(size)))) + 1;
        glTexStorage2D(GL_TEXTURE_CUBE_MAP, levels, GL_R11F_G11F_B10F, size, size);
        glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
        glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
        const int padded = size + 2 * kSkyMargin;
        glCreateTextures(GL_TEXTURE_2D, 1, &raw_);
        glTextureStorage2D(raw_, 1, GL_R11F_G11F_B10F, padded, padded);
        glCreateTextures(GL_TEXTURE_2D, 1, &rawStars_);
        glTextureStorage2D(rawStars_, 1, GL_RG32UI, padded, padded);
        for (GLuint t : {raw_, rawStars_}) {
            glTextureParameteri(t, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
            glTextureParameteri(t, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        }
        glGenTextures(1, &skyDiffuse_);
        glBindTexture(GL_TEXTURE_CUBE_MAP, skyDiffuse_);
        glTexStorage2D(GL_TEXTURE_CUBE_MAP, levels, GL_R11F_G11F_B10F, size, size);
        glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
        glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glGenTextures(1, &stars_);
        glBindTexture(GL_TEXTURE_2D_ARRAY, stars_);
        glTexStorage3D(GL_TEXTURE_2D_ARRAY, 1, GL_RG32UI, size, size, 6);
        glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glGenTextures(12, faceViews_);
        for (int f = 0; f < 6; ++f) {
            glTextureView(faceViews_[f], GL_TEXTURE_2D, sky_, GL_R11F_G11F_B10F, 0, GLuint(levels), GLuint(f), 1);
            glTextureView(faceViews_[6 + f], GL_TEXTURE_2D, skyDiffuse_, GL_R11F_G11F_B10F, 0, GLuint(levels), GLuint(f), 1);
        }
        glGenRenderbuffers(1, &skyDepth_);
        glBindRenderbuffer(GL_RENDERBUFFER, skyDepth_);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT32F, size + 2 * kSkyMargin, size + 2 * kSkyMargin);
        skySize_ = size;
        all = true;
    }
    glEnable(GL_TEXTURE_CUBE_MAP_SEAMLESS);
    glBindFramebuffer(GL_FRAMEBUFFER, skyFbo_);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, skyDepth_);
    // The face and its margin, at the same pixels: the tangent reaches past 1 by the margin.
    const int padded = size + 2 * kSkyMargin;
    const double tanHalf = double(padded) / size;
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, raw_, 0);
    glViewport(0, 0, padded, padded);
    const double ppr = size * 0.5;   // at the middle of a face
    for (int n = 0; n < (all ? 6 : 1); ++n) {
        const int face = all ? n : nextFace_;
        glDepthMask(GL_TRUE);
        glClearColor(0, 0, 0, 1);
        glClearDepth(0.0);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        paint(kFaces[face], viewProjection(kFaces[face], 2.0 * std::atan(tanHalf), 1.0, 0.0005), tanHalf, ppr, padded);
        glCopyImageSubData(raw_, GL_TEXTURE_2D, 0, kSkyMargin, kSkyMargin, 0, sky_, GL_TEXTURE_CUBE_MAP, 0, 0, 0, face, size, size, 1);
        extractStars(face);
        glBindFramebuffer(GL_FRAMEBUFFER, skyFbo_);
        glViewport(0, 0, padded, padded);
    }
    if (all) {
        glGenerateTextureMipmap(sky_);
        glGenerateTextureMipmap(skyDiffuse_);
    } else {
        glGenerateTextureMipmap(faceViews_[nextFace_]);
        glGenerateTextureMipmap(faceViews_[6 + nextFace_]);
        nextFace_ = (nextFace_ + 1) % 6;
    }
}

void BlackHoleRenderer::extractStars(int face) {
    const GLboolean depthTest = glIsEnabled(GL_DEPTH_TEST), blend = glIsEnabled(GL_BLEND);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glDepthMask(GL_FALSE);
    glBindFramebuffer(GL_FRAMEBUFFER, starFbo_);
    const int padded = skySize_ + 2 * kSkyMargin;
    glBindVertexArray(vao_);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, raw_);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, rawStars_);
    glActiveTexture(GL_TEXTURE0);
    // The stars of the face and of its margin; those of the face proper are kept...
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, rawStars_, 0);
    glViewport(0, 0, padded, padded);
    glUseProgram(starProgram_);
    setInt(starProgram_, "uRaw", 0);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glCopyImageSubData(rawStars_, GL_TEXTURE_2D, 0, kSkyMargin, kSkyMargin, 0, stars_, GL_TEXTURE_2D_ARRAY, 0, 0, 0, face, skySize_, skySize_, 1);
    // ...then the face without them, nor those of the margin that reach into it.
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GLenum(GL_TEXTURE_CUBE_MAP_POSITIVE_X + face), skyDiffuse_, 0);
    glViewport(0, 0, skySize_, skySize_);
    glUseProgram(diffuseProgram_);
    setInt(diffuseProgram_, "uRaw", 0);
    setInt(diffuseProgram_, "uStars", 1);
    setInt(diffuseProgram_, "uMargin", kSkyMargin);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glBindVertexArray(0);
    glDepthMask(GL_TRUE);
    if (depthTest) glEnable(GL_DEPTH_TEST);
    if (blend) glEnable(GL_BLEND);
}

void BlackHoleRenderer::apply(GLuint sceneTexture, GLuint sceneDepth, const BlackHoleView& view) {
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glUseProgram(program_);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, sceneTexture);
    setInt(program_, "uScene", 0);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, sceneDepth);
    setInt(program_, "uDepth", 1);
    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_CUBE_MAP, sky_);
    setInt(program_, "uSky", 2);
    glActiveTexture(GL_TEXTURE3);
    glBindTexture(GL_TEXTURE_3D, noise_);
    setInt(program_, "uNoise", 3);
    glActiveTexture(GL_TEXTURE4);
    glBindTexture(GL_TEXTURE_CUBE_MAP, skyDiffuse_);
    setInt(program_, "uSkyDiffuse", 4);
    glActiveTexture(GL_TEXTURE5);
    glBindTexture(GL_TEXTURE_2D_ARRAY, stars_);
    setInt(program_, "uStars", 5);
    glActiveTexture(GL_TEXTURE0);

    const dvec3 n = normalize(view.diskNormal);
    const dvec3 a = normalize(cross(n, std::abs(n.x) < 0.9 ? dvec3(1, 0, 0) : dvec3(0, 0, 1)));
    setVec3(program_, "uCam", view.camRs);
    setVec3(program_, "uRight", view.basis.right);
    setVec3(program_, "uUp", view.basis.up);
    setVec3(program_, "uFwd", view.basis.fwd);
    setVec3(program_, "uDiskN", n);
    setVec3(program_, "uDiskA", a);
    setVec3(program_, "uDiskB", cross(n, a));
    glUniform2f(glGetUniformLocation(program_, "uTan"), float(view.tanHalfFovY * view.aspect), float(view.tanHalfFovY));
    setFloat(program_, "uPixel", 1.0 / view.pixelsPerRadian);
    // Fewer, longer steps while the hole is small on the screen.
    const double shadowPixels = shadowAngle(length(view.camRs)) * view.pixelsPerRadian;
    setFloat(program_, "uStep", shadowPixels > 80.0 ? 0.035 : shadowPixels > 12.0 ? 0.05 : 0.08);
    setFloat(program_, "uDiscIn", view.discInner);
    setFloat(program_, "uDiscOut", view.discOuter);
    setFloat(program_, "uDiscTemp", view.discTemp);
    setFloat(program_, "uDiscTime", view.discTime);
    setFloat(program_, "uJets", view.jets ? 1.0 : 0.0);
    setFloat(program_, "uSpin", 0.5 * std::clamp(view.spin, 0.0, 0.998));
    setFloat(program_, "uFall", std::min(view.fallSpeed, 0.995));
    setFloat(program_, "uWhiteout", view.whiteout);
    setFloat(program_, "uSkySize", skySize_);
    setFloat(program_, "uForegroundKm", view.foregroundKm);
    setFloat(program_, "uNearKm", view.nearKm);
    setFloat(program_, "uCityWormhole", view.cityWormhole ? 1.0 : 0.0);
    glBindVertexArray(vao_);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glBindVertexArray(0);
}

}  // namespace wx
