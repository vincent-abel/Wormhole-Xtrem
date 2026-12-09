// A cache on disk of what takes long to make at start-up and is the same at every start: the
// textures once decoded, resized and compressed, and the compiled shader programs. Each entry is
// one file holding a few blobs of bytes, stamped with a key that names everything it was made
// from (the size and date of the source files, the version of the code that made it), so an entry
// made from other sources or by other code is refused and made again.
//
// Entries are read from the user's cache directory, then from the read-only directories added with
// addCacheReadDirectory() (for instance one shipped with the game); they are written only to the
// user's cache directory.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace wx {

// wormhole-xtrem in the user's cache directory: %LOCALAPPDATA% on Windows, $XDG_CACHE_HOME or
// ~/.cache elsewhere. Empty when none of these is set.
std::string defaultCacheDirectory();
// The directory entries are written to and read from first; an empty one turns the cache off.
// Until set, the WORMHOLE_CACHE environment variable ("off" turns the cache off), or the default.
void setCacheDirectory(const std::string& directory);
std::string cacheDirectory();
// Another directory entries are read from (never written to), after the user's.
void addCacheReadDirectory(const std::string& directory);

// Builds the key of an entry from everything it depends on.
class CacheKey {
public:
    explicit CacheKey(const std::string& kind);
    CacheKey& add(uint64_t v);
    CacheKey& add(double v);
    CacheKey& add(const std::string& s);
    CacheKey& add(const void* bytes, size_t size);
    // The size and the date of a file (a missing file counts too: making it appear changes the key).
    CacheKey& addFile(const std::string& path);
    uint64_t value() const { return h_; }

private:
    uint64_t h_;
};

// A fast checksum of bytes (not cryptographic), for the entries' integrity.
uint64_t checksum(const void* bytes, size_t size, uint64_t seed = 0);

// Reads the entry `name` of the cache directories. False, with `blobs` empty, when there is none or
// it was written with another key, by another version of the format, or is damaged.
bool readCacheEntry(const std::string& name, uint64_t key, std::vector<std::vector<uint8_t>>& blobs);
// Writes the entry `name` to the user's cache directory (through a temporary file renamed when
// complete, so a reader never sees half an entry). False if the cache is off or the write failed.
bool writeCacheEntry(const std::string& name, uint64_t key, const std::vector<std::vector<uint8_t>>& blobs);
// The same, at a given path (for tests and tools).
bool readCacheFile(const std::string& path, uint64_t key, std::vector<std::vector<uint8_t>>& blobs);
bool writeCacheFile(const std::string& path, uint64_t key, const std::vector<std::vector<uint8_t>>& blobs);

}  // namespace wx
