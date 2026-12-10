#include "core/paths.h"

#include <cstdlib>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#endif

namespace wx {

std::filesystem::path fsPath(const std::string& utf8) {
#ifdef _WIN32
    return std::filesystem::path(std::u8string(utf8.begin(), utf8.end()));
#else
    return std::filesystem::path(utf8);
#endif
}

std::string utf8Path(const std::filesystem::path& path) {
#ifdef _WIN32
    const std::u8string u8 = path.u8string();
    return std::string(u8.begin(), u8.end());
#else
    return path.string();
#endif
}

std::string environment(const char* name) {
#ifdef _WIN32
    const std::filesystem::path wide = fsPath(name);
    const wchar_t* value = _wgetenv(wide.c_str());
    if (!value || !*value) return {};
    return utf8Path(std::filesystem::path(value));
#else
    const char* value = std::getenv(name);
    return value ? std::string(value) : std::string();
#endif
}

bool setEnvironment(const char* name, const std::string& value) {
#ifdef _WIN32
    return _wputenv_s(fsPath(name).c_str(), fsPath(value).c_str()) == 0;
#else
    return setenv(name, value.c_str(), 1) == 0;
#endif
}

std::FILE* openFile(const std::string& path, const char* mode) {
#ifdef _WIN32
    return _wfopen(fsPath(path).c_str(), fsPath(mode).c_str());
#else
    return std::fopen(path.c_str(), mode);
#endif
}

bool readWholeFile(const std::string& path, std::vector<uint8_t>& out, std::string& error, size_t maxBytes) {
    out.clear();
    std::FILE* f = openFile(path, "rb");
    if (!f) {
        error = "cannot open";
        return false;
    }
    uint8_t chunk[65536];
    bool ok = true;
    for (;;) {
        const size_t n = std::fread(chunk, 1, sizeof chunk, f);
        if (out.size() + n > maxBytes) {
            error = "file too large";
            ok = false;
            break;
        }
        out.insert(out.end(), chunk, chunk + n);
        if (n < sizeof chunk) {
            if (std::ferror(f)) {
                error = "read error";
                ok = false;
            }
            break;
        }
    }
    std::fclose(f);
    if (!ok) out.clear();
    return ok;
}

std::vector<std::string> utf8Arguments(int argc, char** argv) {
    std::vector<std::string> out;
#ifdef _WIN32
    int count = 0;
    if (LPWSTR* wide = CommandLineToArgvW(GetCommandLineW(), &count)) {
        for (int i = 0; i < count; ++i) out.push_back(utf8Path(std::filesystem::path(wide[i])));
        LocalFree(wide);
        return out;
    }
#endif
    for (int i = 0; i < argc; ++i) out.push_back(argv[i]);
    return out;
}

}  // namespace wx
