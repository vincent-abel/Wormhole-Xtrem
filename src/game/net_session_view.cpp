#include "game/net_session_view.h"

#include <algorithm>
#include <cmath>
#include <vector>

#include "core/format.h"

namespace wx {

void drawChat(ui::Canvas& ui, const NetSession& net, double time, float height, float lift) {
    using ui::Tone;
    using ui::Type;
    const std::vector<ChatMessage>& log = net.chatLog();
    const bool typing = net.chatOpen();
    if (!typing && !net.online() && log.empty()) return;
    const float H = height, lh = ui.lineHeight();
    const size_t keep = 6;
    const size_t first = log.size() > keep ? log.size() - keep : 0;
    const size_t rows = (log.size() - first) + (typing ? 1u : 0u);
    if (rows == 0) return;
    TextRenderer& text = ui.renderer();
    const float pad = ui.px(14), bw = ui.px(500), bh = float(rows) * lh + ui.px(20), bx = ui.px(16), by = H - bh - ui.px(16) - lift;
    ui.panel({bx, by, bw, bh}, typing ? 0.78f : 0.55f, typing);
    float y = by + ui.px(10);
    for (size_t i = first; i < log.size(); ++i) {
        // Who speaks, then what is said; a message to everyone is marked [G] and in the accent colour.
        const ChatMessage& m = log[i];
        const std::string who = std::string(m.global ? "[G] " : "") + (m.senderName.empty() ? "" : m.senderName + ":");
        const TextStyle bold{FontFace::SemiBold, ui.style(Type::Body).size, 0, 0};
        float x = bx + pad;
        if (!who.empty()) {
            text.text(x, y, who, ui.tone(m.global ? Tone::Accent : Tone::Dim), bold);
            x += text.textWidth(who, bold) + ui.px(7);
        }
        ui.text(x, y, ui.fit(m.text, bx + bw - pad - x, Type::Body), Type::Body, ui.tone(Tone::Text, m.global ? 1.0f : 0.90f));
        y += lh;
    }
    if (typing) {
        // The line being typed, after a mark; the cursor blinks.
        ui.text(bx + pad, y, ">", Type::Body, ui.tone(Tone::Accent));
        const float x = bx + pad + ui.textWidth(">") + ui.px(8);
        const std::string draft = ui.fit(net.chatDraft(), bx + bw - pad - x - ui.px(10), Type::Body, true);
        ui.text(x, y, draft, Type::Body, ui.tone(Tone::Text));
        if (std::fmod(time, 1.0) < 0.5) text.rect(x + ui.textWidth(draft) + ui.px(2), y + ui.px(2), ui.px(2), lh - ui.px(4), ui.tone(Tone::Accent));
    }
}

void drawDirectory(ui::Canvas& ui, const DirectoryView& view, float width, float height) {
    using ui::Align;
    using ui::Tone;
    using ui::Type;
    TextRenderer& t = ui.renderer();
    const float lh = ui.lineHeight(), lhSmall = ui.lineHeight(Type::Small), lhLabel = ui.lineHeight(Type::Label);
    const float pad = ui.px(18), w = std::round(ui.px(600)), x = width - ui.px(12) - w, y = ui.px(90);   // under the bookmarks tab
    const float headH = std::round(lhLabel + ui.px(24)), worldH = std::round(lh + lhSmall + ui.px(10)), rowH = std::round(lh + ui.px(6));
    const float noteH = lhSmall + ui.px(14), room = height * 0.80f - y - headH - noteH;
    const size_t count = view.discoverers ? view.rows.size() : view.worlds.size();
    // As many as fit; the table of the discoverers has a line of headings.
    const float step = view.discoverers ? rowH : worldH, first = view.discoverers ? lhSmall + ui.px(8) : 0.0f;
    const size_t shown = std::min(count, size_t(std::max(1.0f, (room - first) / step)));
    const float h = std::round(headH + first + float(std::max<size_t>(shown, 1)) * step + noteH);
    ui.panel({x, y, w, h}, 0.80f);

    // The tabs, the one shown underlined, and the key that turns to the next.
    float tx = x + pad;
    const float ty = y + ui.px(12);
    for (const bool second : {false, true}) {
        const char* name = second ? "Discoverers" : "Worlds";
        const bool lit = second == view.discoverers;
        const float tw = ui.textWidth(second ? "DISCOVERERS" : "WORLDS", Type::Label);
        ui.text(tx, ty, name, Type::Label, ui.tone(lit ? Tone::Accent : Tone::Dim));
        if (lit) t.rect(tx, ty + lhLabel + ui.px(4), tw, ui.px(2), ui.tone(Tone::Accent));
        tx += tw + ui.px(28);
    }
    ui.hints(x + w - pad, ty, view.key + (view.discoverers ? ": close" : ": discoverers"), Align::Right);

    float ry = y + headH;
    if (view.discoverers) {
        const float gatesX = x + w - pad, worldsX = gatesX - ui.px(120), nameX = x + pad + ui.px(44);
        ui.text(nameX, ry, "Pilot", Type::Small, ui.tone(Tone::Dim));
        ui.text(worldsX, ry, "Worlds named", Type::Small, ui.tone(Tone::Dim), Align::Right);
        ui.text(gatesX, ry, "Gates lit", Type::Small, ui.tone(Tone::Dim), Align::Right);
        ry += first;
        if (shown == 0) ui.text(x + pad, ry, "No one has named a world or lit a gate yet", Type::Body, ui.tone(Tone::Dim));
        for (size_t i = 0; i < shown; ++i, ry += step) {
            const DiscovererRecord& r = view.rows[i];
            const Tone tone = r.name == view.self ? Tone::Accent : Tone::Text;
            if (i % 2 == 0) t.rect(x + ui.px(8), ry - ui.px(3), w - 2 * ui.px(8), step, ui.tone(Tone::Accent, 0.035f));
            if (view.online) ui.text(x + pad, ry, std::to_string(i + 1), Type::Body, ui.tone(Tone::Dim));
            ui.text(nameX, ry, ui.fit(r.name, worldsX - ui.px(110) - nameX, Type::Body), Type::Body, ui.tone(tone));
            ui.text(worldsX, ry, std::to_string(r.worlds), Type::Body, ui.tone(tone), Align::Right);
            ui.text(gatesX, ry, std::to_string(r.gates), Type::Body, ui.tone(tone), Align::Right);
        }
    } else {
        if (shown == 0)
            ui.text(x + pad, ry, view.online ? "No public beacons registered yet" : "You have not named a world or lit a gate yet", Type::Body, ui.tone(Tone::Dim));
        for (size_t i = 0; i < shown; ++i, ry += step) {
            const DirectoryView::World& b = view.worlds[i];
            const float trafficW = ui.textWidth(b.traffic, Type::Small);
            ui.text(x + pad, ry, ui.fit(b.name, w - 2 * pad - trafficW - ui.px(14), Type::Body), Type::Body, ui.tone(Tone::Text));
            ui.text(x + w - pad, ry + std::round((lh - lhSmall) / 2), b.traffic, Type::Small, ui.tone(Tone::Dim), Align::Right);
            std::string line = b.about;
            auto add = [&](const std::string& what, const std::string& who) {
                if (!who.empty()) line += (line.empty() ? "" : "   -   ") + what + who;
            };
            add("Discovered by ", b.discoveredBy);
            add("Relit by ", b.relitBy);
            ui.text(x + pad, ry + lh, ui.fit(line, w - 2 * pad, Type::Small), Type::Small, ui.tone(Tone::Accent, 0.85f));
        }
    }
    const std::string note = !view.online ? "Alone: your own discoveries - launch with --server HOST:PORT to share them"
                             : shown < count ? fmt("%zu of %zu shown", shown, count) : std::string("Shared by everyone on this server");
    ui.text(x + pad, y + h - noteH + ui.px(4), note, Type::Small, ui.tone(Tone::Dim));
}

}  // namespace wx
