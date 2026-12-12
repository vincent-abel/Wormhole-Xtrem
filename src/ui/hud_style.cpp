#include "ui/hud_style.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>

namespace wx::ui {

namespace {
constexpr float kPi = 3.14159265f;

Rgba fade(Rgba c, float a) { return {c.r, c.g, c.b, c.a * a}; }
Rgba mix(Rgba a, Rgba b, float t) { return {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t, a.a + (b.a - a.a) * t}; }

std::string upper(std::string_view s) {
    std::string out(s);
    for (char& ch : out) ch = char(std::toupper(static_cast<unsigned char>(ch)));
    return out;
}

std::string_view trim(std::string_view s) {
    while (!s.empty() && s.front() == ' ') s.remove_prefix(1);
    while (!s.empty() && s.back() == ' ') s.remove_suffix(1);
    return s;
}

// The em size of each text style at 1080p, and the space added between its letters.
struct TypeSpec {
    FontFace face;
    float size, tracking;
};
TypeSpec spec(Type type) {
    switch (type) {
        case Type::Small: return {FontFace::Medium, 15.0f, 0.0f};
        case Type::Label: return {FontFace::SemiBold, 13.5f, 1.6f};
        case Type::Title: return {FontFace::SemiBold, 21.0f, 1.2f};
        case Type::Value: return {FontFace::SemiBold, 24.0f, 0.0f};
        case Type::Display: return {FontFace::SemiBold, 46.0f, 9.0f};
        case Type::Body: break;
    }
    return {FontFace::Medium, 18.0f, 0.0f};
}
}  // namespace

float Canvas::scaleFor(int width, int height) {
    // Proportional to the height from 1080p up; below, text shrinks more slowly so that it stays
    // readable, until the window is too small for the menus. A narrow window scales down too.
    const float w = float(width), h = float(height);
    float s = std::max(h / 1080.0f, std::min(0.78f, h / 880.0f));
    s = std::min(s, std::max(w / 1560.0f, 0.5f));
    return std::clamp(s, 0.5f, 4.0f);
}

void Canvas::begin(int width, int height, double seconds) {
    w_ = float(width);
    h_ = float(height);
    scale_ = scaleFor(width, height);
    r_.setScale(scale_);
    dt_ = std::clamp(seconds - now_, 0.0, 0.1);
    now_ = seconds;
    if (eased_.size() > 512) std::erase_if(eased_, [&](const auto& e) { return now_ - e.second.touched > 2.0; });
}

float Canvas::px(float units) const {
    if (units == 0) return 0;
    const float v = std::max(1.0f, std::round(std::fabs(units) * scale_));
    return units < 0 ? -v : v;
}

Rgba Canvas::tone(Tone tone, float alpha) const {
    switch (tone) {
        case Tone::Text: return {0.90f, 0.95f, 1.00f, alpha};
        case Tone::Dim: return {0.56f, 0.70f, 0.81f, alpha};
        case Tone::Warn: return {1.00f, 0.74f, 0.30f, alpha};
        case Tone::Danger: return {1.00f, 0.38f, 0.32f, alpha};
        case Tone::Accent: break;
    }
    return {0.40f, 0.90f, 1.00f, alpha};
}

float Canvas::eased(std::string_view key, float target, float rate) {
    auto [it, fresh] = eased_.try_emplace(std::string(key));
    Eased& e = it->second;
    // Seen for the first time, or again after a while: it is there at once, no sweep from zero.
    if (fresh || now_ - e.touched > 0.5) e.value = target;
    else e.value += (target - e.value) * std::min(1.0f, rate * float(dt_));
    e.touched = now_;
    return e.value;
}

float Canvas::appear(std::string_view key, std::string_view content, float seconds) {
    Appear& a = appear_[std::string(key)];
    if (a.content != content) {
        a.content = std::string(content);
        a.since = now_;
    }
    const float t = seconds > 0 ? std::clamp(float(now_ - a.since) / seconds, 0.0f, 1.0f) : 1.0f;
    return t * t * (3.0f - 2.0f * t);
}

TextStyle Canvas::style(Type type, bool halo) const {
    const TypeSpec s = spec(type);
    return {s.face, std::max(8.0f, std::round(s.size * scale_)), std::round(s.tracking * scale_), halo ? 1.0f : 0.0f};
}

float Canvas::textWidth(std::string_view s, Type type) const {
    return type == Type::Label ? r_.textWidth(upper(s), style(type)) : r_.textWidth(s, style(type));
}
float Canvas::lineHeight(Type type) const { return r_.lineHeight(style(type)); }

void Canvas::text(float x, float y, std::string_view s, Type type, Rgba color, Align align, bool halo) {
    const std::string capitals = type == Type::Label ? upper(s) : std::string();
    if (type == Type::Label) s = capitals;
    const TextStyle st = style(type, halo);
    if (align != Align::Left) {
        const float w = r_.textWidth(s, st);
        x -= align == Align::Centre ? std::round(w * 0.5f) : w;
    }
    r_.text(x, y, s, color, st);
}

std::string Canvas::fit(std::string_view s, float width, Type type, bool keepEnd) const {
    if (textWidth(s, type) <= width) return std::string(s);
    std::string out(s);
    while (!out.empty() && textWidth(out, type) + textWidth("...", type) > width) {
        if (keepEnd) out.erase(out.begin());
        else out.pop_back();
    }
    return keepEnd ? "..." + out : out + "...";
}

float Canvas::tagWidth(std::string_view name, std::string_view detail) const {
    return textWidth(name, Type::Body) + (detail.empty() ? 0.0f : px(8) + textWidth(detail, Type::Small));
}

float Canvas::tag(float x, float y, std::string_view name, std::string_view detail, Tone tn, Align align, float opacity) {
    const float w = tagWidth(name, detail);
    if (align != Align::Left) x -= align == Align::Centre ? std::round(w * 0.5f) : w;
    text(x, y, name, Type::Body, tone(tn, opacity), Align::Left, true);
    if (!detail.empty()) {
        // The smaller text sits on the same baseline as the name.
        const float drop = std::round(0.975f * (style(Type::Body).size - style(Type::Small).size));
        text(x + textWidth(name, Type::Body) + px(8), y + drop, detail, Type::Small, tone(tn == Tone::Dim ? Tone::Dim : tn, opacity * 0.82f), Align::Left, true);
    }
    return w;
}

void Canvas::scrim(float opacity) { r_.rect(0, 0, w_, h_, {0.0f, 0.012f, 0.03f, opacity}); }

void Canvas::panel(const Rect& in, float opacity, bool lit) {
    const Rect r{std::round(in.x), std::round(in.y), std::round(in.w), std::round(in.h)};
    const float cut = std::min(px(10), std::min(r.w, r.h) * 0.3f);
    const Corners corners{px(2), cut};
    r_.boxGlow(r.x, r.y + px(3), r.w, r.h, corners, px(20), {0.0f, 0.0f, 0.0f, 0.34f * opacity});
    if (lit) r_.boxGlow(r.x, r.y, r.w, r.h, corners, px(30), tone(Tone::Accent, 0.10f));
    r_.box(r.x, r.y, r.w, r.h, corners, {0.036f, 0.078f, 0.118f, opacity}, {0.010f, 0.028f, 0.052f, std::min(1.0f, opacity + 0.06f)});
    r_.boxOutline(r.x, r.y, r.w, r.h, corners, 1.0f, tone(Tone::Accent, lit ? 0.42f : 0.26f));
    // The two cut corners are picked out: the signature of every panel.
    const float t = std::max(1.5f, 1.5f * scale_);
    r_.line(r.x + 0.5f, r.y + cut + 0.5f, r.x + cut + 0.5f, r.y + 0.5f, t, tone(Tone::Accent, 0.95f));
    r_.line(r.x + r.w - cut - 0.5f, r.y + r.h - 0.5f, r.x + r.w - 0.5f, r.y + r.h - cut - 0.5f, t, tone(Tone::Accent, 0.95f));
}

float Canvas::windowHeader() const { return px(54); }

Rect Canvas::window(const Rect& r, std::string_view title, std::string_view note) {
    panel(r, 0.90f, true);
    const float pad = px(24), header = windowHeader();
    const float ty = r.y + std::round((header - lineHeight(Type::Title)) * 0.5f) + px(2);
    text(r.x + pad, ty, upper(title), Type::Title, tone(Tone::Accent));
    if (!note.empty())
        text(r.x + r.w - pad, ty + std::round(0.975f * (style(Type::Title).size - style(Type::Small).size)), note, Type::Small, tone(Tone::Dim), Align::Right);
    const float ly = std::round(r.y + header);
    r_.rect(r.x + pad, ly, r.w - 2 * pad, 1, tone(Tone::Accent, 0.20f));
    r_.rect(r.x + pad, ly - px(1), px(64), px(2), tone(Tone::Accent, 0.95f));
    return {r.x + pad, ly + px(16), r.w - 2 * pad, r.h - header - px(16) - px(20)};
}

Rect Canvas::headline(float cx, float y, Icon ic, std::string_view title, std::string_view sub) {
    const float iconSize = px(18), gap = px(9), padX = px(26);
    const float titleW = textWidth(title, Type::Title), subW = textWidth(sub, Type::Small);
    const float lhTitle = lineHeight(Type::Title), lhSub = lineHeight(Type::Small);
    const float w = std::max(iconSize + gap + titleW, subW) + 2 * padX, h = px(9) + lhTitle + (sub.empty() ? 0.0f : lhSub) + px(9);
    const Rect r{std::round(cx - w * 0.5f), std::round(y), std::round(w), h};
    panel(r, 0.68f);
    const float tx = std::round(cx - (iconSize + gap + titleW) * 0.5f), ty = r.y + px(9);
    icon(ic, tx + iconSize * 0.5f, ty + lhTitle * 0.5f, iconSize, tone(Tone::Accent));
    text(tx + iconSize + gap, ty, title, Type::Title, tone(Tone::Text));
    if (!sub.empty()) text(cx, ty + lhTitle, sub, Type::Small, tone(Tone::Dim), Align::Centre);
    return r;
}

void Canvas::button(const Rect& in, std::string_view label, std::string_view value, bool hot, Tone valueTone, bool valueIsKey) {
    const Rect r{std::round(in.x), std::round(in.y), std::round(in.w), std::round(in.h)};
    const float k = eased("button:" + std::to_string(int(r.x)) + ":" + std::to_string(int(r.y)), hot ? 1.0f : 0.0f, 18.0f);
    const float cut = std::min(px(7), r.h * 0.3f);
    const Corners corners{px(2), cut};
    if (k > 0.01f) r_.boxGlow(r.x, r.y, r.w, r.h, corners, px(12), tone(Tone::Accent, 0.16f * k));
    r_.box(r.x, r.y, r.w, r.h, corners, mix({0.060f, 0.110f, 0.155f, 0.62f}, {0.10f, 0.36f, 0.48f, 0.94f}, k),
           mix({0.040f, 0.082f, 0.122f, 0.62f}, {0.05f, 0.21f, 0.31f, 0.94f}, k));
    r_.boxOutline(r.x, r.y, r.w, r.h, corners, 1.0f, tone(Tone::Accent, 0.10f + 0.62f * k));
    if (k > 0.01f) r_.rect(r.x, r.y + cut, px(3), r.h - cut, tone(Tone::Accent, k));
    const float ty = r.y + std::round((r.h - lineHeight(Type::Body)) * 0.5f);
    text(r.x + px(18), ty, label, Type::Body, mix({0.76f, 0.85f, 0.93f, 1.0f}, {1.0f, 1.0f, 1.0f, 1.0f}, k));
    if (value.empty()) return;
    const float right = r.x + r.w - px(16);
    if (valueIsKey) {
        const float sy = r.y + std::round((r.h - lineHeight(Type::Small)) * 0.5f);
        if (valueTone == Tone::Accent) keycap(right - keycapWidth(value), sy, value);
        else {
            // A key that needs attention keeps the keycap's shape, in the colour of its tone.
            const float w = keycapWidth(value), h = lineHeight(Type::Small) + px(2);
            r_.box(right - w, sy - px(1), w, h, {px(3), 0}, tone(valueTone, 0.14f), tone(valueTone, 0.14f));
            r_.boxOutline(right - w, sy - px(1), w, h, {px(3), 0}, 1.0f, tone(valueTone, 0.70f));
            r_.text(std::round(right - w * 0.5f - r_.textWidth(value, {FontFace::SemiBold, style(Type::Small).size, 0, 0}) * 0.5f), sy, value,
                    tone(valueTone), {FontFace::SemiBold, style(Type::Small).size, 0, 0});
        }
    } else {
        text(right, ty, value, Type::Body, valueTone == Tone::Accent ? mix(tone(Tone::Accent), tone(Tone::Text), k * 0.6f) : tone(valueTone), Align::Right);
    }
}

void Canvas::slider(const Rect& track, float fraction, bool hot) {
    fraction = std::clamp(fraction, 0.0f, 1.0f);
    const float cy = std::round(track.y + track.h * 0.5f), t = px(3), x = std::round(track.x), w = std::round(track.w);
    r_.rect(x, cy - std::floor(t * 0.5f), w, t, {0.30f, 0.48f, 0.58f, 0.40f});
    r_.rect(x, cy - std::floor(t * 0.5f), std::round(w * fraction), t, tone(Tone::Accent));
    for (int i = 0; i <= 4; ++i) r_.rect(x + std::round(w * float(i) * 0.25f) - (i == 4 ? 1.0f : 0.0f), cy + t, 1, px(3), tone(Tone::Accent, 0.35f));
    const float kx = x + std::round(w * fraction), kw = px(8), kh = px(18);
    r_.boxGlow(kx - kw * 0.5f, cy - kh * 0.5f, kw, kh, {px(2), 0}, px(8), tone(Tone::Accent, hot ? 0.40f : 0.18f));
    r_.box(kx - kw * 0.5f, cy - kh * 0.5f, kw, kh, {px(2), 0}, tone(Tone::Text), tone(Tone::Text));
}

void Canvas::progress(const Rect& r, float fraction, Tone tn) {
    fraction = std::clamp(fraction, 0.0f, 1.0f);
    const float x = std::round(r.x), y = std::round(r.y), w = std::round(r.w), h = std::max(1.0f, std::round(r.h));
    r_.rect(x, y, w, h, {0.30f, 0.50f, 0.60f, 0.30f});
    if (fraction <= 0) return;
    const float fw = std::round(w * fraction);
    r_.rect(x, y, fw, h, tone(tn));
    r_.boxGlow(x + fw - px(3), y - px(1), px(3), h + px(2), {1, 0}, px(8), tone(tn, 0.55f));
}

float Canvas::keycapWidth(std::string_view key) const {
    const TextStyle st{FontFace::SemiBold, style(Type::Small).size, 0, 0};
    return std::max(r_.textWidth(key, st) + px(12), lineHeight(Type::Small) + px(2));
}

float Canvas::keycap(float x, float y, std::string_view key, float opacity) {
    const TextStyle st{FontFace::SemiBold, style(Type::Small).size, 0, 0};
    const float w = keycapWidth(key), h = lineHeight(Type::Small) + px(2);
    x = std::round(x);
    y = std::round(y);
    r_.box(x, y - px(1), w, h, {px(3), 0}, {0.05f, 0.16f, 0.22f, 0.80f * opacity}, {0.03f, 0.10f, 0.15f, 0.80f * opacity});
    r_.boxOutline(x, y - px(1), w, h, {px(3), 0}, 1.0f, tone(Tone::Accent, 0.55f * opacity));
    r_.text(x + std::round((w - r_.textWidth(key, st)) * 0.5f), y, key, tone(Tone::Accent, opacity), st);
    return w;
}

std::vector<Canvas::Segment> Canvas::parseHints(std::string_view line) const {
    std::vector<Segment> out;
    size_t i = 0;
    while (i < line.size()) {
        // A segment ends at three spaces in a row.
        size_t end = line.find("   ", i);
        if (end == std::string_view::npos) end = line.size();
        const std::string_view part = trim(line.substr(i, end - i));
        i = end;
        while (i < line.size() && line[i] == ' ') ++i;
        if (part.empty()) continue;
        Segment s;
        const size_t colon = part.find(": ");
        if (colon == std::string_view::npos || colon == 0) {
            s.what = part;
        } else {
            s.key = part.substr(0, colon);
            s.what = trim(part.substr(colon + 2));
            // A key name: short, and no word of it starts with a small letter ("Left Shift", "Q/R", "F1").
            s.cap = s.key.size() <= 16;
            bool wordStart = true;
            for (char ch : s.key) {
                if (wordStart && std::islower(static_cast<unsigned char>(ch))) s.cap = false;
                wordStart = ch == ' ' || ch == '/';
            }
        }
        out.push_back(s);
    }
    return out;
}

float Canvas::hintsWidth(std::string_view line) const {
    float w = 0;
    bool first = true;
    for (const Segment& s : parseHints(line)) {
        if (!first) w += px(22);
        first = false;
        if (s.cap) w += keycapWidth(s.key) + px(7);
        else if (!s.key.empty()) w += textWidth(s.key, Type::Small) + textWidth(":", Type::Small) + px(6);
        w += textWidth(s.what, Type::Small);
    }
    return w;
}

void Canvas::hints(float x, float y, std::string_view line, Align align, bool halo, float opacity) {
    if (align != Align::Left) {
        const float w = hintsWidth(line);
        x -= align == Align::Centre ? std::round(w * 0.5f) : w;
    }
    x = std::round(x);
    bool first = true;
    for (const Segment& s : parseHints(line)) {
        if (!first) x += px(22);
        first = false;
        if (s.cap) {
            x += keycap(x, y, s.key, opacity) + px(7);
        } else if (!s.key.empty()) {
            const std::string key = std::string(s.key) + ":";
            text(x, y, key, Type::Small, tone(Tone::Text, opacity), Align::Left, halo);
            x += textWidth(key, Type::Small) + px(6);
        }
        text(x, y, s.what, Type::Small, tone(s.key.empty() ? Tone::Text : Tone::Dim, opacity), Align::Left, halo);
        x += textWidth(s.what, Type::Small);
    }
}

Rect Canvas::infoPanel(float x, float y, const std::vector<std::string>& lines, Align align) {
    if (lines.empty()) return {x, y, 0, 0};
    // Where the values start: the first column at which every row has a word after a space, one row at
    // least being padded there (rows that start with spaces are sub-tables and are left alone).
    size_t split = 0;
    for (size_t k = 3; k < 28 && split == 0; ++k) {
        int rows = 0, padded = 0;
        bool all = true;
        for (size_t i = 1; i < lines.size() && all; ++i) {
            const std::string& l = lines[i];
            if (l.empty() || l[0] == ' ') continue;
            if (l.size() <= k || l[k - 1] != ' ' || l[k] == ' ') all = false;
            else {
                ++rows;
                if (l[k - 2] == ' ') ++padded;
            }
        }
        if (all && rows >= 2 && padded >= 1) split = k;
    }
    const TextStyle body = style(Type::Body), titleStyle{FontFace::SemiBold, body.size, 0, 0};
    const float lh = lineHeight(Type::Body), pad = px(16), gap = px(16);
    float labelW = 0, valueW = 0, wide = r_.textWidth(lines[0], titleStyle);
    auto isRow = [&](const std::string& l) { return split > 0 && !l.empty() && l[0] != ' ' && l.size() > split; };
    for (size_t i = 1; i < lines.size(); ++i) {
        const std::string& l = lines[i];
        if (isRow(l)) {
            labelW = std::max(labelW, r_.textWidth(trim(std::string_view(l).substr(0, split)), body));
            valueW = std::max(valueW, r_.columnTextWidth(std::string_view(l).substr(split), body));
        } else {
            wide = std::max(wide, r_.columnTextWidth(l, body));
        }
    }
    if (split > 0) wide = std::max(wide, labelW + gap + valueW);
    const float headH = lh + px(13);
    Rect r{x, y, wide + 2 * pad, pad * 0.75f + headH + float(lines.size() - 1) * lh + pad * 0.85f};
    if (align == Align::Right) r.x -= r.w;
    else if (align == Align::Centre) r.x -= r.w * 0.5f;
    r.x = std::round(std::clamp(r.x, px(6), std::max(px(6), w_ - r.w - px(6))));
    r.y = std::round(std::clamp(r.y, px(6), std::max(px(6), h_ - r.h - px(6))));
    r.w = std::round(r.w);
    r.h = std::round(r.h);
    panel(r, 0.88f);
    float ty = r.y + std::round(pad * 0.75f);
    r_.text(r.x + pad, ty, lines[0], tone(Tone::Accent), titleStyle);
    r_.rect(r.x + pad, ty + lh + px(5), r.w - 2 * pad, 1, tone(Tone::Accent, 0.20f));
    r_.rect(r.x + pad, ty + lh + px(4), px(36), px(2), tone(Tone::Accent, 0.95f));
    ty += headH;
    for (size_t i = 1; i < lines.size(); ++i, ty += lh) {
        const std::string& l = lines[i];
        if (isRow(l)) {
            r_.text(r.x + pad, ty, trim(std::string_view(l).substr(0, split)), tone(Tone::Dim), body);
            r_.columnText(r.x + pad + labelW + gap, ty, std::string_view(l).substr(split), tone(Tone::Text), body);
        } else {
            r_.columnText(r.x + pad, ty, l, tone(!l.empty() && l[0] == ' ' ? Tone::Dim : Tone::Text), body);
        }
    }
    return r;
}

void Canvas::notice(float cx, float y, std::string_view message, Tone tn, float visible) {
    if (visible <= 0.01f || message.empty()) return;
    const float lh = lineHeight(Type::Body), iconSize = px(16), gap = px(9), padX = px(18);
    const float w = std::round(iconSize + gap + textWidth(message, Type::Body) + 2 * padX), h = lh + px(16);
    const float x = std::round(cx - w * 0.5f), top = std::round(y - (1.0f - visible) * px(12));
    const float cut = px(8);
    const Corners corners{px(2), cut};
    r_.boxGlow(x, top + px(2), w, h, corners, px(16), {0.0f, 0.0f, 0.0f, 0.30f * visible});
    r_.box(x, top, w, h, corners, {0.036f, 0.078f, 0.118f, 0.80f * visible}, {0.010f, 0.028f, 0.052f, 0.86f * visible});
    r_.boxOutline(x, top, w, h, corners, 1.0f, tone(tn, 0.55f * visible));
    r_.rect(x, top + cut, px(3), h - cut, tone(tn, visible));
    const Tone textTone = tn == Tone::Accent || tn == Tone::Dim ? Tone::Text : tn;
    icon(tn == Tone::Warn || tn == Tone::Danger ? Icon::Warning : Icon::Info, x + padX + iconSize * 0.5f, top + h * 0.5f, iconSize, tone(tn, visible));
    text(x + padX + iconSize + gap, top + px(8), message, Type::Body, tone(textTone, visible));
}

void Canvas::glowLine(float x0, float y0, float x1, float y1, float width, Rgba color) {
    r_.line(x0 + 1, y0 + 1, x1 + 1, y1 + 1, width + 0.5f, {0.0f, 0.012f, 0.03f, 0.32f * color.a});
    if (x0 != x1 && y0 != y1) r_.line(x0, y0, x1, y1, width + px(3), fade(color, 0.10f));
    r_.line(x0, y0, x1, y1, width, color);
}

void Canvas::reticle(float cx, float cy) {
    cx = std::round(cx);
    cy = std::round(cy);
    const float thin = std::max(1.25f, 1.4f * scale_), t = std::max(1.0f, std::round(1.5f * scale_));
    const float ring = px(12), in = px(17), out = px(29);
    // A ring broken where the arms would meet it, the arms (left, right, top: the bottom is left open
    // for the flight path marker) and a dot.
    for (int q = 0; q < 4; ++q) {
        const float a = float(q) * kPi * 0.5f + kPi * 0.25f;
        r_.arc(cx + 1, cy + 1, ring, a - 0.52f, a + 0.52f, thin + 0.5f, {0.0f, 0.012f, 0.03f, 0.30f});
        r_.arc(cx, cy, ring, a - 0.52f, a + 0.52f, thin, tone(Tone::Accent, 0.55f));
    }
    glowLine(cx - out, cy, cx - in, cy, t, tone(Tone::Accent, 0.95f));
    glowLine(cx + in, cy, cx + out, cy, t, tone(Tone::Accent, 0.95f));
    glowLine(cx, cy - out, cx, cy - in, t, tone(Tone::Accent, 0.95f));
    // Short serifs at the outer ends of the side arms.
    r_.rect(cx - out, cy - px(3), t, px(6) + t - 1, tone(Tone::Accent, 0.70f));
    r_.rect(cx + out - t, cy - px(3), t, px(6) + t - 1, tone(Tone::Accent, 0.70f));
    r_.disc(cx, cy, std::max(1.2f, 1.5f * scale_), tone(Tone::Accent));
}

void Canvas::arcGauge(float cx, float cy, float radius, const ArcGauge& g) {
    const float half = 0.50f;                       // half the angle the arc covers, in radians
    const std::string key = std::string(g.left ? "gauge-left:" : "gauge-right:") + g.title;
    const float target = std::clamp(g.value, 0.0f, 1.0f);
    const float value = eased(key, target, 9.0f);
    // How fast the value moves, smoothed over a quarter of a second: the trend drawn on the scale. A
    // leap (a jump, a scene that starts) is not a trend: it starts again from there.
    Trend& trend = trends_[key];
    if (now_ - trend.touched > 0.5 || dt_ <= 0 || std::fabs(target - trend.last) > 0.04f) trend = {target, 0.0f, now_};
    else {
        trend.rate += ((target - trend.last) / float(dt_) - trend.rate) * std::min(1.0f, 4.0f * float(dt_));
        trend.last = target;
        trend.touched = now_;
    }
    // The angle of a point of the scale: the bottom of the arc is 0, its top 1.
    auto angle = [&](float at) { return g.left ? kPi - half + 2 * half * at : half - 2 * half * at; };
    auto point = [&](float a, float r, float& x, float& y) {
        x = cx + std::cos(a) * r;
        y = cy + std::sin(a) * r;
    };
    auto stroke = [&](float a, float r0, float r1, float width, Rgba c) {
        float x0, y0, x1, y1;
        point(a, r0, x0, y0);
        point(a, r1, x1, y1);
        glowLine(x0, y0, x1, y1, width, c);
    };
    const Rgba color = tone(g.tone);
    const float thin = std::max(1.25f, 1.5f * scale_), band = std::max(3.0f, 4.0f * scale_);
    const float edge = radius + px(6);              // the hairline the marks stand on
    const float a0 = angle(0), a1 = angle(1);

    // A dark bed for bright skies, the hairline, and the band: short segments, lit up to the value,
    // brighter towards it.
    r_.arc(cx, cy, radius, a0, a1, band + px(4), {0.0f, 0.02f, 0.04f, 0.16f});
    r_.arc(cx, cy, edge, a0, a1, thin, tone(Tone::Accent, 0.34f));
    r_.arc(cx, cy, radius, a0, std::lerp(a0, a1, value), band * 3.0f, fade(color, 0.08f));
    constexpr int kSegments = 30;
    const float gap = 0.5f * float(px(2)) / radius;
    for (int i = 0; i < kSegments; ++i) {
        const float from = float(i) / kSegments, to = float(i + 1) / kSegments;
        const float lit = std::clamp((value - from) / (to - from), 0.0f, 1.0f);
        r_.arc(cx, cy, radius, angle(from) + (g.left ? gap : -gap), angle(to) - (g.left ? gap : -gap), band, tone(Tone::Accent, 0.10f));
        if (lit <= 0) continue;
        const float strength = 0.35f + 0.65f * std::pow(to / std::max(value, 1e-3f), 2.0f);
        r_.arc(cx, cy, radius, angle(from) + (g.left ? gap : -gap), angle(from + (to - from) * lit) - (lit < 1 ? 0.0f : (g.left ? gap : -gap)), band,
               fade(color, std::min(1.0f, strength)));
    }
    // End caps across the scale.
    stroke(a0, radius - px(7), edge + px(5), thin, tone(Tone::Accent, 0.70f));
    stroke(a1, radius - px(7), edge + px(5), thin, tone(Tone::Accent, 0.70f));

    // The marks: long ones with their labels, short ones between.
    const float lhSmall = lineHeight(Type::Small);
    for (float at : g.minor) stroke(angle(at), edge, edge + px(5), std::max(1.0f, 1.2f * scale_), tone(Tone::Accent, 0.42f));
    for (const Tick& tick : g.ticks) {
        const float a = angle(tick.at);
        stroke(a, edge, edge + px(11), thin, tone(Tone::Accent, 0.80f));
        float tx, ty;
        point(a, edge + px(17), tx, ty);
        text(tx, ty - lhSmall * 0.5f, tick.label, Type::Small, tone(Tone::Text, 0.82f), g.left ? Align::Right : Align::Left, true);
    }

    // The trend: where the value will be in a second and a half if it keeps changing as it does,
    // drawn along the hairline from the needle.
    const float ahead = std::clamp(value + trend.rate * 1.5f, 0.0f, 1.0f);
    if (std::fabs(ahead - value) > 0.006f) {
        r_.arc(cx, cy, edge, angle(value), angle(ahead), thin + px(2), fade(color, 0.85f));
        float dx, dy;
        point(angle(ahead), edge, dx, dy);
        r_.disc(dx, dy, px(3), color);
    }

    // The second scale inside: a thin track, filled to its value, with a caret.
    if (g.inner >= 0) {
        const float ri = radius - px(26), at = std::clamp(g.inner, 0.0f, 1.0f);
        r_.arc(cx, cy, ri, a0, a1, px(2) + 2.0f, {0.0f, 0.02f, 0.04f, 0.30f});
        r_.arc(cx, cy, ri, a0, a1, px(2), tone(Tone::Accent, 0.14f));
        r_.arc(cx, cy, ri, a0, angle(at), px(2), tone(Tone::Accent, 0.62f));
        for (int i = 0; i <= 4; ++i) stroke(angle(float(i) * 0.25f), ri - px(4), ri - px(2), 1.0f, tone(Tone::Accent, 0.40f));
        stroke(angle(at), ri - px(5), ri + px(4), thin, tone(Tone::Text, 0.90f));
    }

    // The needle: a small arrow inside the band, pointing at it, and a bright stroke across it.
    {
        const float a = angle(value);
        float tipX, tipY, baseX, baseY;
        point(a, radius - px(5), tipX, tipY);
        point(a, radius - px(17), baseX, baseY);
        const float nx = -std::sin(a) * px(6), ny = std::cos(a) * px(6);
        r_.triangle(tipX + 1, tipY + 1, baseX + nx + 1, baseY + ny + 1, baseX - nx + 1, baseY - ny + 1, {0.0f, 0.012f, 0.03f, 0.35f});
        r_.triangle(tipX, tipY, baseX + nx, baseY + ny, baseX - nx, baseY - ny, color);
        stroke(a, radius - px(3), edge + px(2), thin + 0.5f, tone(Tone::Text));
    }

    // The read-out, in a small box under the lower end of the arc, joined to it by a thin line.
    float ex, ey;
    point(a0, radius, ex, ey);
    const size_t space = g.readout.rfind(' ');
    const std::string number = space == std::string::npos ? g.readout : g.readout.substr(0, space);
    const std::string unit = space == std::string::npos ? std::string() : g.readout.substr(space + 1);
    const float pad = px(12), lhLabel = lineHeight(Type::Label), lhValue = lineHeight(Type::Value);
    const float numberW = textWidth(number, Type::Value), unitW = unit.empty() ? 0.0f : px(6) + textWidth(unit, Type::Small);
    const float headW = textWidth(g.title, Type::Label) + (g.note.empty() ? 0.0f : px(14) + textWidth(g.note, Type::Small));
    const float w = std::round(std::max({px(150), numberW + unitW + 2 * pad, headW + 2 * pad})), h = std::round(px(8) + lhLabel + lhValue + px(4));
    const Rect box{std::round(g.left ? ex + px(10) - w : ex - px(10)), std::round(ey + px(26)), w, h};
    r_.line(std::round(ex) + 0.5f, ey + px(8), std::round(ex) + 0.5f, box.y, 1.0f, tone(Tone::Accent, 0.40f));
    panel(box, 0.58f);
    if (g.tone != Tone::Accent) r_.boxOutline(box.x, box.y, box.w, box.h, {px(2), std::min(px(10), box.h * 0.3f)}, 1.0f, fade(color, 0.75f));
    text(box.x + pad, box.y + px(7), g.title, Type::Label, tone(Tone::Accent, 0.90f));
    if (!g.note.empty())
        text(box.x + w - pad, box.y + px(7) + std::round(0.975f * (style(Type::Label).size - style(Type::Small).size)), g.note, Type::Small, tone(Tone::Dim),
             Align::Right);
    const float vy = box.y + px(5) + lhLabel;
    const float vx = g.left ? box.x + w - pad - numberW - unitW : box.x + pad;
    text(vx, vy, number, Type::Value, g.tone == Tone::Accent ? tone(Tone::Text) : color);
    if (!unit.empty())
        text(vx + numberW + px(6), vy + std::round(0.975f * (style(Type::Value).size - style(Type::Small).size)), unit, Type::Small,
             g.tone == Tone::Accent ? tone(Tone::Accent, 0.85f) : color);
}

void Canvas::flightPath(float x, float y, Tone tn, float opacity) {
    x = std::round(x);
    y = std::round(y);
    const float r = px(7), wing = px(11), fin = px(7), t = std::max(1.25f, 1.5f * scale_);
    const Rgba c = tone(tn, opacity);
    r_.circle(x + 1, y + 1, r, t + 0.5f, {0.0f, 0.012f, 0.03f, 0.32f * opacity});
    r_.circle(x, y, r, t + px(3), fade(c, 0.10f));
    r_.circle(x, y, r, t, c);
    glowLine(x - r - wing, y, x - r, y, t, c);
    glowLine(x + r, y, x + r + wing, y, t, c);
    glowLine(x, y - r - fin, x, y - r, t, c);
}

namespace {
float smooth(float e0, float e1, float v) {
    const float t = std::clamp((v - e0) / (e1 - e0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}
}  // namespace

void Canvas::pitchLadder(float cx, float cy, float pitch, float roll, float pixelsPerRadian, float reach) {
    const float upX = std::sin(roll), upY = -std::cos(roll);       // "up" on the screen
    const float alongX = -upY, alongY = upX;
    const float thin = std::max(1.25f, 1.5f * scale_), lhSmall = lineHeight(Type::Small);
    for (int mark = -90; mark <= 90; mark += 5) {
        const float offset = float((float(mark) * kPi / 180.0f - pitch) * pixelsPerRadian);
        if (std::fabs(offset) > reach) continue;
        const float visible = 1.0f - smooth(reach * 0.62f, reach, std::fabs(offset));
        const bool horizon = mark == 0, major = mark % 10 == 0;
        const float mx = cx + upX * offset, my = cy + upY * offset;
        const float halfW = horizon ? h_ * 0.25f : major ? h_ * 0.085f : h_ * 0.045f;
        const float gap = horizon ? h_ * 0.055f : h_ * 0.030f;
        const Rgba c = tone(Tone::Accent, (horizon ? 0.95f : major ? 0.68f : 0.30f) * visible);
        const float width = horizon ? thin + 0.75f : thin;
        // Towards the horizon: the rungs above it bend down at their ends, those below up.
        const float towardX = mark > 0 ? -upX : upX, towardY = mark > 0 ? -upY : upY;
        for (float side : {-1.0f, 1.0f}) {
            const float x0 = mx + side * alongX * gap, y0 = my + side * alongY * gap;
            const float x1 = mx + side * alongX * halfW, y1 = my + side * alongY * halfW;
            if (mark < 0 && major) {
                // Below the horizon the rungs are dashed.
                for (int d = 0; d < 3; ++d) {
                    const float f0 = float(d) / 3.0f + 0.04f, f1 = float(d + 1) / 3.0f - 0.04f;
                    glowLine(std::lerp(x0, x1, f0), std::lerp(y0, y1, f0), std::lerp(x0, x1, f1), std::lerp(y0, y1, f1), width, c);
                }
            } else {
                glowLine(x0, y0, x1, y1, width, c);
            }
            if (horizon) {
                // The horizon's inner ends turn down a little, like a pair of wings.
                glowLine(x0, y0, x0 - upX * px(6), y0 - upY * px(6), width, c);
                continue;
            }
            if (!major) continue;
            glowLine(x1, y1, x1 + towardX * px(7), y1 + towardY * px(7), width, c);
            const float lx = x1 + side * alongX * px(9), ly = y1 + side * alongY * px(9);
            const bool right = side * alongX >= 0;
            text(lx, ly - lhSmall * 0.5f, std::to_string(mark), Type::Small, tone(Tone::Accent, 0.78f * visible), right ? Align::Left : Align::Right, true);
        }
    }
}

void Canvas::rollScale(float cx, float cy, float radius, float roll) {
    const float top = -kPi * 0.5f, deg = kPi / 180.0f, span = 32.0f * deg;
    const float thin = std::max(1.25f, 1.4f * scale_);
    auto stroke = [&](float a, float r0, float r1, float width, Rgba c) {
        glowLine(cx + std::cos(a) * r0, cy + std::sin(a) * r0, cx + std::cos(a) * r1, cy + std::sin(a) * r1, width, c);
    };
    r_.arc(cx, cy, radius, top - span, top + span, thin + 3.0f, {0.0f, 0.02f, 0.04f, 0.25f});
    r_.arc(cx, cy, radius, top - span, top + span, thin, tone(Tone::Accent, 0.36f));
    for (int d : {-30, -20, -10, 10, 20, 30}) {
        const bool major = d % 30 == 0;
        stroke(top + float(d) * deg, radius, radius + (major ? px(11) : px(6)), thin, tone(Tone::Accent, major ? 0.75f : 0.50f));
    }
    // Level: a small hollow triangle over the scale.
    {
        const float y0 = cy - radius - px(3), s = px(6);
        glowLine(cx, y0, cx - s, y0 - s * 1.4f, thin, tone(Tone::Accent, 0.80f));
        glowLine(cx, y0, cx + s, y0 - s * 1.4f, thin, tone(Tone::Accent, 0.80f));
        glowLine(cx - s, y0 - s * 1.4f, cx + s, y0 - s * 1.4f, thin, tone(Tone::Accent, 0.80f));
    }
    // The pointer, inside the arc, at the angle of the ground's "up".
    // Beyond the scale it waits at its end, dimmer.
    const float a = top + std::clamp(roll, -span - 4.0f * deg, span + 4.0f * deg);
    const Rgba c = tone(Tone::Accent, std::fabs(roll) > span ? 0.55f : 1.0f);
    const float tipX = cx + std::cos(a) * (radius - px(3)), tipY = cy + std::sin(a) * (radius - px(3));
    const float bx = cx + std::cos(a) * (radius - px(14)), by = cy + std::sin(a) * (radius - px(14));
    const float nx = -std::sin(a) * px(6), ny = std::cos(a) * px(6);
    r_.triangle(tipX + 1, tipY + 1, bx + nx + 1, by + ny + 1, bx - nx + 1, by - ny + 1, {0.0f, 0.012f, 0.03f, 0.35f});
    r_.triangle(tipX, tipY, bx + nx, by + ny, bx - nx, by - ny, c);
}

float Canvas::headingTapeHeight() const { return px(10) + lineHeight(Type::Body) + px(4); }

void Canvas::headingTape(float cx, float y, float width, float heading, std::string_view reference) {
    cx = std::round(cx);
    y = std::round(y);
    float deg = std::fmod(heading * 180.0f / kPi, 360.0f);
    if (deg < 0) deg += 360.0f;
    const float span = 50.0f, perDeg = width / span, halfW = width * 0.5f;
    const float boxW = px(58), boxH = lineHeight(Type::Body) + px(4), lhSmall = lineHeight(Type::Small);
    // The baseline, in short pieces that fade towards its ends.
    for (int i = 0; i < 20; ++i) {
        const float x0 = cx - halfW + width * float(i) / 20.0f, mid = std::fabs(x0 + width / 40.0f - cx) / halfW;
        r_.rect(std::round(x0), y, std::round(width / 20.0f), 1, tone(Tone::Accent, 0.38f * (1.0f - smooth(0.55f, 1.0f, mid))));
    }
    for (int d = int(std::floor((deg - span * 0.5f) / 5.0f)) * 5; d <= int(deg + span * 0.5f) + 5; d += 5) {
        const float x = std::round(cx + (float(d) - deg) * perDeg);
        if (std::fabs(x - cx) > halfW) continue;
        const float visible = 1.0f - smooth(0.55f, 1.0f, std::fabs(x - cx) / halfW);
        const int wrapped = ((d % 360) + 360) % 360;
        const bool major = wrapped % 10 == 0 || wrapped % 45 == 0;
        r_.rect(x, y + 1, 1, major ? px(9) : px(5), tone(Tone::Accent, (major ? 0.80f : 0.45f) * visible));
        if (!major || std::fabs(x - cx) < boxW * 0.5f + px(20)) continue;
        static const char* const kPoints[8] = {"N", "NE", "E", "SE", "S", "SW", "W", "NW"};
        const bool point = wrapped % 45 == 0;
        char tens[4];
        std::snprintf(tens, sizeof tens, "%02d", wrapped / 10);
        const std::string label = point ? kPoints[wrapped / 45] : tens;
        text(x, y + px(11), label, Type::Small, tone(point ? Tone::Accent : Tone::Text, (point ? 0.95f : 0.70f) * visible), Align::Centre, true);
    }
    // The heading in a box over the middle, with a notch pointing at the baseline.
    const Rect box{cx - std::round(boxW * 0.5f), y + px(10), boxW, boxH};
    r_.triangle(cx, y + 2, cx - px(5), box.y + 1, cx + px(5), box.y + 1, tone(Tone::Accent, 0.95f));
    r_.boxGlow(box.x, box.y, box.w, box.h, {px(2), px(5)}, px(10), tone(Tone::Accent, 0.10f));
    r_.box(box.x, box.y, box.w, box.h, {px(2), px(5)}, {0.036f, 0.078f, 0.118f, 0.82f}, {0.010f, 0.028f, 0.052f, 0.86f});
    r_.boxOutline(box.x, box.y, box.w, box.h, {px(2), px(5)}, 1.0f, tone(Tone::Accent, 0.75f));
    char digits[8];
    std::snprintf(digits, sizeof digits, "%03d", int(std::lround(deg)) % 360);
    const TextStyle strong{FontFace::SemiBold, style(Type::Body).size, 0, 0};
    r_.text(std::round(cx - r_.textWidth(digits, strong) * 0.5f), box.y + px(2), digits, tone(Tone::Text), strong);
    const float ly = y + px(11) + std::round((lhSmall - lineHeight(Type::Label)) * 0.5f);
    text(cx - halfW - px(14), ly, "HDG", Type::Label, tone(Tone::Accent, 0.80f), Align::Right, true);
    if (!reference.empty()) text(cx + halfW + px(14), ly, reference, Type::Label, tone(Tone::Dim, 0.85f), Align::Left, true);
}

float Canvas::pillWidth(std::string_view word) const { return textWidth(word, Type::Label) + px(30); }
float Canvas::pillHeight() const { return lineHeight(Type::Label) + px(10); }

void Canvas::pill(float x, float y, float w, std::string_view word, Tone tn, bool lit) {
    x = std::round(x);
    y = std::round(y);
    w = std::round(std::max(w, pillWidth(word)));
    const float h = pillHeight();
    const Corners corners{px(2), px(5)};
    if (lit) {
        r_.boxGlow(x, y, w, h, corners, px(10), tone(tn, 0.20f));
        r_.box(x, y, w, h, corners, mix({0.02f, 0.05f, 0.08f, 0.80f}, tone(tn, 0.80f), 0.22f), mix({0.01f, 0.03f, 0.05f, 0.82f}, tone(tn, 0.80f), 0.12f));
        r_.boxOutline(x, y, w, h, corners, 1.0f, tone(tn, 0.85f));
        r_.disc(x + px(11), y + h * 0.5f, px(3), tone(tn));
        r_.disc(x + px(11), y + h * 0.5f, px(6), tone(tn, 0.18f));
    } else {
        r_.box(x, y, w, h, corners, {0.036f, 0.078f, 0.118f, 0.55f}, {0.010f, 0.028f, 0.052f, 0.60f});
        r_.boxOutline(x, y, w, h, corners, 1.0f, tone(Tone::Accent, 0.20f));
        r_.circle(x + px(11), y + h * 0.5f, px(3), 1.0f, tone(Tone::Dim, 0.45f));
    }
    text(x + px(20), y + std::round((h - lineHeight(Type::Label)) * 0.5f), word, Type::Label, lit ? tone(tn == Tone::Accent ? Tone::Text : tn) : tone(Tone::Dim, 0.60f));
}

void Canvas::frame(const Rect& in, float arm, float opacity) {
    const Rect r{std::round(in.x), std::round(in.y), std::round(in.w), std::round(in.h)};
    const float t = std::max(1.0f, std::round(1.25f * scale_));
    const Rgba c = tone(Tone::Accent, 0.42f * opacity), shade{0.0f, 0.012f, 0.03f, 0.30f * opacity};
    for (int pass = 0; pass < 2; ++pass) {
        const float o = pass == 0 ? 1.0f : 0.0f;
        const Rgba col = pass == 0 ? shade : c;
        for (float sx : {0.0f, 1.0f})
            for (float sy : {0.0f, 1.0f}) {
                const float x = r.x + sx * (r.w - t) + o, y = r.y + sy * (r.h - t) + o;
                r_.rect(sx == 0 ? x : x - arm + t, y, arm, t, col);
                r_.rect(x, sy == 0 ? y : y - arm + t, t, arm, col);
                // A small notch a little way in along the top and bottom arms.
                r_.rect(sx == 0 ? x + arm + px(5) : x - arm - px(5) - px(4) + t, y, px(4), t, col);
            }
    }
}

void Canvas::marker(float x, float y, std::string_view name, std::string_view detail, Tone tn, float opacity) {
    x = std::round(x);
    y = std::round(y);
    const float half = px(15), arm = px(7), t = std::max(1.0f, std::round(1.5f * scale_));
    const Rgba c = tone(tn, opacity), shade{0.0f, 0.012f, 0.03f, 0.45f * opacity};
    for (int pass = 0; pass < 2; ++pass) {
        // A dark copy one pixel down and right keeps the brackets visible on a bright ground.
        const float o = pass == 0 ? 1.0f : 0.0f;
        const Rgba col = pass == 0 ? shade : c;
        for (float sx : {-1.0f, 1.0f})
            for (float sy : {-1.0f, 1.0f}) {
                const float cornerX = x + sx * half + o, cornerY = y + sy * half + o;
                r_.rect(sx < 0 ? cornerX : cornerX - arm, sy < 0 ? cornerY : cornerY - t, arm, t, col);
                r_.rect(sx < 0 ? cornerX : cornerX - t, sy < 0 ? cornerY : cornerY - arm, t, arm, col);
            }
    }
    r_.disc(x, y, std::max(1.2f, 1.5f * scale_), fade(c, 0.9f));
    tag(x + half + px(9), y - std::round(lineHeight(Type::Body) * 0.5f), name, detail, tn, Align::Left, opacity);
}

void Canvas::edgeArrow(float cx, float cy, float dx, float dy, float radius, std::string_view name, std::string_view detail, Tone tn, float opacity) {
    const float len = std::sqrt(dx * dx + dy * dy);
    if (len < 1e-6f) {
        dx = 0;
        dy = 1;
    } else {
        dx /= len;
        dy /= len;
    }
    const float x = cx + dx * radius, y = cy + dy * radius, a = px(15), b = px(9);
    const Rgba c = tone(tn, opacity);
    // A chevron: two strokes meeting at the tip.
    const float tipX = x + dx * a, tipY = y + dy * a, t = std::max(2.0f, 2.5f * scale_);
    r_.line(tipX, tipY, x - dy * b - dx * px(2), y + dx * b - dy * px(2), t + 2, {0.0f, 0.012f, 0.03f, 0.40f * opacity});
    r_.line(tipX, tipY, x + dy * b - dx * px(2), y - dx * b - dy * px(2), t + 2, {0.0f, 0.012f, 0.03f, 0.40f * opacity});
    r_.line(tipX, tipY, x - dy * b - dx * px(2), y + dx * b - dy * px(2), t, c);
    r_.line(tipX, tipY, x + dy * b - dx * px(2), y - dx * b - dy * px(2), t, c);
    tag(x - dx * px(30), y - dy * px(30) - std::round(lineHeight(Type::Body) * 0.5f), name, detail, tn, Align::Centre, opacity);
}

void Canvas::icon(Icon ic, float cx, float cy, float size, Rgba c) {
    const float t = std::max(1.25f, size * 0.085f);
    auto X = [&](float u) { return cx + u * size; };
    auto Y = [&](float v) { return cy + v * size; };
    auto L = [&](float u0, float v0, float u1, float v1) {
        // Lines along an axis are kept between pixels by the renderer; half a pixel avoids a blur on the others.
        r_.line(X(u0), Y(v0), X(u1), Y(v1), t, c);
    };
    switch (ic) {
        case Icon::Gate: {
            r_.circle(cx, cy, size * 0.40f, std::max(1.5f, size * 0.12f), c);
            if (size >= 28.0f) {
                // Seven locks round the ring, and a faint inner circle.
                for (int i = 0; i < 7; ++i) {
                    const float a = -kPi * 0.5f + float(i) * 2 * kPi / 9.0f - 3 * 2 * kPi / 9.0f;
                    const float ox = std::cos(a), oy = std::sin(a);
                    r_.line(cx + ox * size * 0.49f, cy + oy * size * 0.49f, cx + ox * size * 0.56f, cy + oy * size * 0.56f, std::max(2.0f, size * 0.07f), c);
                }
                r_.circle(cx, cy, size * 0.27f, 1.0f, fade(c, 0.35f));
            }
            break;
        }
        case Icon::Planet:
            r_.circle(cx, cy, size * 0.27f, t, c);
            L(-0.50f, 0.19f, 0.50f, -0.19f);
            break;
        case Icon::Star:
            r_.disc(cx, cy, size * 0.15f, c);
            L(-0.48f, 0.0f, -0.24f, 0.0f);
            L(0.24f, 0.0f, 0.48f, 0.0f);
            L(0.0f, -0.48f, 0.0f, -0.24f);
            L(0.0f, 0.24f, 0.0f, 0.48f);
            break;
        case Icon::Galaxy:
            r_.disc(cx, cy, size * 0.11f, c);
            r_.arc(cx, cy, size * 0.30f, -2.6f, -0.6f, t, c);
            r_.arc(cx, cy, size * 0.30f, 0.54f, 2.54f, t, c);
            r_.arc(cx, cy, size * 0.46f, -1.2f, 0.1f, t, fade(c, 0.6f));
            r_.arc(cx, cy, size * 0.46f, 1.94f, 3.24f, t, fade(c, 0.6f));
            break;
        case Icon::Walker:
            r_.disc(cx, Y(-0.34f), size * 0.13f, c);
            L(0.0f, -0.16f, 0.0f, 0.14f);
            L(-0.22f, -0.04f, 0.22f, -0.04f);
            L(0.0f, 0.14f, -0.17f, 0.48f);
            L(0.0f, 0.14f, 0.17f, 0.48f);
            break;
        case Icon::Ship:
            L(0.0f, -0.46f, 0.36f, 0.40f);
            L(0.36f, 0.40f, 0.0f, 0.20f);
            L(0.0f, 0.20f, -0.36f, 0.40f);
            L(-0.36f, 0.40f, 0.0f, -0.46f);
            break;
        case Icon::Target:
            L(0.0f, -0.46f, 0.46f, 0.0f);
            L(0.46f, 0.0f, 0.0f, 0.46f);
            L(0.0f, 0.46f, -0.46f, 0.0f);
            L(-0.46f, 0.0f, 0.0f, -0.46f);
            r_.disc(cx, cy, size * 0.10f, c);
            break;
        case Icon::Drive:
            L(-0.42f, -0.34f, -0.06f, 0.0f);
            L(-0.06f, 0.0f, -0.42f, 0.34f);
            L(0.04f, -0.34f, 0.40f, 0.0f);
            L(0.40f, 0.0f, 0.04f, 0.34f);
            break;
        case Icon::Info:
            r_.circle(cx, cy, size * 0.44f, t, c);
            r_.disc(cx, Y(-0.20f), t * 0.75f, c);
            r_.rect(std::round(cx - t * 0.5f), Y(-0.06f), std::max(1.0f, std::round(t)), size * 0.30f, c);
            break;
        case Icon::Warning:
            L(0.0f, -0.44f, 0.48f, 0.40f);
            L(0.48f, 0.40f, -0.48f, 0.40f);
            L(-0.48f, 0.40f, 0.0f, -0.44f);
            r_.rect(std::round(cx - t * 0.5f), Y(-0.14f), std::max(1.0f, std::round(t)), size * 0.26f, c);
            r_.disc(cx, Y(0.26f), t * 0.7f, c);
            break;
        case Icon::City:
            r_.rect(std::round(X(-0.42f)), Y(0.02f), std::round(size * 0.22f), size * 0.42f, c);
            r_.rect(std::round(X(-0.12f)), Y(-0.44f), std::round(size * 0.24f), size * 0.88f, c);
            r_.rect(std::round(X(0.20f)), Y(-0.16f), std::round(size * 0.22f), size * 0.60f, c);
            break;
        case Icon::Chat:
            r_.boxOutline(X(-0.46f), Y(-0.38f), size * 0.92f, size * 0.62f, {size * 0.12f, 0}, t, c);
            L(-0.22f, 0.24f, -0.30f, 0.46f);
            L(-0.30f, 0.46f, -0.02f, 0.24f);
            break;
    }
}

}  // namespace wx::ui
