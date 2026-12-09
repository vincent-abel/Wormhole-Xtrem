#include "render/crowd_renderer.h"

#include <cmath>

#include "core/hash.h"

namespace wx {

namespace {

constexpr double kPeopleRangeM = 280.0;
constexpr int kCraftCount = 110;

const char* kPeopleVs = R"(
layout(location=0) in vec3 aPos; layout(location=1) in vec3 aNormal; layout(location=2) in float aPart;
layout(location=3) in vec4 aWho;     // x, z, heading, stride phase
layout(location=4) in vec3 aShirt;
layout(location=5) in vec4 aLook;    // height factor, skin tone 0..1, hair tone 0..1, trousers tone 0..1
out vec3 vRel; out vec3 vNormal; out vec3 vCol; out vec3 vBody; out float vShadow;
// Turns a point and its normal about the left-right axis through height `pivot`; a positive angle
// carries what hangs below the pivot towards the back.
void swing(inout vec3 p, inout vec3 n, float pivot, float angle) {
    float c = cos(angle), s = sin(angle);
    p.y -= pivot;
    p = vec3(p.x, pivot + p.y * c - p.z * s, p.y * s + p.z * c);
    n = vec3(n.x, n.y * c - n.z * s, n.y * s + n.z * c);
}
void main() {
    int part = int(aPart + 0.5);
    vec3 p = aPos, n = aNormal;
    float phase = aWho.w;
    float stride = sin(phase) * 0.52;
    // Thigh and shin of each leg: the knee bends while the leg comes forward.
    bool left = part == 2 || part == 6 || part == 9, right = part == 3 || part == 7 || part == 10;
    if (part == 6 || part == 9) swing(p, n, 0.47, 0.95 * max(0.0, -cos(phase)));
    if (part == 7 || part == 10) swing(p, n, 0.47, 0.95 * max(0.0, cos(phase)));
    if (left) swing(p, n, 0.88, stride);
    if (right) swing(p, n, 0.88, -stride);
    // Arms swing against the legs, the forearm a little bent.
    if (part == 4 || part == 11) swing(p, n, 1.40, -stride * 0.8);
    if (part == 5 || part == 12) swing(p, n, 1.40, stride * 0.8);
    p.y += abs(cos(phase)) * 0.035;                         // a slight bob with each step
    p.x += sin(phase) * 0.015;                              // and a sway from foot to foot
    vBody = p;
    vShadow = part == 15 ? 1.0 : 0.0;
    p *= aLook.x;
    float c = cos(aWho.z), s = sin(aWho.z);
    vec3 local = vec3(aWho.x + p.x * c + p.z * s, p.y, aWho.y - p.x * s + p.z * c);
    vRel = placed(local);
    vNormal = uAxes * vec3(n.x * c + n.z * s, n.y, -n.x * s + n.z * c);
    vec3 skin = mix(vec3(0.36, 0.23, 0.16), vec3(0.86, 0.66, 0.54), aLook.y);
    vec3 hair = mix(vec3(0.05, 0.04, 0.03), vec3(0.62, 0.45, 0.22), aLook.z * aLook.z);
    vec3 trousers = mix(vec3(0.08, 0.09, 0.13), vec3(0.42, 0.38, 0.30), aLook.w);
    vCol = part == 0 || part == 4 || part == 5 ? aShirt
         : part == 1 || part == 11 || part == 12 || part == 13 ? skin
         : part == 8 ? hair
         : part == 9 || part == 10 ? vec3(0.06, 0.05, 0.05) : trousers;
    gl_Position = uViewProj * vec4(vRel, 1.0);
})";
const char* kPeopleFs = R"(
in vec3 vRel; in vec3 vNormal; in vec3 vCol; in vec3 vBody; in float vShadow;
out vec4 oCol;
void main() {
    if (vShadow > 0.5) {
        // The shadow at the walker's feet: a dark patch, darkest in the middle.
        oCol = vec4(0.0, 0.0, 0.0, 0.42 * (1.0 - uNight) * (1.0 - smoothstep(0.25, 0.42, length(vBody.xz))));
        return;
    }
    // Cloth: a weave too fine to see from far, and a belt.
    vec3 albedo = vCol * (0.85 + 0.3 * texture(uNoise, vBody * 6.0).r);
    albedo *= 1.0 - 0.5 * step(abs(vBody.y - 0.90), 0.025);
    oCol = vec4(haze(lit(albedo, normalize(vNormal)), length(vRel)), 1.0);
})";

// Aircars over the streets.
const char* kCraftVs = R"(
layout(location=0) in vec3 aPos; layout(location=1) in vec3 aNormal; layout(location=2) in float aPart;
layout(location=3) in vec4 aWhere;   // x, height, z, heading
layout(location=4) in vec3 aPaint;
out vec3 vRel; out vec3 vNormal; out vec3 vCol; out float vPart;
void main() {
    float c = cos(aWhere.w), s = sin(aWhere.w);
    vec3 local = vec3(aWhere.x + aPos.x * c + aPos.z * s, aWhere.y + aPos.y, aWhere.z - aPos.x * s + aPos.z * c);
    vRel = placed(local);
    vNormal = uAxes * vec3(aNormal.x * c + aNormal.z * s, aNormal.y, -aNormal.x * s + aNormal.z * c);
    vCol = aPaint;
    vPart = aPart;
    gl_Position = uViewProj * vec4(vRel, 1.0);
})";
const char* kCraftFs = R"(
in vec3 vRel; in vec3 vNormal; in vec3 vCol; in float vPart;
out vec4 oCol;
void main() {
    int part = int(vPart + 0.5);
    vec3 n = normalize(vNormal);
    vec3 col = lit(part == 1 ? vec3(0.04, 0.07, 0.10) : vCol, n);
    col += uSunColor * pow(max(dot(reflect(normalize(vRel), n), uSunDir), 0.0), 40.0) * (part == 1 ? 1.2 : 0.4);
    if (part == 2) col = vec3(1.0, 0.95, 0.8) * (1.2 + 1.5 * uNight);              // headlights
    if (part == 3) col = vec3(1.0, 0.08, 0.04) * (1.0 + 1.5 * uNight);             // tail lights
    if (part == 4) col = vec3(0.3, 0.7, 1.0) * (1.2 + 0.4 * sin(uTime * 30.0));    // lifters under the hull
    oCol = vec4(haze(col, length(vRel)), 1.0);
})";

struct FigureVertex {
    float px, py, pz, nx, ny, nz, part;
};
// A walker, standing, facing +z: limbs are eight-sided and tapered, the head is a small sphere.
std::vector<FigureVertex> buildFigure() {
    std::vector<FigureVertex> verts;
    auto push = [&](const dvec3& p, const dvec3& n, float part) {
        verts.push_back({float(p.x), float(p.y), float(p.z), float(n.x), float(n.y), float(n.z), part});
    };
    // A tapered limb between two ellipses, closed at both ends.
    auto limb = [&](double x, double z, double y0, double rx0, double rz0, double y1, double rx1, double rz1, float part) {
        const int sides = 8;
        auto at = [&](int i, bool top) {
            double a = 2 * kPi * i / sides;
            return dvec3(x + (top ? rx1 : rx0) * std::cos(a), top ? y1 : y0, z + (top ? rz1 : rz0) * std::sin(a));
        };
        auto normal = [&](int i) { double a = 2 * kPi * i / sides; return normalize(dvec3(std::cos(a) / std::max(rx0, 1e-3), 0, std::sin(a) / std::max(rz0, 1e-3))); };
        for (int i = 0; i < sides; ++i) {
            push(at(i, false), normal(i), part); push(at(i + 1, false), normal(i + 1), part); push(at(i + 1, true), normal(i + 1), part);
            push(at(i, false), normal(i), part); push(at(i + 1, true), normal(i + 1), part); push(at(i, true), normal(i), part);
            push(dvec3(x, y1, z), {0, 1, 0}, part); push(at(i, true), {0, 1, 0}, part); push(at(i + 1, true), {0, 1, 0}, part);
            push(dvec3(x, y0, z), {0, -1, 0}, part); push(at(i, false), {0, -1, 0}, part); push(at(i + 1, false), {0, -1, 0}, part);
        }
    };
    // Part of an ellipsoid, from latitude lat0 to lat1 (radians).
    auto ball = [&](const dvec3& c, const dvec3& r, double lat0, double lat1, float part) {
        const int rings = 5, sides = 10;
        auto at = [&](int i, int j, dvec3& n) {
            double lat = lat0 + (lat1 - lat0) * i / rings, lon = 2 * kPi * j / sides;
            n = dvec3(std::cos(lat) * std::cos(lon), std::sin(lat), std::cos(lat) * std::sin(lon));
            return c + dvec3(r.x * n.x, r.y * n.y, r.z * n.z);
        };
        for (int i = 0; i < rings; ++i)
            for (int j = 0; j < sides; ++j) {
                dvec3 n00, n01, n11, n10;
                dvec3 p00 = at(i, j, n00), p01 = at(i, j + 1, n01), p11 = at(i + 1, j + 1, n11), p10 = at(i + 1, j, n10);
                push(p00, n00, part); push(p01, n01, part); push(p11, n11, part);
                push(p00, n00, part); push(p11, n11, part); push(p10, n10, part);
            }
    };
    auto box = [&](dvec3 lo, dvec3 hi, float part) {
        dvec3 p[8];
        for (int i = 0; i < 8; ++i) p[i] = {i & 1 ? hi.x : lo.x, i & 2 ? hi.y : lo.y, i & 4 ? hi.z : lo.z};
        const int faces[6][4] = {{0, 1, 3, 2}, {4, 5, 7, 6}, {0, 1, 5, 4}, {2, 3, 7, 6}, {0, 2, 6, 4}, {1, 3, 7, 5}};
        const dvec3 normals[6] = {{0, 0, -1}, {0, 0, 1}, {0, -1, 0}, {0, 1, 0}, {-1, 0, 0}, {1, 0, 0}};
        for (int f = 0; f < 6; ++f)
            for (int i : {0, 1, 2, 0, 2, 3}) push(p[faces[f][i]], normals[f], part);
    };
    limb(0, 0, 0.86, 0.165, 0.105, 1.18, 0.17, 0.11, 14);          // hips, in the colour of the trousers
    limb(0, 0, 1.00, 0.17, 0.11, 1.44, 0.215, 0.125, 0);           // torso
    limb(0, 0, 1.44, 0.05, 0.05, 1.53, 0.048, 0.048, 13);          // neck
    ball({0, 1.635, 0.005}, {0.105, 0.125, 0.115}, -kPi / 2, kPi / 2, 1);     // head
    ball({0, 1.650, -0.012}, {0.113, 0.128, 0.122}, 0.15, kPi / 2, 8);        // hair
    for (int side = 0; side < 2; ++side) {
        const double sx = side == 0 ? -1.0 : 1.0;
        limb(sx * 0.092, 0, 0.47, 0.066, 0.070, 0.90, 0.085, 0.090, float(2 + side));       // thigh
        limb(sx * 0.092, 0, 0.07, 0.046, 0.050, 0.47, 0.062, 0.068, float(6 + side));       // shin
        box({sx * 0.092 - 0.05, 0.0, -0.07}, {sx * 0.092 + 0.05, 0.075, 0.17}, float(9 + side));   // foot
        limb(sx * 0.262, 0, 0.86, 0.036, 0.040, 1.42, 0.050, 0.055, float(4 + side));       // arm
        ball({sx * 0.262, 0.82, 0.0}, {0.04, 0.055, 0.045}, -kPi / 2, kPi / 2, float(11 + side));   // hand
    }
    // The shadow on the ground, drawn first so the feet cover it.
    std::vector<FigureVertex> shadow;
    for (int i = 0; i < 12; ++i) {
        double a0 = 2 * kPi * i / 12, a1 = 2 * kPi * (i + 1) / 12;
        shadow.push_back({0, 0.02f, 0, 0, 1, 0, 15});
        shadow.push_back({float(0.42 * std::cos(a0)), 0.02f, float(0.42 * std::sin(a0)), 0, 1, 0, 15});
        shadow.push_back({float(0.42 * std::cos(a1)), 0.02f, float(0.42 * std::sin(a1)), 0, 1, 0, 15});
    }
    shadow.insert(shadow.end(), verts.begin(), verts.end());
    return shadow;
}

struct CraftVertex {
    float px, py, pz, nx, ny, nz, part;
};
// A small aircar, nose towards +z: a body, a glass cabin, lights at both ends and two lifters under it.
std::vector<CraftVertex> buildCraft() {
    std::vector<CraftVertex> verts;
    auto box = [&](dvec3 lo, dvec3 hi, float part) {
        dvec3 p[8];
        for (int i = 0; i < 8; ++i) p[i] = {i & 1 ? hi.x : lo.x, i & 2 ? hi.y : lo.y, i & 4 ? hi.z : lo.z};
        const int faces[6][4] = {{0, 1, 3, 2}, {4, 5, 7, 6}, {0, 1, 5, 4}, {2, 3, 7, 6}, {0, 2, 6, 4}, {1, 3, 7, 5}};
        const dvec3 normals[6] = {{0, 0, -1}, {0, 0, 1}, {0, -1, 0}, {0, 1, 0}, {-1, 0, 0}, {1, 0, 0}};
        for (int f = 0; f < 6; ++f)
            for (int i : {0, 1, 2, 0, 2, 3}) {
                const dvec3& q = p[faces[f][i]];
                verts.push_back({float(q.x), float(q.y), float(q.z), float(normals[f].x), float(normals[f].y), float(normals[f].z), part});
            }
    };
    box({-1.0, 0.0, -2.4}, {1.0, 0.7, 2.4}, 0);
    box({-0.8, 0.7, -1.2}, {0.8, 1.25, 1.0}, 1);
    box({-0.9, 0.2, 2.4}, {0.9, 0.5, 2.48}, 2);
    box({-0.9, 0.2, -2.48}, {0.9, 0.5, -2.4}, 3);
    box({-0.8, -0.12, 0.9}, {0.8, 0.0, 1.7}, 4);
    box({-0.8, -0.12, -1.7}, {0.8, 0.0, -0.9}, 4);
    return verts;
}

}  // namespace

CrowdRenderer::CrowdRenderer() {
    peopleProgram_ = siteProgram("people", kPeopleVs, kPeopleFs);
    craftProgram_ = siteProgram("aircars", kCraftVs, kCraftFs);
    noise_ = makeNoiseTexture3D();
    const std::vector<FigureVertex> figure = buildFigure();
    figureCount_ = GLsizei(figure.size());
    instancedMesh(figure, figureVao_, figureVbo_, peopleVbo_, {4, 3, 4});
    const std::vector<CraftVertex> craft = buildCraft();
    craftCount_ = GLsizei(craft.size());
    instancedMesh(craft, craftVao_, craftVbo_, craftInstanceVbo_, {4, 3});
    glBindVertexArray(0);
}

CrowdRenderer::~CrowdRenderer() {
    for (GLuint b : {figureVbo_, peopleVbo_, craftVbo_, craftInstanceVbo_}) glDeleteBuffers(1, &b);
    for (GLuint v : {figureVao_, craftVao_}) glDeleteVertexArrays(1, &v);
    for (GLuint p : {peopleProgram_, craftProgram_}) glDeleteProgram(p);
    glDeleteTextures(1, &noise_);
}

void CrowdRenderer::setSite(const Site& site) { site_ = site; }

void CrowdRenderer::draw(const SiteView& view) {
    // People near the camera.
    std::vector<float> people;
    for (const Walker& w : site_.walkers) {
        float x, z, heading;
        walkerPosition(w, view.time, x, z, heading);
        if (std::hypot(double(x) - view.cameraM.x, double(z) - view.cameraM.z) > kPeopleRangeM) continue;
        Rng rng(w.seed);
        const double stride = double(w.phase) + view.time * double(w.speed) * 4.2;
        const float shirt[3] = {float(rng.range(0.12, 0.85)), float(rng.range(0.12, 0.85)), float(rng.range(0.12, 0.85))};
        people.insert(people.end(), {x, z, heading, float(std::fmod(stride, 2 * kPi)), shirt[0], shirt[1], shirt[2], float(rng.range(0.90, 1.08)),
                                     float(rng.uniform()), float(rng.uniform()), float(rng.uniform())});
    }
    if (!people.empty()) {
        setSiteCommon(peopleProgram_, view, noise_);
        glBindBuffer(GL_ARRAY_BUFFER, peopleVbo_);
        glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(people.size() * sizeof(float)), people.data(), GL_STREAM_DRAW);
        glBindVertexArray(figureVao_);
        // The first 36 vertices are the shadow: blended, and not written to the depth buffer.
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glDepthMask(GL_FALSE);
        glDrawArraysInstanced(GL_TRIANGLES, 0, 36, GLsizei(people.size() / 11));
        glDisable(GL_BLEND);
        glDepthMask(GL_TRUE);
        glDrawArraysInstanced(GL_TRIANGLES, 36, figureCount_ - 36, GLsizei(people.size() / 11));
    }

    // Aircars fly along the streets, above the roofs of the low buildings, each lane at its own height.
    if (site_.city) {
        std::vector<float> craft;
        const double span = 0.74 * kCityRadiusM;
        for (int i = 0; i < kCraftCount; ++i) {
            Rng rng(hashCombine(site_.seed, uint64_t(i), 0x41495243ull));
            const double street = (rng.rangeInt(-11, 10) + 0.5) * 64.0;
            const bool alongX = rng.uniform() < 0.5;
            const double way = rng.uniform() < 0.5 ? -1.0 : 1.0;
            const double height = 30.0 + 13.0 * rng.rangeInt(0, 6) + (alongX ? 6.0 : 0.0);
            const double speed = rng.range(16.0, 38.0);
            const double along = way * (-span + std::fmod(rng.range(0.0, 2.0 * span) + view.time * speed, 2.0 * span));
            const double side = street + way * (alongX ? -2.6 : 2.6);
            const double x = alongX ? along : side, z = alongX ? side : along;
            const float paint[3] = {float(rng.range(0.15, 0.9)), float(rng.range(0.15, 0.9)), float(rng.range(0.15, 0.9))};
            if (std::hypot(x, z) > span || (std::fabs(x) < 14.0 && std::fabs(z) < 14.0)) continue;
            const double heading = alongX ? (way > 0 ? kPi / 2 : -kPi / 2) : (way > 0 ? 0.0 : kPi);
            craft.insert(craft.end(), {float(x), float(height), float(z), float(heading), paint[0], paint[1], paint[2]});
        }
        if (!craft.empty()) {
            setSiteCommon(craftProgram_, view, noise_);
            glBindBuffer(GL_ARRAY_BUFFER, craftInstanceVbo_);
            glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(craft.size() * sizeof(float)), craft.data(), GL_STREAM_DRAW);
            glBindVertexArray(craftVao_);
            glDrawArraysInstanced(GL_TRIANGLES, 0, craftCount_, GLsizei(craft.size() / 7));
        }
    }
    glBindVertexArray(0);
}

}  // namespace wx
