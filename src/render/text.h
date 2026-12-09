// 2D overlay: monospace text and translucent panels, in pixel coordinates (origin top-left).
#pragma once
#include <epoxy/gl.h>
#include <string>
#include <vector>

namespace wx {

struct Rgba {
    float r, g, b, a;
};

class TextRenderer {
public:
    TextRenderer();
    ~TextRenderer();
    TextRenderer(const TextRenderer&) = delete;
    TextRenderer& operator=(const TextRenderer&) = delete;

    int charWidth() const;
    int lineHeight() const;
    int textWidth(const std::string& s) const;

    void rect(float x, float y, float w, float h, Rgba color);
    // A straight line of the given width, and a filled four-sided shape (corners in order).
    void line(float x0, float y0, float x1, float y1, float width, Rgba color);
    void shape(float x0, float y0, float x1, float y1, float x2, float y2, float x3, float y3, Rgba color);
    void circle(float cx, float cy, float radius, float width, Rgba color);
    void text(float x, float y, const std::string& s, Rgba color);
    // A panel with one line of text per entry; returns its height. The panel is kept inside the screen.
    void panel(float x, float y, const std::vector<std::string>& lines, Rgba textColor, int screenW, int screenH);
    // Draws everything queued since the last flush.
    void flush(int screenW, int screenH);

private:
    struct Vertex {
        float x, y, u, v;
        Rgba c;
    };
    void quad(float x, float y, float w, float h, int glyph, Rgba c);
    std::vector<Vertex> verts_;
    GLuint program_ = 0, vao_ = 0, vbo_ = 0, texture_ = 0;
};

}  // namespace wx
