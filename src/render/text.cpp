#include "render/text.h"

#include <algorithm>
#include <cmath>
#include <cstddef>

#include "render/font_data.h"
#include "render/gl_util.h"

namespace wx {

namespace {
const char* kVs = R"(#version 450 core
layout(location=0) in vec2 aPos; layout(location=1) in vec2 aUv; layout(location=2) in vec4 aCol;
uniform vec2 uScreen;
out vec2 vUv; out vec4 vCol;
void main() {
    vUv = aUv; vCol = aCol;
    gl_Position = vec4(aPos.x / uScreen.x * 2.0 - 1.0, 1.0 - aPos.y / uScreen.y * 2.0, 0.0, 1.0);
})";
const char* kFs = R"(#version 450 core
in vec2 vUv; in vec4 vCol;
uniform sampler2D uAtlas;
out vec4 oCol;
void main() { oCol = vec4(vCol.rgb, vCol.a * texture(uAtlas, vUv).r); })";
}  // namespace

TextRenderer::TextRenderer() {
    program_ = makeProgram("text", kVs, kFs);
    glGenTextures(1, &texture_);
    glBindTexture(GL_TEXTURE_2D, texture_);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, font::kAtlasW, font::kAtlasH, 0, GL_RED, GL_UNSIGNED_BYTE, font::kAtlas);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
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
    glBindVertexArray(0);
}

TextRenderer::~TextRenderer() {
    glDeleteProgram(program_);
    glDeleteTextures(1, &texture_);
    glDeleteBuffers(1, &vbo_);
    glDeleteVertexArrays(1, &vao_);
}

int TextRenderer::charWidth() const { return font::kCellW; }
int TextRenderer::lineHeight() const { return font::kCellH; }
int TextRenderer::textWidth(const std::string& s) const { return int(s.size()) * font::kCellW; }

void TextRenderer::quad(float x, float y, float w, float h, int glyph, Rgba c) {
    float u0 = float(glyph % font::kCols) / font::kCols, v0 = float(glyph / font::kCols) / font::kRows;
    float u1 = u0 + 1.0f / font::kCols, v1 = v0 + 1.0f / font::kRows;
    if (glyph == 95) {   // solid block: sample its centre only
        u0 = u1 = (u0 + u1) * 0.5f;
        v0 = v1 = (v0 + v1) * 0.5f;
    }
    Vertex a{x, y, u0, v0, c}, b{x + w, y, u1, v0, c}, d{x, y + h, u0, v1, c}, e{x + w, y + h, u1, v1, c};
    verts_.insert(verts_.end(), {a, b, d, b, e, d});
}

void TextRenderer::rect(float x, float y, float w, float h, Rgba color) { quad(x, y, w, h, 95, color); }

void TextRenderer::shape(float x0, float y0, float x1, float y1, float x2, float y2, float x3, float y3, Rgba c) {
    // The solid block of the atlas, sampled at its centre.
    const float u = (float(95 % font::kCols) + 0.5f) / font::kCols, v = (float(95 / font::kCols) + 0.5f) / font::kRows;
    Vertex a{x0, y0, u, v, c}, b{x1, y1, u, v, c}, d{x2, y2, u, v, c}, e{x3, y3, u, v, c};
    verts_.insert(verts_.end(), {a, b, d, a, d, e});
}

void TextRenderer::line(float x0, float y0, float x1, float y1, float width, Rgba color) {
    float dx = x1 - x0, dy = y1 - y0;
    float len = std::sqrt(dx * dx + dy * dy);
    if (len < 1e-3f) return;
    float nx = -dy / len * width * 0.5f, ny = dx / len * width * 0.5f;
    shape(x0 + nx, y0 + ny, x1 + nx, y1 + ny, x1 - nx, y1 - ny, x0 - nx, y0 - ny, color);
}

void TextRenderer::circle(float cx, float cy, float radius, float width, Rgba color) {
    const int segments = 40;
    for (int i = 0; i < segments; ++i) {
        float a0 = 6.2831853f * float(i) / segments, a1 = 6.2831853f * float(i + 1) / segments;
        line(cx + std::cos(a0) * radius, cy + std::sin(a0) * radius, cx + std::cos(a1) * radius, cy + std::sin(a1) * radius, width, color);
    }
}

void TextRenderer::text(float x, float y, const std::string& s, Rgba color) {
    x = float(int(x));
    y = float(int(y));
    for (char ch : s) {
        int code = static_cast<unsigned char>(ch);
        if (code > 32 && code < 127) quad(x, y, float(font::kCellW), float(font::kCellH), code - 32, color);
        x += float(font::kCellW);
    }
}

void TextRenderer::panel(float x, float y, const std::vector<std::string>& lines, Rgba textColor, int screenW, int screenH) {
    int widest = 0;
    for (const auto& l : lines) widest = std::max(widest, textWidth(l));
    const float pad = 8.0f;
    float w = float(widest) + 2 * pad, h = float(lines.size()) * float(lineHeight()) + 2 * pad;
    x = std::clamp(x, 2.0f, std::max(2.0f, float(screenW) - w - 2.0f));
    y = std::clamp(y, 2.0f, std::max(2.0f, float(screenH) - h - 2.0f));
    rect(x, y, w, h, {0.02f, 0.05f, 0.10f, 0.82f});
    rect(x, y, w, 1, {0.35f, 0.75f, 1.0f, 0.9f});
    rect(x, y + h - 1, w, 1, {0.35f, 0.75f, 1.0f, 0.4f});
    float ty = y + pad;
    for (size_t i = 0; i < lines.size(); ++i) {
        text(x + pad, ty, lines[i], i == 0 ? Rgba{1.0f, 0.92f, 0.6f, 1.0f} : textColor);
        ty += float(lineHeight());
    }
}

void TextRenderer::flush(int screenW, int screenH) {
    if (verts_.empty()) return;
    glDisable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glUseProgram(program_);
    glUniform2f(glGetUniformLocation(program_, "uScreen"), float(screenW), float(screenH));
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, texture_);
    setInt(program_, "uAtlas", 0);
    glBindVertexArray(vao_);
    glBindBuffer(GL_ARRAY_BUFFER, vbo_);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(verts_.size() * sizeof(Vertex)), verts_.data(), GL_STREAM_DRAW);
    glDrawArrays(GL_TRIANGLES, 0, GLsizei(verts_.size()));
    glBindVertexArray(0);
    verts_.clear();
}

}  // namespace wx
