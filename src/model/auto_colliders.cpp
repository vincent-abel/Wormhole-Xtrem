// The solid boxes of a model that brings none of its own (model_catalog.h: autoColliders).
//
// Most buildings stand on the ground and nobody goes under them: eight bands of their height, each a box
// from the ground up round what is in it, are enough. Some are open below: a bridge between two towers,
// an arch, a deep canopy. To find out, the model is laid in a grid of small cells and the air is followed
// from outside, wherever a person has room; where it ends up under something, the bands are divided so that
// the way stays open, and what hangs over it gets boxes with a bottom.
#include <algorithm>
#include <cmath>
#include <cstdint>

#include "model/model_catalog.h"

namespace wx::model {

namespace {

constexpr int kBands = 8;
constexpr float kHeadroomM = 2.2f;    // what is lower than that is not a way through
constexpr float kPassageM = 1.5f;     // nor what is narrower
constexpr float kDeepM = 2.0f;        // a roof that reaches less far out than that is a ledge: solid below, as a wall
constexpr float kFloorM = 0.5f;       // what a walker steps onto
constexpr int kMaxPieces = 8;         // boxes of one kind in a band

enum class Matter : uint8_t { None, Glass, Solid };

Matter matterOf(const ModelPrim& p, const std::vector<ModelMaterial>& materials) {
    if (p.material < 0) return Matter::Solid;
    const ModelMaterial& m = materials[size_t(p.material)];
    if (m.alpha == AlphaMode::Blend) return Matter::Glass;
    const bool lightOnly = (m.emissive[0] + m.emissive[1] + m.emissive[2]) > 0.0f && (m.baseColor[0] + m.baseColor[1] + m.baseColor[2]) < 0.05f;
    return lightOnly ? Matter::None : Matter::Solid;
}

template <typename Fn>
void forTriangles(const Model& m, const std::vector<ModelMaterial>& materials, bool glassToo, Fn&& fn) {
    for (const ModelPart& part : m.parts) {
        if (part.lod != 0) continue;
        for (int pi : part.prims) {
            const ModelPrim& p = m.prims[size_t(pi)];
            const Matter matter = matterOf(p, materials);
            if (matter == Matter::None || (matter == Matter::Glass && !glassToo)) continue;
            for (size_t t = 0; t + 2 < p.idx.size(); t += 3) fn(&p.pos[size_t(p.idx[t]) * 3], &p.pos[size_t(p.idx[t + 1]) * 3], &p.pos[size_t(p.idx[t + 2]) * 3]);
        }
    }
}

// Every band a box round what is in it, from the ground up.
std::vector<Box> plainBands(const Model& m, const std::vector<ModelMaterial>& materials) {
    const float lo = m.lo[1], hi = m.hi[1], band = (hi - lo) / kBands;
    float bx0[kBands], bx1[kBands], bz0[kBands], bz1[kBands];
    bool any[kBands] = {};
    forTriangles(m, materials, false, [&](const float* a, const float* b, const float* c) {
        const float x0 = std::min({a[0], b[0], c[0]}), x1 = std::max({a[0], b[0], c[0]});
        const float y0 = std::min({a[1], b[1], c[1]}), y1 = std::max({a[1], b[1], c[1]});
        const float z0 = std::min({a[2], b[2], c[2]}), z1 = std::max({a[2], b[2], c[2]});
        const int b0 = std::clamp(int((y0 - lo) / band), 0, kBands - 1);
        const int b1 = std::clamp(int((y1 - lo) / band), 0, kBands - 1);
        for (int k = b0; k <= b1; ++k) {
            bx0[k] = any[k] ? std::min(bx0[k], x0) : x0;
            bx1[k] = any[k] ? std::max(bx1[k], x1) : x1;
            bz0[k] = any[k] ? std::min(bz0[k], z0) : z0;
            bz1[k] = any[k] ? std::max(bz1[k], z1) : z1;
            any[k] = true;
        }
    });
    std::vector<Box> out;
    for (int b = 0; b < kBands; ++b) {
        if (!any[b]) continue;
        const float x0 = std::max(bx0[b] - 0.1f, m.lo[0]), x1 = std::min(bx1[b] + 0.1f, m.hi[0]);
        const float z0 = std::max(bz0[b] - 0.1f, m.lo[2]), z1 = std::min(bz1[b] + 0.1f, m.hi[2]);
        Box box;
        box.cx = 0.5f * (x0 + x1);
        box.cz = 0.5f * (z0 + z1);
        box.halfW = 0.5f * (x1 - x0);
        box.halfD = 0.5f * (z1 - z0);
        box.bottom = lo;
        box.top = b == kBands - 1 ? hi : lo + band * float(b + 1);
        out.push_back(box);
    }
    return out;
}

struct Point {
    float x, y, z;
};
// A triangle, or what is left of it once cut four times: each cut adds one corner at most.
struct Piece {
    Point p[8];
    int n = 0;
    float least(float Point::* axis) const {
        float v = p[0].*axis;
        for (int i = 1; i < n; ++i) v = std::min(v, p[i].*axis);
        return v;
    }
    float most(float Point::* axis) const {
        float v = p[0].*axis;
        for (int i = 1; i < n; ++i) v = std::max(v, p[i].*axis);
        return v;
    }
};
// The part of it on one side of a plane across an axis.
Piece cut(const Piece& in, float Point::* axis, float at, bool above) {
    Piece out;
    auto inside = [&](const Point& p) { return above ? p.*axis - at : at - p.*axis; };
    for (int i = 0; i < in.n; ++i) {
        const Point &a = in.p[i], &b = in.p[i + 1 < in.n ? i + 1 : 0];
        const float da = inside(a), db = inside(b);
        if (da >= 0 && out.n < 8) out.p[out.n++] = a;
        if ((da >= 0) != (db >= 0) && out.n < 8) {
            const float t = da / (da - db);
            out.p[out.n++] = {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t};
        }
    }
    return out;
}

// The model in small cells, with a margin of free ones round it and above it.
class Grid {
public:
    explicit Grid(const Model& m) : m_(m) {
        const float w = m.hi[0] - m.lo[0], d = m.hi[2] - m.lo[2], h = m.hi[1] - m.lo[1];
        cell = std::max(std::max(w, d) / 160.0f, 0.25f);
        layer = std::max(h / 128.0f, 0.25f);
        room = std::max(0, int(std::ceil((kPassageM / cell - 1.0f) * 0.5f)));
        deep = std::max(0, int(std::ceil((kDeepM / cell - 1.0f) * 0.5f)));
        head = std::max(1, int(std::ceil(kHeadroomM / layer)));
        margin = 2 * room + 2;
        nx = int(std::ceil(w / cell)) + 2 * margin;
        nz = int(std::ceil(d / cell)) + 2 * margin;
        ny = int(std::ceil(h / layer)) + head + 1;
        full.assign(size_t(nx) * size_t(nz) * size_t(ny), 0);
        low.assign(full.size(), 255);
        high.assign(full.size(), 0);
    }
    size_t at(int x, int y, int z) const { return (size_t(y) * size_t(nz) + size_t(z)) * size_t(nx) + size_t(x); }
    float xOf(int i) const { return m_.lo[0] + float(i - margin) * cell; }
    float zOf(int i) const { return m_.lo[2] + float(i - margin) * cell; }
    int columnOf(float x) const { return std::clamp(int(std::floor((x - m_.lo[0]) / cell)) + margin, 0, nx - 1); }
    int rowOf(float z) const { return std::clamp(int(std::floor((z - m_.lo[2]) / cell)) + margin, 0, nz - 1); }

    void add(const float* a, const float* b, const float* c) {
        Piece whole;
        whole.n = 3;
        whole.p[0] = {a[0], a[1], a[2]};
        whole.p[1] = {b[0], b[1], b[2]};
        whole.p[2] = {c[0], c[1], c[2]};
        const int z0 = rowOf(whole.least(&Point::z)), z1 = rowOf(whole.most(&Point::z));
        for (int z = z0; z <= z1; ++z) {
            const Piece strip = z0 == z1 ? whole : cut(cut(whole, &Point::z, zOf(z), true), &Point::z, zOf(z + 1), false);
            if (strip.n == 0) continue;
            const int x0 = columnOf(strip.least(&Point::x)), x1 = columnOf(strip.most(&Point::x));
            for (int x = x0; x <= x1; ++x) {
                const Piece piece = x0 == x1 ? strip : cut(cut(strip, &Point::x, xOf(x), true), &Point::x, xOf(x + 1), false);
                if (piece.n > 0) fill(x, z, piece);
            }
        }
    }

    float cell = 0, layer = 0;
    int nx = 0, ny = 0, nz = 0;
    int room = 0, deep = 0, head = 1, margin = 0;   // in cells: half widths of a passage and of a roof; headroom; the margin
    std::vector<uint8_t> full;                      // something of the model is in the cell
    std::vector<uint8_t> low, high;                 // from where to where in the cell, in 255ths

private:
    void fill(int x, int z, const Piece& piece) {
        const float from = (piece.least(&Point::y) - m_.lo[1]) / layer, to = (piece.most(&Point::y) - m_.lo[1]) / layer;
        const int j0 = std::clamp(int(from), 0, ny - 1), j1 = std::clamp(int(to - 1e-3f), j0, ny - 1);
        for (int j = j0; j <= j1; ++j) {
            const size_t i = at(x, j, z);
            full[i] = 1;
            low[i] = std::min(low[i], uint8_t(std::clamp(std::floor((from - float(j)) * 255.0f), 0.0f, 255.0f)));
            high[i] = std::max(high[i], uint8_t(std::clamp(std::ceil((to - float(j)) * 255.0f), 0.0f, 255.0f)));
        }
    }
    const Model& m_;
};

// Spreads marks along `n` lanes of `width` cells, `stride` apart: to the `before` lanes before each, and the `after` after.
void spread(uint8_t* cells, int n, size_t stride, int width, int before, int after, std::vector<uint8_t>& left) {
    left.assign(size_t(width), 0);      // for how many more lanes each mark goes on
    const uint8_t reach = uint8_t(std::min(before + after + 1, 255));
    for (int lane = 0; lane < n + before; ++lane) {
        if (lane < n) {
            const uint8_t* from = cells + size_t(lane) * stride;
            for (int i = 0; i < width; ++i) left[size_t(i)] = from[i] ? reach : left[size_t(i)];
        }
        if (lane >= before) {
            uint8_t* to = cells + size_t(lane - before) * stride;
            for (int i = 0; i < width; ++i) to[i] = left[size_t(i)] > 0;
        }
        for (int i = 0; i < width; ++i) left[size_t(i)] = uint8_t(left[size_t(i)] - (left[size_t(i)] > 0));
    }
}
void spreadSideways(const Grid& g, std::vector<uint8_t>& cells, int by) {
    std::vector<uint8_t> left;
    for (int y = 0; y < g.ny; ++y) {
        for (int z = 0; z < g.nz; ++z) spread(&cells[g.at(0, y, z)], g.nx, 1, 1, by, by, left);
        spread(&cells[g.at(0, y, 0)], g.nz, size_t(g.nx), g.nx, by, by, left);
    }
}
void spreadUpwards(const Grid& g, std::vector<uint8_t>& cells, int before, int after) {
    std::vector<uint8_t> left;
    spread(cells.data(), g.ny, size_t(g.nx) * size_t(g.nz), g.nx * g.nz, before, after, left);
}

// The cells that a person's room of air reaches from outside.
std::vector<uint8_t> openAir(const Grid& g) {
    // Where that room does not fit, by its foot: the model spread by the room's size.
    std::vector<uint8_t> shut = g.full;
    spreadSideways(g, shut, g.room);
    spreadUpwards(g, shut, g.head - 1, 0);
    std::vector<uint8_t> air(g.full.size(), 0);
    // Row by row: a whole stretch of free cells at a time, then the stretches that touch it in the four rows beside.
    struct Start {
        int x, y, z;
    };
    std::vector<Start> todo = {{0, 0, 0}};      // in the margin
    while (!todo.empty()) {
        const Start at = todo.back();
        todo.pop_back();
        const size_t row = g.at(0, at.y, at.z);
        if (air[row + size_t(at.x)] || shut[row + size_t(at.x)]) continue;
        int x0 = at.x, x1 = at.x;
        while (x0 > 0 && !shut[row + size_t(x0) - 1]) --x0;
        while (x1 + 1 < g.nx && !shut[row + size_t(x1) + 1]) ++x1;
        std::fill(air.begin() + std::ptrdiff_t(row) + x0, air.begin() + std::ptrdiff_t(row) + x1 + 1, uint8_t(1));
        const int beside[4][2] = {{at.y - 1, at.z}, {at.y + 1, at.z}, {at.y, at.z - 1}, {at.y, at.z + 1}};
        for (const auto& [y, z] : beside) {
            if (y < 0 || y >= g.ny || z < 0 || z >= g.nz) continue;
            const size_t other = g.at(0, y, z);
            bool inside = false;
            for (int x = x0; x <= x1; ++x) {
                const bool free = !shut[other + size_t(x)] && !air[other + size_t(x)];
                if (free && !inside) todo.push_back({x, y, z});
                inside = free;
            }
        }
    }
    spreadSideways(g, air, g.room);
    spreadUpwards(g, air, 0, g.head - 1);
    return air;
}

// The open air that is under something, where that reaches far enough out; the rest of it, under ledges,
// is taken out of `air`. Empty when nothing is left.
std::vector<uint8_t> airUnderRoofs(const Grid& g, std::vector<uint8_t>& air) {
    std::vector<uint8_t> under(air.size(), 0);
    bool any = false;
    for (int z = 0; z < g.nz; ++z)
        for (int x = 0; x < g.nx; ++x) {
            bool covered = false;
            for (int y = g.ny - 1; y >= 0; --y) {
                const size_t i = g.at(x, y, z);
                if (!air[i]) covered = true;
                else if (covered) under[i] = 1, any = true;
            }
        }
    if (!any) return {};
    // Kept: wherever a square of the least size fits, and the cells beside it.
    std::vector<uint8_t> kept(under.size());
    for (size_t i = 0; i < under.size(); ++i) kept[i] = !under[i];
    spreadSideways(g, kept, g.deep);
    any = false;
    for (uint8_t& k : kept) {
        k = !k;
        any = any || k;
    }
    if (!any) return {};
    spreadSideways(g, kept, g.deep + 1);
    for (size_t i = 0; i < under.size(); ++i) {
        if (under[i] && !kept[i]) air[i] = 0;
        under[i] = under[i] && kept[i];
    }
    return under;
}

struct Rect {
    int x0 = 0, x1 = -1, z0 = 0, z1 = -1;   // both ends in
    bool empty() const { return x1 < x0; }
};

// Covers the marked cells of a plan with a few rectangles, so that they take in little of what has a price.
class Cover {
public:
    Cover(const Grid& g, const std::vector<uint8_t>& marks, const std::vector<uint8_t>& price) : nx_(g.nx), nz_(g.nz), marks_(marks) {
        sum_.assign(size_t(nx_ + 1) * size_t(nz_ + 1), 0);
        for (int z = 0; z < nz_; ++z)
            for (int x = 0; x < nx_; ++x)
                sum_[s(x + 1, z + 1)] = sum_[s(x, z + 1)] + sum_[s(x + 1, z)] - sum_[s(x, z)] + price[size_t(z) * size_t(nx_) + size_t(x)];
    }
    // Divides the pieces as long as that saves at least `worth`.
    std::vector<Rect> pieces(int worth) const {
        std::vector<Rect> out;
        const Rect all = round({0, nx_ - 1, 0, nz_ - 1});
        if (all.empty()) return out;
        out.push_back(all);
        std::vector<Split> splits = {best(all)};
        while (int(out.size()) < kMaxPieces) {
            size_t pick = 0;
            for (size_t i = 1; i < splits.size(); ++i)
                if (splits[i].saved > splits[pick].saved) pick = i;
            if (splits[pick].saved < worth) break;
            const Split split = splits[pick];
            out.erase(out.begin() + std::ptrdiff_t(pick));
            splits.erase(splits.begin() + std::ptrdiff_t(pick));
            for (const Rect& r : split.parts)
                if (!r.empty()) {
                    out.push_back(r);
                    splits.push_back(best(r));
                }
        }
        return out;
    }

private:
    struct Split {
        int saved = 0;
        Rect parts[3];
    };
    size_t s(int x, int z) const { return size_t(z) * size_t(nx_ + 1) + size_t(x); }
    int priceOf(const Rect& r) const { return r.empty() ? 0 : sum_[s(r.x1 + 1, r.z1 + 1)] - sum_[s(r.x0, r.z1 + 1)] - sum_[s(r.x1 + 1, r.z0)] + sum_[s(r.x0, r.z0)]; }
    // The smallest rectangle round the marks within `r`.
    Rect round(const Rect& r) const {
        Rect out{nx_, -1, nz_, -1};
        for (int z = r.z0; z <= r.z1; ++z)
            for (int x = r.x0; x <= r.x1; ++x)
                if (marks_[size_t(z) * size_t(nx_) + size_t(x)]) grow(out, x, x, z, z);
        return out;
    }
    static void grow(Rect& r, int x0, int x1, int z0, int z1) {
        r.x0 = std::min(r.x0, x0);
        r.x1 = std::max(r.x1, x1);
        r.z0 = std::min(r.z0, z0);
        r.z1 = std::max(r.z1, z1);
    }
    // The best way to cut a rectangle in two or three across x or across z. (Three: a porch between its two
    // sides shows no gain before both cuts are made.)
    Split best(const Rect& r) const {
        Split out;
        const int before = priceOf(r);
        if (before == 0) return out;
        for (int axis = 0; axis < 2; ++axis) {
            const int first = axis == 0 ? r.x0 : r.z0, last = axis == 0 ? r.x1 : r.z1, n = last - first + 1;
            // The marks of each line across the axis, and round those before and after it.
            const Rect none{nx_, -1, nz_, -1};
            std::vector<Rect> line(size_t(n), none), left(size_t(n) + 1, none), right(size_t(n) + 1, none);
            for (int i = 0; i < n; ++i) line[size_t(i)] = round(axis == 0 ? Rect{first + i, first + i, r.z0, r.z1} : Rect{r.x0, r.x1, first + i, first + i});
            auto join = [](Rect a, const Rect& b) {
                if (!b.empty()) grow(a, b.x0, b.x1, b.z0, b.z1);
                return a;
            };
            for (int i = 0; i < n; ++i) left[size_t(i) + 1] = join(left[size_t(i)], line[size_t(i)]);
            for (int i = n - 1; i >= 0; --i) right[size_t(i)] = join(right[size_t(i) + 1], line[size_t(i)]);
            for (int a = 0; a < n; ++a) {
                const int leftPrice = priceOf(left[size_t(a)]);
                if (before - leftPrice <= out.saved) break;
                Rect middle = none;
                for (int b = a + 1; b <= n; ++b) {
                    middle = join(middle, line[size_t(b) - 1]);
                    const int saved = before - leftPrice - priceOf(middle) - priceOf(right[size_t(b)]);
                    if (saved > out.saved) out = {saved, {left[size_t(a)], middle, right[size_t(b)]}};
                }
            }
        }
        return out;
    }

    int nx_, nz_;
    const std::vector<uint8_t>& marks_;
    std::vector<int> sum_;
};

// What a band holds over each cell of the plan, of one kind.
struct Layer {
    std::vector<uint8_t> marks;
    std::vector<float> bottom, top;
    void add(size_t i, float from, float to) {
        bottom[i] = marks[i] ? std::min(bottom[i], from) : from;
        top[i] = marks[i] ? std::max(top[i], to) : to;
        marks[i] = 1;
    }
};

std::vector<Box> openedBands(const Model& m, const Grid& g, const std::vector<uint8_t>& air, const std::vector<uint8_t>& under) {
    const float lo = m.lo[1], hi = m.hi[1], band = (hi - lo) / kBands;
    const size_t plan = size_t(g.nx) * size_t(g.nz);
    // From the ground through the band, ending in it, or low enough to step onto; hanging over open air,
    // from the band below or from within this one.
    enum { kThrough, kEnding, kFloor, kCarried, kHanging, kKinds };
    std::vector<Layer> layers(size_t(kBands) * kKinds);
    for (Layer& l : layers) {
        l.marks.assign(plan, 0);
        l.bottom.assign(plan, 0.0f);
        l.top.assign(plan, 0.0f);
    }
    int footprint = 0;
    for (int z = 0; z < g.nz; ++z)
        for (int x = 0; x < g.nx; ++x) {
            const size_t i = size_t(z) * size_t(g.nx) + size_t(x);
            bool any = false;
            for (int y = 0; y < g.ny;) {
                if (air[g.at(x, y, z)]) {
                    ++y;
                    continue;
                }
                int end = y;
                while (end + 1 < g.ny && !air[g.at(x, end + 1, z)]) ++end;
                const size_t first = g.at(x, y, z), last = g.at(x, end, z);
                const bool grounded = y == 0;
                const float from = grounded ? lo : lo + (float(y) + (g.full[first] ? float(g.low[first]) / 255.0f : 0.0f)) * g.layer;
                const float to = std::min(hi, lo + (float(end) + (g.full[last] ? float(g.high[last]) / 255.0f : 1.0f)) * g.layer);
                y = end + 1;
                // A cranny at the foot of a wall, where a person has no room but nothing stands.
                if (!(to > from)) continue;
                any = true;
                for (int b = std::clamp(int((from - lo) / band), 0, kBands - 1); b < kBands; ++b) {
                    const float bandLo = lo + band * float(b), bandHi = b == kBands - 1 ? hi : lo + band * float(b + 1);
                    if (to <= bandLo && b > 0) break;
                    const int kind = !grounded ? (from <= bandLo ? kCarried : kHanging) : to >= bandHi - 0.01f * band ? kThrough : to <= lo + kFloorM ? kFloor : kEnding;
                    layers[size_t(b) * kKinds + size_t(kind)].add(i, grounded ? lo : std::max(from, bandLo), std::min(to, bandHi));
                }
            }
            footprint += any;
        }
    // A roof that ends in a band takes the height of its highest cell: the few that rise well above all the
    // others, where a wall leans or a mast stands, are counted with what goes through the band instead.
    for (int b = 0; b < kBands; ++b) {
        Layer &through = layers[size_t(b) * kKinds + kThrough], &ending = layers[size_t(b) * kKinds + kEnding];
        std::vector<float> tops;
        for (size_t i = 0; i < plan; ++i)
            if (ending.marks[i]) tops.push_back(ending.top[i]);
        if (tops.empty()) continue;
        const auto most = tops.begin() + std::ptrdiff_t(tops.size() - 1 - tops.size() / 10);
        std::nth_element(tops.begin(), most, tops.end());
        const float roof = *most + kFloorM, bandHi = b == kBands - 1 ? hi : lo + band * float(b + 1);
        for (size_t i = 0; i < plan; ++i)
            if (ending.marks[i] && ending.top[i] > roof) {
                ending.marks[i] = 0;
                through.add(i, lo, bandHi);
            }
    }
    const int worth = std::max(1, footprint / 20);
    std::vector<Box> out;
    std::vector<uint8_t> dear(plan), price(plan);
    for (int b = 0; b < kBands; ++b) {
        // Ways under a roof must stay open more than the free air beside the model.
        std::fill(dear.begin(), dear.end(), uint8_t(1));
        const int y0 = int(band * float(b) / g.layer), y1 = std::min(g.ny - 1, int(band * float(b + 1) / g.layer));
        for (int y = y0; y <= y1; ++y)
            for (size_t i = 0; i < plan; ++i)
                if (under[size_t(y) * plan + i]) dear[i] = 8;
        const Layer* of = &layers[size_t(b) * kKinds];
        for (int kind = 0; kind < kKinds; ++kind) {
            const Layer& l = of[kind];
            for (size_t i = 0; i < plan; ++i) {
                const bool through = of[kThrough].marks[i];
                const bool taken = l.marks[i] || through || (kind == kFloor && of[kEnding].marks[i]) || (kind == kHanging && of[kCarried].marks[i]);
                price[i] = taken ? 0 : dear[i];
            }
            for (const Rect& r : Cover(g, l.marks, price).pieces(worth)) {
                float bottom = 1e30f, top = -1e30f;
                for (int z = r.z0; z <= r.z1; ++z)
                    for (int x = r.x0; x <= r.x1; ++x) {
                        const size_t i = size_t(z) * size_t(g.nx) + size_t(x);
                        if (!l.marks[i]) continue;
                        bottom = std::min(bottom, l.bottom[i]);
                        top = std::max(top, l.top[i]);
                    }
                const float x0 = std::max(g.xOf(r.x0), m.lo[0]), x1 = std::min(g.xOf(r.x1 + 1), m.hi[0]);
                const float z0 = std::max(g.zOf(r.z0), m.lo[2]), z1 = std::min(g.zOf(r.z1 + 1), m.hi[2]);
                if (!(x1 > x0) || !(z1 > z0)) continue;
                out.push_back({0.5f * (x0 + x1), 0.5f * (z0 + z1), bottom, top, 0.5f * (x1 - x0), 0.5f * (z1 - z0)});
            }
        }
    }
    return out;
}

}  // namespace

std::vector<Box> autoColliders(const Model& m, const std::vector<ModelMaterial>& materials) {
    if (!(m.hi[1] > m.lo[1])) return {};
    if (m.hi[1] - m.lo[1] > kHeadroomM) {
        Grid grid(m);
        // Glass stops people: a lobby behind panes is not open.
        forTriangles(m, materials, true, [&](const float* a, const float* b, const float* c) { grid.add(a, b, c); });
        std::vector<uint8_t> air = openAir(grid);
        const std::vector<uint8_t> under = airUnderRoofs(grid, air);
        if (!under.empty()) return openedBands(m, grid, air, under);
    }
    return plainBands(m, materials);
}

}  // namespace wx::model
