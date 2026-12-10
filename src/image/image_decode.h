// Decoding of the pictures a model carries (PNG always, JPEG when the build found libjpeg) into RGBA8.
// No graphics dependency: the game, the model checker and the tests link it; the server does not.
#pragma once
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace wx {

struct Image {
    int width = 0, height = 0;
    std::vector<uint8_t> rgba;   // RGBA8, rows from the top, as glTF's UVs expect (no flip needed)
};

constexpr int kImageMaxSide = 16384;

// Decodes PNG or JPEG bytes. The format is told by the bytes themselves; `mime` is only a hint for the
// message when they are neither. False with `error` set when they cannot be decoded.
bool decodeImage(std::span<const uint8_t> bytes, std::string_view mime, Image& out, std::string& error);
// Whether this build reads JPEG (it was configured with libjpeg).
bool jpegSupported();

}  // namespace wx
