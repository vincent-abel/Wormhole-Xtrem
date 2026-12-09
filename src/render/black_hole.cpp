#include "render/black_hole.h"

#include <algorithm>
#include <cmath>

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
const char* kFs = R"(#version 450 core
in vec2 vNdc;
uniform sampler2D uScene;
uniform sampler2D uDepth;
uniform samplerCube uSky;
uniform sampler3D uNoise;
uniform vec3 uCam, uRight, uUp, uFwd;
uniform vec3 uDiskN, uDiskA, uDiskB;     // axis of the disc and two axes in its plane
uniform vec2 uTan;
uniform float uPixel;                    // radians per pixel
uniform float uStep;                     // integration step, radians of the orbit
uniform float uDiscIn, uDiscOut, uDiscTemp, uDiscTime;
uniform float uJets;
uniform float uFall;                     // the camera's inward speed past an observer at rest, / c
uniform float uWhiteout;
uniform float uSkySize;
uniform float uForegroundKm, uNearKm;
out vec4 oCol;

const float kPi = 3.14159265;
const float kCritical = 2.5980762;       // impact parameter of the rays that graze the photon sphere
const float kMaxTurn = 4.0 * kPi;        // rays that wind further are taken as lost in the photon ring
const float kLayer = 36.0;               // life of one layer of the gas pattern, in r_s / c

struct Ray {
    vec3 dir;            // direction it leaves in, when it escapes
    bool lost;           // fell through the horizon, or circles for ever
    int hits;            // crossings of the disc, nearest first
    vec3 pos[3];
    float g[3];          // received over emitted frequency at each crossing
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

Ray trace(vec3 ro, vec3 rd, float step, float strongReach) {
    Ray R;
    R.dir = rd;
    R.lost = false;
    R.hits = 0;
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
        return R;
    }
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

float noiseAt(vec3 q, float lod) { return textureLod(uNoise, q, lod).r; }

// The gas: streaks drawn out along the orbits at three scales, turning at the Keplerian speed of their
// radius. The shear would wind them ever tighter, so two layers live in turn, each fading in and out.
float gas(float r, float ang, float footprint) {
    float lr = log(r);
    float sum = 0.0;
    for (int l = 0; l < 2; ++l) {
        float age = fract(uDiscTime / kLayer + 0.5 * float(l));
        float weight = sin(kPi * age);
        weight *= weight;
        float a = ang - sqrt(0.5 / (r * r * r)) * age * kLayer + 2.1 * float(l);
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

vec3 sky(vec3 d, float lod) { return textureLod(uSky, d, lod).rgb; }

float hash12(vec2 p) {
    vec3 p3 = fract(vec3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}

// The two jets of an active hole, along the axis of its disc, as a straight ray sees them (the bending
// matters only at their foot, hidden in the glare of the disc). The one coming towards the viewer is
// brighter (relativistic beaming at 0.9 c).
vec3 jets(vec3 ro, vec3 rd, float tMax, float jitter) {
    const float reach = 260.0;
    float bq = dot(ro, rd), cq = dot(ro, ro) - reach * reach;
    float disc = bq * bq - cq;
    if (disc <= 0.0) return vec3(0.0);
    float t0 = max(-bq - sqrt(disc), 0.0), t1 = min(-bq + sqrt(disc), tMax);
    if (t1 <= t0) return vec3(0.0);
    const int kSteps = 56;
    float dt = (t1 - t0) / float(kSteps);
    vec3 sum = vec3(0.0);
    for (int i = 0; i < kSteps; ++i) {
        vec3 p = ro + rd * (t0 + (float(i) + jitter) * dt);
        float z = dot(p, uDiskN);
        float az = abs(z);
        float rho = length(p - uDiskN * z);
        float width = 0.7 + 0.085 * az;
        float body = exp(-rho * rho / (width * width)) / (width * width);
        float knots = 0.55 + 0.45 * sin(az * 0.09 - uDiscTime * 0.08 + (z > 0.0 ? 0.0 : 1.7));
        float rise = smoothstep(1.5, 9.0, az) * (1.0 - smoothstep(reach * 0.45, reach, az));
        float cosA = dot(sign(z) * uDiskN, -rd);
        float beam = 1.0 / (2.294 * (1.0 - 0.9 * cosA));
        sum += vec3(0.55, 0.70, 1.0) * body * knots * rise * pow(beam, 3.0) * dt;
    }
    return sum * 2.2;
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

    float camShift;
    vec3 rd = aberrate(look, camShift);
    float strongReach = max(uDiscOut * 1.1, 40.0);
    Ray R = trace(uCam, rd, uStep, strongReach);

    // How wide a pixel is where the ray lands, for filtering what it sees there: the sky by the spread
    // of the directions the rays leave in, the disc by the spread of the points they cross it at.
    vec3 dd = fwidth(R.dir);
    float spread = max(length(dd), uPixel);
    float skyLod = log2(max(spread * uSkySize * 0.6366, 1e-4));
    float foot0 = length(fwidth(R.pos[0]));
    float foot1 = length(fwidth(R.pos[1]));

    // Near the edge of the shadow everything changes within a pixel: four more rays there.
    float s = length(cross(rd, normalize(uCam)));
    float b = r0 * s / lapseAtCam;
    float bPixel = r0 * abs(dot(rd, normalize(uCam))) * uPixel / lapseAtCam + 1e-6;
    bool edge = r0 > 1.6 && abs(b - kCritical) < 3.0 * bPixel + 0.004 * kCritical && !front;

    vec3 sum = vec3(0.0);
    int samples = edge ? 5 : 1;
    for (int k = 0; k < samples; ++k) {
        Ray S = R;
        if (k > 0) {
            // A rotated grid of four, in pixels from the middle of this one.
            vec2 o = k == 1 ? vec2(0.125, 0.375) : k == 2 ? vec2(-0.375, 0.125) : k == 3 ? vec2(0.375, -0.125) : vec2(-0.125, -0.375);
            vec2 ndc = vNdc + o * uPixel / uTan;
            vec3 l2 = normalize(uRight * (ndc.x * uTan.x) + uUp * (ndc.y * uTan.y) + uFwd);
            float sh;
            S = trace(uCam, aberrate(l2, sh), uStep * 0.75, strongReach);
        }
        vec3 col = vec3(0.0);
        float through = 1.0;
        for (int h = 0; h < 3; ++h) {
            if (h >= S.hits) break;
            vec4 d = discLight(S.pos[h], S.g[h] * camShift, h == 0 ? foot0 : (h == 1 ? foot1 : 0.5));
            col += through * d.rgb;
            through *= 1.0 - d.a;
        }
        if (!S.lost) col += through * sky(S.dir, skyLod) * min(camShift / lapseAtCam, 3.0);
        sum += col;
    }
    vec3 col = sum / float(samples);

    // Where the light is hardly bent, the scene itself (sharper, and with the nearby worlds) shows.
    if (!R.lost && R.hits == 0 && !edge && uFall <= 0.0) {
        float bent = length(R.dir - rd) / uPixel;
        col = mix(scene, col, smoothstep(0.25, 1.0, bent));
    }
    if (uJets > 0.0) {
        float tca = -dot(uCam, rd);
        float tMax = b < kCritical && tca > 0.0 ? tca : 1e9;
        col += jets(uCam, rd, tMax, hash12(gl_FragCoord.xy));
    }
    if (front) col = scene;
    oCol = vec4(mix(col, vec3(6.0), uWhiteout), 1.0);
})";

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
    program_ = makeProgram("black hole", kVs, kFs);
    glGenVertexArrays(1, &vao_);
    noise_ = makeNoiseTexture3D();
}

BlackHoleRenderer::~BlackHoleRenderer() {
    glDeleteVertexArrays(1, &vao_);
    glDeleteProgram(program_);
    glDeleteTextures(1, &noise_);
    glDeleteTextures(1, &sky_);
    glDeleteRenderbuffers(1, &skyDepth_);
    glDeleteFramebuffers(1, &skyFbo_);
}

int BlackHoleRenderer::skySizeFor(double pixelsPerRadian) {
    // A face spans two radians' worth of tangent; 1.5 texels per screen pixel at its middle.
    const int wanted = int(std::ceil(pixelsPerRadian * 2.0 * 1.5 / 256.0)) * 256;
    return std::clamp(wanted, 512, 2048);
}

void BlackHoleRenderer::updateSky(int size, bool all, const SkyPainter& paint) {
    if (size != skySize_) {
        glDeleteTextures(1, &sky_);
        glDeleteRenderbuffers(1, &skyDepth_);
        if (!skyFbo_) glGenFramebuffers(1, &skyFbo_);
        glGenTextures(1, &sky_);
        glBindTexture(GL_TEXTURE_CUBE_MAP, sky_);
        const int levels = int(std::floor(std::log2(double(size)))) + 1;
        glTexStorage2D(GL_TEXTURE_CUBE_MAP, levels, GL_R11F_G11F_B10F, size, size);
        glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
        glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
        glGenRenderbuffers(1, &skyDepth_);
        glBindRenderbuffer(GL_RENDERBUFFER, skyDepth_);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT32F, size, size);
        skySize_ = size;
        all = true;
    }
    glEnable(GL_TEXTURE_CUBE_MAP_SEAMLESS);
    glBindFramebuffer(GL_FRAMEBUFFER, skyFbo_);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, skyDepth_);
    glViewport(0, 0, size, size);
    const double ppr = size * 0.5;   // at the middle of a face
    for (int n = 0; n < (all ? 6 : 1); ++n) {
        const int face = all ? n : nextFace_;
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GLenum(GL_TEXTURE_CUBE_MAP_POSITIVE_X + face), sky_, 0);
        glDepthMask(GL_TRUE);
        glClearColor(0, 0, 0, 1);
        glClearDepth(0.0);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        paint(kFaces[face], viewProjection(kFaces[face], kPi * 0.5, 1.0, 0.0005), ppr, size);
    }
    if (!all) nextFace_ = (nextFace_ + 1) % 6;
    glBindTexture(GL_TEXTURE_CUBE_MAP, sky_);
    glGenerateMipmap(GL_TEXTURE_CUBE_MAP);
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
    setFloat(program_, "uFall", std::min(view.fallSpeed, 0.995));
    setFloat(program_, "uWhiteout", view.whiteout);
    setFloat(program_, "uSkySize", skySize_);
    setFloat(program_, "uForegroundKm", view.foregroundKm);
    setFloat(program_, "uNearKm", view.nearKm);
    glBindVertexArray(vao_);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glBindVertexArray(0);
}

}  // namespace wx
