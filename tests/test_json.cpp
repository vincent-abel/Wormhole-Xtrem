// Checks of the JSON reader: valid documents, member order, escapes, UTF-8, the errors with their line
// and column, every prefix of a document refused without a crash, numbers whatever the locale.
#include <clocale>
#include <cmath>
#include <cstdio>
#include <locale>
#include <string>

#include "core/json.h"

using namespace wx;

static int failures = 0;
#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #cond);        \
            ++failures;                                                          \
        }                                                                        \
    } while (0)

namespace {

bool fails(const std::string& text, const std::string& where) {
    Json j;
    std::string error;
    const bool ok = parseJson(text, j, error);
    if (ok) return false;
    if (error.rfind(where, 0) != 0) std::printf("  error was '%s', expected it to start with '%s'\n", error.c_str(), where.c_str());
    return error.rfind(where, 0) == 0;
}

}  // namespace

int main() {
    const std::string doc = R"({
  "z": 1, "a": [true, false, null, -0.5e2, "x"],
  "obj": {"k": "v\n\"q\"\u00e9\ud83d\ude00", "n": 9007199254740993, "i": 9007199254740992},
  "e": [], "o": {}
})";
    Json j;
    std::string error;
    CHECK(parseJson(doc, j, error));
    CHECK(j.isObject() && j.size() == 5);
    CHECK(j.members[0].first == "z" && j.members[1].first == "a" && j.members[2].first == "obj");   // order kept
    CHECK(j.find("z")->integer(0) == 1);
    const Json& a = *j.find("a");
    CHECK(a.size() == 5 && a[0].boolean(false) && !a[1].boolean(true) && a[2].type == Json::Type::Null);
    CHECK(a[3].number(0) == -50.0);
    CHECK(a[4].string("") == "x");
    CHECK(a[99].type == Json::Type::Null);
    CHECK(j.find("missing") == nullptr);
    CHECK(a.find("z") == nullptr);
    const Json& obj = *j.find("obj");
    CHECK(obj.find("k")->string("") == "v\n\"q\"\xC3\xA9\xF0\x9F\x98\x80");
    CHECK(obj.find("i")->integer(-1) == 9007199254740992ll);   // 2^53, exact
    CHECK(obj.find("k")->integer(-7) == -7);
    CHECK(j.find("e")->isArray() && j.find("e")->size() == 0);
    CHECK(j.find("o")->isObject() && j.find("o")->size() == 0);
    Json plain;
    CHECK(parseJson("\"caf\xC3\xA9\"", plain, error) && plain.string("") == "caf\xC3\xA9");
    CHECK(parseJson("  42  ", plain, error) && plain.integer(0) == 42);
    CHECK(parseJson("1.5", plain, error) && plain.integer(-1) == -1);
    CHECK(parseJson("1e-400", plain, error) && plain.number(1) == 0.0);   // underflow is zero

    // Errors, with where they are.
    CHECK(fails("{\"a\": \"\\ud800\"}", "line 1, column 14"));                // lone high surrogate
    CHECK(fails("[\"\\udc00\"]", "line 1, column"));                           // lone low surrogate
    CHECK(fails("[\"\xC3\x28\"]", "line 1, column 3"));                         // bad UTF-8
    CHECK(fails("[\"\xE0\x80\xAF\"]", "line 1, column 3"));                     // overlong
    CHECK(fails("{\"a\": 1,\n}", "line 2, column 1"));                          // trailing comma
    CHECK(fails("[1,]", "line 1, column 4"));
    CHECK(fails("[1e999]", "line 1, column 2"));
    CHECK(fails("{} x", "line 1, column 4"));
    CHECK(fails("[01]", "line 1, column 3"));
    CHECK(fails("[NaN]", "line 1, column 2"));
    CHECK(fails("\"tab\there\"", "line 1, column 5"));
    std::string deep(65, '['), deepEnd(65, ']');
    CHECK(fails(deep + deepEnd, "line 1, column 65"));
    std::string ok64(64, '['), ok64End(64, ']');
    CHECK(parseJson(ok64 + ok64End, plain, error));
    CHECK(fails("", "line 1, column 1"));
    // Every prefix of a valid document is refused, and nothing crashes.
    for (size_t n = 0; n < doc.size(); ++n) {
        Json part;
        std::string e;
        const bool ok = parseJson(doc.substr(0, n), part, e);
        CHECK(!ok);
        CHECK(!e.empty());
    }
    // Numbers do not depend on the locale.
    bool localeTried = false;
    for (const char* name : {"fr_FR.UTF-8", "fr_FR.utf8", "de_DE.UTF-8"}) {
        if (!std::setlocale(LC_ALL, name)) continue;
        try {
            std::locale::global(std::locale(name));
        } catch (...) {
        }
        Json n;
        CHECK(parseJson("[3.25, -1.5e3]", n, error) && n[0].number(0) == 3.25 && n[1].number(0) == -1500.0);
        localeTried = true;
        std::setlocale(LC_ALL, "C");
        std::locale::global(std::locale::classic());
        break;
    }
    if (!localeTried) std::printf("(no French or German locale here: locale check skipped)\n");
    if (failures) {
        std::printf("%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("all json tests passed\n");
    return 0;
}
