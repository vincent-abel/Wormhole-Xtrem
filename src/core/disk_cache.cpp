#include "core/disk_cache.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <random>
#include <system_error>
#include <thread>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <fcntl.h>
#include <io.h>
#include <process.h>
#include <windows.h>
#else
#include <unistd.h>
#endif

#include "core/hash.h"

namespace wx {

namespace {

constexpr char kMagic[8] = {'W', 'X', 'C', 'A', 'C', 'H', 'E', '\n'};
constexpr uint32_t kFormat = 1;
constexpr uint64_t kMaxBlobs = 4096;

struct Directories {
    std::mutex mutex;
    bool set = false;
    std::string write;
    std::vector<std::string> read;
};
Directories& directories() {
    static Directories d;
    return d;
}

void put32(std::vector<uint8_t>& out, uint32_t v) {
    for (int i = 0; i < 4; ++i) out.push_back(uint8_t(v >> (8 * i)));
}
void put64(std::vector<uint8_t>& out, uint64_t v) {
    for (int i = 0; i < 8; ++i) out.push_back(uint8_t(v >> (8 * i)));
}
uint64_t get(const uint8_t* p, int bytes) {
    uint64_t v = 0;
    for (int i = 0; i < bytes; ++i) v |= uint64_t(p[i]) << (8 * i);
    return v;
}

std::vector<std::string> readDirectories() {
    Directories& d = directories();
    const std::string first = cacheDirectory();
    std::lock_guard<std::mutex> lock(d.mutex);
    std::vector<std::string> all;
    if (!first.empty()) all.push_back(first);
    for (const std::string& r : d.read)
        if (r != first) all.push_back(r);
    return all;
}

// Paths are UTF-8 strings everywhere in the game. On Windows the narrow functions of the C library
// and std::filesystem::path(std::string) read them in the local code page instead, which turns a
// user name such as "José" into another path: there they go through the wide functions.
std::filesystem::path fsPath(const std::string& utf8) {
#ifdef _WIN32
    return std::filesystem::path(std::u8string(utf8.begin(), utf8.end()));
#else
    return std::filesystem::path(utf8);
#endif
}

// An environment variable, in UTF-8; empty when unset.
std::string environment(const char* name) {
#ifdef _WIN32
    const std::filesystem::path wide = fsPath(name);
    const wchar_t* value = _wgetenv(wide.c_str());
    if (!value || !*value) return {};
    const std::u8string u8 = std::filesystem::path(value).u8string();
    return std::string(u8.begin(), u8.end());
#else
    const char* value = std::getenv(name);
    return value ? std::string(value) : std::string();
#endif
}

// Opens a file in binary mode. A reader lets the file be replaced while it reads it (on Windows a file
// open in the usual way cannot be renamed over, so another copy of the game writing the same entry
// would fail): it goes on reading the old contents.
std::FILE* openFile(const std::string& path, bool write) {
#ifdef _WIN32
    const std::filesystem::path p = fsPath(path);
    if (write) return _wfopen(p.c_str(), L"wb");
    HANDLE h = CreateFileW(p.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (h == INVALID_HANDLE_VALUE) return nullptr;
    const int fd = _open_osfhandle(reinterpret_cast<intptr_t>(h), _O_RDONLY | _O_BINARY);
    if (fd < 0) {
        CloseHandle(h);
        return nullptr;
    }
    std::FILE* f = _fdopen(fd, "rb");
    if (!f) _close(fd);
    return f;
#else
    return std::fopen(path.c_str(), write ? "wb" : "rb");
#endif
}

// Puts the finished temporary file in the place of the entry, at once: a reader sees the old entry
// or the new one, never none or half of one.
bool replaceFile(const std::string& from, const std::string& to) {
#ifdef _WIN32
    // An antivirus or the indexer may hold a file that was just written for a moment: tried again
    // a few times before giving up (the entry is then only not kept).
    const std::filesystem::path a = fsPath(from), b = fsPath(to);
    for (int attempt = 0; attempt < 8; ++attempt) {
        if (MoveFileExW(a.c_str(), b.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return true;
        const DWORD error = GetLastError();
        if (error != ERROR_ACCESS_DENIED && error != ERROR_SHARING_VIOLATION && error != ERROR_LOCK_VIOLATION) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(2 << attempt));
    }
    return false;
#else
    std::error_code ec;
    std::filesystem::rename(from, to, ec);      // rename(2): atomic, replaces the file that exists
    return !ec;
#endif
}

int processId() {
#ifdef _WIN32
    return _getpid();
#else
    return int(getpid());
#endif
}

}  // namespace

std::string defaultCacheDirectory() {
#ifdef _WIN32
    if (const std::string local = environment("LOCALAPPDATA"); !local.empty()) return local + "/wormhole-xtrem/cache";
#endif
    if (const std::string cache = environment("XDG_CACHE_HOME"); !cache.empty()) return cache + "/wormhole-xtrem";
    if (const std::string home = environment("HOME"); !home.empty()) return home + "/.cache/wormhole-xtrem";
    return {};
}

void setCacheDirectory(const std::string& directory) {
    Directories& d = directories();
    std::lock_guard<std::mutex> lock(d.mutex);
    d.write = directory;
    d.set = true;
}

std::string cacheDirectory() {
    Directories& d = directories();
    std::lock_guard<std::mutex> lock(d.mutex);
    if (!d.set) {
        d.set = true;
        const std::string env = environment("WORMHOLE_CACHE");
        if (!env.empty()) d.write = env == "off" ? std::string() : env;
        else d.write = defaultCacheDirectory();
    }
    return d.write;
}

void addCacheReadDirectory(const std::string& directory) {
    Directories& d = directories();
    std::lock_guard<std::mutex> lock(d.mutex);
    if (!directory.empty() && std::find(d.read.begin(), d.read.end(), directory) == d.read.end()) d.read.push_back(directory);
}

CacheKey::CacheKey(const std::string& kind) : h_(0x5758434B45590001ull) { add(kind); }
CacheKey& CacheKey::add(uint64_t v) {
    h_ = hashCombine(h_, v);
    return *this;
}
CacheKey& CacheKey::add(double v) {
    uint64_t bits;
    std::memcpy(&bits, &v, sizeof bits);
    return add(bits);
}
CacheKey& CacheKey::add(const std::string& s) { return add(s.data(), s.size()); }
CacheKey& CacheKey::add(const void* bytes, size_t size) {
    add(uint64_t(size));
    return add(checksum(bytes, size));
}
CacheKey& CacheKey::addFile(const std::string& path) {
    std::error_code ec;
    const std::filesystem::path file = fsPath(path);
    const uintmax_t size = std::filesystem::file_size(file, ec);
    if (ec) return add(std::string("missing")).add(path);
    const auto time = std::filesystem::last_write_time(file, ec);
    return add(path).add(uint64_t(size)).add(ec ? uint64_t(0) : uint64_t(time.time_since_epoch().count()));
}

uint64_t checksum(const void* bytes, size_t size, uint64_t seed) {
    // Four independent lanes of multiply and rotate, eight bytes at a time.
    const uint8_t* p = static_cast<const uint8_t*>(bytes);
    uint64_t lane[4] = {seed ^ 0x243F6A8885A308D3ull, seed ^ 0x13198A2E03707344ull, seed ^ 0xA4093822299F31D0ull, seed ^ 0x082EFA98EC4E6C89ull};
    constexpr uint64_t kPrime = 0x9E3779B97F4A7C15ull;
    size_t i = 0;
    for (; i + 32 <= size; i += 32)
        for (int k = 0; k < 4; ++k) {
            uint64_t w;
            std::memcpy(&w, p + i + size_t(k) * 8, 8);
            lane[k] = ((lane[k] ^ w) * kPrime);
            lane[k] = (lane[k] << 31) | (lane[k] >> 33);
        }
    uint64_t h = mix64(lane[0]) ^ mix64(lane[1] + 1) ^ mix64(lane[2] + 2) ^ mix64(lane[3] + 3);
    for (; i < size; ++i) h = hashCombine(h, uint64_t(p[i]));
    return hashCombine(h, uint64_t(size));
}

bool readCacheFile(const std::string& path, uint64_t key, std::vector<std::vector<uint8_t>>& blobs) {
    blobs.clear();
    std::FILE* f = openFile(path, false);
    if (!f) return false;
    bool ok = false;
    uint8_t head[28];
    if (std::fread(head, 1, sizeof head, f) == sizeof head && std::memcmp(head, kMagic, 8) == 0 && get(head + 8, 4) == kFormat &&
        get(head + 12, 8) == key) {
        const uint64_t count = get(head + 20, 8);
        std::vector<uint8_t> sizes(size_t(count <= kMaxBlobs ? count : 0) * 8);
        if (count <= kMaxBlobs && std::fread(sizes.data(), 1, sizes.size(), f) == sizes.size()) {
            ok = true;
            uint64_t sum = checksum(sizes.data(), sizes.size(), key);
            blobs.resize(size_t(count));
            for (size_t b = 0; b < blobs.size() && ok; ++b) {
                const uint64_t size = get(&sizes[b * 8], 8);
                if (size > (uint64_t(1) << 34)) { ok = false; break; }
                blobs[b].resize(size_t(size));
                ok = std::fread(blobs[b].data(), 1, blobs[b].size(), f) == blobs[b].size();
                if (ok) sum = hashCombine(sum, checksum(blobs[b].data(), blobs[b].size()));
            }
            uint8_t tail[8];
            ok = ok && std::fread(tail, 1, 8, f) == 8 && get(tail, 8) == sum && std::fgetc(f) == EOF;
        }
    }
    std::fclose(f);
    if (!ok) blobs.clear();
    return ok;
}

bool writeCacheFile(const std::string& path, uint64_t key, const std::vector<std::vector<uint8_t>>& blobs) {
    static std::atomic<uint64_t> serial{0};
    std::error_code ec;
    const std::filesystem::path file = fsPath(path);
    if (file.has_parent_path()) std::filesystem::create_directories(file.parent_path(), ec);
    std::vector<uint8_t> head(kMagic, kMagic + 8);
    put32(head, kFormat);
    put64(head, key);
    put64(head, blobs.size());
    std::vector<uint8_t> sizes;
    for (const auto& b : blobs) put64(sizes, b.size());
    uint64_t sum = checksum(sizes.data(), sizes.size(), key);
    for (const auto& b : blobs) sum = hashCombine(sum, checksum(b.data(), b.size()));
    std::vector<uint8_t> tail;
    put64(tail, sum);
    // A name of its own for the temporary file, so two writers (threads or programs) never share one.
    const std::string temporary =
        path + ".part" + std::to_string(processId()) + "-" + std::to_string(serial++) + "-" + std::to_string(std::random_device{}());
    std::FILE* f = openFile(temporary, true);
    if (!f) return false;
    bool ok = std::fwrite(head.data(), 1, head.size(), f) == head.size() && std::fwrite(sizes.data(), 1, sizes.size(), f) == sizes.size();
    for (const auto& b : blobs) ok = ok && std::fwrite(b.data(), 1, b.size(), f) == b.size();
    ok = ok && std::fwrite(tail.data(), 1, tail.size(), f) == tail.size();
    ok = std::fclose(f) == 0 && ok;
    ok = ok && replaceFile(temporary, path);
    if (!ok) std::filesystem::remove(fsPath(temporary), ec);
    return ok;
}

bool readCacheEntry(const std::string& name, uint64_t key, std::vector<std::vector<uint8_t>>& blobs) {
    for (const std::string& dir : readDirectories())
        if (readCacheFile(dir + "/" + name, key, blobs)) return true;
    return false;
}

bool writeCacheEntry(const std::string& name, uint64_t key, const std::vector<std::vector<uint8_t>>& blobs) {
    const std::string dir = cacheDirectory();
    return !dir.empty() && writeCacheFile(dir + "/" + name, key, blobs);
}

}  // namespace wx
