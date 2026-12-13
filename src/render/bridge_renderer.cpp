#include "render/bridge_renderer.h"

#include <algorithm>
#include <cmath>
#include <string>

#include "render/bridge_mesh.h"
#include "render/gl_util.h"
#include "render/shadow_map.h"

namespace wx {

namespace {

constexpr double kCastWithinKm = 0.7;      // a bridge this near the camera throws the sun's shadow
constexpr double kMirroredWithinKm = 2.5;  // the reflections of its lamps are seen from this near

const char* kVs = R"(#version 450 core
layout(location=0) in vec3 aPos;
layout(location=1) in vec3 aNormal;
layout(location=2) in vec2 aLook;     // material, tone
uniform mat4 uViewProj;
uniform mat3 uAxes;                   // columns: along, up, across
uniform vec3 uOrigin;                 // km from the camera
uniform int uCasting;
out vec3 vRel, vPos, vNormal;
flat out vec2 vLook;
void main() {
    vRel = uOrigin + uAxes * (aPos * 0.001);
    vPos = aPos;
    vNormal = aNormal;
    vLook = aLook;
    vec3 at = vRel;
    // Beyond a couple of kilometres it is drawn clear of the coarse far terrain, as the roads are.
    float dist = length(vRel), down = max(-dot(vRel, uAxes[1]) / max(dist, 1e-4), 0.02);
    if (uCasting == 0) at *= 1.0 - min(smoothstep(1.2, 3.0, dist) * (0.003 + 0.0052 * dist) / down / max(dist, 1e-4), 0.45);
    gl_Position = uViewProj * vec4(at, 1.0);
}
)";

const char* kFs = R"(
in vec3 vRel, vPos, vNormal;
flat in vec2 vLook;
uniform mat3 uAxes;
uniform vec3 uSunDir, uSunColor, uSky;
uniform float uAir, uAlt, uShell, uNight;
uniform int uCasting, uRuins, uLit;
uniform vec4 uLamps;                  // how many on a side, how far from the middle, how high over the deck, length of the bridge
uniform vec4 uDeck;                   // where the water starts and ends along it, the height of the deck there, and at its ends
uniform float uDeckEnd;
uniform sampler3D uNoise;
out vec4 oCol;
float n3(vec3 p) { return clamp((texture(uNoise, p).r - 0.5) * 2.4 + 0.5, 0.0, 1.0); }
float hash(vec2 p) { return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453); }
// Courses of blocks: the tone of each, and the joint between them.
vec2 courses(vec2 p, vec2 size) {
    float w = max(fwidth(p.x) + fwidth(p.y), 1e-4), row = floor(p.y / size.y);
    p.x += size.x * (0.5 * mod(row, 2.0) + 0.3 * hash(vec2(row, 3.0)));
    vec2 cell = vec2(floor(p.x / size.x), row), in_ = fract(p / size) * size;
    vec2 edge = min(in_, size - in_);
    float joint = 1.0 - smoothstep(0.015, 0.03 + w, min(edge.x, edge.y));
    return vec2(hash(cell), joint * (1.0 - smoothstep(0.08, 0.3, w)));
}
float deckAt(float along) {
    if (along < uDeck.x) return mix(uDeck.w, uDeck.z, smoothstep(0.0, uDeck.x, along));
    if (along > uDeck.y) return mix(uDeck.z, uDeckEnd, smoothstep(uDeck.y, uLamps.w, along));
    return uDeck.z;
}
// The light of the lamps on this point, whose normal is n, all in the frame of the bridge.
float lampLight(vec3 n) {
    float light = 0.0, along = vPos.x + 0.5 * uLamps.w;
    if (uLamps.x < 2.0) {
        // Lines of light along the edges.
        for (int side = -1; side <= 1; side += 2) {
            vec2 to = vec2(deckAt(along) + 0.35, float(side) * uLamps.y) - vPos.yz;
            float d = length(to);
            light += (0.35 + 0.65 * max(dot(n.yz, to / max(d, 1e-3)), 0.0)) / (1.0 + 1.6 * d * d);
        }
        return light * 0.9;
    }
    float step_ = uLamps.w / (uLamps.x - 1.0), first = floor(along / step_);
    for (int k = -1; k <= 2; ++k) {
        float at = clamp(first + float(k), 0.0, uLamps.x - 1.0);
        if (at != first + float(k)) continue;
        for (int side = -1; side <= 1; side += 2) {
            vec3 to = vec3(at * step_ - 0.5 * uLamps.w, deckAt(at * step_) + uLamps.z, float(side) * uLamps.y) - vPos;
            float d = length(to);
            light += (0.2 + 0.8 * max(dot(n, to / max(d, 1e-3)), 0.0)) / (1.0 + 0.5 * d * d / max(uLamps.z, 1.0)) * (1.0 - smoothstep(12.0, 30.0, d));
        }
    }
    return light;
}
void main() {
    if (uCasting == 1) { oCol = vec4(1.0); return; }
    vec3 n = normalize(uAxes * vNormal), up = uAxes[1];
    float dist = length(vRel);
    if (dot(n, vRel) > 0.0) n = -n;       // thin things are seen from both sides
    int material = int(vLook.x + 0.5);
    // The face it is on, in metres along it.
    vec3 a = abs(vNormal);
    vec2 face = a.y > 0.7 ? vPos.xz : a.z > a.x ? vPos.xy : vPos.zy;
    float grain = n3(vPos * 0.11), fine = n3(vPos * 0.9);
    vec3 albedo;
    float shine = 0.0, rough = 40.0;
    if (material == 0) {
        albedo = mix(vec3(0.15, 0.105, 0.07), vec3(0.27, 0.205, 0.14), 0.6 * vLook.y + 0.4 * n3(vPos * vec3(0.5, 0.5, 2.5)));
    } else if (material == 1) {
        albedo = mix(vec3(0.24, 0.185, 0.125), vec3(0.40, 0.325, 0.235), vLook.y) * (0.75 + 0.5 * n3(vPos * vec3(2.6, 2.6, 0.25)));
    } else if (material == 2) {
        vec2 c = courses(face, vec2(0.95, 0.42));
        albedo = mix(vec3(0.34, 0.315, 0.27), vec3(0.50, 0.465, 0.40), 0.55 * c.x + 0.45 * grain) * (0.82 + 0.3 * fine) * (0.8 + 0.4 * vLook.y);
        albedo *= 1.0 - 0.55 * c.y;
        // Damp and green where the water reaches.
        albedo = mix(albedo, vec3(0.10, 0.115, 0.06), 0.75 * smoothstep(1.5, 0.2, vPos.y + grain));
    } else if (material == 3) {
        vec2 c = courses(vPos.xz, vec2(0.34, 0.24));
        albedo = mix(vec3(0.25, 0.235, 0.21), vec3(0.40, 0.375, 0.33), 0.6 * c.x + 0.4 * grain) * (1.0 - 0.5 * c.y);
        // Worn by the wheels.
        albedo *= 0.88 + 0.2 * smoothstep(0.5, 0.2, abs(abs(vPos.z) - 0.9));
    } else if (material == 4) {
        // Painted steel, rust coming through.
        float rust = smoothstep(0.52, 0.75, grain * 0.7 + fine * 0.4 + (uRuins == 1 ? 0.25 : 0.0));
        albedo = mix(vec3(0.17, 0.235, 0.215), vec3(0.28, 0.135, 0.07), rust);
        if (uLit == 2) albedo = vec3(0.55, 0.57, 0.6);
        shine = 0.35 * (1.0 - rust);
    } else if (material == 5) {
        albedo = vec3(0.43, 0.42, 0.39) * (0.78 + 0.4 * grain) * (0.94 + 0.12 * step(0.06, fract(vPos.y / 1.2)));
        albedo = mix(albedo, vec3(0.13, 0.135, 0.09), 0.7 * smoothstep(1.2, 0.2, vPos.y + grain));
    } else if (material == 6) {
        albedo = vec3(0.12, 0.12, 0.125) * (0.8 + 0.4 * fine);
        // A dashed line down the middle.
        float w = fwidth(vPos.z) + 1e-4;
        albedo = mix(albedo, vec3(0.62, 0.60, 0.52), (1.0 - smoothstep(0.06, 0.06 + w, abs(vPos.z))) * step(fract(vPos.x / 6.0), 0.5) * clamp(0.12 / w, 0.0, 1.0));
    } else if (material == 7) {
        float seam = 1.0 - smoothstep(0.015, 0.03 + fwidth(vPos.x), abs(fract(vPos.x / 8.0) - 0.5) * 8.0 * 0.5);
        albedo = vec3(0.74, 0.76, 0.78) * (0.93 + 0.1 * grain) * (uRuins == 1 ? 0.6 : 1.0) * (1.0 - 0.25 * seam);
        if (a.y > 0.7 && vNormal.y > 0.0 && abs(vPos.z) < 6.0) albedo *= 0.72;
        shine = 0.25;
    } else {
        albedo = vec3(0.8);
    }
    if (uRuins == 1) albedo *= 0.8;
    float fade, sun = sunShadowAt(vRel, fade);
    sun = sun < 0.0 ? 1.0 : mix(sun, 1.0, fade);
    // Under the deck, which keeps the light of the sky off.
    float upward = 0.5 + 0.5 * dot(n, up), open = vNormal.y < -0.5 ? 0.45 : 1.0;
    float grey = dot(uSky, vec3(0.3, 0.5, 0.2)) * uAir;
    vec3 ambient = mix(vec3(grey), uSky * uAir, 0.45) * (0.22 + 0.30 * upward) * open + vec3(0.10, 0.09, 0.08) * grey * (1.0 - upward) + 0.015;
    vec3 col = albedo * (max(dot(n, uSunDir), 0.0) * sun * uSunColor + ambient);
    if (shine > 0.0) {
        vec3 h = normalize(uSunDir - normalize(vRel));
        col += uSunColor * sun * shine * pow(max(dot(n, h), 0.0), rough);
    }
    vec3 lamp = uLit == 2 ? vec3(0.55, 0.85, 1.0) : vec3(1.0, 0.68, 0.36);
    // Under the deck there is none of it.
    if (uRuins == 0 && uNight > 0.0 && vPos.y > deckAt(vPos.x + 0.5 * uLamps.w) - 0.2) col += albedo * lamp * (1.6 * uNight * lampLight(normalize(vNormal)));
    if (material == 8 && uRuins == 0) {
        col = mix(col, lamp * 3.0, 0.15 + 0.85 * uNight);
    }
    float sinDown = max(-dot(vRel, up) / max(dist, 1e-4), 0.0);
    float path = min(dist, uShell / max(sinDown, 0.05)), weight = max(exp(-uAlt * 3.0 / uShell), 0.06);
    col = mix(col, uSky, (1.0 - exp(-path * weight * 0.22 / uShell)) * min(uAir, 1.0));
    oCol = vec4(col, 1.0);
}
)";

}  // namespace

BridgeRenderer::BridgeRenderer() {
    program_ = makeProgram("bridges", kVs, (std::string("#version 450 core\n") + kSunShadowGlsl + kFs).c_str());
    noise_ = makeNoiseTexture3D();
}

BridgeRenderer::~BridgeRenderer() {
    for (auto& [id, m] : meshes_) release(m);
    glDeleteProgram(program_);
    glDeleteTextures(1, &noise_);
}

void BridgeRenderer::release(Mesh& m) {
    glDeleteVertexArrays(1, &m.vao);
    glDeleteBuffers(1, &m.vbo);
}

void BridgeRenderer::setBridges(uint64_t key, const std::vector<Bridge>& all, const std::vector<int>& near, double radiusKm, CivilizationEra era, bool ruins) {
    for (auto it = meshes_.begin(); it != meshes_.end();)
        if (key != key_ || std::find(near.begin(), near.end(), it->first) == near.end()) {
            release(it->second);
            it = meshes_.erase(it);
        } else {
            ++it;
        }
    key_ = key;
    int built = 0;
    for (int id : near) {
        if (meshes_.count(id) || built >= 2) continue;        // no more at once: each takes a millisecond or two
        ++built;
        const Bridge& b = all[size_t(id)];
        const std::vector<BridgeVertex> data = buildBridge(b, era, ruins);
        Mesh m;
        m.frame = b.frame(radiusKm);
        m.bridge = b;
        m.lamps = bridgeLamps(b, era);
        m.vertices = GLsizei(data.size());
        glGenVertexArrays(1, &m.vao);
        glGenBuffers(1, &m.vbo);
        glBindVertexArray(m.vao);
        glBindBuffer(GL_ARRAY_BUFFER, m.vbo);
        glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(data.size() * sizeof(BridgeVertex)), data.data(), GL_STATIC_DRAW);
        const struct { GLuint index; GLint size; size_t at; } parts[3] = {{0, 3, 0}, {1, 3, 3}, {2, 2, 6}};
        for (const auto& p : parts) {
            glEnableVertexAttribArray(p.index);
            glVertexAttribPointer(p.index, p.size, GL_FLOAT, GL_FALSE, sizeof(BridgeVertex), reinterpret_cast<const void*>(p.at * sizeof(float)));
        }
        glBindVertexArray(0);
        meshes_.emplace(id, m);
    }
}

const Bridge::Frame* BridgeRenderer::casting(const SettlementView& view) const {
    const Bridge::Frame* best = nullptr;
    double nearest = kCastWithinKm;
    for (const auto& [id, m] : meshes_) {
        const double km = length(view.centreKm + view.spin.rotate(m.frame.origin));
        if (km < nearest) nearest = km, best = &m.frame;
    }
    return best;
}

void BridgeRenderer::draw(const SettlementView& view) {
    if (meshes_.empty()) return;
    const bool casting = sunShadowState().drawing;
    if (!casting) {
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_GREATER);
        glDepthMask(GL_TRUE);
    }
    glDisable(GL_CULL_FACE);
    glDisable(GL_BLEND);
    glUseProgram(program_);
    setMat4(program_, "uViewProj", view.viewProj);
    setVec3(program_, "uSunDir", view.sunDir);
    glUniform3f(glGetUniformLocation(program_, "uSunColor"), view.sunColor[0], view.sunColor[1], view.sunColor[2]);
    glUniform3f(glGetUniformLocation(program_, "uSky"), view.skyColor[0], view.skyColor[1], view.skyColor[2]);
    setFloat(program_, "uAir", view.atmosphere ? 1.0 : 0.0);
    setFloat(program_, "uAlt", std::max(length(view.centreKm) - view.planetRadiusKm, 0.0));
    setFloat(program_, "uShell", view.planetRadiusKm * 0.014);
    setInt(program_, "uCasting", casting ? 1 : 0);
    setInt(program_, "uRuins", view.ruins ? 1 : 0);
    setInt(program_, "uLit", view.era == CivilizationEra::SciFi ? 2 : 1);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_3D, noise_);
    setInt(program_, "uNoise", 0);
    for (const auto& [id, m] : meshes_) {
        const dvec3 origin = view.centreKm + view.spin.rotate(m.frame.origin);
        const double km = length(origin);
        if (casting && km > kCastWithinKm + 0.3) continue;
        // Beyond this it is a few pixels of the road's own line.
        if (m.bridge.length / 1000.0 / km * view.pixelsPerRadian < 6.0) continue;
        const dvec3 x = view.spin.rotate(m.frame.x), y = view.spin.rotate(m.frame.y), z = view.spin.rotate(m.frame.z);
        const float axes[9] = {float(x.x), float(x.y), float(x.z), float(y.x), float(y.y), float(y.z), float(z.x), float(z.y), float(z.z)};
        glUniformMatrix3fv(glGetUniformLocation(program_, "uAxes"), 1, GL_FALSE, axes);
        setVec3(program_, "uOrigin", origin);
        setFloat(program_, "uNight", 1.0 - smoothstep(-0.10, 0.12, dot(y, view.sunDir)));
        const Bridge& b = m.bridge;
        glUniform4f(glGetUniformLocation(program_, "uLamps"), float(m.lamps.count), float(m.lamps.sideM), float(m.lamps.highM), float(b.length));
        glUniform4f(glGetUniformLocation(program_, "uDeck"), float(b.bankA), float(b.bankB), float(b.deck), float(b.groundA));
        setFloat(program_, "uDeckEnd", b.groundB);
        if (!casting) bindSunShadows(program_, origin, x, y, z);
        glBindVertexArray(m.vao);
        glDrawArrays(GL_TRIANGLES, 0, m.vertices);
    }
    glBindVertexArray(0);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_3D, 0);
    if (!casting) glDisable(GL_DEPTH_TEST);
}

void BridgeRenderer::waterLights(const SettlementView& view, WaterLights& out) const {
    if (view.ruins) return;
    const bool scifi = view.era == CivilizationEra::SciFi;
    const float lamp[3] = {scifi ? 0.55f : 1.0f, scifi ? 0.85f : 0.68f, scifi ? 1.0f : 0.36f};
    for (const auto& [id, m] : meshes_) {
        const dvec3 origin = view.centreKm + view.spin.rotate(m.frame.origin);
        const double km = length(origin);
        if (km > kMirroredWithinKm) continue;
        const dvec3 x = view.spin.rotate(m.frame.x), y = view.spin.rotate(m.frame.y), z = view.spin.rotate(m.frame.z);
        const double night = 1.0 - smoothstep(-0.10, 0.12, dot(y, view.sunDir));
        if (night <= 0.0) continue;
        const Bridge& b = m.bridge;
        auto at = [&](double along, double high, double side) { return origin + (x * (along - 0.5 * b.length) + y * high + z * side) / 1000.0; };
        // What it is built of hides the lamps beyond it from the water under it: its deck, level over the
        // water, the ramps that climb to it from the banks, in two stretches each, and the ribs of an arch.
        WaterBridge pieces;
        pieces.first = int(out.decks.size());
        std::vector<WaterDeck> own;
        const double mid = 0.5 * (b.bankA + b.bankB), half = 0.5 * (b.bankB - b.bankA) + 6.0;
        own.push_back({at(mid, b.deck, 0.0), x * (half / 1000.0), z * (b.halfWidth / 1000.0)});
        auto stretch = [&](double from, double to) {
            const dvec3 p0 = at(from, b.deckAt(from), 0.0), p1 = at(to, b.deckAt(to), 0.0);
            own.push_back({(p0 + p1) * 0.5, (p1 - p0) * 0.5, z * (b.halfWidth / 1000.0)});
            // The fill under a ramp is a wall down to the ground: a lamp on the bank beyond it, lower than
            // the way over its top, is hidden by it too. Its middle plane stands for it.
            const double top = 0.5 * (b.deckAt(from) + b.deckAt(to));
            own.push_back({(at(from, 0.5 * top, 0.0) + at(to, 0.5 * top, 0.0)) * 0.5, x * (0.5 * (to - from) / 1000.0), y * (0.5 * top / 1000.0)});
        };
        stretch(0.0, 0.5 * b.bankA);
        stretch(0.5 * b.bankA, b.bankA - 6.0);
        stretch(b.bankB + 6.0, 0.5 * (b.bankB + b.length));
        stretch(0.5 * (b.bankB + b.length), b.length);
        if (scifi) {
            // Each rib in stretches short enough to follow its curve within its own thickness, as a band as
            // thick as it across its line, in the upright plane it leans in: the lamps on the banks are
            // seen past it low over the water.
            constexpr int kRibStretches = 10;
            for (double side : {-1.0, 1.0})
                for (int k = 0; k < kRibStretches; ++k) {
                    const dvec3 r0 = bridgeArchAt(b, double(k) / kRibStretches, side), r1 = bridgeArchAt(b, double(k + 1) / kRibStretches, side);
                    const dvec3 p0 = at(r0.x + 0.5 * b.length, r0.y, r0.z), p1 = at(r1.x + 0.5 * b.length, r1.y, r1.z);
                    const dvec3 along = (p1 - p0) * 0.5, across = normalize(cross(along, z)) * 0.0009;
                    own.push_back({(p0 + p1) * 0.5, along, across});
                }
        }
        int deck = -1;
        if (out.decks.size() + own.size() <= size_t(kMaxWaterDecks)) {
            deck = pieces.first;
            pieces.count = int(own.size());
            pieces.centreKm = origin;
            pieces.reachKm = (0.5 * b.length + 150.0) / 1000.0;
            out.decks.insert(out.decks.end(), own.begin(), own.end());
            out.bridges.push_back(pieces);
        }
        // As bright as the lamps' glass (the draw above), fading out before the reflections are thinner than a pixel.
        const double bright = 3.0 * night * (1.0 - smoothstep(kMirroredWithinKm * 0.7, kMirroredWithinKm, km));
        auto add = [&](const dvec3& from, const dvec3& to, double scale) {
            WaterLight light;
            light.relKm = from;
            light.toKm = to;
            for (int i = 0; i < 3; ++i) light.rgb[i] = float(lamp[i] * bright * scale);
            light.deck = deck;
            light.decks = deck >= 0 ? int(own.size()) : 0;
            out.lights.push_back(light);
        };
        if (m.lamps.count >= 2) {
            // Only those over the water or near it: the others stand over the banks.
            for (int k = 0; k < m.lamps.count; ++k) {
                const double along = b.length * k / (m.lamps.count - 1);
                if (along < b.bankA - 15.0 || along > b.bankB + 15.0) continue;
                for (double side : {-1.0, 1.0}) {
                    const dvec3 p = at(along, b.deckAt(along) + m.lamps.highM, side * m.lamps.sideM);
                    add(p, p, 1.0);
                }
            }
        } else {
            // The lines of light along its edges, unbroken, where the deck is level over the water: the
            // ramps stand over the banks, and their bends would mirror twice where two lines met.
            for (double side : {-1.0, 1.0})
                add(at(b.bankA - 6.0, b.deck + 0.35, side * m.lamps.sideM), at(b.bankB + 6.0, b.deck + 0.35, side * m.lamps.sideM), 0.8);
        }
    }
}

}  // namespace wx
