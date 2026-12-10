// Bookmarks and their panel on the HUD.
#include "game/game.h"

namespace wx {

// ---- Bookmarks ---------------------------------------------------------------------------------

void Game::storeBookmarks() {
    if (bookmarksPath_.empty()) return;
    std::string error;
    if (!writeBookmarks(bookmarksPath_, bookmarks_, error)) notify("Bookmarks not saved: " + error);
}

// The place the ship is at, as a bookmark: the planet it is at (landed, on foot, or within a few
// radii), else the system. None between the stars.
std::optional<Bookmark> Game::placeHere() const {
    if (!inWorld_ || !inSystem_) return std::nullopt;
    Bookmark b;
    b.seed = universe_.seed();
    b.galaxy = frame_.cell;
    b.star = system_.id;
    b.name = system_.name;
    if (nearPlanet_ >= 0) {
        const Planet& p = system_.planets[size_t(nearPlanet_)];
        if (onFoot_ || landed_ || altitudeKm_ < p.radiusKm * 5.0) {
            b.planet = nearPlanet_;
            b.name = planetDisplayName(p);
        }
    }
    return b;
}

void Game::addBookmark() {
    // A world the probes have just locked, when it is the one chosen in their list; else this place.
    if (probes_.out && !onFoot_ && probes_.selected >= 0 && probes_.selected < int(probes_.results.size()) &&
        probes_.results[size_t(probes_.selected)].lockPct >= 100) {
        addBookmarkOf(scanPlace(probes_.results[size_t(probes_.selected)]));
        return;
    }
    const std::optional<Bookmark> here = placeHere();
    if (!here) {
        notify("Fly into a star system to bookmark it");
        return;
    }
    addBookmarkOf(*here);
}

Bookmark Game::scanPlace(const ScanResult& r) const {
    Bookmark b;
    b.name = r.sig.place;
    b.seed = universe_.seed();
    b.galaxy = r.sig.key.galaxy;
    b.star = r.sig.key.star;
    b.planet = r.sig.key.planet;
    return b;
}

void Game::addBookmarkOf(const Bookmark& b) {
    for (const Bookmark& old : bookmarks_)
        if (samePlace(old, b)) {
            notify("Already bookmarked: " + old.name);
            return;
        }
    if (shownBookmarks().size() >= kMaxBookmarks || bookmarks_.size() >= kMaxBookmarksInFile) {
        notify(fmt("Bookmarks full (%d in this universe): remove one in the list (%s)", int(kMaxBookmarks),
                   keyName(settings_.key[int(Action::BookmarksList)]).c_str()));
        return;
    }
    bookmarks_.push_back(b);
    storeBookmarks();
    synth_->trigger(Sound::Target);
    notify("Bookmarked: " + b.name + "  -  " + keyName(settings_.key[int(Action::BookmarksList)]) + " lists the bookmarks");
}

// Where a bookmark is, as seen from here: in this system, so many light-years away, in another
// galaxy, or in another universe.
std::string Game::bookmarkWhere(const Bookmark& b) const {
    if (b.seed != universe_.seed()) return fmt("universe %llu", static_cast<unsigned long long>(b.seed));
    if (!(b.galaxy == frame_.cell)) {
        const std::optional<GalaxyDesc> desc = universe_.galaxyAt(b.galaxy);
        return desc ? desc->name + " galaxy" : std::string("another galaxy");
    }
    if (inSystem_ && system_.id == b.star) return b.planet >= 0 ? "this system" : "here";
    const std::vector<Star> cell = galaxy_->generateCell(b.star.cell);
    if (b.star.index >= cell.size()) return "lost";
    const double ly = length(Galaxy::starPosition(b.star.cell, cell[b.star.index]) - gal_);
    return ly < 10.0 ? fmt("%.1f ly", ly) : fmt("%.0f ly", ly);
}

// Targets a bookmark, so that the jump key takes the ship there: the planet in this system, the
// star elsewhere in this galaxy (then the planet on arrival), or the galaxy it is in.
void Game::goToBookmark(size_t index) {
    if (index >= bookmarks_.size()) return;
    targetPlace(bookmarks_[index]);
}

// GCC 15 reports this copy of an optional's strings as maybe uninitialized once the file is compiled
// on its own (a false positive of its inliner); the value is fully built before it is copied.
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized"
#endif
void Game::targetPlace(const Bookmark& b) {
    const std::string jump = keyName(settings_.key[int(Action::Jump)]);
    if (b.seed != universe_.seed()) {
        notify(fmt("%s is in another universe: start New galaxy with seed %llu first", b.name.c_str(), static_cast<unsigned long long>(b.seed)));
        return;
    }
    if (drive_ != Drive::Normal) {
        notify("Wait for the end of the jump");
        return;
    }
    Target t;
    if (!(b.galaxy == frame_.cell)) {
        const std::optional<GalaxyDesc> desc = universe_.galaxyAt(b.galaxy);
        if (!desc) {
            notify("This bookmark's galaxy no longer exists");
            return;
        }
        t.kind = Target::Kind::Galaxy;
        t.galaxy = *desc;
        t.name = desc->name + " galaxy";
        target_ = t;
        closeMenu();
        notify(t.name + " targeted  -  " + jump + " to jump, then pick the bookmark again");
        return;
    }
    if (inSystem_ && system_.id == b.star) {
        if (b.planet >= 0 && b.planet < int(system_.planets.size())) {
            t.kind = Target::Kind::Planet;
            t.planetIndex = b.planet;
            t.name = system_.planets[size_t(b.planet)].name;
            target_ = t;
            closeMenu();
            notify(b.name + " targeted  -  " + jump + " to jump there");
        } else {
            closeMenu();
            notify("You are in " + b.name);
        }
        return;
    }
    const std::vector<Star> cell = galaxy_->generateCell(b.star.cell);
    if (b.star.index >= cell.size()) {
        notify("This bookmark's star no longer exists");
        return;
    }
    const Star& star = cell[b.star.index];
    const dvec3 pos = Galaxy::starPosition(b.star.cell, star);
    t.kind = Target::Kind::Star;
    t.star = {b.star, star, pos, length(pos - gal_), 0.0};
    t.name = galaxy_->starName(b.star);
    target_ = t;
    pendingBookmark_.reset();
    if (b.planet >= 0) pendingBookmark_ = b;
    closeMenu();
    synth_->trigger(Sound::Target);
    notify(b.name + " targeted  -  " + jump + " to jump" + (b.planet >= 0 ? " to its star, then again to the planet" : ""));
}
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic pop
#endif

// ---- Bookmarks on the HUD ---------------------------------------------------------------------

void Game::removeBookmark(size_t index) {
    if (index >= bookmarks_.size()) return;
    notify("Bookmark removed: " + bookmarks_[index].name);
    bookmarks_.erase(bookmarks_.begin() + long(index));
    storeBookmarks();
}

void Game::setBookmarkPanel(bool open) {
    if (open && (!inWorld_ || !bookmarkHudShown())) return;
    bookmarkPanel_ = open;
    if (!open) return;
    showDirectory_ = false;                  // they share the right of the screen
    if (buildMode_) {                        // the list and build mode both want Backspace and the wheel
        buildMode_ = false;
        buildPreview_.reset();
    }
    if (mouseLook_) setMouseLook(false);     // the list wants the cursor
}

// The keys of the open list: Up and Down choose, Enter goes (or adds this place), Delete removes,
// Esc closes. The others go on to the game, which keeps running.
bool Game::bookmarkPanelKey(int key) {
    const std::vector<size_t> shown = shownBookmarks();
    const int count = int(shown.size()) + 1;      // the bookmarks, then "Bookmark this place"
    bookmarkItem_ = std::clamp(bookmarkItem_, 0, count - 1);
    switch (key) {
        case GLFW_KEY_ESCAPE: setBookmarkPanel(false); return true;
        case GLFW_KEY_UP:
        case GLFW_KEY_DOWN:
            bookmarkItem_ = (bookmarkItem_ + (key == GLFW_KEY_UP ? count - 1 : 1)) % count;
            if (bookmarkItem_ < count - 1) {      // keep it in sight
                if (bookmarkItem_ < bookmarkScroll_) bookmarkScroll_ = bookmarkItem_;
                if (bookmarkItem_ >= bookmarkScroll_ + bookmarkVisible_) bookmarkScroll_ = bookmarkItem_ - bookmarkVisible_ + 1;
            }
            return true;
        case GLFW_KEY_ENTER:
        case GLFW_KEY_KP_ENTER:
            if (bookmarkItem_ < count - 1) {
                setBookmarkPanel(false);
                goToBookmark(shown[size_t(bookmarkItem_)]);
            } else {
                addBookmark();
                bookmarkItem_ = int(shownBookmarks().size());    // stays on this row
            }
            return true;
        case GLFW_KEY_DELETE:
        case GLFW_KEY_BACKSPACE:
            if (bookmarkItem_ < count - 1) removeBookmark(shown[size_t(bookmarkItem_)]);
            return true;
        default: return false;
    }
}

bool Game::overBookmarkHud(double x, double y) const {
    for (const HudButton& b : bookmarkButtons_)
        if (x >= b.x && x < b.x + b.w && y >= b.y && y < b.y + b.h) return true;
    return false;
}

void Game::pointerPosition(double& x, double& y) const {
    if (opt_.mouseX >= 0 || mouseLook_) {     // a scripted cursor, or the middle of the picture
        x = cursorX_;
        y = cursorY_;
        return;
    }
    x = winCursorX_ * fbW_ / std::max(winW_, 1);
    y = winCursorY_ * fbH_ / std::max(winH_, 1);
}

// A click on the tab opens or closes the list; on a bookmark it targets it and closes the list.
bool Game::bookmarkHudClick(double x, double y) {
    for (auto it = bookmarkButtons_.rbegin(); it != bookmarkButtons_.rend(); ++it) {     // the topmost first
        const HudButton b = *it;
        if (!(x >= b.x && x < b.x + b.w && y >= b.y && y < b.y + b.h)) continue;
        const std::vector<size_t> shown = shownBookmarks();
        const bool valid = b.row >= 0 && b.row < int(shown.size());
        switch (b.hit) {
            case HudHit::Panel: break;
            case HudHit::Tab: setBookmarkPanel(!bookmarkPanel_); break;
            case HudHit::Close: setBookmarkPanel(false); break;
            case HudHit::Go:
                if (valid) {
                    setBookmarkPanel(false);
                    goToBookmark(shown[size_t(b.row)]);
                }
                break;
            case HudHit::Remove:
                if (valid) {
                    bookmarkItem_ = b.row;
                    removeBookmark(shown[size_t(b.row)]);
                }
                break;
            case HudHit::Add:
                addBookmark();
                bookmarkItem_ = int(shownBookmarks().size());    // stays on this row
                break;
        }
        return true;
    }
    return false;
}

// The tab in the top right corner and, when open, the list under it. topRight and topBottom: the
// right edge and the bottom of the place's name at the top, not to be covered; bottomLimit: where
// the list must stop (the range gauge in flight).
void Game::drawBookmarkHud(float topRight, float topBottom, float bottomLimit) {
    bookmarkButtons_.clear();
    if (!bookmarkHudShown()) return;
    TextRenderer& t = *text_;
    ui::Canvas& ui = *ui_;
    using ui::Align;
    using ui::Tone;
    using ui::Type;
    const Rgba amber{1.0f, 0.85f, 0.45f, 1.0f};
    const float W = float(fbW_), lh = ui.lineHeight(), lhSmall = ui.lineHeight(Type::Small), lhLabel = ui.lineHeight(Type::Label);
    const float margin = ui.px(12), top = ui.px(14), tabH = std::round(lh + ui.px(14)), pad = ui.px(14), signW = ui.px(16), gap = ui.px(9);
    const std::vector<size_t> shown = shownBookmarks();
    const int count = int(shown.size());
    const std::string key = keyName(settings_.key[int(Action::BookmarksList)]);
    const std::string title = fmt("Bookmarks  %d", count);
    auto hovered = [&](float x, float y, float w, float h) {
        return !mouseLook_ && !looking_ && cursorX_ >= x && cursorX_ < x + w && cursorY_ >= y && cursorY_ < y + h;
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

    if (!bookmarkPanel_) {
        const float w = std::round(pad + signW + gap + ui.textWidth(title, Type::Label) + gap + ui.keycapWidth(key) + pad);
        const float x = W - margin - w, y = x < topRight + ui.px(10) ? topBottom + ui.px(8) : top;
        const bool hot = hovered(x, y, w, tabH);
        ui.panel({x, y, w, tabH}, 0.62f, hot);
        heading(x, y, tabH, hot);
        ui.keycap(x + w - pad - ui.keycapWidth(key), y + std::round((tabH - lhSmall) / 2), key);
        bookmarkButtons_.push_back({x, y, w, tabH, HudHit::Tab, -1});
        return;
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
    bookmarkVisible_ = std::max(2, showHint ? withHint : withoutHint);
    const int visible = std::min(count, bookmarkVisible_);
    bookmarkItem_ = std::clamp(bookmarkItem_, 0, count);
    bookmarkScroll_ = std::clamp(bookmarkScroll_, 0, std::max(0, count - visible));
    const int listed = std::max(visible, 1);     // an empty list still takes a row, to say so
    const float addY = rowsTop + float(listed) * step, hintY = addY + step, height = std::round((showHint ? hintY + hintH : addY + rowH + inner) - y);

    ui.panel({x, y, width, height}, 0.86f, true);
    bookmarkButtons_.push_back({x, y, width, height, HudHit::Panel, -1});
    // The heading: the sign, the count, which ones are shown when they do not all fit, and a close button.
    heading(x, y, tabH, false);
    const float closeW = std::round(lh + ui.px(8)), closeH = tabH - ui.px(12), closeX = x + width - inner - closeW, closeY = y + ui.px(6);
    const bool closeHot = hovered(closeX, closeY, closeW, closeH);
    ui.button({closeX, closeY, closeW, closeH}, "", "", closeHot);
    ui.text(closeX + closeW / 2, closeY + std::round((closeH - lh) / 2), "x", Type::Body, ui.tone(closeHot ? Tone::Text : Tone::Dim), Align::Centre);
    bookmarkButtons_.push_back({closeX, closeY, closeW, closeH, HudHit::Close, -1});
    float headRight = closeX - gap;
    headRight -= ui.keycapWidth(key);
    ui.keycap(headRight, y + std::round((tabH - lhSmall) / 2), key);
    if (count > visible)
        ui.text(headRight - gap, y + std::round((tabH - lhSmall) / 2), fmt("%d-%d of %d", bookmarkScroll_ + 1, bookmarkScroll_ + visible, count), Type::Small,
                ui.tone(Tone::Dim), Align::Right);

    // The bookmarks: the name, where it is, Go and x (remove). The one of this place is in amber.
    const std::optional<Bookmark> here = placeHere();
    const float rowX = x + inner, rowW = width - 2 * inner - (count > visible ? ui.px(8) : 0.0f);
    if (count == 0) ui.text(rowX + ui.px(10), rowsTop + std::round((rowH - lh) / 2), "No bookmarks in this universe yet", Type::Body, ui.tone(Tone::Dim));
    for (int r = 0; r < visible; ++r) {
        const int i = bookmarkScroll_ + r;
        const Bookmark& b = bookmarks_[shown[size_t(i)]];
        const float ry = rowsTop + float(r) * step;
        const bool chosen = i == bookmarkItem_, isHere = here && samePlace(b, *here);
        const float removeW = std::round(lh + ui.px(10)), removeX = rowX + rowW - removeW, goW = std::round(ui.textWidth("Go") + ui.px(24)),
                    goX = removeX - ui.px(4) - goW;
        const bool rowHot = hovered(rowX, ry, goX + goW - rowX, rowH), removeHot = hovered(removeX, ry, removeW, rowH);
        ui.button({rowX, ry, goX - ui.px(4) - rowX, rowH}, "", "", chosen || rowHot);
        const float ty = ry + std::round((rowH - lh) / 2);
        const std::string where = isHere ? "here" : bookmarkWhere(b);
        const float whereX = goX - ui.px(14) - ui.textWidth(where, Type::Small);
        const Rgba nameColour = isHere ? amber : ui.tone(Tone::Text, chosen || rowHot ? 1.0f : 0.80f);
        ui.text(rowX + ui.px(14), ty, ui.fit(b.name, whereX - ui.px(12) - (rowX + ui.px(14)), Type::Body), Type::Body, nameColour);
        ui.text(whereX, ry + std::round((rowH - lhSmall) / 2), where, Type::Small, isHere ? amber : ui.tone(Tone::Dim));
        ui.button({goX, ry, goW, rowH}, "", "", rowHot || chosen);
        ui.text(goX + goW / 2, ty, "Go", Type::Body, ui.tone(rowHot || chosen ? Tone::Text : Tone::Accent), Align::Centre);
        ui.button({removeX, ry, removeW, rowH}, "", "", removeHot);
        ui.text(removeX + removeW / 2, ty, "x", Type::Body, ui.tone(removeHot ? Tone::Danger : Tone::Dim), Align::Centre);
        bookmarkButtons_.push_back({rowX, ry, goX + goW - rowX, rowH, HudHit::Go, i});
        bookmarkButtons_.push_back({removeX, ry, removeW, rowH, HudHit::Remove, i});
    }
    // A thin bar on the right when the list scrolls.
    if (count > visible) {
        const float barX = x + width - inner - ui.px(3), barH = float(listed) * step - rowGap, barTop = rowsTop + barH * float(bookmarkScroll_) / float(count);
        t.rect(barX, rowsTop, ui.px(2), barH, ui.tone(Tone::Accent, 0.25f));
        t.rect(barX, barTop, ui.px(2), barH * float(visible) / float(count), ui.tone(Tone::Accent, 0.95f));
    }

    // The last row adds this place.
    {
        const bool chosen = bookmarkItem_ == count, hot = hovered(rowX, addY, width - 2 * inner, rowH);
        const bool known = here && std::any_of(shown.begin(), shown.end(), [&](size_t i) { return samePlace(bookmarks_[i], *here); });
        const bool canAdd = here && !known;
        const std::string value = !here ? "no system here" : (known ? "bookmarked" : keyName(settings_.key[int(Action::Bookmark)]));
        ui.button({rowX, addY, width - 2 * inner, rowH}, "", canAdd ? value : "", chosen || hot, Tone::Accent, true);
        ui.text(rowX + ui.px(14), addY + std::round((rowH - lh) / 2), "+  Add this place", Type::Body, ui.tone(canAdd ? Tone::Accent : Tone::Dim));
        if (!canAdd) ui.text(rowX + width - 2 * inner - ui.px(16), addY + std::round((rowH - lhSmall) / 2), value, Type::Small, ui.tone(Tone::Dim), Align::Right);
        bookmarkButtons_.push_back({rowX, addY, width - 2 * inner, rowH, HudHit::Add, -1});
    }
    if (showHint) ui.hints(x + width / 2, hintY + ui.px(4), "Enter: go   Del: remove   Esc: close", Align::Centre);
}

}  // namespace wx
