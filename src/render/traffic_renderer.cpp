#include "render/traffic_renderer.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <string>

#include "core/hash.h"
#include "render/crowd_common.h"

namespace wx {

namespace {

constexpr double kBlockM = 64.0;           // between street axes, as the city is laid out
constexpr double kLaneM = 2.6;             // a car keeps this far to the right of the street's axis
constexpr double kNearM = 170.0;           // the fine mesh is drawn up to this distance
constexpr int kCircuits = 70, kTaxis = 34;

const char* kCraftVs = R"(
layout(location=0) in vec3 aPos; layout(location=1) in vec3 aNormal; layout(location=2) in float aPart;
layout(location=3) in vec4 aWhere;   // x, height, z, heading
layout(location=4) in vec3 aPaint;
layout(location=5) in vec4 aTilt;    // bank, pitch, hover, seed
out vec3 vRel; out vec3 vNormal; out vec3 vCol; out vec3 vModel; out float vPart; out float vHover; out float vSeed;
void main() {
    // Lean, then nose up or down, then heading.
    float cb = cos(aTilt.x), sb = sin(aTilt.x), cp = cos(aTilt.y), sp = sin(aTilt.y), c = cos(aWhere.w), s = sin(aWhere.w);
    vec3 p = aPos, n = aNormal;
    p = vec3(p.x * cb + p.y * sb, -p.x * sb + p.y * cb, p.z);
    n = vec3(n.x * cb + n.y * sb, -n.x * sb + n.y * cb, n.z);
    p = vec3(p.x, p.y * cp + p.z * sp, -p.y * sp + p.z * cp);
    n = vec3(n.x, n.y * cp + n.z * sp, -n.y * sp + n.z * cp);
    vec3 local = vec3(aWhere.x + p.x * c + p.z * s, aWhere.y + p.y, aWhere.z - p.x * s + p.z * c);
    vRel = placed(castShadow(local));
    vNormal = uAxes * vec3(n.x * c + n.z * s, n.y, -n.x * s + n.z * c);
    vCol = aPaint;
    vModel = aPos;
    vPart = aPart;
    vHover = aTilt.z;
    vSeed = aTilt.w;
    gl_Position = uViewProj * vec4(vRel, 1.0);
})";
const char* kCraftFs = R"(
in vec3 vRel; in vec3 vNormal; in vec3 vCol; in vec3 vModel; in float vPart; in float vHover; in float vSeed;
uniform float uCast, uShadowLight;
out vec4 oCol;
void main() {
    if (uCast > 0.5) { oCol = vec4(0.0, 0.0, 0.0, uShadowLight); return; }
    int part = int(vPart + 0.5);
    vec3 n = normalize(vNormal);
    vec3 view = normalize(-vRel);
    if (dot(n, view) < 0.0) n = -n;          // both sides of a sheet are lit as seen
    vec3 mirror = reflect(-view, n);
    float fresnel = pow(1.0 - max(dot(n, view), 0.0), 5.0);
    // What a polished surface shows of the sky: brighter towards the horizon, dark towards the ground.
    float up = dot(mirror, uAxesUp);
    vec3 sky = uSky * mix(0.35, 1.0, smoothstep(-0.1, 0.25, up)) * mix(1.15, 0.8, smoothstep(0.2, 1.0, up)) + vec3(0.02);
    float glint = pow(max(dot(mirror, uSunDir), 0.0), 220.0);
    vec3 col;
    if (part == 1) {
        // Canopy: dark glass that mirrors the sky.
        col = lit(vec3(0.015, 0.02, 0.03), n) + sky * (0.10 + 0.75 * fresnel) + uSunColor * glint * 3.0;
    } else if (part == 4) {
        // Lifters: dark rings with a blue glow under them, stronger when the car hovers.
        float under = smoothstep(-0.2, -0.75, dot(normalize(vNormal), uAxesUp));
        col = lit(vec3(0.05, 0.05, 0.06), n) + sky * 0.25 * fresnel;
        col += vec3(0.25, 0.65, 1.0) * under * (1.1 + 1.6 * vHover) * (0.85 + 0.15 * sin(uTime * 37.0 + vSeed * 40.0));
    } else if (part == 5) {
        col = lit(vec3(0.03), n) + sky * 0.1 * fresnel;                     // trim, under the body
    } else {
        // Body: paint under a clear coat, seams round the doors, lamps at both ends.
        vec3 paint = pow(vCol, vec3(1.8));
        float flake = rich(vModel * 60.0);
        vec3 base = lit(paint * (0.92 + 0.16 * flake), n);
        float seam = line(abs(vModel.z - 0.15) - 0.62, 0.012) * step(0.18, vModel.y) + line(vModel.y - 0.44, 0.010) * step(abs(vModel.z - 0.15), 1.25);
        base *= 1.0 - 0.55 * clamp(seam, 0.0, 1.0) * visible(0.02, vModel.z);
        col = base + sky * (0.02 + 0.40 * fresnel) + uSunColor * glint * 2.2;
        // Lamps: two white ones low on the nose, a red bar across the tail.
        float head = step(2.05, vModel.z) * step(abs(abs(vModel.x) - 0.52), 0.20) * step(abs(vModel.y - 0.40), 0.075);
        float tail = step(vModel.z, -2.28) * step(abs(vModel.x), 0.78) * step(abs(vModel.y - 0.52), 0.045);
        col = mix(col, vec3(1.0, 0.96, 0.85) * (1.5 + 2.5 * uNight), head);
        col = mix(col, vec3(1.0, 0.06, 0.03) * (0.9 + 1.8 * uNight), tail);
    }
    oCol = vec4(haze(col, length(vRel)), 1.0);
})";

struct CraftVertex {
    float px, py, pz, nx, ny, nz, part;
};

// Triangles of a sheet of points P(t, a), a closed round the part, with normals measured on the surface.
void sheet(std::vector<CraftVertex>& out, int nt, int na, float part, const std::function<dvec3(double, double)>& at,
           const std::function<dvec3(double)>& inside) {
    auto vertex = [&](int i, int j) {
        const double t = double(i) / nt, a = double(j) / na, e = 1e-3;
        const dvec3 p = at(t, a);
        dvec3 n = cross(at(std::min(t + e, 1.0), a) - at(std::max(t - e, 0.0), a), at(t, a + e) - at(t, a - e));
        const dvec3 away = p - inside(t);
        if (length(n) < 1e-12) n = away;
        n = normalize(n);
        if (dot(n, away) < 0) n = -n;
        return CraftVertex{float(p.x), float(p.y), float(p.z), float(n.x), float(n.y), float(n.z), part};
    };
    for (int i = 0; i < nt; ++i)
        for (int j = 0; j < na; ++j) {
            const CraftVertex a = vertex(i, j), b = vertex(i, j + 1), c = vertex(i + 1, j + 1), d = vertex(i + 1, j);
            out.insert(out.end(), {a, b, c, a, c, d});
        }
}

double bump(double x, double centre, double width) { return std::exp(-0.5 * std::pow((x - centre) / width, 2)); }

// An aircar, nose towards +z, 5.2 m long: a low rounded body that swells round the cabin, a glass
// canopy, and four lifters carried on short arms. `detail` scales the number of triangles.
std::vector<CraftVertex> buildCraft(double detail) {
    std::vector<CraftVertex> v;
    auto n = [&](int full) { return std::max(4, int(std::lround(full * detail))); };
    const double two_pi = 2 * kPi;
    // Body: sections across z. Half width, top and bottom follow smooth curves from tail to nose.
    auto halfWidth = [](double z) { return 1.02 * std::pow(std::max(0.0, 1.0 - std::pow(std::fabs(z + 0.15) / 2.55, 2.6)), 0.5) * (1.0 - 0.10 * smoothstep(0.5, 2.4, z)); };
    auto top = [](double z) { return 0.50 + 0.26 * bump(z, 0.15, 1.05) - 0.24 * smoothstep(1.0, 2.5, z) - 0.10 * smoothstep(-1.2, -2.6, z); };
    auto bottom = [](double z) { return 0.16 + 0.14 * smoothstep(1.4, 2.6, z) + 0.20 * smoothstep(-1.5, -2.6, z); };
    sheet(v, n(44), n(40), 0,
          [&](double t, double a) {
              const double u = -1.0 + 2.0 * t, z = -0.15 + 2.55 * (u < 0 ? -1 : 1) * std::pow(std::fabs(u), 0.72);     // more sections near both ends
              const double c = std::cos(a * two_pi), s = std::sin(a * two_pi);
              const double w = halfWidth(z), mid = 0.5 * (top(z) + bottom(z)), half = 0.5 * (top(z) - bottom(z));
              const double pinch = std::pow(std::max(0.0, 1.0 - std::pow(std::fabs(z + 0.15) / 2.55, 4.0)), 0.5);
              return dvec3(w * (c < 0 ? -1 : 1) * std::pow(std::fabs(c), 0.62), mid + half * pinch * (s < 0 ? -1 : 1) * std::pow(std::fabs(s), s > 0 ? 0.75 : 0.5), z);
          },
          [&](double t) { return dvec3(0, 0.4, -0.15 + 2.3 * (2.0 * t - 1.0)); });
    // Canopy: a long bubble let into the roof.
    sheet(v, n(26), n(30), 1,
          [&](double t, double a) {
              const double lat = kPi * 0.5 * t, lon = a * two_pi;       // from the rim up to the crown
              const dvec3 d(std::cos(lat) * std::cos(lon), std::sin(lat), std::cos(lat) * std::sin(lon));
              const double stretch = d.z > 0 ? 1.45 : 1.05;             // longer towards the nose: a raked screen
              return dvec3(0.74 * d.x, 0.66 + 0.40 * d.y, 0.10 + stretch * d.z);
          },
          [](double) { return dvec3(0, 0.6, 0.1); });
    // Four lifters: a ring with a rounded shell, on an arm that leaves the body low on the flank.
    for (double sx : {-1.0, 1.0})
        for (double z : {-1.45, 1.35}) {
            const dvec3 hub(sx * 1.18, 0.20, z);
            sheet(v, n(16), n(24), 4,
                  [&](double t, double a) {
                      // A torus-like shell: outside wall, lip, and the inside of the duct.
                      const double turn = t * two_pi, lon = a * two_pi;
                      const double r = 0.40 + 0.085 * std::cos(turn), y = 0.13 * std::sin(turn);
                      return hub + dvec3(r * std::cos(lon), y, r * std::sin(lon));
                  },
                  [&](double) { return hub + dvec3(0.40, 0, 0); });
            // The glowing disc inside the ring, facing down.
            sheet(v, 1, n(24), 4, [&](double t, double a) { return hub + dvec3(0.33 * t * std::cos(a * two_pi), -0.06, 0.33 * t * std::sin(a * two_pi)); },
                  [&](double) { return hub + dvec3(0, 0.5, 0); });
            // The arm.
            sheet(v, n(8), n(12), 5,
                  [&](double t, double a) {
                      const dvec3 from(sx * 0.62, 0.26, z * 0.92), to = hub - dvec3(sx * 0.36, 0, 0);
                      const double c = std::cos(a * two_pi), s = std::sin(a * two_pi);
                      return from + (to - from) * t + dvec3(0, 0.055 * s, 0.16 * c);
                  },
                  [&](double t) { return dvec3(sx * (0.62 + 0.2 * t), 0.26, z * 0.95); });
        }
    // A low fin on the tail.
    sheet(v, n(10), n(14), 0,
          [&](double t, double a) {
              const double c = std::cos(a * two_pi), s = std::sin(a * two_pi);
              const double z = -1.35 - 1.05 * t, height = 0.34 * std::sin(kPi * std::min(1.0, t * 1.15)) * (0.5 + 0.5 * s);
              return dvec3(0.035 * c * (1.0 - 0.5 * (0.5 + 0.5 * s)), top(z) - 0.03 + std::max(0.0, height), z + 0.10 * s);
          },
          [&](double t) { return dvec3(0, 0.6, -1.35 - 1.05 * t); });
    return v;
}

// A route under construction: points a metre or so apart, with the speed wanted at each.
struct Leg {
    dvec3 p;
    double speed;
    double hover;
    double wait = 0;         // seconds spent standing at this point
};

void straight(std::vector<Leg>& legs, const dvec3& from, const dvec3& to, double speed, double hover) {
    const double len = length(to - from);
    const int steps = std::max(1, int(std::ceil(len / 1.5)));
    for (int i = (legs.empty() ? 0 : 1); i <= steps; ++i) legs.push_back({from + (to - from) * (double(i) / steps), speed, hover});
}
// A turn of radius r from the direction `in` to the direction `out`, starting at `from`.
void arc(std::vector<Leg>& legs, const dvec3& from, const dvec3& in, const dvec3& out, double r, double speed) {
    const double angle = std::acos(clampd(dot(in, out), -1.0, 1.0));
    if (angle < 0.02) return;
    const dvec3 side = normalize(out - in * dot(in, out));          // towards the inside of the turn
    const dvec3 centre = from + side * r;
    const int steps = std::max(3, int(std::ceil(angle * r / 1.2)));
    for (int i = 1; i <= steps; ++i) {
        const double a = angle * i / steps;
        legs.push_back({centre - side * (r * std::cos(a)) + in * (r * std::sin(a)), speed, 0.0});
    }
}
// A level path through corners, each rounded; `closed` joins the end to the start.
void through(std::vector<Leg>& legs, const std::vector<dvec3>& c, bool closed, double radius, double cruise, double cornering) {
    const size_t n = c.size();
    auto dir = [&](size_t i, size_t j) { return normalize(c[j] - c[i]); };
    auto corner = [&](size_t k, const dvec3& from) {
        const size_t prev = (k + n - 1) % n, next = (k + 1) % n;
        const dvec3 in = dir(prev, k), out = dir(k, next);
        const double r = std::min(radius, 0.45 * std::min(length(c[k] - c[prev]), length(c[next] - c[k])));
        straight(legs, from, c[k] - in * r, cruise, 0.0);
        arc(legs, c[k] - in * r, in, out, r, cornering);
        legs.back().p = c[k] + out * r;
        return c[k] + out * r;
    };
    if (closed) {
        const double r0 = std::min(radius, 0.45 * std::min(length(c[0] - c[n - 1]), length(c[1] - c[0])));
        dvec3 at = c[0] + dir(0, 1) * r0;
        for (size_t k = 1; k <= n; ++k) at = corner(k % n, at);
        legs.pop_back();                                            // the last point is the first one again
    } else {
        dvec3 at = c[0];
        for (size_t k = 1; k + 1 < n; ++k) at = corner(k, at);
        straight(legs, at, c[n - 1], cruise, 0.0);
    }
}

// Turns the points into a timed route. The car cannot speed up or brake harder than a passenger
// would accept, so it slows before a corner, a crossing or a stop, and picks up after it.
TrafficRenderer::Route timed(std::vector<Leg> legs, bool closed) {
    TrafficRenderer::Route route;
    const size_t n = legs.size();
    if (n < 4) return route;
    for (Leg& l : legs) {
        // Crossings are where both coordinates are near a street axis.
        const double fx = std::fabs(std::remainder(l.p.x - kBlockM / 2, kBlockM)), fz = std::fabs(std::remainder(l.p.z - kBlockM / 2, kBlockM));
        if (l.hover < 0.5 && std::max(fx, fz) < 7.0) l.speed *= 0.62;
    }
    const double accel = 3.2;
    auto next = [&](size_t i) { return closed ? (i + 1) % n : std::min(i + 1, n - 1); };
    auto prev = [&](size_t i) { return closed ? (i + n - 1) % n : (i == 0 ? 0 : i - 1); };
    for (int round = 0; round < 2; ++round) {
        for (size_t i = 0; i < n; ++i) {
            const size_t a = prev(i);
            if (a != i) legs[i].speed = std::min(legs[i].speed, std::sqrt(legs[a].speed * legs[a].speed + 2 * accel * length(legs[i].p - legs[a].p)));
        }
        for (size_t i = n; i-- > 0;) {
            const size_t b = next(i);
            if (b != i) legs[i].speed = std::min(legs[i].speed, std::sqrt(legs[b].speed * legs[b].speed + 2 * accel * length(legs[i].p - legs[b].p)));
        }
    }
    route.samples.resize(n);
    std::vector<char> known(n, 0);
    double time = 0;
    for (size_t i = 0; i < n; ++i) {
        const Leg& l = legs[i];
        const dvec3 along = legs[next(i)].p - legs[prev(i)].p;
        TrafficRenderer::Sample& s = route.samples[i];
        s.x = float(l.p.x); s.y = float(l.p.y); s.z = float(l.p.z);
        // The heading follows the path over the ground; where the car only rises, sinks or waits it has
        // none of its own yet.
        known[i] = std::hypot(along.x, along.z) > 0.4;
        s.heading = known[i] ? float(std::atan2(along.x, along.z)) : 0.0f;
        s.hover = float(l.hover);
        s.pitch = float(-0.05 * l.speed / 26.0);
        s.bank = 0;
        s.time = time;
        time += l.wait;
        if (i + 1 < n || closed) time += length(legs[(i + 1) % n].p - l.p) / std::max(0.5 * (l.speed + legs[(i + 1) % n].speed), 0.3);
    }
    route.period = time;
    // Between two stretches of flight (a rise, a wait on a roof, a descent) the car turns slowly from
    // the heading it came with to the one it will leave with.
    for (size_t i = 0; i < n; ++i) {
        if (known[i]) continue;
        // The nearest samples with a heading, before and after, going round the end of the route.
        size_t a = i, b = i;
        for (size_t k = 0; k < n && !known[a]; ++k) a = (a + n - 1) % n;
        for (size_t k = 0; k < n && !known[b]; ++k) b = (b + 1) % n;
        if (!known[a] || !known[b]) continue;
        const double t0 = route.samples[a].time - (a > i ? route.period : 0.0), t1 = route.samples[b].time + (b < i ? route.period : 0.0);
        const double u = smoothstep(0.0, 1.0, (route.samples[i].time - t0) / std::max(t1 - t0, 1e-6));
        const double from = route.samples[a].heading, turn = std::remainder(double(route.samples[b].heading) - from, 2 * kPi);
        route.samples[i].heading = float(from + turn * u);
    }
    // Lean into the turns: as much as the turn and the speed ask, within reason.
    std::vector<float> bank(n, 0.0f);
    for (size_t i = 0; i < n; ++i) {
        const size_t a = prev(i), b = next(i);
        double dt = route.samples[b].time - route.samples[a].time;
        if (dt <= 0) dt += route.period;
        const double rate = std::remainder(double(route.samples[b].heading) - double(route.samples[a].heading), 2 * kPi) / std::max(dt, 1e-3);
        bank[i] = float(clampd(std::atan(legs[i].speed * rate / 9.8), -0.65, 0.65) * (1.0 - legs[i].hover));
    }
    for (int pass = 0; pass < 6; ++pass) {
        std::vector<float> smoothed(n);
        for (size_t i = 0; i < n; ++i) smoothed[i] = 0.25f * bank[prev(i)] + 0.5f * bank[i] + 0.25f * bank[next(i)];
        bank = smoothed;
    }
    for (size_t i = 0; i < n; ++i) route.samples[i].bank = bank[i];
    return route;
}

}  // namespace

TrafficRenderer::Sample TrafficRenderer::at(const Route& route, double time) {
    const std::vector<Sample>& s = route.samples;
    const double tau = time + route.offset - std::floor((time + route.offset) / route.period) * route.period;
    size_t hi = size_t(std::upper_bound(s.begin(), s.end(), tau, [](double t, const Sample& x) { return t < x.time; }) - s.begin());
    const size_t a = hi == 0 ? 0 : hi - 1, b = hi < s.size() ? hi : 0;
    const double t0 = s[a].time, t1 = hi < s.size() ? s[b].time : route.period;
    const float u = float(clampd((tau - t0) / std::max(t1 - t0, 1e-6), 0.0, 1.0));
    Sample out = s[a];
    out.x += (s[b].x - s[a].x) * u;
    out.y += (s[b].y - s[a].y) * u;
    out.z += (s[b].z - s[a].z) * u;
    out.heading += float(std::remainder(double(s[b].heading) - double(s[a].heading), 2 * kPi)) * u;
    out.bank += (s[b].bank - s[a].bank) * u;
    out.pitch += (s[b].pitch - s[a].pitch) * u;
    out.hover += (s[b].hover - s[a].hover) * u;
    return out;
}

TrafficRenderer::TrafficRenderer() {
    const std::string vs = std::string("#version 450 core\n") + kSitePlacementGlsl + kCastGlsl + kCraftVs;
    const std::string fs = std::string("#version 450 core\n") + kSiteLightingGlsl + kCraftFs;
    program_ = makeProgram("aircars", vs.c_str(), fs.c_str());
    noise_ = makeNoiseTexture3D();
    const double detail[2] = {1.0, 0.36};
    for (int lod = 0; lod < 2; ++lod) {
        const std::vector<CraftVertex> mesh = buildCraft(detail[lod]);
        count_[lod] = GLsizei(mesh.size());
        instancedMesh(mesh, vao_[lod], vbo_[lod], instanceVbo_[lod], {4, 3, 4});
    }
    glBindVertexArray(0);
}

TrafficRenderer::~TrafficRenderer() {
    for (int lod = 0; lod < 2; ++lod) {
        glDeleteBuffers(1, &vbo_[lod]);
        glDeleteBuffers(1, &instanceVbo_[lod]);
        glDeleteVertexArrays(1, &vao_[lod]);
    }
    glDeleteTextures(1, &noise_);
    glDeleteProgram(program_);
}

void TrafficRenderer::setSite(const Site& site, const model::SiteDressing& dressing) {
    routes_.clear();
    clock_.clear();
    pace_.clear();
    waited_.clear();
    lastTime_ = -1;
    if (!site.city || site.era != CivilizationEra::SciFi || site.state == SettlementState::Ruins) return;
    if (!site.gate && site.kind < SettlementKind::Town) return;   // no aircars over a village
    const double reach = 0.70 * double(site.cityRadius);
    auto paint = [](Rng& rng, Route& r) {
        // Mostly sober colours, as cars are; one in five is bright.
        const double tone = rng.uniform();
        if (rng.uniform() < 0.2) { r.paint[0] = float(rng.range(0.1, 0.95)); r.paint[1] = float(rng.range(0.1, 0.8)); r.paint[2] = float(rng.range(0.1, 0.8)); }
        else { r.paint[0] = float(0.12 + 0.75 * tone); r.paint[1] = float(0.12 + 0.76 * tone); r.paint[2] = float(0.14 + 0.78 * tone); }
    };
    // Circuits round one to four blocks, to the right of each street's axis.
    for (int i = 0; i < kCircuits; ++i) {
        Rng rng(hashCombine(site.seed, uint64_t(i), 0x4349524Bull));
        const int i0 = rng.rangeInt(-10, 7), j0 = rng.rangeInt(-10, 7), i1 = i0 + rng.rangeInt(1, 4), j1 = j0 + rng.rangeInt(1, 4);
        const double x0 = (i0 + 0.5) * kBlockM, x1 = (i1 + 0.5) * kBlockM, z0 = (j0 + 0.5) * kBlockM, z1 = (j1 + 0.5) * kBlockM;
        if (std::max(std::hypot(x0, z0), std::max(std::hypot(x1, z0), std::max(std::hypot(x0, z1), std::hypot(x1, z1)))) > reach) continue;
        const bool clockwise = rng.uniform() < 0.5;
        const double h = 30.0 + 13.0 * rng.rangeInt(0, 6) + (clockwise ? 6.0 : 0.0);
        // Keeping right: a clockwise circuit runs inside the rectangle of the axes, the other outside.
        const double in = clockwise ? kLaneM : -kLaneM;
        std::vector<dvec3> corners = {{x0 + in, h, z0 + in}, {x0 + in, h, z1 - in}, {x1 - in, h, z1 - in}, {x1 - in, h, z0 + in}};
        if (!clockwise) std::reverse(corners.begin(), corners.end());
        std::vector<Leg> legs;
        through(legs, corners, true, 13.0, rng.range(17.0, 30.0), 9.5);
        Route route = timed(legs, true);
        if (route.samples.empty()) continue;
        route.offset = rng.range(0.0, route.period);
        paint(rng, route);
        routes_.push_back(std::move(route));
    }
    // Taxis between the flat roofs of low buildings.
    struct Roof {
        float x, z, height;
    };
    std::vector<Roof> roofs;
    for (size_t i = 0; i < site.buildings.size(); ++i) {
        const Building& b = site.buildings[i];
        if (std::hypot(double(b.x), double(b.z)) >= reach) continue;
        if (const model::DressedBuilding* d = dressing.of(i)) {
            for (const model::Socket& k : d->composed.sockets) {
                if (k.name != "pad") continue;
                const float p[3] = {k.x, k.y, k.z};
                float at[3];
                model::dressedPoint(*d, p, at);
                if (at[1] < 60.0f) roofs.push_back({at[0], at[2], at[1]});
                break;
            }
        } else if (b.height < 60.0f && std::min(b.halfW, b.halfD) >= 15.0f) {
            roofs.push_back({b.x, b.z, b.height});
        }
    }
    std::vector<bool> taken(roofs.size(), false);       // a roof is the pad of one taxi only
    for (int i = 0; i < kTaxis && roofs.size() >= 2; ++i) {
        Rng rng(hashCombine(site.seed, uint64_t(i), 0x54415849ull));
        const size_t ia = size_t(rng.rangeInt(0, int(roofs.size()) - 1)), ib = size_t(rng.rangeInt(0, int(roofs.size()) - 1));
        const Roof &a = roofs[ia], &b = roofs[ib];
        const double span = std::hypot(double(a.x - b.x), double(a.z - b.z));
        if (span < 150.0 || span > 520.0 || taken[ia] || taken[ib]) continue;
        taken[ia] = taken[ib] = true;
        const double h = std::max(double(std::max(a.height, b.height)) + 12.0 + 4.0 * (i % 3), 38.0);
        const double cruise = rng.range(20.0, 28.0);
        std::vector<Leg> legs;
        // One way: up from the roof, along the row of the first building to a street, along that street
        // and then the one that passes the second building, over its roof, and down.
        auto trip = [&](const Roof& from, const Roof& to) {
            const dvec3 start(from.x, from.height, from.z), end(to.x, to.height, to.z);
            auto axisNear = [](double v, double other) {
                const double lot = std::round(v / kBlockM) * kBlockM, lo = lot - kBlockM / 2, hi = lot + kBlockM / 2;
                return std::fabs(other - lo) > std::fabs(other - hi) ? lo : hi;      // the street further from `other`
            };
            // Leave by the street on the side of the destination, arrive by the one away from the start.
            const double lotX = std::round(start.x / kBlockM) * kBlockM;
            const double street = (end.x > start.x ? lotX + kBlockM / 2 : lotX - kBlockM / 2) + (end.z > start.z ? kLaneM : -kLaneM);
            double cross = axisNear(end.z, start.z);
            cross += (end.x > street ? -kLaneM : kLaneM);
            straight(legs, start, start + dvec3(0, 3.0, 0), 1.6, 1.0);
            straight(legs, start + dvec3(0, 3.0, 0), dvec3(start.x, h, start.z), 5.0, 0.4);
            through(legs, {dvec3(start.x, h, start.z), dvec3(street, h, start.z), dvec3(street, h, cross), dvec3(end.x, h, cross), dvec3(end.x, h, end.z)}, false, 11.0,
                    cruise, 9.0);
            legs.back().speed = 1.2;
            straight(legs, dvec3(end.x, h, end.z), end + dvec3(0, 3.0, 0), 4.5, 0.4);
            straight(legs, end + dvec3(0, 3.0, 0), end, 1.2, 1.0);
            legs.back().speed = 0.5;
            legs.back().wait = rng.range(6.0, 14.0);
        };
        trip(a, b);
        trip(b, a);
        legs.front().speed = 0.5;
        Route route = timed(legs, false);
        if (route.samples.empty()) continue;
        route.offset = rng.range(0.0, route.period);
        paint(rng, route);
        route.paint[0] = 0.85f; route.paint[1] = 0.66f; route.paint[2] = 0.10f;       // taxis are yellow
        routes_.push_back(std::move(route));
    }
    // No two cars start on top of each other: a car that would is set back along its route until it
    // has room.
    for (size_t i = 1; i < routes_.size(); ++i)
        for (int tries = 0; tries < 400; ++tries) {
            const Sample mine = at(routes_[i], 0.0);
            bool crowded = false;
            for (size_t j = 0; j < i && !crowded; ++j) {
                const Sample other = at(routes_[j], 0.0);
                crowded = std::fabs(mine.y - other.y) < 3.5 && std::hypot(double(mine.x - other.x), double(mine.z - other.z)) < 14.0;
            }
            if (!crowded) break;
            routes_[i].offset = std::fmod(routes_[i].offset + 1.3, routes_[i].period);
        }
}

// Cars keep clear of each other. Each one looks where it and the others will be in the next seconds.
// Behind a car that goes its way, or that stands in its way, it keeps its distance. Where its path
// crosses another's, one of the two stops short of the crossing and lets the other through: the one
// that is not yet seen by the other, or else the one with the higher number. A car that has waited
// too long goes first for a moment, so that nobody waits for ever.
void TrafficRenderer::advance(double dt, bool yield) {
    const size_t n = routes_.size();
    if (clock_.size() != n) {
        clock_.assign(n, 0.0);
        pace_.assign(n, 1.0);
        waited_.assign(n, 0.0);
    }
    constexpr double kTouch = 4.6;       // metres between two cars' centres at which they would touch
    constexpr double kGap = 9.0;         // the distance a car keeps behind the one it follows
    constexpr double kLevels = 3.5;      // cars further apart in height than this cannot touch
    constexpr double kAhead = 3.0;       // seconds looked ahead
    struct State { dvec3 pos, vel; };
    std::vector<State> state(n);
    for (size_t i = 0; i < n; ++i) {
        const Sample a = at(routes_[i], clock_[i]), b = at(routes_[i], clock_[i] + 0.25);
        state[i].pos = {a.x, a.y, a.z};
        state[i].vel = (dvec3(b.x, b.y, b.z) - state[i].pos) / 0.25;
    }
    for (size_t i = 0; i < n; ++i) {
        double wanted = 1.0;
        const bool pushing = waited_[i] > 4.0;          // it has waited long enough: it goes first
        for (size_t j = 0; yield && j < n; ++j) {
            if (j == i) continue;
            const dvec3 d = state[j].pos - state[i].pos;
            if (std::fabs(d.y) > kLevels || std::fabs(d.x) > 110.0 || std::fabs(d.z) > 110.0) continue;
            // The other car as it really moves now (it may itself be slowed), this one at full speed.
            const dvec3 rel = state[j].vel * pace_[j] - state[i].vel;
            const double speed2 = dot(rel, rel);
            const double when = speed2 > 1e-6 ? clampd(-dot(d, rel) / speed2, 0.0, kAhead) : 0.0;
            if (length(d + rel * when) > kTouch) continue;
            if (dot(d, state[i].vel) <= 0.0) continue;                 // it is behind: its business
            const double gap = length(d);
            const bool seen = dot(d, state[j].vel) < 0.0;              // this car is ahead of the other, too
            const bool sameWay = dot(state[i].vel, state[j].vel) > 0.6 * length(state[i].vel) * length(state[j].vel);
            if ((sameWay && !seen) || pace_[j] < 0.3) {
                // Following, or coming up on a car that stands there: keep the gap.
                wanted = std::min(wanted, clampd((gap - kGap) / (2.0 * kGap), 0.0, 1.0));
            } else if (!pushing && (!seen || j < i || waited_[j] > 4.0) && gap > 6.0) {
                // Crossing: stop short and let it through. (Too close to stop, it goes on and clears the way.)
                wanted = 0.0;
            }
        }
        pace_[i] += clampd(wanted - pace_[i], -2.4 * dt, 0.7 * dt);
        waited_[i] = pace_[i] < 0.1 ? waited_[i] + dt : (waited_[i] > 4.0 && waited_[i] < 7.0 ? waited_[i] + dt : 0.0);
        clock_[i] += dt * pace_[i];
    }
}

void TrafficRenderer::draw(const SiteView& view, bool shadows) {
    if (routes_.empty()) return;
    // Time passes once a frame, whichever of the two passes comes first; a jump in time (a saved
    // position loaded, a new site) is not played through.
    if (view.time != lastTime_) {
        const double step = view.time - lastTime_;
        advance(lastTime_ < 0 || step < 0 || step > 0.5 ? 0.0 : step);
        lastTime_ = view.time;
    }
    std::vector<float> instances[2];
    for (size_t i = 0; i < routes_.size(); ++i) {
        const Sample s = at(routes_[i], clock_[i]);
        const double ground = -(double(s.x) * s.x + double(s.z) * s.z) / (2.0 * view.planetRadiusM);
        const double dist = length(dvec3(s.x, s.y + ground, s.z) - view.cameraM);
        if (shadows && s.y > 70.0) continue;                                           // too high for its shadow to be seen as its own
        const int lod = dist < kNearM ? 0 : 1;
        const float seed = float(i % 97) / 97.0f;
        instances[lod].insert(instances[lod].end(), {s.x, float(s.y + ground), s.z, s.heading, routes_[i].paint[0], routes_[i].paint[1], routes_[i].paint[2],
                                                     s.bank, s.pitch, s.hover, seed});
    }
    setSiteCommon(program_, view, noise_);
    setCast(program_, view, shadows);
    setFloat(program_, "uShadowLight", shadowLight(view));
    for (int lod = 0; lod < 2; ++lod) {
        if (instances[lod].empty()) continue;
        glBindBuffer(GL_ARRAY_BUFFER, instanceVbo_[lod]);
        glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(instances[lod].size() * sizeof(float)), instances[lod].data(), GL_STREAM_DRAW);
        glBindVertexArray(vao_[lod]);
        glDrawArraysInstanced(GL_TRIANGLES, 0, count_[lod], GLsizei(instances[lod].size() / 11));
    }
    glBindVertexArray(0);
}

}  // namespace wx
