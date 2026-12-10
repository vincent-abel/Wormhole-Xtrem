#include "game/net_session_view.h"

#include <algorithm>
#include <cmath>
#include <vector>

#include "core/format.h"
#include "world/address.h"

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

void drawDirectory(ui::Canvas& ui, const NetSession& net, const std::string& closeKey, const GalaxyCell& galaxy,
                   const std::string& currentWorld, float width) {
    std::vector<std::string> lines;
    lines.push_back("Galactic Directory  (" + closeKey + " to close)");
    if (net.online()) {
        const std::vector<BeaconRecord>& entries = net.directory();
        if (entries.empty()) {
            lines.push_back("No public beacons registered yet");
        } else {
            for (size_t i = 0; i < std::min<size_t>(entries.size(), 12); ++i) {
                const BeaconRecord& b = entries[i];
                std::string pcode;
                encodePlanetCode(b.planet, galaxy, pcode);
                lines.push_back(fmt("%-10s %-20s %u online  %u visits", pcode.c_str(), b.title.substr(0, 20).c_str(),
                                    unsigned(b.onlineCount), unsigned(b.visits)));
            }
        }
    } else {
        lines.push_back("Offline solo mode - launch with --server HOST:PORT");
        if (!currentWorld.empty()) lines.push_back("Current world: " + currentWorld);
    }
    ui.infoPanel(width - ui.px(12), ui.px(90), lines, ui::Align::Right);   // under the bookmarks tab, on the right
}

}  // namespace wx
