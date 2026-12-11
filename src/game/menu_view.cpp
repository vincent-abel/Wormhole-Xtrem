// How the menu is shown, and where its rows are on the screen.
#include "game/menu_view.h"

#include <algorithm>
#include <cmath>

#include "render/text.h"

namespace wx {

float guideBodyHeight(const ui::Canvas& ui, const Settings& settings) {
    size_t most = 0;
    for (const GuidePage& page : guidePages(settings)) most = std::max(most, page.lines.size());
    return ui.lineHeight(ui::Type::Title) + ui.px(12) + float(most) * (ui.lineHeight() + ui.px(4)) + ui.px(20);
}

// Where a row of the open menu is drawn: one column, or two for the long list of keys. The sizes
// follow the scale of the interface, as everything drawn does.
MenuBox menuBox(const ui::Canvas& ui, const Menu& menu, const MenuSituation& at, int row, int count, int fbW, int fbH) {
    const bool two = menu.twoColumns(count);
    const float rowH = ui.px(two ? 36 : 40);
    const int perColumn = two ? (count + 1) / 2 : count;
    const float width = ui.px(two ? 470 : 540), gap = ui.px(18);
    const int columns = two ? 2 : 1;
    const float body = menu.page() == MenuPage::Guide ? guideBodyHeight(ui, menu.settings()) : 0.0f;
    // The title menu has the name of the game above its panel: its rows start lower.
    const float lower = menu.page() == MenuPage::Main && !at.inWorld ? ui.px(64) : 0.0f;
    const float left = std::round((float(fbW) - (width * columns + gap * (columns - 1))) / 2),
                top = std::round((float(fbH) - rowH * perColumn - body) / 2 + ui.px(18) + body + lower);
    return {left + float(row / perColumn) * (width + gap), top + float(row % perColumn) * rowH, width, rowH - ui.px(5)};
}

int menuRowAt(const ui::Canvas& ui, const Menu& menu, const MenuSituation& at, double x, double y, int fbW, int fbH) {
    const int count = int(menu.rows(at).size());
    for (int i = 0; i < count; ++i) {
        const MenuBox b = menuBox(ui, menu, at, i, count, fbW, fbH);
        if (x >= b.x && x < b.x + b.w && y >= b.y && y < b.y + b.h) return i;
    }
    return -1;
}

void drawMenu(ui::Canvas& ui, const Menu& menu, const MenuSituation& at, int fbW, int fbH, double uiClock) {
    TextRenderer& t = ui.renderer();
    using ui::Align;
    using ui::Tone;
    using ui::Type;
    const float W = float(fbW), H = float(fbH), lh = ui.lineHeight();
    const bool titleMenu = menu.page() == MenuPage::Main && !at.inWorld;
    const std::vector<MenuRow> rows = menu.rows(at);
    const int count = int(rows.size());
    const MenuBox first = menuBox(ui, menu, at, 0, count, fbW, fbH), last = menuBox(ui, menu, at, count - 1, count, fbW, fbH);
    const char* titles[] = {"", "WORMHOLE XTREM  -  PAUSED", "AUDIO", "KEY BINDINGS", "NEW GALAXY", "MULTIPLAYER", "TUTORIAL", "BOOKMARKS", "THE GUIDE"};
    const std::string title = titleMenu ? "WORMHOLE XTREM" : titles[int(menu.page())];
    std::string hint = "Arrows or mouse: choose    Enter or click: select    Esc: back";
    if (menu.page() == MenuPage::Audio) hint = "Left / Right or click on the bar: change the level    Esc: back";
    if (menu.page() == MenuPage::Keys) {
        hint = menu.rebinding() >= 0 ? "Press the new key    Esc: keep the old one" : "Enter or click: change a key    Esc: back";
        // A key on several actions does all of them: shown in amber, and named for the chosen row.
        if (menu.rebinding() < 0 && menu.item() < kActionCount) {
            const std::string others = menu.sharedWith(menu.item());
            if (!others.empty()) hint = keyName(menu.settings().key[menu.item()]) + " also does: " + others;
        }
    }
    if (menu.page() == MenuPage::NewGalaxy) hint = "Type the digits of a seed    Enter: start    Esc: back";
    if (menu.page() == MenuPage::Multiplayer) hint = "Type in the fields    Tab: next    Enter: connect    Esc: back";
    if (titleMenu) hint = "Arrows or mouse: choose    Enter or click: select";
    if (menu.page() == MenuPage::Tutorial) hint = "You play each lesson, away from your own game    Esc: back";
    if (menu.page() == MenuPage::Guide) hint = "Left / Right: turn the page    Enter or click: select    Esc: back";
    if (menu.page() == MenuPage::Bookmarks) hint = "Enter or click: target it    Delete: remove it    Esc: back";

    // The panel holds the rows, the page of the guide above them and the hint under them.
    const float pad = ui.px(26);
    float panelW = std::max(last.x + last.w + pad - (first.x - pad), ui.hintsWidth(hint) + 2 * pad);
    const float body = menu.page() == MenuPage::Guide ? guideBodyHeight(ui, menu.settings()) : 0.0f;
    std::vector<GuidePage> pages;
    if (menu.page() == MenuPage::Guide) {
        pages = guidePages(menu.settings());
        for (const std::string& line : pages[size_t(menu.guidePage())].lines) panelW = std::max(panelW, ui.textWidth(line) + 2 * pad + ui.px(12));
    }
    const float panelX = std::round((W - panelW) / 2);
    float bottom = first.y;
    for (int i = 0; i < count; ++i) bottom = std::max(bottom, menuBox(ui, menu, at, i, count, fbW, fbH).y + menuBox(ui, menu, at, i, count, fbW, fbH).h);
    const float head = titleMenu ? ui.px(22) : ui.windowHeader() + ui.px(16);
    const float panelY = first.y - body - head;
    const ui::Rect panel{panelX, panelY, panelW, bottom + ui.px(18) + ui.lineHeight(Type::Small) + ui.px(20) - panelY};

    if (at.inWorld) {
        ui.scrim(0.62f);
    } else {
        // Nothing of the galaxy exists yet: a great faint ring turns slowly behind the menu.
        const float cx = W / 2, cy = H / 2, radius = H * 0.44f, turn = float(std::fmod(uiClock * 0.03, 6.2831853));
        t.circle(cx, cy, radius, ui.px(30), ui.tone(Tone::Accent, 0.030f));
        t.circle(cx, cy, radius + ui.px(17), std::max(1.25f, 1.5f * ui.scale()), ui.tone(Tone::Accent, 0.16f));
        t.circle(cx, cy, radius - ui.px(17), std::max(1.25f, 1.5f * ui.scale()), ui.tone(Tone::Accent, 0.10f));
        for (int i = 0; i < 36; ++i) {
            const float a = turn + float(i) * 6.2831853f / 36.0f;
            t.arc(cx, cy, radius, a, a + 0.085f, ui.px(10), ui.tone(Tone::Accent, i % 4 == 0 ? 0.16f : 0.06f));
        }
    }
    if (titleMenu) {
        // The name of the game, with the ring that gives it, above the panel.
        const float nameY = panelY - ui.px(26) - ui.lineHeight(Type::Display), mark = ui.px(58);
        ui.icon(ui::Icon::Gate, W / 2, nameY - ui.px(18) - mark * 0.5f, mark, ui.tone(Tone::Accent));
        ui.text(W / 2, nameY, title, Type::Display, ui.tone(Tone::Text), Align::Centre);
        ui.panel(panel, 0.90f, true);
    } else {
        // "NAME  -  STATE" gives the panel its title and a note at the right of its bar.
        const size_t dash = title.find("  -  ");
        ui.window(panel, title.substr(0, dash), dash == std::string::npos ? std::string() : title.substr(dash + 5));
    }
    if (menu.page() == MenuPage::Guide) {
        // The page: its heading, then its lines, left-aligned in the panel.
        const GuidePage& page = pages[size_t(menu.guidePage())];
        float y = panelY + head;
        ui.text(panelX + pad, y, page.heading, Type::Title, ui.tone(Tone::Text));
        y += ui.lineHeight(Type::Title) + ui.px(12);
        for (const std::string& line : page.lines) {
            ui.text(panelX + pad, y, line, Type::Body, ui.tone(Tone::Text, 0.86f));
            y += lh + ui.px(4);
        }
    }
    for (int i = 0; i < count; ++i) {
        const MenuBox b = menuBox(ui, menu, at, i, count, fbW, fbH);
        const MenuRow& row = rows[size_t(i)];
        const bool chosen = i == menu.item();
        const ui::Rect r{b.x, b.y, b.w, b.h};
        if (row.kind == MenuRow::Kind::Text) {
            // A field to type in: its text starts at the left of a darker box, so the cursor does not make it jump.
            ui.button(r, row.label, "", chosen);
            const float fx = std::round(b.x + b.w * 0.44f), fy = b.y + ui.px(4), fw = b.x + b.w - ui.px(8) - fx, fh = b.h - 2 * ui.px(4);
            t.box(fx, fy, fw, fh, {ui.px(2), 0}, {0.0f, 0.02f, 0.04f, 0.60f}, {0.0f, 0.02f, 0.04f, 0.60f});
            t.boxOutline(fx, fy, fw, fh, {ui.px(2), 0}, 1.0f, ui.tone(Tone::Accent, chosen ? 0.70f : 0.22f));
            ui.text(fx + ui.px(10), b.y + std::round((b.h - lh) / 2), row.value, Type::Body, ui.tone(Tone::Text));
            continue;
        }
        const bool alert = menu.page() == MenuPage::Keys && (menu.rebinding() == i || (i < kActionCount && !menu.sharedWith(i).empty()));
        ui.button(r, row.label, row.value, chosen, alert ? Tone::Warn : Tone::Accent, row.kind == MenuRow::Kind::Key);
        if (row.kind == MenuRow::Kind::Slider) ui.slider({b.x + b.w * 0.42f, b.y, b.w * 0.38f, b.h}, float(row.fraction), chosen);
    }
    ui.hints(W / 2, bottom + ui.px(18), hint, Align::Centre);
    t.flush(fbW, fbH);
}

}  // namespace wx
