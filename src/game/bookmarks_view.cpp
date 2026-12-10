#include "game/bookmarks_view.h"

#include <algorithm>
#include <cmath>

#include "core/format.h"
#include "render/text.h"

namespace wx {

// The tab in the top right corner and, when open, the list under it.
BookmarkHudLayout drawBookmarkHud(ui::Canvas& ui, const Bookmarks& bookmarks, const BookmarkSituation& at, const Settings& settings,
                                  const HudPointer& pointer, float screenWidth, float topRight, float topBottom, float bottomLimit) {
    BookmarkHudLayout layout;
    if (!at.hudShown) return layout;
    TextRenderer& t = ui.renderer();
    std::vector<BookmarkButton>& buttons = layout.buttons;
    using ui::Align;
    using ui::Tone;
    using ui::Type;
    const Rgba amber{1.0f, 0.85f, 0.45f, 1.0f};
    const float W = screenWidth, lh = ui.lineHeight(), lhSmall = ui.lineHeight(Type::Small), lhLabel = ui.lineHeight(Type::Label);
    const float margin = ui.px(12), top = ui.px(14), tabH = std::round(lh + ui.px(14)), pad = ui.px(14), signW = ui.px(16), gap = ui.px(9);
    const std::vector<size_t> shown = bookmarks.shown(at.seed);
    const std::vector<Bookmark>& all = bookmarks.all();
    const int count = int(shown.size());
    const std::string key = keyName(settings.key[int(Action::BookmarksList)]);
    const std::string title = fmt("Bookmarks  %d", count);
    auto hovered = [&](float x, float y, float w, float h) {
        return pointer.free && pointer.x >= x && pointer.x < x + w && pointer.y >= y && pointer.y < y + h;
    };
    // A small four-pointed star, the sign of the bookmarks, with a dark copy under it for bright skies.
    auto star = [&](float x, float y) {
        const float r = ui.px(8);
        for (int pass = 0; pass < 2; ++pass) {
            const float o = pass == 0 ? 1.0f : 0.0f;
            const Rgba c = pass == 0 ? Rgba{0.0f, 0.012f, 0.03f, 0.45f} : amber;
            t.shape(x + o, y - r + o, x + r * 0.3f + o, y + o, x + o, y + r + o, x - r * 0.3f + o, y + o, c);
            t.shape(x - r + o, y + o, x + o, y - r * 0.3f + o, x + r + o, y + o, x + o, y + r * 0.3f + o, c);
        }
    };
    // The heading of the tab and of the list: the sign and the count, in small capitals.
    auto heading = [&](float x, float y, float h, bool hot) {
        star(x + pad + signW / 2, y + h / 2);
        ui.text(x + pad + signW + gap, y + std::round((h - lhLabel) / 2), title, Type::Label, hot ? ui.tone(Tone::Text) : ui.tone(Tone::Accent));
    };

    if (!bookmarks.isOpen()) {
        const float w = std::round(pad + signW + gap + ui.textWidth(title, Type::Label) + gap + ui.keycapWidth(key) + pad);
        const float x = W - margin - w, y = x < topRight + ui.px(10) ? topBottom + ui.px(8) : top;
        const bool hot = hovered(x, y, w, tabH);
        ui.panel({x, y, w, tabH}, 0.62f, hot);
        heading(x, y, tabH, hot);
        ui.keycap(x + w - pad - ui.keycapWidth(key), y + std::round((tabH - lhSmall) / 2), key);
        buttons.push_back({x, y, w, tabH, BookmarkHit::Tab, -1});
        return layout;
    }

    // Open: as wide as a third of the screen, kept clear of the place's name.
    float width = std::round(std::clamp(W * 0.30f, ui.px(460), ui.px(600))), x = W - margin - width, y = top;
    if (x < topRight + ui.px(10)) {
        if (W - margin - (topRight + ui.px(10)) >= ui.px(440)) {
            x = topRight + ui.px(10);
            width = W - margin - x;
        } else y = topBottom + ui.px(8);
    }
    const float inner = ui.px(8), rowH = std::round(lh + ui.px(8)), rowGap = ui.px(2), step = rowH + rowGap, rowsTop = y + tabH + ui.px(4);
    const float hintH = lhSmall + ui.px(14);
    // As many bookmarks as fit above the limit, with room for the last row and the hint; on a small
    // screen the hint gives its room to the bookmarks.
    const int withHint = int((bottomLimit - rowsTop - step - hintH - inner) / step), withoutHint = int((bottomLimit - rowsTop - step - inner) / step);
    const bool showHint = withHint >= 4 || withHint >= count;
    layout.room = std::max(2, showHint ? withHint : withoutHint);
    layout.count = count;
    const Bookmarks::Window window = bookmarks.window(layout.room, count);
    const int visible = window.visible, first = window.first, item = window.item;
    const int listed = std::max(visible, 1);     // an empty list still takes a row, to say so
    const float addY = rowsTop + float(listed) * step, hintY = addY + step, height = std::round((showHint ? hintY + hintH : addY + rowH + inner) - y);

    ui.panel({x, y, width, height}, 0.86f, true);
    buttons.push_back({x, y, width, height, BookmarkHit::Panel, -1});
    // The heading: the sign, the count, which ones are shown when they do not all fit, and a close button.
    heading(x, y, tabH, false);
    const float closeW = std::round(lh + ui.px(8)), closeH = tabH - ui.px(12), closeX = x + width - inner - closeW, closeY = y + ui.px(6);
    const bool closeHot = hovered(closeX, closeY, closeW, closeH);
    ui.button({closeX, closeY, closeW, closeH}, "", "", closeHot);
    ui.text(closeX + closeW / 2, closeY + std::round((closeH - lh) / 2), "x", Type::Body, ui.tone(closeHot ? Tone::Text : Tone::Dim), Align::Centre);
    buttons.push_back({closeX, closeY, closeW, closeH, BookmarkHit::Close, -1});
    float headRight = closeX - gap;
    headRight -= ui.keycapWidth(key);
    ui.keycap(headRight, y + std::round((tabH - lhSmall) / 2), key);
    if (count > visible)
        ui.text(headRight - gap, y + std::round((tabH - lhSmall) / 2), fmt("%d-%d of %d", first + 1, first + visible, count), Type::Small,
                ui.tone(Tone::Dim), Align::Right);

    // The bookmarks: the name, where it is, Go and x (remove). The one of this place is in amber.
    const std::optional<Bookmark>& here = at.here;
    const float rowX = x + inner, rowW = width - 2 * inner - (count > visible ? ui.px(8) : 0.0f);
    if (count == 0) ui.text(rowX + ui.px(10), rowsTop + std::round((rowH - lh) / 2), "No bookmarks in this universe yet", Type::Body, ui.tone(Tone::Dim));
    for (int r = 0; r < visible; ++r) {
        const int i = first + r;
        const Bookmark& b = all[shown[size_t(i)]];
        const float ry = rowsTop + float(r) * step;
        const bool chosen = i == item, isHere = here && samePlace(b, *here);
        const float removeW = std::round(lh + ui.px(10)), removeX = rowX + rowW - removeW, goW = std::round(ui.textWidth("Go") + ui.px(24)),
                    goX = removeX - ui.px(4) - goW;
        const bool rowHot = hovered(rowX, ry, goX + goW - rowX, rowH), removeHot = hovered(removeX, ry, removeW, rowH);
        ui.button({rowX, ry, goX - ui.px(4) - rowX, rowH}, "", "", chosen || rowHot);
        const float ty = ry + std::round((rowH - lh) / 2);
        const std::string where = isHere ? "here" : bookmarks.where(b, at);
        const float whereX = goX - ui.px(14) - ui.textWidth(where, Type::Small);
        const Rgba nameColour = isHere ? amber : ui.tone(Tone::Text, chosen || rowHot ? 1.0f : 0.80f);
        ui.text(rowX + ui.px(14), ty, ui.fit(b.name, whereX - ui.px(12) - (rowX + ui.px(14)), Type::Body), Type::Body, nameColour);
        ui.text(whereX, ry + std::round((rowH - lhSmall) / 2), where, Type::Small, isHere ? amber : ui.tone(Tone::Dim));
        ui.button({goX, ry, goW, rowH}, "", "", rowHot || chosen);
        ui.text(goX + goW / 2, ty, "Go", Type::Body, ui.tone(rowHot || chosen ? Tone::Text : Tone::Accent), Align::Centre);
        ui.button({removeX, ry, removeW, rowH}, "", "", removeHot);
        ui.text(removeX + removeW / 2, ty, "x", Type::Body, ui.tone(removeHot ? Tone::Danger : Tone::Dim), Align::Centre);
        buttons.push_back({rowX, ry, goX + goW - rowX, rowH, BookmarkHit::Go, i});
        buttons.push_back({removeX, ry, removeW, rowH, BookmarkHit::Remove, i});
    }
    // A thin bar on the right when the list scrolls.
    if (count > visible) {
        const float barX = x + width - inner - ui.px(3), barH = float(listed) * step - rowGap, barTop = rowsTop + barH * float(first) / float(count);
        t.rect(barX, rowsTop, ui.px(2), barH, ui.tone(Tone::Accent, 0.25f));
        t.rect(barX, barTop, ui.px(2), barH * float(visible) / float(count), ui.tone(Tone::Accent, 0.95f));
    }

    // The last row adds this place.
    {
        const bool chosen = item == count, hot = hovered(rowX, addY, width - 2 * inner, rowH);
        const bool known = here && std::any_of(shown.begin(), shown.end(), [&](size_t i) { return samePlace(all[i], *here); });
        const bool canAdd = here && !known;
        const std::string value = !here ? "no system here" : (known ? "bookmarked" : keyName(settings.key[int(Action::Bookmark)]));
        ui.button({rowX, addY, width - 2 * inner, rowH}, "", canAdd ? value : "", chosen || hot, Tone::Accent, true);
        ui.text(rowX + ui.px(14), addY + std::round((rowH - lh) / 2), "+  Add this place", Type::Body, ui.tone(canAdd ? Tone::Accent : Tone::Dim));
        if (!canAdd) ui.text(rowX + width - 2 * inner - ui.px(16), addY + std::round((rowH - lhSmall) / 2), value, Type::Small, ui.tone(Tone::Dim), Align::Right);
        buttons.push_back({rowX, addY, width - 2 * inner, rowH, BookmarkHit::Add, -1});
    }
    if (showHint) ui.hints(x + width / 2, hintY + ui.px(4), "Enter: go   Del: remove   Esc: close", Align::Centre);
    return layout;
}

}  // namespace wx
