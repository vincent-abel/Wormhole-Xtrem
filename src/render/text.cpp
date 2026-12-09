#include "render/text.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>

#include "render/font_data.h"
#include "render/gl_util.h"

namespace wx {

namespace {
constexpr int kAtlasW = 2048, kAtlasH = 1024;
constexpr float kDefaultSize = 18.0f;
constexpr float kPiF = 3.14159265f;

// What a vertex draws (its `kind`): the fragment shader works out the coverage of the pixel.
constexpr float kSolid = 0, kGlyph = 1, kHalo = 2, kBoxFill = 3, kBoxLine = 4, kBoxGlow = 5, kLine = 6, kArc = 7;

const char* kVs = R"(#version 450 core
layout(location=0) in vec2 aPos; layout(location=1) in vec2 aUv; layout(location=2) in vec4 aCol;
layout(location=3) in vec4 aP; layout(location=4) in vec2 aKind;
uniform vec2 uScreen;
out vec2 vUv; out vec4 vCol; out vec4 vP; out vec2 vKind;
void main() {
    vUv = aUv; vCol = aCol; vP = aP; vKind = aKind;
    gl_Position = vec4(aPos.x / uScreen.x * 2.0 - 1.0, 1.0 - aPos.y / uScreen.y * 2.0, 0.0, 1.0);
})";
const char* kFs = R"(#version 450 core
in vec2 vUv; in vec4 vCol; in vec4 vP; in vec2 vKind;
uniform sampler2D uAtlas;
out vec4 oCol;
// Distance to the edge of a box of half-size h, corners rounded by r, top-left and bottom-right cut.
float boxDistance(vec2 p, vec2 h, float r, float cut) {
    vec2 q = abs(p) - h + r;
    float d = min(max(q.x, q.y), 0.0) + length(max(q, 0.0)) - r;
    if (cut > 0.0) {
        float k = h.x + h.y - cut;
        d = max(d, max(-p.x - p.y - k, p.x + p.y - k) * 0.70710678);
    }
    return d;
}
void main() {
    int kind = int(vKind.x + 0.5);
    float a = 1.0;
    if (kind == 1) a = texture(uAtlas, vUv).r;
    else if (kind == 2) a = texture(uAtlas, vUv).g;
    else if (kind >= 3 && kind <= 5) {
        float d = boxDistance(vUv, vP.xy, vP.z, vKind.y);
        if (kind == 3) a = clamp(0.5 - d, 0.0, 1.0);
        else if (kind == 4) a = clamp(0.5 + vP.w * 0.5 - abs(d + vP.w * 0.5), 0.0, 1.0);
        else { float f = 1.0 - clamp(d / vP.w, 0.0, 1.0); a = clamp(d + 0.5, 0.0, 1.0) * f * f; }
    } else if (kind == 6) {
        a = clamp(vP.x + 0.5 - abs(vUv.y), 0.0, 1.0) * clamp(min(vUv.x, vP.y - vUv.x) + 0.5, 0.0, 1.0);
    } else if (kind == 7) {
        float len = length(vUv);
        float d = abs(len - vP.x) - vP.y;
        if (vP.w < 3.14159) {
            float da = abs(mod(atan(vUv.y, vUv.x) - vP.z + 3.14159265, 6.2831853) - 3.14159265) - vP.w;
            d = max(d, da * len);
        }
        a = clamp(0.5 - d, 0.0, 1.0);
    }
    oCol = vec4(vCol.rgb, vCol.a * a);
})";

// Adds the signed area a line covers in each pixel it crosses, to a buffer of w x h pixels; summing a
// row from left to right then gives the coverage of each pixel of a closed outline.
void accumulateLine(std::vector<float>& acc, int w, int h, float x0, float y0, float x1, float y1) {
    if (y0 == y1) return;
    float dir = 1.0f;
    if (y0 > y1) {
        dir = -1.0f;
        std::swap(x0, x1);
        std::swap(y0, y1);
    }
    const float dxdy = (x1 - x0) / (y1 - y0);
    float x = x0;
    if (y0 < 0) x -= y0 * dxdy;
    const int yStart = std::max(0, int(std::floor(y0))), yEnd = std::min(h, int(std::ceil(y1)));
    for (int y = yStart; y < yEnd; ++y) {
        const float dy = std::min(float(y + 1), y1) - std::max(float(y), y0);
        const float xNext = x + dxdy * dy, d = dy * dir;
        const float xa = std::min(x, xNext), xb = std::max(x, xNext);
        const float xaFloor = std::floor(xa), xbCeil = std::ceil(xb);
        const int xi0 = std::clamp(int(xaFloor), 0, w - 2), xi1 = std::clamp(int(xbCeil), 0, w - 1);
        float* row = &acc[size_t(y) * size_t(w)];
        if (xi1 <= xi0 + 1) {
            const float mid = 0.5f * (x + xNext) - xaFloor;
            row[xi0] += d - d * mid;
            row[xi0 + 1] += d * mid;
        } else {
            const float s = 1.0f / (xb - xa);
            const float f0 = xa - xaFloor, a0 = 0.5f * s * (1.0f - f0) * (1.0f - f0);
            const float f1 = xb - xbCeil + 1.0f, am = 0.5f * s * f1 * f1;
            row[xi0] += d * a0;
            if (xi1 == xi0 + 2) {
                row[xi0 + 1] += d * (1.0f - a0 - am);
            } else {
                const float a1 = s * (1.5f - f0);
                row[xi0 + 1] += d * (a1 - a0);
                for (int xi = xi0 + 2; xi < xi1 - 1; ++xi) row[xi] += d * s;
                const float a2 = a1 + float(xi1 - xi0 - 3) * s;
                row[xi1 - 1] += d * (1.0f - a2 - am);
            }
            row[xi1] += d * am;
        }
        x = xNext;
    }
}

struct Point {
    float x, y;
    bool on;
};

// The outline of one contour of a glyph, as lines: TrueType curves are quadratic, and two control
// points in a row have a point of the curve half-way between them.
void traceContour(const std::vector<Point>& pts, std::vector<float>& acc, int w, int h) {
    const size_t n = pts.size();
    if (n < 2) return;
    auto lineTo = [&](Point a, Point b) { accumulateLine(acc, w, h, a.x, a.y, b.x, b.y); };
    auto curveTo = [&](Point a, Point c, Point b) {
        const float bend = std::hypot(a.x - 2 * c.x + b.x, a.y - 2 * c.y + b.y);
        const int steps = std::clamp(int(std::ceil(std::sqrt(bend * 2.5f))), 1, 24);
        Point prev = a;
        for (int i = 1; i <= steps; ++i) {
            const float t = float(i) / float(steps), u = 1 - t;
            const Point p{u * u * a.x + 2 * u * t * c.x + t * t * b.x, u * u * a.y + 2 * u * t * c.y + t * t * b.y, true};
            lineTo(prev, p);
            prev = p;
        }
    };
    size_t first = 0, count = n;
    Point start{};
    if (pts[0].on) {
        start = pts[0];
        first = 1;
        count = n - 1;
    } else if (pts[n - 1].on) {
        start = pts[n - 1];
        count = n - 1;
    } else {
        start = {(pts[0].x + pts[n - 1].x) * 0.5f, (pts[0].y + pts[n - 1].y) * 0.5f, true};
    }
    Point cur = start, ctrl{};
    bool haveCtrl = false;
    for (size_t k = 0; k < count; ++k) {
        const Point p = pts[first + k];
        if (p.on) {
            if (haveCtrl) curveTo(cur, ctrl, p);
            else lineTo(cur, p);
            cur = p;
            haveCtrl = false;
        } else {
            if (haveCtrl) {
                const Point mid{(ctrl.x + p.x) * 0.5f, (ctrl.y + p.y) * 0.5f, true};
                curveTo(cur, ctrl, mid);
                cur = mid;
            }
            ctrl = p;
            haveCtrl = true;
        }
    }
    if (haveCtrl) curveTo(cur, ctrl, start);
    else lineTo(cur, start);
}

const font::Face& faceData(int face) { return face == int(FontFace::SemiBold) ? font::kSemiBold : font::kMedium; }
}  // namespace

TextRenderer::TextRenderer() {
    program_ = makeProgram("text", kVs, kFs);
    screenLoc_ = glGetUniformLocation(program_, "uScreen");
    atlasLoc_ = glGetUniformLocation(program_, "uAtlas");
    glGenTextures(1, &texture_);
    glBindTexture(GL_TEXTURE_2D, texture_);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    const std::vector<unsigned char> empty(size_t(kAtlasW) * size_t(kAtlasH) * 2, 0);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RG8, kAtlasW, kAtlasH, 0, GL_RG, GL_UNSIGNED_BYTE, empty.data());
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glGenVertexArrays(1, &vao_);
    glGenBuffers(1, &vbo_);
    glBindVertexArray(vao_);
    glBindBuffer(GL_ARRAY_BUFFER, vbo_);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(Vertex), reinterpret_cast<void*>(offsetof(Vertex, x)));
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(Vertex), reinterpret_cast<void*>(offsetof(Vertex, u)));
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, sizeof(Vertex), reinterpret_cast<void*>(offsetof(Vertex, c)));
    glEnableVertexAttribArray(3);
    glVertexAttribPointer(3, 4, GL_FLOAT, GL_FALSE, sizeof(Vertex), reinterpret_cast<void*>(offsetof(Vertex, p)));
    glEnableVertexAttribArray(4);
    glVertexAttribPointer(4, 2, GL_FLOAT, GL_FALSE, sizeof(Vertex), reinterpret_cast<void*>(offsetof(Vertex, kind)));
    glBindVertexArray(0);
}

TextRenderer::~TextRenderer() {
    glDeleteProgram(program_);
    glDeleteTextures(1, &texture_);
    glDeleteBuffers(1, &vbo_);
    glDeleteVertexArrays(1, &vao_);
}

void TextRenderer::setScale(float scale) { scale_ = std::clamp(scale, 0.4f, 6.0f); }

// The glyphs of a face at a size, rasterised into the atlas the first time they are asked for.
const TextRenderer::Instance& TextRenderer::instance(const TextStyle& style) const {
    const int px = std::clamp(int(std::lround(style.size > 0 ? style.size : kDefaultSize * scale_)), 6, 160);
    const std::pair<int, int> key{int(style.face), px};
    if (auto it = instances_.find(key); it != instances_.end()) return it->second;

    const font::Face& f = faceData(key.first);
    const float sx = float(px) / float(f.unitsPerEm);
    // Small text is stretched a hair so that capitals and digits are a whole number of pixels high:
    // their tops and feet then fall on pixel edges and stay crisp.
    const float capPx = std::max(1.0f, std::round(float(f.capHeight) * sx));
    const float sy = px < 48 ? capPx / float(f.capHeight) : sx;
    const int pad = std::max(3, int(std::lround(float(px) * 0.18f)));   // room for the halo
    Instance in;
    in.lineHeight = std::round(float(px) * 1.25f);
    in.baseline = std::round((in.lineHeight + capPx) * 0.5f);
    in.glyphs.resize(size_t(font::kCharCount));
    const int startX = shelfX_, startY = shelfY_, startH = shelfH_;
    std::vector<Point> points;
    std::vector<std::vector<Point>> contours;
    std::vector<float> acc, cover, blur;
    std::vector<unsigned char> pixels;
    glBindTexture(GL_TEXTURE_2D, texture_);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    for (int i = 0; i < font::kCharCount; ++i) {
        Glyph& g = in.glyphs[size_t(i)];
        g.advance = std::round(float(f.advances[i]) * sx);
        const int16_t* d = f.data + f.offsets[i];
        const int contourCount = *d++;
        if (contourCount == 0) continue;
        contours.clear();
        float minX = 1e9f, minY = 1e9f, maxX = -1e9f, maxY = -1e9f;
        for (int c = 0; c < contourCount; ++c) {
            const int n = *d++;
            points.clear();
            for (int k = 0; k < n; ++k, d += 2) {
                const Point p{float(d[0] >> 1) * sx, -float(d[1]) * sy, (d[0] & 1) != 0};
                minX = std::min(minX, p.x); maxX = std::max(maxX, p.x);
                minY = std::min(minY, p.y); maxY = std::max(maxY, p.y);
                points.push_back(p);
            }
            contours.push_back(points);
        }
        const int left = int(std::floor(minX)) - pad, top = int(std::floor(minY)) - pad;
        const int w = int(std::ceil(maxX)) + pad - left + 1, h = int(std::ceil(maxY)) + pad - top;
        if (shelfX_ + w > kAtlasW) {
            shelfX_ = 0;
            shelfY_ += shelfH_;
            shelfH_ = 0;
        }
        if (shelfY_ + h > kAtlasH || w > kAtlasW) {
            // No room: draw with a size already there, and start the atlas afresh after this frame.
            shelfX_ = startX; shelfY_ = startY; shelfH_ = startH;
            atlasFull_ = true;
            if (!instances_.empty()) {
                auto best = instances_.begin();
                for (auto it = instances_.begin(); it != instances_.end(); ++it)
                    if (it->first.first == key.first && std::abs(it->first.second - px) < std::abs(best->first.second - px)) best = it;
                return best->second;
            }
            break;
        }
        acc.assign(size_t(w) * size_t(h), 0.0f);
        for (std::vector<Point>& contour : contours) {
            for (Point& p : contour) {
                p.x -= float(left);
                p.y -= float(top);
            }
            traceContour(contour, acc, w, h);
        }
        cover.assign(acc.size(), 0.0f);
        for (int y = 0; y < h; ++y) {
            float sum = 0;
            for (int x = 0; x < w; ++x) {
                sum += acc[size_t(y) * size_t(w) + size_t(x)];
                cover[size_t(y) * size_t(w) + size_t(x)] = std::min(std::fabs(sum), 1.0f);
            }
        }
        // The halo: the glyph spread out, by blurring it twice along each axis.
        const int r = std::max(1, (pad - 1) / 2);
        blur = cover;
        for (int pass = 0; pass < 4; ++pass) {
            const bool alongX = pass % 2 == 0;
            std::vector<float> next(blur.size(), 0.0f);
            for (int y = 0; y < h; ++y)
                for (int x = 0; x < w; ++x) {
                    float sum = 0;
                    for (int k = -r; k <= r; ++k) {
                        const int xx = alongX ? x + k : x, yy = alongX ? y : y + k;
                        if (xx >= 0 && xx < w && yy >= 0 && yy < h) sum += blur[size_t(yy) * size_t(w) + size_t(xx)];
                    }
                    next[size_t(y) * size_t(w) + size_t(x)] = sum / float(2 * r + 1);
                }
            blur.swap(next);
        }
        pixels.resize(cover.size() * 2);
        for (size_t k = 0; k < cover.size(); ++k) {
            pixels[k * 2] = static_cast<unsigned char>(std::lround(cover[k] * 255.0f));
            pixels[k * 2 + 1] = static_cast<unsigned char>(std::lround(std::min(1.0f, blur[k] * 4.5f) * 255.0f));
        }
        glTexSubImage2D(GL_TEXTURE_2D, 0, shelfX_, shelfY_, w, h, GL_RG, GL_UNSIGNED_BYTE, pixels.data());
        g.u0 = float(shelfX_) / kAtlasW;
        g.v0 = float(shelfY_) / kAtlasH;
        g.u1 = float(shelfX_ + w) / kAtlasW;
        g.v1 = float(shelfY_ + h) / kAtlasH;
        g.left = float(left);
        g.top = float(top);
        g.w = float(w);
        g.h = float(h);
        shelfX_ += w + 1;
        shelfH_ = std::max(shelfH_, h + 1);
    }
    return instances_.emplace(key, std::move(in)).first->second;
}

int TextRenderer::charWidth() const { return int(instance({}).glyphs[size_t('0' - font::kFirstChar)].advance); }
int TextRenderer::lineHeight() const { return int(instance({}).lineHeight); }
int TextRenderer::textWidth(const std::string& s) const { return int(textWidth(s, {})); }
float TextRenderer::lineHeight(const TextStyle& style) const { return instance(style).lineHeight; }

namespace {
// The index of a character in the glyph table; anything outside printable ASCII counts as a space.
int glyphIndex(char ch) {
    const int code = static_cast<unsigned char>(ch);
    return code > font::kFirstChar && code < font::kFirstChar + font::kCharCount ? code - font::kFirstChar : 0;
}
}  // namespace

float TextRenderer::textWidth(std::string_view s, const TextStyle& style) const {
    const Instance& in = instance(style);
    const float track = std::round(style.tracking);
    float w = 0;
    for (char ch : s) w += in.glyphs[size_t(glyphIndex(ch))].advance + track;
    return s.empty() ? 0.0f : w - track;
}

void TextRenderer::quad(float x, float y, float w, float h, float u0, float v0, float u1, float v1, Rgba c, float kind, float p0, float p1,
                        float p2, float p3, float extra) {
    const Vertex a{x, y, u0, v0, c, {p0, p1, p2, p3}, kind, extra}, b{x + w, y, u1, v0, c, {p0, p1, p2, p3}, kind, extra},
        d{x, y + h, u0, v1, c, {p0, p1, p2, p3}, kind, extra}, e{x + w, y + h, u1, v1, c, {p0, p1, p2, p3}, kind, extra};
    verts_.insert(verts_.end(), {a, b, d, b, e, d});
}

void TextRenderer::text(float x, float y, const std::string& s, Rgba color) { text(x, y, std::string_view(s), color, {}); }

void TextRenderer::text(float x, float y, std::string_view s, Rgba color, const TextStyle& style) {
    const Instance& in = instance(style);
    const float track = std::round(style.tracking);
    const float startX = std::round(x), base = std::round(y) + in.baseline;
    for (int pass = style.halo > 0 ? 0 : 1; pass < 2; ++pass) {
        const Rgba c = pass == 0 ? Rgba{0.0f, 0.012f, 0.03f, std::min(1.0f, style.halo) * color.a} : color;
        float pen = startX;
        for (char ch : s) {
            const Glyph& g = in.glyphs[size_t(glyphIndex(ch))];
            if (g.w > 0) quad(pen + g.left, base + g.top, g.w, g.h, g.u0, g.v0, g.u1, g.v1, c, pass == 0 ? kHalo : kGlyph);
            pen += g.advance + track;
        }
    }
}

namespace {
// Calls visit(column, cell) for each run of words of a line written for a fixed pitch: cells are
// separated by two or more spaces, and `column` is the index of the cell's first character.
template <typename Visit>
void forEachCell(std::string_view s, Visit visit) {
    size_t i = 0;
    while (i < s.size()) {
        while (i < s.size() && s[i] == ' ') ++i;
        if (i >= s.size()) break;
        size_t end = i;
        while (end < s.size() && !(s[end] == ' ' && (end + 1 >= s.size() || s[end + 1] == ' '))) ++end;
        visit(i, s.substr(i, end - i));
        i = end;
    }
}
}  // namespace

float TextRenderer::columnTextWidth(std::string_view s, const TextStyle& style) const {
    const Instance& in = instance(style);
    const float pitch = in.glyphs[size_t('0' - font::kFirstChar)].advance, space = in.glyphs[0].advance;
    float end = 0;
    forEachCell(s, [&](size_t column, std::string_view cell) {
        const float at = end > 0 ? std::max(float(column) * pitch, end + 2 * space) : float(column) * pitch;
        end = at + textWidth(cell, style);
    });
    return end;
}

float TextRenderer::columnText(float x, float y, std::string_view s, Rgba color, const TextStyle& style) {
    const Instance& in = instance(style);
    const float pitch = in.glyphs[size_t('0' - font::kFirstChar)].advance, space = in.glyphs[0].advance;
    float end = 0;
    forEachCell(s, [&](size_t column, std::string_view cell) {
        const float at = end > 0 ? std::max(float(column) * pitch, end + 2 * space) : float(column) * pitch;
        text(x + at, y, cell, color, style);
        end = at + textWidth(cell, style);
    });
    return end;
}

void TextRenderer::rect(float x, float y, float w, float h, Rgba color) { quad(x, y, w, h, 0, 0, 0, 0, color, kSolid); }

void TextRenderer::shape(float x0, float y0, float x1, float y1, float x2, float y2, float x3, float y3, Rgba c) {
    const Vertex a{x0, y0, 0, 0, c, {0, 0, 0, 0}, kSolid, 0}, b{x1, y1, 0, 0, c, {0, 0, 0, 0}, kSolid, 0},
        d{x2, y2, 0, 0, c, {0, 0, 0, 0}, kSolid, 0}, e{x3, y3, 0, 0, c, {0, 0, 0, 0}, kSolid, 0};
    verts_.insert(verts_.end(), {a, b, d, a, d, e});
}

void TextRenderer::triangle(float x0, float y0, float x1, float y1, float x2, float y2, Rgba c) {
    const Vertex a{x0, y0, 0, 0, c, {0, 0, 0, 0}, kSolid, 0}, b{x1, y1, 0, 0, c, {0, 0, 0, 0}, kSolid, 0},
        d{x2, y2, 0, 0, c, {0, 0, 0, 0}, kSolid, 0};
    verts_.insert(verts_.end(), {a, b, d});
    // A thin smoothed line along each edge hides the steps of the fill.
    const Rgba edge{c.r, c.g, c.b, c.a * 0.5f};
    const float px[3] = {x0, x1, x2}, py[3] = {y0, y1, y2};
    for (int i = 0; i < 3; ++i) {
        const int j = (i + 1) % 3;
        if (px[i] != px[j] && py[i] != py[j]) line(px[i], py[i], px[j], py[j], 1.0f, edge);
    }
}

void TextRenderer::line(float x0, float y0, float x1, float y1, float width, Rgba color) {
    const float dx = x1 - x0, dy = y1 - y0;
    const float len = std::sqrt(dx * dx + dy * dy);
    if (len < 1e-3f) return;
    if (dx == 0 || dy == 0) {
        // Along an axis: whole pixels, no smoothing needed.
        const float w = std::max(1.0f, std::floor(width + 0.25f));
        if (dy == 0) rect(std::min(x0, x1), std::round(y0 - w * 0.5f), len, w, color);
        else rect(std::round(x0 - w * 0.5f), std::min(y0, y1), w, len, color);
        return;
    }
    const float ux = dx / len, uy = dy / len, half = width * 0.5f + 1.0f;
    const float nx = -uy * half, ny = ux * half;
    auto vertex = [&](float along, float side) {
        return Vertex{x0 + ux * along + nx * side, y0 + uy * along + ny * side, along, side * half, color, {width * 0.5f, len, 0, 0}, kLine, 0};
    };
    const Vertex a = vertex(-1, 1), b = vertex(len + 1, 1), d = vertex(len + 1, -1), e = vertex(-1, -1);
    verts_.insert(verts_.end(), {a, b, d, a, d, e});
}

void TextRenderer::circle(float cx, float cy, float radius, float width, Rgba color) { arc(cx, cy, radius, 0, 2 * kPiF, width, color); }

void TextRenderer::arc(float cx, float cy, float radius, float fromAngle, float toAngle, float width, Rgba color) {
    if (toAngle < fromAngle) std::swap(fromAngle, toAngle);
    const float span = std::min(toAngle - fromAngle, 2 * kPiF), reach = radius + width * 0.5f + 1.0f;
    // The box round the arc: its ends, and the points where it crosses the axes.
    float minX = -reach, maxX = reach, minY = -reach, maxY = reach;
    if (span < 2 * kPiF - 1e-3f) {
        minX = minY = 1e9f;
        maxX = maxY = -1e9f;
        const float inner = std::max(0.0f, radius - width * 0.5f - 1.0f);
        auto add = [&](float angle) {
            for (float r : {inner, reach}) {
                const float px = std::cos(angle) * r, py = std::sin(angle) * r;
                minX = std::min(minX, px - 1); maxX = std::max(maxX, px + 1);
                minY = std::min(minY, py - 1); maxY = std::max(maxY, py + 1);
            }
        };
        add(fromAngle);
        add(toAngle);
        for (float q = std::ceil(fromAngle / (kPiF * 0.5f)) * (kPiF * 0.5f); q < toAngle; q += kPiF * 0.5f) add(q);
    }
    quad(cx + minX, cy + minY, maxX - minX, maxY - minY, minX, minY, maxX, maxY, color, kArc, radius, width * 0.5f, (fromAngle + toAngle) * 0.5f,
         span * 0.5f);
}

void TextRenderer::disc(float cx, float cy, float radius, Rgba color) {
    box(cx - radius, cy - radius, 2 * radius, 2 * radius, {radius, 0}, color, color);
}

void TextRenderer::boxQuad(float x, float y, float w, float h, float margin, Corners corners, float kind, float p3, Rgba top, Rgba bottom) {
    const float hx = w * 0.5f, hy = h * 0.5f, radius = std::min(corners.radius, std::min(hx, hy));
    const float x0 = x - margin, y0 = y - margin, x1 = x + w + margin, y1 = y + h + margin;
    auto vertex = [&](float px, float py, Rgba c) {
        return Vertex{px, py, px - (x + hx), py - (y + hy), c, {hx, hy, radius, p3}, kind, corners.cut};
    };
    const Vertex a = vertex(x0, y0, top), b = vertex(x1, y0, top), d = vertex(x0, y1, bottom), e = vertex(x1, y1, bottom);
    verts_.insert(verts_.end(), {a, b, d, b, e, d});
}

void TextRenderer::box(float x, float y, float w, float h, Corners corners, Rgba top, Rgba bottom) {
    boxQuad(x, y, w, h, 1.0f, corners, kBoxFill, 0, top, bottom);
}

void TextRenderer::boxOutline(float x, float y, float w, float h, Corners corners, float width, Rgba color) {
    boxQuad(x, y, w, h, 1.0f, corners, kBoxLine, width, color, color);
}

void TextRenderer::boxGlow(float x, float y, float w, float h, Corners corners, float spread, Rgba color) {
    boxQuad(x, y, w, h, spread + 1.0f, corners, kBoxGlow, std::max(spread, 1.0f), color, color);
}

void TextRenderer::panel(float x, float y, const std::vector<std::string>& lines, Rgba textColor, int screenW, int screenH) {
    float widest = 0;
    for (const auto& l : lines) widest = std::max(widest, columnTextWidth(l, {}));
    const float pad = std::round(10.0f * scale_), lh = float(lineHeight());
    const float w = widest + 2 * pad, h = float(lines.size()) * lh + 2 * pad;
    x = std::round(std::clamp(x, 2.0f, std::max(2.0f, float(screenW) - w - 2.0f)));
    y = std::round(std::clamp(y, 2.0f, std::max(2.0f, float(screenH) - h - 2.0f)));
    const Corners corners{2.0f, std::round(8.0f * scale_)};
    box(x, y, w, h, corners, {0.030f, 0.065f, 0.105f, 0.86f}, {0.012f, 0.030f, 0.055f, 0.90f});
    boxOutline(x, y, w, h, corners, 1.0f, {0.40f, 0.90f, 1.0f, 0.32f});
    float ty = y + pad;
    for (size_t i = 0; i < lines.size(); ++i) {
        columnText(x + pad, ty, lines[i], i == 0 ? Rgba{0.40f, 0.90f, 1.0f, 1.0f} : textColor, {i == 0 ? FontFace::SemiBold : FontFace::Medium, 0, 0, 0});
        ty += lh;
    }
}

void TextRenderer::flush(int screenW, int screenH) {
    if (verts_.empty()) return;
    glDisable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glUseProgram(program_);
    glUniform2f(screenLoc_, float(screenW), float(screenH));
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, texture_);
    glUniform1i(atlasLoc_, 0);
    glBindVertexArray(vao_);
    glBindBuffer(GL_ARRAY_BUFFER, vbo_);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(verts_.size() * sizeof(Vertex)), verts_.data(), GL_STREAM_DRAW);
    glDrawArrays(GL_TRIANGLES, 0, GLsizei(verts_.size()));
    glBindVertexArray(0);
    verts_.clear();
    if (atlasFull_) {
        // Too many sizes were asked for (a window being resized): forget them all and start again.
        instances_.clear();
        shelfX_ = shelfY_ = shelfH_ = 0;
        atlasFull_ = false;
    }
}

}  // namespace wx
