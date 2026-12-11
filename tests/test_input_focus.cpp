// Who each key goes to, when several parts of the game read the keyboard at once.
#include <cstdio>

#include "game/input_focus.h"

using namespace wx;

static int failures = 0;
static void check(bool ok, const char* what) {
    if (!ok) {
        std::printf("FAIL: %s\n", what);
        ++failures;
    }
}

int main() {
    check(keyFocus({}) == KeyFocus::Game, "nothing open: the game");
    check(keyFocus({.bookmarkList = true}) == KeyFocus::BookmarkList, "the list alone takes its keys");
    // Build mode owns Backspace and the wheel: never the bookmarks list.
    check(keyFocus({.build = true, .bookmarkList = true}) == KeyFocus::Build, "build mode before the list");
    check(keyFocus({.console = true, .build = true, .bookmarkList = true}) == KeyFocus::Console, "the console before build mode");
    // A line being typed takes every key, whatever else is open.
    check(keyFocus({.chat = true, .menu = true, .console = true, .build = true, .bookmarkList = true}) == KeyFocus::Chat, "chat first");
    check(keyFocus({.console = true, .build = true, .bookmarkList = true, .naming = true}) == KeyFocus::Naming, "the name of a world takes every key");
    check(keyFocus({.menu = true, .build = true, .bookmarkList = true}) == KeyFocus::Menu, "the menu before the game");

    const int closeKey = 'E';
    check(consoleSymbolKey('H', closeKey), "a letter is a symbol at the console");
    check(consoleSymbolKey('7', closeKey), "a digit is a symbol");
    check(consoleSymbolKey(325, closeKey), "a keypad digit is a symbol");
    check(!consoleSymbolKey('E', closeKey), "the key that closes the console is not");
    check(!consoleSymbolKey(259, closeKey), "Backspace is not a symbol");
    check(!consoleSymbolKey(256, closeKey), "Esc is not a symbol");
    check(!consoleSymbolKey(290, closeKey), "F1 is not a symbol");

    if (failures == 0) std::printf("input focus: all checks passed\n");
    return failures == 0 ? 0 : 1;
}
