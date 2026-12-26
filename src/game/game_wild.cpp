// The rocks, plants and animals of the open ground: kept round the camera, drawn, and the rocks and
// trunks solid for the walker.
#include <cstdio>
#include <stdexcept>

#include "core/frame_trace.h"
#include "game/game.h"
#include "planet/drawn_ground.h"
#include "planet/settlements.h"
#include "render/prop_models.h"
#include "render/shadow_map.h"

namespace wx {

namespace {
constexpr double kWildAltitudeKm = 3.0;   // higher, they are too small to see
constexpr int kWildBudget = 1500;         // places worked out in one frame
constexpr int kWildSettleBudget = 1 << 15; // settle near trees & undergrowth on the first frame
constexpr int kFarTreeBudget = 250;       // places of the far forest worked out in one frame
constexpr int kFarSettleBudget = 1 << 20; // and all of them on the frame the wild is born: the forest is
                                          // complete as soon as the ground under it is shown, rather than
                                          // filling in over the first seconds (once worked out, the rings
                                          // stand still while the eye stays, so this costs nothing after)
constexpr int kFarRefreshFrames = 12;     // the far forest is handed to the GPU again at most this often while it changes
constexpr double kFarWorkedM = 40.0;      // within this of the point the list is fixed on, its changes are handed over as it settles
// The trees of the groves and the large trees give way to the far forest, which stands for them, over
// these distances (metres): within the reach of their tiers (wild_cover.cpp).
constexpr double kGroveHandOver[2] = {340.0, 410.0};
constexpr double kLargeHandOver[2] = {760.0, 880.0};
constexpr double kWalkerReachM = 32.0;    // the animals run from a walker this close
constexpr double kShipReachM = 90.0;      // and from a ship
constexpr double kSwardAltitudeKm = 0.06; // higher, the sward is out of reach
constexpr int kSwardBudget = 6;           // patches of it worked out in one frame
constexpr int kSwardSettleBudget = 256;   // settle all sward patches within reach on the first frame
constexpr double kSwardAnchorM = 60.0;    // the sward is handed over again once the walker is this far from where it was

// What the GPU spends on each part of the wild, for the frame trace (only while it is written): each
// part has a ring of timer queries, read a few frames late so that nothing waits for them.
class WildGpuClock {
public:
    enum Part { kSward, kTrees, kPlants, kAnimals, kShadows, kParts };
    static WildGpuClock& get() {
        static WildGpuClock clock;
        return clock;
    }
    void begin(Part part) {
        if (!trace::FrameTrace::get().on()) return;
        Ring& r = rings_[part];
        if (!r.made) {
            glGenQueries(kDepth, r.queries);
            r.made = true;
        }
        Slot& slot = r.slots[r.next];
        if (slot.pending) {
            GLint ready = 0;
            glGetQueryObjectiv(r.queries[r.next], GL_QUERY_RESULT_AVAILABLE, &ready);
            if (ready) {
                GLuint64 ns = 0;
                glGetQueryObjectui64v(r.queries[r.next], GL_QUERY_RESULT, &ns);
                trace::FrameTrace::get().add(kNames[part], double(ns) * 1e-6);
            }
            slot.pending = false;
        }
        glBeginQuery(GL_TIME_ELAPSED, r.queries[r.next]);
        active_ = part;
    }
    void end() {
        if (active_ < 0) return;
        glEndQuery(GL_TIME_ELAPSED);
        Ring& r = rings_[active_];
        r.slots[r.next].pending = true;
        r.next = (r.next + 1) % kDepth;
        active_ = -1;
    }

private:
    static constexpr int kDepth = 4;
    static constexpr const char* kNames[kParts] = {"gpu-sward", "gpu-trees", "gpu-plants", "gpu-animals", "gpu-wild-shadows"};
    struct Slot {
        bool pending = false;
    };
    struct Ring {
        bool made = false;
        GLuint queries[kDepth] = {};
        Slot slots[kDepth];
        int next = 0;
    };
    Ring rings_[kParts];
    int active_ = -1;
};
}  // namespace

void Game::updateWild() {
    WX_TRACE("wild-update");
    const Terrain* terrain = inSystem_ && nearPlanet_ >= 0 && planets_ ? planets_->terrain(nearPlanet_) : nullptr;
    if (!terrain || !terrain->solid() || altitudeKm_ > kWildAltitudeKm) {
        wild_.reset();
        wildFar_.reset();
        sward_.reset();
        fauna_.reset();
        wildTerrain_ = nullptr;
        wildClock_ = -1;
        return;
    }
    const Planet& p = system_.planets[size_t(nearPlanet_)];
    if (terrain != wildTerrain_) {
        wild_ = std::make_unique<WildCover>(*terrain, p.seed);
        wildFar_ = std::make_unique<WildCover>(*terrain, p.seed, WildCover::Reach::Far);
        wildFrame_.far = false;   // the trees on the GPU are those of another world
        sward_ = std::make_unique<Sward>(*terrain, p.seed);
        wildFrame_.swardRevision = ~0ull;   // the tufts on the GPU are those of another world
        fauna_ = std::make_unique<Fauna>(*terrain, p.seed, p.atmosphere);
        wildTerrain_ = terrain;
        wildClock_ = -1;
    }
    const Quat back = spin(nearPlanet_).conjugate();
    const dvec3 camera = back.rotate(sysKm_ + cameraOffsetKm_ - p.posKm);
    wild_->update(normalize(camera), wildClock_ < 0 ? kWildSettleBudget : kWildBudget);
    // The first list of the far forest is worked out whole on the frame the wild is born, so that the
    // forest stands complete from the first frame the ground is shown (the clock is still unset then).
    if (wildClock_ < 0) wildFar_->update(normalize(camera), kFarSettleBudget);
    wildFar_->update(normalize(camera), kFarTreeBudget);
    if (altitudeKm_ < kSwardAltitudeKm) sward_->update(normalize(camera), wildClock_ < 0 ? kSwardSettleBudget : kSwardBudget);

    // What frightens the animals: the walker, the parked ship, the ship in flight (the more, the lower
    // it goes).
    std::vector<FaunaThreat> threats;
    if (onFoot_) threats.push_back({back.rotate(sysKm_ - p.posKm), kWalkerReachM});
    else threats.push_back({back.rotate(sysKm_ - p.posKm), kShipReachM * (1.0 + 0.5 * smoothstep(0.3, 0.02, altitudeKm_))});
    if (onFoot_ && parked_.valid && parked_.planet == nearPlanet_) threats.push_back({back.rotate(parked_.posKm - p.posKm), kShipReachM * 0.4});
    const double dt = wildClock_ < 0 ? 0.0 : std::clamp(time_ - wildClock_, 0.0, 0.25);
    wildClock_ = time_;
    fauna_->update(camera, time_, dt, threats);
}

bool Game::insideClaimedParcel(const dvec3& bodyPosKm, double bufferM) const {
    if (!wildTerrain_ || builder_.parcels().empty()) return false;
    const double radKm = wildTerrain_->radiusKm();
    for (const ActiveParcel& ap : builder_.parcels()) {
        const dvec3 anchorKm = ap.record.anchorDir * (radKm + ap.record.anchorHeightKm);
        const double clearM = double(ap.record.radiusM) + bufferM;
        if (length(bodyPosKm - anchorKm) * 1000.0 <= clearM) return true;
    }
    return false;
}

void Game::prepareWild(const dvec3& camKm, const Mat4& viewProj) {
    WX_TRACE("wild-prepare");
    WildFrame& f = wildFrame_;
    f.ready = false;
    f.things.clear();
    f.plants.clear();
    f.animals.clear();
    f.sward = false;
    if (!wild_ || !wildTerrain_ || nearPlanet_ < 0) return;
    const Planet& p = system_.planets[size_t(nearPlanet_)];
    const Quat turned = spin(nearPlanet_);
    const dvec3 dir = normalize(turned.conjugate().rotate(camKm - p.posKm));
    const dvec3 groundKm = dir * (wildTerrain_->radiusKm() + wildTerrain_->surfaceHeight(dir));
    SiteView v = wildView(nearPlanet_, groundKm, camKm, viewProj);
    // The open country is veiled as the terrain round it is (as a settlement's is), so that the far
    // forest and the flocks keep the colours of the hills and the sky they stand against.
    const float countryHazeKm = float(p.radiusKm * 0.014 * 0.12);
    v.hazeKm = countryHazeKm;
    if (!wildLife_) wildLife_ = std::make_unique<WildLifeRenderer>();
    const FloraLook look = floraLook(p.seed, p.type);
    if (wildLook_ != wildTerrain_) {
        wildLife_->setLook(look, p.seed, p.type);
        wildLook_ = wildTerrain_;
    }
    // The leaves of the trees read from files take the world's own shade of green, or its strange colour.
    static const float kGreen[3] = {0.20f, 0.36f, 0.10f};
    float ratio[3], mean = 0;
    for (int i = 0; i < 3; ++i) mean += (ratio[i] = look.leaf[i] / kGreen[i]) / 3.0f;
    for (int i = 0; i < 3; ++i) {
        const float tint = std::clamp(ratio[i] / std::max(mean, 0.05f), 0.45f, 1.8f);
        v.foliage[i] = look.alien > 0 ? tint : 0.5f + 0.5f * tint;   // a usual world only shades its greens
    }
    auto inView = [&](const dvec3& posKm) {
        const dvec3 rel = turned.rotate(posKm - groundKm) * 1000.0;
        return dvec3(dot(rel, v.east), dot(rel, v.up), dot(rel, v.north));
    };
    std::vector<WildProp>& things = f.things;
    std::vector<WildPlant>& plants = f.plants;
    // How much of a tree is shown as it hands over to the far forest: the trees of the groves and the
    // large ones fade out by a dither, the far forest's fade in, each by the share of the trees it
    // stands for.
    auto handOver = [&](const dvec3& atM, const double range[2]) { return smoothstep(range[0], range[1], length(atM - v.cameraM)); };
    auto prop = [&](const WildThing& t) {
        WildProp w;
        w.kind = t.kind == WildKind::Rock ? int(PropKind::Rock) : t.kind == WildKind::Tree ? int(PropKind::Tree) : int(PropKind::Shrub);
        w.arid = t.species == Species::AridTree || t.species == Species::AridShrub || (t.arid && t.kind == WildKind::Shrub);
        w.atM = inView(t.posKm);
        w.heading = t.heading;
        w.sizeM = t.sizeM;
        w.seed = t.seed;
        return w;
    };
    auto plant = [&](const WildThing& t) {
        WildPlant w;
        w.species = t.species;
        w.atM = inView(t.posKm);
        w.heading = t.heading;
        w.sizeM = t.sizeM;
        w.seed = t.seed;
        return w;
    };
    wild_->visit([&](const WildThing& t) {
        if (t.kind != WildKind::Cover && insideClaimedParcel(t.posKm)) return;
        if (t.kind == WildKind::Rock || speciesFromFiles(t.species)) {
            WildProp w = prop(t);
            if (t.kind == WildKind::Tree && (t.tier == 1 || t.tier == 3)) {
                w.shown = float(1.0 - handOver(w.atM, t.tier == 3 ? kGroveHandOver : kLargeHandOver));
                if (w.shown <= 0.0f) return;
            }
            things.push_back(w);
        } else {
            // Where the sward grows, keep tree-base grass tussocks (tier 1/3) and blend sparse taller
            // meadow tussocks smoothly through the 20-80 m transition so the sward never ends on a line.
            WildPlant w = plant(t);
            if (t.species == Species::Grass && sward_ && sward_->grows() && t.tier == 2) {
                const double distM = length(w.atM - v.cameraM);
                const double maxM = 64.0 + 18.0 * t.seed;
                if (distM > maxM) return;
                const double keepChance = lerp(0.24, 0.80, smoothstep(14.0, 32.0, distM));
                if (t.seed > keepChance) return;
                const double scale = lerp(0.80, 1.24, smoothstep(14.0, 32.0, distM)) * smoothstep(maxM, maxM * 0.58, distM);
                w.sizeM *= float(scale);
                if (w.sizeM < 0.08f) return;
            }
            if (t.kind == WildKind::Tree && (t.tier == 1 || t.tier == 3)) {
                w.shown = float(1.0 - handOver(w.atM, t.tier == 3 ? kGroveHandOver : kLargeHandOver));
                if (w.shown <= 0.0f) return;
            }
            plants.push_back(w);
        }
    });
    f.view = v;
    keepFarForest(groundKm, camKm, viewProj);
    if (sward_ && sward_->grows() && altitudeKm_ < kSwardAltitudeKm) {
        // The tufts in the metres of a point of the ground near the walker, handed to the GPU again only
        // when the patches change or he has gone some way from it.
        if (sward_->revision() != f.swardRevision || length(groundKm - f.swardAnchorKm) * 1000.0 > kSwardAnchorM) {
            f.swardAnchorKm = groundKm;
            f.swardRevision = sward_->revision();
            const dvec3 up = normalize(groundKm), east = normalize(cross(std::fabs(up.y) < 0.9 ? dvec3(0, 1, 0) : dvec3(1, 0, 0), up)), north = cross(up, east);
            std::vector<WildTuft> tufts;
            std::vector<WildSwardPatch> patches;
            tufts.reserve(sward_->tufts());
            sward_->visitPatches([&](const dvec3&, const std::vector<SwardTuft>& list) {
                if (list.empty()) return;
                WildSwardPatch patch;
                patch.first = int(tufts.size());
                patch.count = int(list.size());
                dvec3 lo(1e30, 1e30, 1e30), hi(-1e30, -1e30, -1e30);
                for (const SwardTuft& t : list) {
                    const dvec3 rel = (t.posKm - groundKm) * 1000.0;
                    const dvec3 m(dot(rel, east), dot(rel, up), dot(rel, north));
                    lo = dvec3(std::min(lo.x, m.x), std::min(lo.y, m.y), std::min(lo.z, m.z));
                    hi = dvec3(std::max(hi.x, m.x), std::max(hi.y, m.y), std::max(hi.z, m.z));
                    WildTuft w;
                    w.atM[0] = float(m.x);
                    w.atM[1] = float(m.y);
                    w.atM[2] = float(m.z);
                    w.heading = t.heading;
                    w.heightM = t.heightM;
                    w.seed = t.seed;
                    w.normalX = float(dot(t.normal, east));
                    w.normalZ = float(dot(t.normal, north));
                    w.dry = t.dry;
                    tufts.push_back(w);
                }
                patch.middleM = (lo + hi) * 0.5;
                patch.radiusM = length(hi - lo) * 0.5 + 0.6;   // and the height of the blades
                patches.push_back(patch);
            });
            wildLife_->setSward(tufts, std::move(patches));
        }
        f.swardView = wildView(nearPlanet_, f.swardAnchorKm, camKm, viewProj);
        f.swardView.hazeKm = countryHazeKm;
        f.sward = true;
    }
    f.ready = true;
    if (!fauna_) return;
    std::vector<WildAnimal>& animals = f.animals;
    animals.reserve(fauna_->animals().size());
    for (const Animal& a : fauna_->animals()) {
        WildAnimal w;
        w.kind = a.kind;
        w.atM = inView(a.posKm);
        const dvec3 forward = turned.rotate(a.forward);
        w.heading = float(std::atan2(dot(forward, v.east), dot(forward, v.north)));
        w.sizeM = a.sizeM;
        w.seed = a.seed;
        w.gait = a.gait;
        w.pace = a.pace;
        w.graze = a.graze;
        w.alarm = a.alarm;
        w.belowM = a.belowM;
        w.pitch = a.pitch;
        w.shown = a.shown;
        // Its own motion since the last frame, for the temporal antialiasing; none for a jump (a group
        // just made, or put in its place).
        const dvec3 moved = turned.rotate(a.movedKm) * 1000.0;
        if (length(moved) < 30.0) w.movedM = {dot(moved, v.east), dot(moved, v.up), dot(moved, v.north)};
        animals.push_back(w);
    }
}

// The far forest: thousands of trees round the eye, too many to go through every frame. They are handed
// to the GPU in the metres of a point of the ground under the eye, and only again once the eye has gone
// some way from that point, or while it stays near it and the cover is still being worked out round the
// eye (every few frames at most, as it settles); the GPU shows each as much as its distance to the eye
// asks for. Once the eye has gone some way from the point, what is still to be worked out lies at the
// faded edge of the reach, out of sight, and the list waits for the eye.
void Game::keepFarForest(const dvec3& groundKm, const dvec3& camKm, const Mat4& viewProj) {
    WildFrame& f = wildFrame_;
    if (!wildFar_ || !wildLife_ || !siteRenderer_) {
        f.far = false;
        return;
    }
    const void* renderers = siteRenderer_.get();
    ++f.farAge;
    const double fromAnchor = length(groundKm - f.farAnchorKm) * 1000.0;
    const bool moved = fromAnchor > kWildFarAnchorM;
    const bool changed = wildFar_->revision() != f.farRevision && f.farAge >= kFarRefreshFrames && fromAnchor < kFarWorkedM;
    const bool parcelsChanged = builder_.parcels().size() != f.farParcelCount;
    const bool reborn = !f.far || moved || f.farRenderers != renderers || parcelsChanged;
    if (reborn || changed) {
        WX_TRACE("wild-far-forest");
        f.far = true;
        // A refresh while the cover settles gathers again in the metres of the point the list is already
        // fixed on, so that the eye's way from it goes on counting; the list is fixed afresh once the eye
        // has gone some way from that point.
        const dvec3 fixedKm = reborn ? groundKm : f.farAnchorKm;
        f.farAnchorKm = fixedKm;
        f.farRevision = wildFar_->revision();
        f.farAge = 0;
        f.farRenderers = renderers;
        f.farParcelCount = builder_.parcels().size();
        const Quat turned = spin(nearPlanet_);
        const SiteView anchor = wildView(nearPlanet_, fixedKm, camKm, viewProj);
        std::vector<WildFarProp> trees;
        std::vector<WildFarPlant> plants;
        {
            WX_TRACE("wild-far-gather");
            wildFar_->visit([&](const WildThing& t) {
                if (insideClaimedParcel(t.posKm)) return;
                const dvec3 rel = turned.rotate(t.posKm - fixedKm) * 1000.0;
                const dvec3 atM(dot(rel, anchor.east), dot(rel, anchor.up), dot(rel, anchor.north));
                if (speciesFromFiles(t.species)) {
                    WildFarProp w;
                    w.prop.kind = int(PropKind::Tree);
                    w.prop.arid = t.species == Species::AridTree;
                    w.prop.atM = atM;
                    w.prop.heading = t.heading;
                    w.prop.sizeM = t.sizeM;
                    w.prop.seed = t.seed;
                    w.prop.shown = t.groveShare;
                    std::copy(std::begin(t.drawnM), std::end(t.drawnM), w.drawnM);
                    trees.push_back(w);
                } else {
                    WildFarPlant w;
                    w.plant.species = t.species;
                    w.plant.atM = atM;
                    w.plant.heading = t.heading;
                    w.plant.sizeM = t.sizeM;
                    w.plant.seed = t.seed;
                    w.plant.shown = t.groveShare;
                    std::copy(std::begin(t.drawnM), std::end(t.drawnM), w.drawnM);
                    plants.push_back(w);
                }
            });
        }
        {
            WX_TRACE("wild-far-hand");
            siteRenderer_->setWildFar(trees);
            wildLife_->setFarPlants(plants);
        }
        // Where it takes over from the trees of the groves and the large trees (by the share of each it
        // stands for), and towards the edge of its reach it fades away into the forest's colour on the ground.
        const double reach = wildTier(kFarTreeTier).rangeM;
        f.farReach.grove[0] = float(kGroveHandOver[0]);
        f.farReach.grove[1] = float(kGroveHandOver[1]);
        f.farReach.large[0] = float(kLargeHandOver[0]);
        f.farReach.large[1] = float(kLargeHandOver[1]);
        f.farReach.edge[0] = float(0.75 * reach);
        f.farReach.edge[1] = float(0.97 * reach);
        f.farReach.coarsestKm = float(DrawnGround(*wildTerrain_).coarsestKm(normalize(fixedKm)));
    }
    f.farView = wildView(nearPlanet_, f.farAnchorKm, camKm, viewProj);
    f.farView.hazeKm = f.view.hazeKm;
    f.farView.steady = f.view.steady;
    std::copy_n(f.view.foliage, 3, f.farView.foliage);
}

bool Game::wildCastsShadows() const {
    // On foot or low over the ground, by day.
    return wildFrame_.ready && altitudeKm_ < 0.4 && dot(wildFrame_.view.up, wildFrame_.view.sunDir) > 0.02;
}

void Game::drawWildShadows(const Mat4& caster) {
    WX_TRACE("wild-shadows");
    if (!wildCastsShadows() || !wildLife_) return;
    const WildFrame& f = wildFrame_;
    // What stands within the reach of the maps, and is large enough for its shadow to show: the trees and
    // the larger shrubs and rocks, the coded plants that stand up (no ground cover), the animals near by.
    const double reachM = std::min(sunShadowState().reachKm[kSunCascades - 1] * 1000.0, kWildShadowM);
    const dvec3 eye = f.view.cameraM;
    auto within = [&](const dvec3& atM, double extraM) { return length(atM - eye) < reachM + extraM; };
    std::vector<WildProp> things;
    for (const WildProp& t : f.things)
        if (t.sizeM > 0.9 && within(t.atM, t.sizeM)) things.push_back(t);
    std::vector<WildPlant> plants;
    for (const WildPlant& t : f.plants)
        if (t.sizeM > 1.2f && within(t.atM, t.sizeM)) plants.push_back(t);
    std::vector<WildAnimal> animals;
    for (const WildAnimal& a : f.animals)
        if (a.kind != Creature::Fish && length(a.atM - eye) < std::min(reachM, 160.0)) animals.push_back(a);
    SiteView v = f.view;
    v.viewProj = caster;
    WildGpuClock& clock = WildGpuClock::get();
    clock.begin(WildGpuClock::kShadows);
    siteRenderer_->drawWild(v, things);
    wildLife_->drawPlants(v, plants);
    wildLife_->drawAnimals(v, animals);
    clock.end();
}

void Game::drawWild() {
    WX_TRACE("wild-draw");
    const WildFrame& f = wildFrame_;
    if (!f.ready || !wildLife_) return;
    // The sward first, over the ground alone, whose colour it takes from the picture.
    WildGpuClock& clock = WildGpuClock::get();
    clock.begin(WildGpuClock::kSward);
    if (f.sward) wildLife_->drawSward(f.swardView);
    clock.end();
    clock.begin(WildGpuClock::kTrees);
    siteRenderer_->drawWild(f.view, f.things);
    if (f.far) {
        SiteView far = f.farView;
        far.steady = f.view.steady;   // set after prepareWild
        siteRenderer_->drawWildFar(far, f.farReach);
    }
    clock.end();
    clock.begin(WildGpuClock::kPlants);
    wildLife_->drawPlants(f.view, f.plants);
    if (f.far) wildLife_->drawFarPlants(f.farView, f.farReach);
    clock.end();
    clock.begin(WildGpuClock::kAnimals);
    wildLife_->drawAnimals(f.view, f.animals);
    clock.end();
}

// The `wild-KIND` scenes: on foot in the open country of a world of the kind asked with --planet
// (terran unless said), at the nearest place to its landing place that has what the scene shows. The
// `alien` and `night` scenes look for a world that grows strange species (that glow, for `night`).
void Game::placeWildScene(const std::string& kind) {
    static const char* const kKinds[] = {"forest", "mountain", "meadow", "desert", "coast", "alien", "night", "herd", "birds", "fish"};
    if (std::find(std::begin(kKinds), std::end(kKinds), kind) == std::end(kKinds))
        throw std::runtime_error("unknown wild scene '" + kind + "' (expected wild-forest, -mountain, -meadow, -desert, -coast, -alien, -night, -herd, -birds or -fish)");
    if (opt_.planetType.empty()) opt_.planetType = kind == "desert" ? "desert" : "terran";
    static const char* const names[] = {"lava", "barren", "desert", "terran", "ocean", "ice"};
    const bool strange = kind == "alien" || kind == "night";
    // The world: the first of that kind near the starting point (with strange plants, if asked).
    StarHit hit{};
    int planetIndex = -1;
    const CellKey centre = Galaxy::cellAt(1, startPosition());
    for (int ring = 0; ring <= 8 && planetIndex < 0; ++ring)
        for (int dx = -ring; dx <= ring && planetIndex < 0; ++dx)
            for (int dz = -ring; dz <= ring && planetIndex < 0; ++dz) {
                if (std::max(std::abs(dx), std::abs(dz)) != ring) continue;
                const CellKey key{1, centre.x + dx, centre.y, centre.z + dz};
                const std::vector<Star> cell = galaxy_->generateCell(key);
                for (uint32_t i = 0; i < cell.size() && planetIndex < 0; ++i) {
                    const StarSystem sys = generateSystem(*galaxy_, {key, i}, cell[i]);
                    for (const Planet& p : sys.planets) {
                        if (int(p.type) >= 6 || opt_.planetType != names[int(p.type)] || !p.atmosphere) continue;
                        const FloraLook look = floraLook(p.seed, p.type);
                        if (strange && (look.alien <= 0 || (kind == "night" && !look.glows))) continue;
                        hit = {{key, i}, cell[i], sys.starPos, 0.0, 0.0};
                        planetIndex = p.index;
                        break;
                    }
                }
            }
    if (planetIndex < 0) throw std::runtime_error("no world of that kind near the starting point for this seed");
    enterSystem(hit);
    nearPlanet_ = planetIndex;
    const Planet& p = system_.planets[size_t(planetIndex)];
    const Terrain& land = *planets_->terrain(planetIndex);
    const Quat turned = spin(planetIndex);
    const dvec3 from = turned.conjugate().rotate(landingDirection(planetIndex));
    dvec3 east, north;
    settlementAxes(from, east, north);
    auto beside = [&](const dvec3& dir, const dvec3& way, double metres) { return normalize(dir + way * (metres / (p.radiusKm * 1000.0))); };
    auto at = [&](const dvec3& d, double aboveKm) { return p.posKm + turned.rotate(d * (p.radiusKm + land.surfaceHeight(d) + aboveKm)); };
    const bool group = kind == "herd" || kind == "birds" || kind == "fish";
    int checks = 0;
    for (int i = 0; i < 300000; ++i) {
        // A spiral outwards from the landing place, a point for about every 2.5 square kilometres.
        const double r = (group ? 2.0 : 0.9) * std::sqrt(double(i)), a = double(i) * 2.399963229728653;
        if (r > 0.9 * p.radiusKm && kind != "coast") break;
        dvec3 dir = normalize(from + (east * std::cos(a) + north * std::sin(a)) * (r / p.radiusKm));
        if (kind == "coast") {
            // Warm shores are rare near any one place: the whole world is searched, from its equator.
            const double y = (double(i % 2 ? i : -i) / 300000.0) * 0.45, ring = std::sqrt(1.0 - y * y);
            dir = dvec3(ring * std::cos(a), y, ring * std::sin(a));
        }
        if (land.settlements().under(dir) || land.settlements().groundAt(dir) != SettlementGround::Wild) continue;
        if (land.hasSite() && length(dir - land.siteDir()) * p.radiusKm < 3.0) continue;
        if (length(dir - land.vista().dir) * p.radiusKm < 0.3) continue;   // the landing place is kept clear
        double h, water;
        const Terrain::Cover c = land.cover(dir, kMaxOctaves, h, water);
        if (h < water + 0.004) continue;
        const double lat = std::fabs(dir.y);
        bool good = false;
        if (kind == "forest") good = c.forest > 0.45 && c.dry < 0.5 && c.bare < 0.3 && h < 1.5;
        else if (kind == "mountain") good = h > 0.9 && h < 2.4 && c.forest > 0.15 && c.bare < 0.5 && c.dry < 0.6;
        else if (kind == "meadow" || kind == "herd") good = c.forest < 0.25 && c.dry < 0.4 && c.bare < 0.1;
        else if (kind == "desert") good = c.bare < 0.4 && c.dry > 0.3 && c.dry < 0.9;
        else if (kind == "coast") good = water <= 0.001 && h < water + 0.02 && lat < 0.45 && land.hasSea();
        else if (kind == "birds" || kind == "fish") good = true;
        else good = c.bare < 0.3 && c.forest > 0.3;   // alien, night: among its woods
        if (!good) continue;
        // Level ground, looking the way it falls away, where the view is open.
        dvec3 face = north, stand = dir;
        if (!group) {
            double low = 1e9, high = -1e9;
            for (int k = 0; k < 8; ++k) {
                const dvec3 way = east * std::cos(k * kPi / 4) + north * std::sin(k * kPi / 4);
                const double hk = land.surfaceHeight(beside(dir, way, 25.0));
                if (hk < low) low = hk, face = way;
                high = std::max(high, hk);
            }
            if ((high - low) * 1000.0 > (kind == "coast" ? 14.0 : 9.0)) continue;
        }
        // Enough of the plants the scene shows round the place.
        int census[kSpeciesCount] = {};
        if (!group && kind != "meadow") {
            if (++checks > 400) break;
            WildCover cover(land, p.seed);
            while (!cover.update(dir, 1 << 20)) {}
            std::vector<const WildThing*> close;
            cover.near(dir * (p.radiusKm + h), 140.0, close);
            for (const WildThing* t : close) ++census[int(t->species)];
            auto count = [&](std::initializer_list<Species> list) {
                int n = 0;
                for (Species sp : list) n += census[int(sp)];
                return n;
            };
            const int shown = kind == "forest" ? count({Species::Broadleaf, Species::Conifer}) / 4
                              : kind == "mountain" ? count({Species::Conifer})
                              : kind == "desert" ? count({Species::Cactus, Species::Succulent, Species::AridTree, Species::Palm})
                              : kind == "coast" ? count({Species::Palm}) * 2
                              : count({Species::Lantern, Species::Spire, Species::Parasol, Species::Tendril, Species::Glowcap}) / 2;
            if (shown < 8) continue;
            if (kind == "desert" && count({Species::DryGrass, Species::Succulent, Species::AridShrub}) < 40) continue;   // open scrub, not bare ground
        }
        double pitch = -0.04;
        if (kind == "coast") {
            // Facing the sea, a few steps from it.
            bool found = false;
            for (int k = 0; k < 16 && !found; ++k) {
                const dvec3 way = east * std::cos(k * kPi / 8) + north * std::sin(k * kPi / 8);
                for (double m = 10; m <= 60 && !found; m += 10)
                    if (land.waterDepth(beside(dir, way, m)) > 0) found = true, face = way;
            }
            if (!found) continue;
        }
        if (group) {
            // A group of the kind asked within reach: stand some way from it, facing it.
            Fauna fauna(land, p.seed, p.atmosphere);
            fauna.update(dir * (p.radiusKm + h), 0.0, 0.0, {}, 100000);
            const Animal* best = nullptr;
            for (const Animal& an : fauna.animals()) {
                const bool fits = kind == "herd" ? an.kind == Creature::Grazer || an.kind == Creature::Strider || an.kind == Creature::Crawler
                                                 : kind == "birds" ? an.kind == Creature::Bird || an.kind == Creature::Floater : an.kind == Creature::Fish;
                if (fits && (!best || length(an.posKm - dir * p.radiusKm) < length(best->posKm - dir * p.radiusKm))) best = &an;
            }
            if (!best) continue;
            // The middle of its group.
            dvec3 middle;
            int members = 0;
            for (const Animal& an : fauna.animals())
                if (an.kind == best->kind && length(an.posKm - best->posKm) * 1000.0 < 250.0) middle += an.posKm, ++members;
            const dvec3 there = normalize(middle / double(members));
            dvec3 e, n;
            settlementAxes(there, e, n);
            bool placed = false;
            for (int k = 0; k < 16 && !placed; ++k) {
                const dvec3 way = e * std::cos(k * kPi / 8) + n * std::sin(k * kPi / 8);
                const double away = kind == "herd" ? 55.0 : kind == "birds" ? 170.0 : 16.0;
                const dvec3 spot = beside(there, way, away);
                double sh, sw;
                sh = land.rawHeight(spot, kMaxOctaves, sw);
                if (sh < sw + 0.002 || land.settlements().under(spot)) continue;
                stand = spot;
                face = -way;
                placed = true;
            }
            if (!placed) continue;
            pitch = kind == "birds" ? 0.0 : kind == "fish" ? -0.5 : -0.06;
            if (kind == "birds") {
                // Looking up at the flock, over the ground between.
                const double aloftM = (length(middle / double(members)) - p.radiusKm - land.surfaceHeight(stand)) * 1000.0 - kEyeM;
                const double acrossM = length(there - stand) * p.radiusKm * 1000.0;
                pitch = std::clamp(std::atan2(aloftM, std::max(acrossM, 1.0)) * 0.85, 0.0, 0.7);
            }
        }
        const dvec3 vertical = turned.rotate(stand);
        sysKm_ = at(stand, kEyeM / 1000.0);
        const dvec3 ahead = turned.rotate(face);
        footHeading_ = normalize(ahead - vertical * dot(ahead, vertical));
        footHeading_ = normalize(Quat::axisAngle(vertical, opt_.lookYaw * kPi / 180.0).rotate(footHeading_));
        footPitch_ = pitch + opt_.lookPitch * kPi / 180.0;
        // The ship waits far behind, where it frightens nothing.
        const dvec3 behind = beside(stand, -face, 400.0);
        parked_ = {true, frame_.cell, system_.id, planetIndex, at(behind, kEyeHeightKm), quatLookAt(footHeading_, vertical)};
        rampDown_ = 1.0;
        onFoot_ = true;
        altitudeKm_ = kEyeM / 1000.0;
        gal_ = system_.starPos + sysKm_ / kLyKm;
        syncCurrentPlanetState();
        std::printf("wild-%s: on %s (%s plants), %.0f km from the landing place, %.0f m up;", kind.c_str(), p.name.c_str(),
                    floraLook(p.seed, p.type).alien > 0 ? "strange" : "usual", r, land.surfaceHeight(stand) * 1000.0);
        for (int sp = 1; sp < kSpeciesCount; ++sp)
            if (census[sp]) std::printf(" %s %d", speciesName(Species(sp)), census[sp]);
        std::printf("\n");
        return;
    }
    throw std::runtime_error("no place for the wild scene '" + kind + "' near the landing place of this world");
}

}  // namespace wx
