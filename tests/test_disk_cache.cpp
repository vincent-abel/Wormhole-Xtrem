// An entry of the cache on disk must come back exactly as written, and be refused when its key
// differs, when it is damaged or cut short, or when the cache is off.
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "core/disk_cache.h"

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
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "wormhole-xtrem-test-cache";
    fs::remove_all(dir);
    setCacheDirectory((dir / "user").string());

    std::vector<std::vector<uint8_t>> blobs = {{}, {1, 2, 3}, std::vector<uint8_t>(100003)};
    for (size_t i = 0; i < blobs[2].size(); ++i) blobs[2][i] = uint8_t(i * 7 + 3);
    const uint64_t key = CacheKey("test").add(uint64_t(42)).add(2.5).add(std::string("grass")).value();
    CHECK(key != CacheKey("test").add(uint64_t(43)).add(2.5).add(std::string("grass")).value());
    CHECK(key != CacheKey("other").add(uint64_t(42)).add(2.5).add(std::string("grass")).value());

    // Round trip, through a directory that did not exist.
    std::vector<std::vector<uint8_t>> read;
    CHECK(!readCacheEntry("deep/entry.bin", key, read));
    CHECK(writeCacheEntry("deep/entry.bin", key, blobs));
    CHECK(readCacheEntry("deep/entry.bin", key, read));
    CHECK(read == blobs);
    // Written again over itself.
    blobs[1] = {9, 8};
    CHECK(writeCacheEntry("deep/entry.bin", key, blobs));
    CHECK(readCacheEntry("deep/entry.bin", key, read) && read == blobs);
    // No temporary file is left behind.
    int files = 0;
    for (const auto& e : fs::directory_iterator(dir / "user" / "deep")) files += e.is_regular_file() ? 1 : 0;
    CHECK(files == 1);

    // Another key: the entry was made from other sources, or by other code.
    CHECK(!readCacheEntry("deep/entry.bin", key + 1, read) && read.empty());

    const fs::path file = dir / "user" / "deep" / "entry.bin";
    const auto size = fs::file_size(file);
    auto damage = [&](std::streamoff at) {
        std::fstream f(file, std::ios::in | std::ios::out | std::ios::binary);
        f.seekg(at);
        char c = 0;
        f.get(c);
        f.seekp(at);
        f.put(char(c ^ 0x10));
    };
    // One byte changed in the data, in the table of sizes, in the checksum: refused each time.
    for (std::streamoff at : {std::streamoff(size / 2), std::streamoff(30), std::streamoff(size - 1)}) {
        CHECK(writeCacheEntry("deep/entry.bin", key, blobs));
        damage(at);
        CHECK(!readCacheEntry("deep/entry.bin", key, read) && read.empty());
    }
    // Cut short, or with bytes after its end.
    CHECK(writeCacheEntry("deep/entry.bin", key, blobs));
    fs::resize_file(file, size - 5);
    CHECK(!readCacheEntry("deep/entry.bin", key, read));
    CHECK(writeCacheEntry("deep/entry.bin", key, blobs));
    { std::ofstream(file, std::ios::app | std::ios::binary) << 'x'; }
    CHECK(!readCacheEntry("deep/entry.bin", key, read));
    // Not a cache file at all.
    { std::ofstream(file, std::ios::trunc | std::ios::binary) << "hello"; }
    CHECK(!readCacheEntry("deep/entry.bin", key, read));

    // A read-only directory is read after the user's, and never written.
    CHECK(writeCacheFile((dir / "shipped" / "s.bin").string(), key, blobs));
    addCacheReadDirectory((dir / "shipped").string());
    CHECK(readCacheEntry("s.bin", key, read) && read == blobs);
    CHECK(!fs::exists(dir / "user" / "s.bin"));

    // The key of a file follows its size and date.
    const std::string source = (dir / "source.txt").string();
    const uint64_t none = CacheKey("f").addFile(source).value();
    { std::ofstream(source) << "abc"; }
    const uint64_t first = CacheKey("f").addFile(source).value();
    CHECK(first != none && first == CacheKey("f").addFile(source).value());
    { std::ofstream(source) << "abcd"; }
    CHECK(CacheKey("f").addFile(source).value() != first);

    // The cache turned off: nothing is written or read.
    setCacheDirectory("");
    CHECK(!writeCacheEntry("off.bin", key, blobs));
    CHECK(!readCacheEntry("deep/entry.bin", key, read));

    fs::remove_all(dir);
    if (failures == 0) std::printf("disk cache: all tests passed\n");
    return failures == 0 ? 0 : 1;
}
