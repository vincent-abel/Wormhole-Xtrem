#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif
#include "render/figure_assets.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <system_error>

#include "core/paths.h"

namespace wx {

bool readWholeFile(const std::string& path, std::vector<uint8_t>& out) {
    std::ifstream in(fsPath(path), std::ios::binary | std::ios::ate);
    if (!in) return false;
    const std::streamoff size = in.tellg();
    if (size < 0) return false;
    out.resize(size_t(size));
    in.seekg(0);
    in.read(reinterpret_cast<char*>(out.data()), size);
    return bool(in);
}

bool decodeQoi(const std::vector<uint8_t>& bytes, FigureImage& out) {
    if (bytes.size() < 22 || std::memcmp(bytes.data(), "qoif", 4) != 0) return false;
    auto be32 = [&](size_t at) { return uint32_t(bytes[at]) << 24 | uint32_t(bytes[at + 1]) << 16 | uint32_t(bytes[at + 2]) << 8 | uint32_t(bytes[at + 3]); };
    const uint32_t width = be32(4), height = be32(8);
    if (width == 0 || height == 0 || width > 16384 || height > 16384) return false;
    out.width = int(width);
    out.height = int(height);
    out.rgba.resize(size_t(width) * height * 4);
    struct Pixel {
        uint8_t r, g, b, a;
    };
    Pixel seen[64] = {}, px{0, 0, 0, 255};
    size_t at = 14;
    const size_t end = bytes.size() - 8;
    int run = 0;
    for (size_t i = 0; i < out.rgba.size(); i += 4) {
        if (run > 0) {
            --run;
        } else if (at < end) {
            const uint8_t b1 = bytes[at++];
            if ((b1 == 0xFE && at + 3 > end) || (b1 == 0xFF && at + 4 > end)) return false;
            if (b1 == 0xFE) {
                px.r = bytes[at]; px.g = bytes[at + 1]; px.b = bytes[at + 2];
                at += 3;
            } else if (b1 == 0xFF) {
                px.r = bytes[at]; px.g = bytes[at + 1]; px.b = bytes[at + 2]; px.a = bytes[at + 3];
                at += 4;
            } else if ((b1 & 0xC0) == 0x00) {
                px = seen[b1];
            } else if ((b1 & 0xC0) == 0x40) {
                px.r = uint8_t(px.r + ((b1 >> 4) & 3) - 2);
                px.g = uint8_t(px.g + ((b1 >> 2) & 3) - 2);
                px.b = uint8_t(px.b + (b1 & 3) - 2);
            } else if ((b1 & 0xC0) == 0x80 && at < end) {
                const uint8_t b2 = bytes[at++];
                const int dg = (b1 & 0x3F) - 32;
                px.r = uint8_t(px.r + dg - 8 + ((b2 >> 4) & 0x0F));
                px.g = uint8_t(px.g + dg);
                px.b = uint8_t(px.b + dg - 8 + (b2 & 0x0F));
            } else if ((b1 & 0xC0) == 0xC0) {
                run = b1 & 0x3F;
            } else {
                return false;
            }
            seen[(px.r * 3 + px.g * 5 + px.b * 7 + px.a * 11) & 63] = px;
        } else {
            return false;                  // the bytes end before the picture does
        }
        out.rgba[i] = px.r; out.rgba[i + 1] = px.g; out.rgba[i + 2] = px.b; out.rgba[i + 3] = px.a;
    }
    return true;
}

bool loadFigurePicture(const std::string& path, FigureImage& out) {
    std::vector<uint8_t> bytes;
    if (!readWholeFile(path, bytes) || !decodeQoi(bytes, out)) return false;
    for (size_t i = 0; i < out.rgba.size(); i += 4) {
        for (size_t c = 0; c < 3; ++c) {
            const uint8_t six = out.rgba[i + c] & 0x3F;
            out.rgba[i + c] = uint8_t(six << 2 | six >> 4);
        }
        out.rgba[i + 3] = uint8_t((out.rgba[i + 3] & 0x0F) * 17);
    }
    return true;
}

namespace {

// A vertex as it is stored: eighteen bytes.
#pragma pack(push, 1)
struct StoredVertex {
    int16_t p[3];            // metres * 16384
    int8_t n[3];             // * 127
    uint8_t material;
    uint8_t boneA, boneB, weight, shade;
    uint16_t u, v;           // * 65535
};
#pragma pack(pop)
static_assert(sizeof(StoredVertex) == 18);

struct Reader {
    const std::vector<uint8_t>& bytes;
    size_t at = 0;
    bool ok = true;
    bool take(void* to, size_t count) {
        if (!ok || count > bytes.size() - at) return ok = false;
        std::memcpy(to, bytes.data() + at, count);
        at += count;
        return true;
    }
    template <typename T>
    T value() {
        T v{};
        take(&v, sizeof v);
        return v;
    }
};

}  // namespace

bool loadFigureCast(const std::string& directory, FigureCast& out, std::string& error) {
    const std::string path = directory + "/figures.wxf";
    std::vector<uint8_t> bytes;
    if (!readWholeFile(path, bytes)) {
        error = "cannot read " + path;
        return false;
    }
    Reader in{bytes};
    char magic[4] = {};
    in.take(magic, 4);
    if (!in.ok || std::memcmp(magic, "WXFG", 4) != 0 || in.value<uint32_t>() != 1) {
        error = path + " is not a cast of figures this version reads";
        return false;
    }
    out = FigureCast{};
    const uint32_t textures = in.value<uint32_t>();
    for (uint32_t i = 0; in.ok && i < textures && i < 4096; ++i) {
        FigureTexture t;
        t.large = in.value<uint8_t>() != 0;
        const uint8_t dye = in.value<uint8_t>();
        t.dye = dye == 1 ? FigureDye::Cloth : (dye == 2 ? FigureDye::Hair : FigureDye::None);
        for (float& channel : t.key) channel = in.value<uint8_t>() / 255.0f;
        t.file.resize(in.value<uint16_t>());
        in.take(t.file.data(), t.file.size());
        out.textures.push_back(std::move(t));
    }
    const uint32_t models = in.value<uint32_t>();
    for (uint32_t i = 0; in.ok && i < models && i < 4096; ++i) {
        FigureModel m;
        m.woman = in.value<uint8_t>() != 0;
        m.age = in.value<uint8_t>() / 255.0;
        m.darkHair = in.value<uint8_t>() != 0;
        for (int lod = 0; lod < kFigureLods; ++lod) {
            FigureMesh& mesh = m.lods[lod];
            const uint32_t vertices = in.value<uint32_t>();
            if (vertices == 0xFFFFFFFFu && lod > 0) {      // the same mesh as the level before
                mesh = m.lods[lod - 1];
                continue;
            }
            const uint32_t indices = in.value<uint32_t>();
            if (!in.ok || vertices > (1u << 22) || indices > (1u << 24) || indices % 3 != 0) {
                in.ok = false;
                break;
            }
            std::vector<StoredVertex> stored(vertices);
            in.take(stored.data(), stored.size() * sizeof(StoredVertex));
            mesh.indices.resize(indices);
            if (vertices <= 65536) {                       // few enough points for short indices
                std::vector<uint16_t> narrow(indices);
                in.take(narrow.data(), narrow.size() * sizeof(uint16_t));
                std::copy(narrow.begin(), narrow.end(), mesh.indices.begin());
            } else {
                in.take(mesh.indices.data(), mesh.indices.size() * sizeof(uint32_t));
            }
            if (!in.ok) break;
            mesh.vertices.reserve(vertices);
            for (const StoredVertex& s : stored) {
                FigureVertex v{};
                v.px = s.p[0] / 16384.0f; v.py = s.p[1] / 16384.0f; v.pz = s.p[2] / 16384.0f;
                const float nx = s.n[0], ny = s.n[1], nz = s.n[2], len = std::max(1.0f, std::sqrt(nx * nx + ny * ny + nz * nz));
                v.nx = nx / len; v.ny = ny / len; v.nz = nz / len;
                if (len <= 1.0f) v.ny = 1.0f;
                v.boneA = float(std::min<int>(s.boneA, kFigureBones - 1));
                v.boneB = float(std::min<int>(s.boneB, kFigureBones - 1));
                v.weight = s.weight / 255.0f;
                v.material = float(s.material);
                v.shade = s.shade / 255.0f;
                v.u = s.u / 65535.0f;
                v.v = s.v / 65535.0f;
                mesh.vertices.push_back(v);
            }
            for (uint32_t index : mesh.indices)
                if (index >= vertices) in.ok = false;
        }
        out.models.push_back(std::move(m));
    }
    if (!in.ok || out.models.empty()) {
        error = path + " is cut short or damaged";
        out = FigureCast{};
        return false;
    }
    return true;
}

namespace {
// The running program's own file, to look for the game's files beside it.
std::filesystem::path programPath(std::error_code& ec) {
#ifdef _WIN32
    wchar_t buffer[32768];
    const DWORD n = GetModuleFileNameW(nullptr, buffer, DWORD(std::size(buffer)));
    if (n == 0 || n >= std::size(buffer)) {
        ec = std::make_error_code(std::errc::no_such_file_or_directory);
        return {};
    }
    ec.clear();
    return std::filesystem::path(std::wstring(buffer, n));
#else
    return std::filesystem::read_symlink("/proc/self/exe", ec);
#endif
}
}  // namespace

std::string findAssetsDirectory(const std::string& given) {
    namespace fs = std::filesystem;
    std::error_code ec;
    auto there = [&](const fs::path& p) { return fs::is_directory(p, ec); };
    if (!given.empty()) return there(fsPath(given)) ? given : std::string();
    if (const std::string env = environment("WORMHOLE_ASSETS"); !env.empty()) return there(fsPath(env)) ? env : std::string();
    const fs::path program = programPath(ec);
    if (!ec && program.has_parent_path()) {
        const fs::path beside = program.parent_path() / "assets", above = program.parent_path().parent_path() / "assets";
        if (there(beside)) return utf8Path(beside);
        if (there(above)) return utf8Path(above);
    }
    return there("assets") ? std::string("assets") : std::string();
}

std::string shippedCacheDirectory(const std::string& assetsDirectory) { return assetsDirectory.empty() ? std::string() : assetsDirectory + "/cache"; }

}  // namespace wx
