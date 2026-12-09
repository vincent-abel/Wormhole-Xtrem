#include "world/address.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cctype>
#include <cstdint>

#include "core/hash.h"

namespace wx {

namespace {

constexpr char kCrockford[] = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";
constexpr uint64_t kGateMask = (uint64_t(1) << 36) - 1;
constexpr uint64_t kMulA = 0x9E3779B97ull;
constexpr uint64_t kMulB = 0x2545F4915ull;
constexpr int kAxisBits = 12;
constexpr int kAxisOffset = 1 << (kAxisBits - 1);
constexpr uint64_t kChecksumSalt = 0x575841444452ull;

int crockfordDecodeChar(char c) {
    const unsigned char uc = static_cast<unsigned char>(c);
    char u = char(std::toupper(uc));
    if (u == 'O') u = '0';
    if (u == 'I' || u == 'L') u = '1';
    for (int i = 0; i < 32; ++i) {
        if (kCrockford[i] == u) return i;
    }
    return -1;
}

std::string stripSeparators(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        if (c == '-' || c == ' ' || c == '\t') continue;
        out.push_back(c);
    }
    return out;
}

uint64_t inverseOdd36(uint64_t a) {
    uint64_t x = a;
    for (int i = 0; i < 6; ++i) x *= 2 - a * x;
    return x & kGateMask;
}

uint64_t scramble36(uint64_t v) {
    v = (v * kMulA) & kGateMask;
    v ^= v >> 18;
    v = (v * kMulB) & kGateMask;
    v ^= v >> 18;
    return v;
}

uint64_t unscramble36(uint64_t v) {
    v ^= v >> 18;
    v = (v * inverseOdd36(kMulB)) & kGateMask;
    v ^= v >> 18;
    v = (v * inverseOdd36(kMulA)) & kGateMask;
    return v;
}

uint64_t zigZagEncode(int64_t v) {
    const uint64_t uv = std::bit_cast<uint64_t>(v);
    return (uv << 1) ^ (v < 0 ? ~uint64_t(0) : uint64_t(0));
}

int64_t zigZagDecode(uint64_t u) {
    const uint64_t mask = (~(u & 1ull)) + 1ull;
    return std::bit_cast<int64_t>((u >> 1) ^ mask);
}

std::string encodeCrockfordU64(uint64_t v) {
    if (v == 0) return "0";
    std::string s;
    while (v > 0) {
        s.push_back(kCrockford[v & 31ull]);
        v >>= 5;
    }
    std::reverse(s.begin(), s.end());
    return s;
}

bool decodeCrockfordU64(const std::string& text, uint64_t& out) {
    const std::string clean = stripSeparators(text);
    if (clean.empty() || clean.size() > 13) return false;
    uint64_t v = 0;
    for (size_t i = 0; i < clean.size(); ++i) {
        const int d = crockfordDecodeChar(clean[i]);
        if (d < 0) return false;
        if (i == 0 && clean.size() == 13 && d > 15) return false;  // > 64 bits
        v = (v << 5) | uint64_t(d);
    }
    out = v;
    return true;
}

std::string encodeMorton3x64(int64_t x, int64_t y, int64_t z) {
    const uint64_t ux = zigZagEncode(x);
    const uint64_t uy = zigZagEncode(y);
    const uint64_t uz = zigZagEncode(z);

    std::array<uint8_t, 39> digits{};  // 39 * 5 = 195 bits >= 192 bits
    for (int bit = 0; bit < 64; ++bit) {
        const uint64_t bx = (ux >> bit) & 1ull;
        const uint64_t by = (uy >> bit) & 1ull;
        const uint64_t bz = (uz >> bit) & 1ull;
        const int p0 = bit * 3 + 0;
        const int p1 = bit * 3 + 1;
        const int p2 = bit * 3 + 2;
        digits[size_t(p0 / 5)] |= uint8_t(bx << (p0 % 5));
        digits[size_t(p1 / 5)] |= uint8_t(by << (p1 % 5));
        digits[size_t(p2 / 5)] |= uint8_t(bz << (p2 % 5));
    }

    int top = 38;
    while (top > 0 && digits[size_t(top)] == 0) --top;
    std::string out;
    out.reserve(size_t(top + 1));
    for (int i = top; i >= 0; --i) out.push_back(kCrockford[digits[size_t(i)]]);
    return out;
}

bool decodeMorton3x64(const std::string& raw, int64_t& x, int64_t& y, int64_t& z) {
    const std::string clean = stripSeparators(raw);
    if (clean.empty() || clean.size() > 39) return false;

    std::array<uint8_t, 39> digits{};
    for (size_t i = 0; i < clean.size(); ++i) {
        const int d = crockfordDecodeChar(clean[clean.size() - 1 - i]);
        if (d < 0) return false;
        digits[i] = uint8_t(d);
    }
    if (digits[38] > 3) return false;  // bits 192..194 must be 0

    uint64_t ux = 0, uy = 0, uz = 0;
    for (int bit = 0; bit < 64; ++bit) {
        const int p0 = bit * 3 + 0;
        const int p1 = bit * 3 + 1;
        const int p2 = bit * 3 + 2;
        const uint64_t bx = (digits[size_t(p0 / 5)] >> (p0 % 5)) & 1u;
        const uint64_t by = (digits[size_t(p1 / 5)] >> (p1 % 5)) & 1u;
        const uint64_t bz = (digits[size_t(p2 / 5)] >> (p2 % 5)) & 1u;
        ux |= (bx << bit);
        uy |= (by << bit);
        uz |= (bz << bit);
    }
    x = zigZagDecode(ux);
    y = zigZagDecode(uy);
    z = zigZagDecode(uz);
    return true;
}

uint8_t gateChecksum4(uint64_t v) {
    uint32_t acc = 0xAu;
    for (int i = 0; i < 8; ++i) {
        const uint32_t nib = uint32_t((v >> (4 * i)) & 0xFull);
        acc += nib * uint32_t(2 * i + 1);
    }
    const uint32_t topNib = uint32_t((v >> 32) & 0x7ull);
    const uint32_t topBit = uint32_t((v >> 35) & 0x1ull);
    acc += topNib * 5u + topBit * 3u;
    return uint8_t(acc & 0xFu);
}

uint8_t generalCellChecksum(const CellKey& cell) {
    const uint64_t h = hashCombine(kChecksumSalt, uint64_t(cell.level), uint64_t(cell.x), uint64_t(cell.y), uint64_t(cell.z));
    return uint8_t(h & 31ull);
}

bool canUseGateCode(const CellKey& cell) {
    return cell.level == 1 && cell.x >= -kAxisOffset && cell.x < kAxisOffset && cell.y >= -kAxisOffset &&
           cell.y < kAxisOffset && cell.z >= -kAxisOffset && cell.z < kAxisOffset;
}

bool encodeCellPart(const CellKey& cell, std::string& out) {
    if (cell.level < 0 || cell.level >= kLevels) return false;
    if (canUseGateCode(cell)) return encodeGateCode(cell, out);
    const std::string body = encodeMorton3x64(cell.x, cell.y, cell.z);
    out = "L";
    out.push_back(char('0' + cell.level));
    out += body;
    out.push_back('-');
    out.push_back(kCrockford[generalCellChecksum(cell)]);
    return true;
}

bool decodeCellPart(const std::string& s, CellKey& out) {
    const std::string clean = stripSeparators(s);
    if (clean.empty()) return false;
    const char first = char(std::toupper(static_cast<unsigned char>(clean[0])));
    if (first == 'L' && clean.size() >= 4 && clean[1] >= '0' && clean[1] < ('0' + kLevels)) {
        const int level = clean[1] - '0';
        const int chk = crockfordDecodeChar(clean.back());
        if (chk < 0) return false;
        int64_t x = 0, y = 0, z = 0;
        if (!decodeMorton3x64(clean.substr(2, clean.size() - 3), x, y, z)) return false;
        if (x < INT32_MIN || x > INT32_MAX || y < INT32_MIN || y > INT32_MAX || z < INT32_MIN || z > INT32_MAX) return false;
        out = {level, int32_t(x), int32_t(y), int32_t(z)};
        return generalCellChecksum(out) == uint8_t(chk);
    }
    return decodeGateCode(s, out);
}

}  // namespace

bool encodeGateCode(const CellKey& cell, std::string& outCode) {
    if (!canUseGateCode(cell)) return false;
    const uint64_t packed36 = (uint64_t(cell.x + kAxisOffset) << (2 * kAxisBits)) |
                              (uint64_t(cell.y + kAxisOffset) << kAxisBits) |
                              uint64_t(cell.z + kAxisOffset);
    const uint64_t v = scramble36(packed36);
    const uint64_t chk = gateChecksum4(v);
    const uint64_t packed40 = (v << 4) | chk;

    outCode.clear();
    outCode.reserve(9);
    for (int i = 7; i >= 0; --i) {
        if (i == 3) outCode.push_back('-');
        outCode.push_back(kCrockford[(packed40 >> (i * 5)) & 31ull]);
    }
    return true;
}

bool decodeGateCode(const std::string& code, CellKey& outCell) {
    const std::string clean = stripSeparators(code);
    if (clean.size() != 8) return false;

    uint64_t packed40 = 0;
    for (char c : clean) {
        const int d = crockfordDecodeChar(c);
        if (d < 0) return false;
        packed40 = (packed40 << 5) | uint64_t(d);
    }

    const uint64_t v = packed40 >> 4;
    const uint64_t chk = packed40 & 0xFull;
    if (chk != gateChecksum4(v)) return false;

    const uint64_t raw = unscramble36(v);
    outCell.level = 1;
    outCell.z = int32_t(raw & ((1u << kAxisBits) - 1u)) - kAxisOffset;
    outCell.y = int32_t((raw >> kAxisBits) & ((1u << kAxisBits) - 1u)) - kAxisOffset;
    outCell.x = int32_t((raw >> (2 * kAxisBits)) & ((1u << kAxisBits) - 1u)) - kAxisOffset;
    return true;
}

std::string encodeGalaxyPrefix(const GalaxyCell& galaxy) {
    if (galaxy == GalaxyCell{0, 0, 0}) return "";
    return encodeMorton3x64(galaxy.x, galaxy.y, galaxy.z);
}

bool decodeGalaxyPrefix(const std::string& prefix, GalaxyCell& outGalaxy) {
    const std::string clean = stripSeparators(prefix);
    if (clean.empty() || clean == "0") {
        outGalaxy = {0, 0, 0};
        return true;
    }
    return decodeMorton3x64(clean, outGalaxy.x, outGalaxy.y, outGalaxy.z);
}

bool encodePlanetCode(const PlanetKey& key, const GalaxyCell& relativeTo, std::string& outCode) {
    std::string cellCode;
    if (!encodeCellPart(key.star.cell, cellCode)) return false;

    std::string prefix;
    if (!(key.galaxy == relativeTo)) {
        prefix = encodeGalaxyPrefix(key.galaxy);
        if (prefix.empty()) prefix = "0";  // explicit Home Galaxy when jumping from outside
        prefix.push_back(':');
    }

    std::string suffix;
    if (key.planet >= 0) {
        suffix = "#" + encodeCrockfordU64(key.star.index) + "." + encodeCrockfordU64(uint64_t(key.planet));
    } else if (key.star.index != 0) {
        suffix = "#" + encodeCrockfordU64(key.star.index);
    }

    outCode = prefix + cellCode + suffix;
    return true;
}

bool decodePlanetCode(const std::string& code, const GalaxyCell& currentGalaxy, PlanetKey& outKey) {
    outKey = PlanetKey{};
    outKey.galaxy = currentGalaxy;

    size_t start = 0;
    const size_t colon = code.find(':');
    if (colon != std::string::npos) {
        if (code.find(':', colon + 1) != std::string::npos) return false;
        if (!decodeGalaxyPrefix(code.substr(0, colon), outKey.galaxy)) return false;
        start = colon + 1;
    }

    const size_t hash = code.find('#', start);
    const std::string cellStr = (hash == std::string::npos) ? code.substr(start) : code.substr(start, hash - start);
    if (!decodeCellPart(cellStr, outKey.star.cell)) return false;

    if (hash != std::string::npos) {
        const std::string rest = code.substr(hash + 1);
        if (rest.empty()) return false;
        const size_t dot = rest.find('.');
        if (dot == std::string::npos) {
            uint64_t starIdx = 0;
            if (!decodeCrockfordU64(rest, starIdx) || starIdx > UINT32_MAX) return false;
            outKey.star.index = uint32_t(starIdx);
            outKey.planet = -1;
        } else {
            if (rest.find('.', dot + 1) != std::string::npos) return false;
            uint64_t starIdx = 0, planetIdx = 0;
            if (!decodeCrockfordU64(rest.substr(0, dot), starIdx) || starIdx > UINT32_MAX) return false;
            if (!decodeCrockfordU64(rest.substr(dot + 1), planetIdx) || planetIdx > INT32_MAX) return false;
            outKey.star.index = uint32_t(starIdx);
            outKey.planet = int32_t(planetIdx);
        }
    } else {
        outKey.star.index = 0;
        outKey.planet = -1;
    }

    return true;
}

std::string formatDisplayAddress(const std::string& customName, const std::string& code) {
    if (customName.empty()) return code;
    if (code.empty()) return customName;
    return customName + " [" + code + "]";
}

}  // namespace wx
