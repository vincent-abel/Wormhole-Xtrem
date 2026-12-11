#include "game/world_naming_view.h"

#include <algorithm>
#include <cmath>

#include "core/format.h"
#include "world/gameplay.h"

namespace wx {

void drawWorldNaming(ui::Canvas& ui, const WorldNaming& naming, const std::string& address, const std::string& key, double time, float cx, float y) {
    if (!naming.world()) return;
    using ui::Align;
    using ui::Icon;
    using ui::Tone;
    using ui::Type;
    const float lh = ui.lineHeight(), lhSmall = ui.lineHeight(Type::Small), lhLabel = ui.lineHeight(Type::Label), pad = ui.px(18);
    if (!naming.typing()) {
        const std::string hint = key + ": name it";
        const float icon = ui.px(16), gap = ui.px(9), far = ui.px(24);
        const std::string text = address + "  has no name yet";
        const float w = std::round(2 * pad + icon + gap + ui.textWidth(text) + far + ui.hintsWidth(hint)), h = lh + ui.px(16), x = std::round(cx - w / 2);
        ui.panel({x, y, w, h}, 0.68f);
        ui.icon(Icon::Planet, x + pad + icon / 2, y + h / 2, icon, ui.tone(Tone::Accent));
        ui.text(x + pad + icon + gap, y + ui.px(8), text, Type::Body, ui.tone(Tone::Text));
        ui.hints(x + w - pad, y + std::round((h - lhSmall) / 2), hint, Align::Right);
        // How long it stays.
        ui.progress({x + pad, y + h - ui.px(3), w - 2 * pad, ui.px(1)}, float(naming.offerLeft() / WorldNaming::kOfferSeconds), Tone::Dim);
        return;
    }
    const float w = std::round(std::max(ui.px(520), ui.textWidth(address, Type::Small) + ui.textWidth("NAME THIS WORLD", Type::Label) + 3 * pad));
    const float fieldH = lh + ui.px(14), h = std::round(ui.px(12) + lhLabel + ui.px(10) + fieldH + ui.px(10) + lhSmall + ui.px(12)), x = std::round(cx - w / 2);
    ui.panel({x, y, w, h}, 0.88f, true);
    float ry = y + ui.px(12);
    ui.text(x + pad, ry, "Name this world", Type::Label, ui.tone(Tone::Accent));
    ui.text(x + w - pad, ry, address, Type::Small, ui.tone(Tone::Dim), Align::Right);
    ry += lhLabel + ui.px(10);
    // The line being typed; the cursor blinks.
    ui.button({x + pad, ry, w - 2 * pad, fieldH}, "", "", true);
    const float tx = x + pad + ui.px(14), ty = ry + std::round((fieldH - lh) / 2);
    const std::string draft = ui.fit(naming.draft(), w - 2 * pad - ui.px(34), Type::Body, true);
    ui.text(tx, ty, draft, Type::Body, ui.tone(Tone::Text));
    if (std::fmod(time, 1.0) < 0.5) ui.renderer().rect(tx + ui.textWidth(draft) + ui.px(2), ty + ui.px(2), ui.px(2), lh - ui.px(4), ui.tone(Tone::Accent));
    ry += fieldH + ui.px(10);
    ui.hints(x + pad, ry, "Enter: confirm    Esc: leave");
    ui.text(x + w - pad, ry, fmt("%zu / %d", naming.draft().size(), play::kWorldNameMax), Type::Small, ui.tone(Tone::Dim), Align::Right);
}

}  // namespace wx
