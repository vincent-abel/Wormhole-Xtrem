// Settings must come back as written, keep their defaults for what a file does not say, and survive
// a damaged file.
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <set>
#include <string>

#include "core/paths.h"
#include "game/settings.h"

using namespace wx;

static int failures = 0;
#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);          \
            ++failures;                                                          \
        }                                                                        \
    } while (0)

int main() {
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / fsPath("wormhole-xtrem-test-settings-José-ж");
    std::filesystem::remove_all(dir);
    const std::string path = utf8Path(dir / "deep" / "settings.txt");

    // Defaults: full volume, every action has a key and a name of its own.
    Settings d;
    CHECK(d.master == 1.0f && d.music == 1.0f && d.effects == 1.0f);
    CHECK(d.shadows && d.ambientOcclusion && d.bloom && d.temporalAA);
    CHECK(d.server.empty() && d.playerName == "Pilot");
    CHECK(d.ship == ShipDesign::Modern);
    std::set<std::string> ids, labels;
    for (int i = 0; i < kActionCount; ++i) {
        const ActionInfo& info = actionInfo(Action(i));
        CHECK(d.key[i] == info.defaultKey && info.defaultKey >= 32);
        CHECK(!keyName(d.key[i]).empty() && keyName(d.key[i]).rfind("Key ", 0) != 0);
        ids.insert(info.id);
        labels.insert(info.label);
    }
    CHECK(int(ids.size()) == kActionCount && int(labels.size()) == kActionCount);
    // The bookmarks list has a default key of its own, used by no other action.
    CHECK(std::string(actionInfo(Action::BookmarksList).id) == "bookmarks_list" && d.key[int(Action::BookmarksList)] == 'O');
    for (int i = 0; i < kActionCount; ++i)
        if (i != int(Action::BookmarksList)) CHECK(d.key[i] != d.key[int(Action::BookmarksList)]);
    CHECK(keyName('W') == "W" && keyName(290) == "F1" && keyName(340) == "Left Shift" && keyName(999) == "Key 999");

    // Round trip.
    Settings s;
    s.master = 0.5f; s.music = 0.25f; s.effects = 0.0f;
    s.key[int(Action::Forward)] = 265;      // the Up arrow
    s.key[int(Action::Jump)] = 32;          // Space
    s.shadows = false; s.bloom = false; s.temporalAA = false;
    s.server = "example.com:7778";
    s.playerName = "Nova";
    s.ship = ShipDesign::Classic;
    std::string error;
    CHECK(writeSettings(path, s, error));
    Settings r;
    CHECK(readSettings(path, r, error));
    CHECK(r.master == 0.5f && r.music == 0.25f && r.effects == 0.0f);
    for (int i = 0; i < kActionCount; ++i) CHECK(r.key[i] == s.key[i]);
    CHECK(!r.shadows && r.ambientOcclusion && !r.bloom && !r.temporalAA);
    CHECK(r.server == "example.com:7778" && r.playerName == "Nova");
    CHECK(r.ship == ShipDesign::Classic);
    r.ship = ShipDesign::Runic;
    Settings runic;
    CHECK(parseShipDesign(shipDesignId(r.ship), runic.ship) && runic.ship == ShipDesign::Runic);

    // A file that says little, and some nonsense: the rest keeps its defaults, levels stay in range.
    std::ofstream(fsPath(path), std::ios::trunc) << "wormhole-xtrem settings 1\nvolume_music 7\nkey_jump 75\nkey_bookmarks_list 77\nkey_nothing 80\nkey_back 5\ngarbage\nkey_left x\nship_design spaceliner\n";
    Settings p;
    CHECK(readSettings(path, p, error));
    CHECK(p.music == 1.0f && p.master == 1.0f);
    CHECK(p.ship == ShipDesign::Modern);      // a design it does not know keeps the default
    CHECK(p.key[int(Action::Jump)] == 75 && p.key[int(Action::BookmarksList)] == 77 && p.key[int(Action::Back)] == 'S' && p.key[int(Action::Left)] == 'A');

    // No file: refused, and the settings are left alone.
    Settings untouched;
    untouched.master = 0.3f;
    CHECK(!readSettings(utf8Path(dir / "absent.txt"), untouched, error) && untouched.master == 0.3f);

    // The default file under a home whose name is not ASCII, as for a Windows user named José: the
    // environment, the directories made on the way and the file all keep the name.
    {
        const std::string home = utf8Path(dir / fsPath("José"));
#ifdef _WIN32
        CHECK(setEnvironment("APPDATA", home));
#else
        CHECK(setEnvironment("XDG_CONFIG_HOME", home));
#endif
        CHECK(defaultSettingsPath() == home + "/wormhole-xtrem/settings.txt");
        CHECK(writeSettings(defaultSettingsPath(), s, error));
        CHECK(std::filesystem::is_regular_file(dir / fsPath("José") / "wormhole-xtrem" / "settings.txt"));
        Settings again;
        CHECK(readSettings(defaultSettingsPath(), again, error) && again.playerName == "Nova" && again.master == 0.5f);
    }

#ifdef _WIN32
    _putenv_s("APPDATA", "C:/Users/user/AppData/Roaming");
    CHECK(defaultSettingsPath() == "C:/Users/user/AppData/Roaming/wormhole-xtrem/settings.txt");
#else
    setenv("XDG_CONFIG_HOME", "/config/home", 1);
    CHECK(defaultSettingsPath() == "/config/home/wormhole-xtrem/settings.txt");
    unsetenv("XDG_CONFIG_HOME");
    setenv("HOME", "/home/user", 1);
    CHECK(defaultSettingsPath() == "/home/user/.config/wormhole-xtrem/settings.txt");
#endif

    std::filesystem::remove_all(dir);
    if (failures == 0) std::printf("settings: all checks passed\n");
    return failures == 0 ? 0 : 1;
}
