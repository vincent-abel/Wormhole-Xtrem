// 2D overlay: text and antialiased shapes, in pixel coordinates (origin top-left). Everything queued
// is drawn in order by flush(), in one batch. The typeface is kept as outlines (font_data.h) and
// rasterised here at the sizes asked for, so text is sharp at any window size. The styled widgets
// built from these primitives (panels, buttons, gauges...) are in ui/hud_style.h.
#pragma once
#include <epoxy/gl.h>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace wx {

struct Rgba {
    float r, g, b, a;
};

enum class FontFace { Medium, SemiBold };

// How a piece of text is drawn.
struct TextStyle {
    FontFace face = FontFace::Medium;
    float size = 0;        // height of the em square in pixels; 0: the default size, which follows the scale
    float tracking = 0;    // extra space between letters, in pixels
    float halo = 0;        // 0..1: a dark halo behind the letters, to read them over a bright picture
};

// The corners of a box: rounded by `radius`, and its top-left and bottom-right ones cut by `cut`.
struct Corners {
    float radius = 0, cut = 0;
};

class TextRenderer {
public:
    TextRenderer();
    ~TextRenderer();
    TextRenderer(const TextRenderer&) = delete;
    TextRenderer& operator=(const TextRenderer&) = delete;

    // The default text is 18 pixels high times this factor; set it from the window's size.
    void setScale(float scale);
    float scale() const { return scale_; }

    // Default text: the width of a digit, the height of a line, the width of a string.
    int charWidth() const;
    int lineHeight() const;
    int textWidth(const std::string& s) const;
    float textWidth(std::string_view s, const TextStyle& style) const;
    float lineHeight(const TextStyle& style) const;

    // Text; (x, y) is the top-left corner of its line.
    void text(float x, float y, const std::string& s, Rgba color);
    void text(float x, float y, std::string_view s, Rgba color, const TextStyle& style);
    // Text laid out for a fixed pitch (columns padded with spaces): each run of words that follows two
    // or more spaces starts on its column, one digit wide, so tables stay aligned. Returns the width.
    float columnText(float x, float y, std::string_view s, Rgba color, const TextStyle& style);
    float columnTextWidth(std::string_view s, const TextStyle& style) const;

    // A filled rectangle with hard edges, on whole pixels.
    void rect(float x, float y, float w, float h, Rgba color);
    // An antialiased line of the given width; horizontal and vertical ones are kept on whole pixels.
    void line(float x0, float y0, float x1, float y1, float width, Rgba color);
    // A filled four-sided shape (corners in order) and a filled triangle; the triangle's edges are smoothed.
    void shape(float x0, float y0, float x1, float y1, float x2, float y2, float x3, float y3, Rgba color);
    void triangle(float x0, float y0, float x1, float y1, float x2, float y2, Rgba color);
    // A ring, and a part of one: angles in radians, 0 to the right, growing clockwise on screen.
    void circle(float cx, float cy, float radius, float width, Rgba color);
    void arc(float cx, float cy, float radius, float fromAngle, float toAngle, float width, Rgba color);
    void disc(float cx, float cy, float radius, Rgba color);
    // A box with smoothed corners: filled (top colour to bottom colour), its outline (drawn inside its
    // edge), and a soft light spreading outside its edge.
    void box(float x, float y, float w, float h, Corners corners, Rgba top, Rgba bottom);
    void boxOutline(float x, float y, float w, float h, Corners corners, float width, Rgba color);
    void boxGlow(float x, float y, float w, float h, Corners corners, float spread, Rgba color);

    // A plain panel with one line of text per entry, the first as its title; kept inside the screen.
    // (ui::Canvas::infoPanel is the styled version; this one stays for simple callers.)
    void panel(float x, float y, const std::vector<std::string>& lines, Rgba textColor, int screenW, int screenH);
    // Draws everything queued since the last flush.
    void flush(int screenW, int screenH);

private:
    struct Vertex {
        float x, y, u, v;
        Rgba c;
        float p[4];
        float kind, extra;
    };
    struct Glyph {
        float u0 = 0, v0 = 0, u1 = 0, v1 = 0;   // in the atlas
        float left = 0, top = 0, w = 0, h = 0;   // the picture, from the pen on the baseline
        float advance = 0;
    };
    struct Instance {                            // one face at one size
        std::vector<Glyph> glyphs;
        float lineHeight = 0, baseline = 0;
    };
    const Instance& instance(const TextStyle& style) const;
    void quad(float x, float y, float w, float h, float u0, float v0, float u1, float v1, Rgba c, float kind, float p0 = 0,
              float p1 = 0, float p2 = 0, float p3 = 0, float extra = 0);
    void boxQuad(float x, float y, float w, float h, float margin, Corners corners, float kind, float p3, Rgba top, Rgba bottom);

    std::vector<Vertex> verts_;
    float scale_ = 1.0f;
    GLuint program_ = 0, vao_ = 0, vbo_ = 0, texture_ = 0;
    GLint screenLoc_ = -1, atlasLoc_ = -1;
    // The atlas of rasterised glyphs fills up shelf by shelf; when full it is emptied after the next flush.
    mutable std::map<std::pair<int, int>, Instance> instances_;
    mutable int shelfX_ = 0, shelfY_ = 0, shelfH_ = 0;
    mutable bool atlasFull_ = false;
};

}  // namespace wx
