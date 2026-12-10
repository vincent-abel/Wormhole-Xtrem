// Checks of the picture decoder: PNGs of every common layout (written here with libpng) read back as
// RGBA8 with the top row first; damaged data refused; JPEG when the build has libjpeg, a clear refusal
// when it has not.
#include <csetjmp>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include <png.h>

#include "image/image_decode.h"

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

void appendBytes(png_structp png, png_bytep data, png_size_t length) {
    auto* out = static_cast<std::vector<uint8_t>*>(png_get_io_ptr(png));
    out->insert(out->end(), data, data + length);
}
void flushNothing(png_structp) {}

// A PNG of w x h written through libpng's own writer. `rows` holds the samples as the colour type and
// bit depth want them.
std::vector<uint8_t> writePng(int w, int h, int colorType, int bitDepth, bool interlaced, const std::vector<std::vector<uint8_t>>& rows,
                              const std::vector<png_color>& palette = {}, const std::vector<uint8_t>& trns = {}, bool srgb = false, int gamma = 0) {
    std::vector<uint8_t> out;
    png_structp png = png_create_write_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, nullptr);
    png_infop info = png_create_info_struct(png);
    if (setjmp(png_jmpbuf(png))) {
        png_destroy_write_struct(&png, &info);
        return {};
    }
    png_set_write_fn(png, &out, appendBytes, flushNothing);
    png_set_IHDR(png, info, png_uint_32(w), png_uint_32(h), bitDepth, colorType, interlaced ? PNG_INTERLACE_ADAM7 : PNG_INTERLACE_NONE,
                 PNG_COMPRESSION_TYPE_DEFAULT, PNG_FILTER_TYPE_DEFAULT);
    if (!palette.empty()) png_set_PLTE(png, info, palette.data(), int(palette.size()));
    if (!trns.empty()) png_set_tRNS(png, info, trns.data(), int(trns.size()), nullptr);
    if (srgb) png_set_sRGB(png, info, PNG_sRGB_INTENT_PERCEPTUAL);
    if (gamma > 0) png_set_gAMA_fixed(png, info, gamma);
    png_write_info(png, info);
    if (bitDepth == 16) png_set_swap(png);   // our rows hold 16-bit samples little-endian
    std::vector<png_bytep> pointers;
    for (const auto& r : rows) pointers.push_back(const_cast<png_bytep>(r.data()));
    png_write_image(png, pointers.data());
    png_write_end(png, nullptr);
    png_destroy_write_struct(&png, &info);
    return out;
}

const uint8_t* pixel(const Image& im, int x, int y) { return &im.rgba[size_t(y * im.width + x) * 4]; }

}  // namespace

int main() {
    // RGBA8, 3x2: the top row is red then green then blue, the bottom row half transparent white.
    {
        std::vector<std::vector<uint8_t>> rows = {{255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255}, {255, 255, 255, 128, 255, 255, 255, 128, 255, 255, 255, 128}};
        const std::vector<uint8_t> png = writePng(3, 2, PNG_COLOR_TYPE_RGBA, 8, false, rows);
        Image im;
        std::string error;
        CHECK(decodeImage(png, "image/png", im, error));
        CHECK(im.width == 3 && im.height == 2 && im.rgba.size() == 24);
        CHECK(pixel(im, 0, 0)[0] == 255 && pixel(im, 0, 0)[1] == 0 && pixel(im, 0, 0)[3] == 255);   // top row first
        CHECK(pixel(im, 1, 0)[1] == 255 && pixel(im, 2, 0)[2] == 255);
        CHECK(pixel(im, 0, 1)[3] == 128 && pixel(im, 2, 1)[0] == 255);
        // Truncated and damaged data are refused.
        for (size_t cut : {size_t(0), size_t(8), size_t(30), png.size() / 2, png.size() - 13}) {
            Image bad;
            std::string e;
            CHECK(!decodeImage(std::span<const uint8_t>(png.data(), cut), "image/png", bad, e));
            CHECK(!e.empty());
        }
        std::vector<uint8_t> damaged = png;
        for (size_t i = 40; i < damaged.size() - 12; ++i) damaged[i] ^= 0x5A;
        Image bad;
        CHECK(!decodeImage(damaged, "image/png", bad, error));
    }
    // Grey, 8 bits: value replicated, alpha 255.
    {
        std::vector<std::vector<uint8_t>> rows = {{0, 100}, {200, 255}};
        Image im;
        std::string error;
        CHECK(decodeImage(writePng(2, 2, PNG_COLOR_TYPE_GRAY, 8, false, rows), "", im, error));
        CHECK(im.width == 2 && pixel(im, 1, 0)[0] == 100 && pixel(im, 1, 0)[2] == 100 && pixel(im, 1, 0)[3] == 255);
        CHECK(pixel(im, 0, 1)[1] == 200);
    }
    // Palette with tRNS: index 1 transparent.
    {
        const std::vector<png_color> palette = {{10, 20, 30}, {40, 50, 60}};
        std::vector<std::vector<uint8_t>> rows = {{0, 1}};
        Image im;
        std::string error;
        CHECK(decodeImage(writePng(2, 1, PNG_COLOR_TYPE_PALETTE, 8, false, rows, palette, {255, 0}), "image/png", im, error));
        CHECK(pixel(im, 0, 0)[0] == 10 && pixel(im, 0, 0)[3] == 255);
        CHECK(pixel(im, 1, 0)[0] == 40 && pixel(im, 1, 0)[3] == 0);
    }
    // 16-bit RGB: reduced to 8 bits.
    {
        std::vector<std::vector<uint8_t>> rows = {{0x00, 0xFF, 0x00, 0x80, 0x00, 0x00}};   // R 0xFF00, G 0x8000, B 0 (little-endian)
        Image im;
        std::string error;
        CHECK(decodeImage(writePng(1, 1, PNG_COLOR_TYPE_RGB, 16, false, rows), "image/png", im, error));
        CHECK(im.width == 1 && pixel(im, 0, 0)[0] >= 0xFE && pixel(im, 0, 0)[1] >= 0x7F && pixel(im, 0, 0)[1] <= 0x80 && pixel(im, 0, 0)[2] == 0);
    }
    // What a file says of its colour space changes nothing: glTF wants the samples as they are.
    for (int bits : {8, 16})
        for (int kind = 0; kind < 4; ++kind) {
            const std::vector<std::vector<uint8_t>> rows = {std::vector<uint8_t>(size_t(bits / 8) * 4, 0x80)};
            Image im;
            std::string error;
            CHECK(decodeImage(writePng(1, 1, PNG_COLOR_TYPE_RGBA, bits, false, rows, {}, {}, kind == 1, kind == 2 ? 45455 : kind == 3 ? 100000 : 0), "image/png", im, error));
            for (int k = 0; k < 4; ++k) CHECK(im.width == 1 && pixel(im, 0, 0)[k] == 0x80);
        }
    // Interlaced (Adam7), 9x9 with a pattern.
    {
        std::vector<std::vector<uint8_t>> rows(9, std::vector<uint8_t>(27));
        for (int y = 0; y < 9; ++y)
            for (int x = 0; x < 9; ++x) {
                rows[size_t(y)][size_t(x) * 3] = uint8_t(x * 20);
                rows[size_t(y)][size_t(x) * 3 + 1] = uint8_t(y * 20);
                rows[size_t(y)][size_t(x) * 3 + 2] = 7;
            }
        Image im;
        std::string error;
        CHECK(decodeImage(writePng(9, 9, PNG_COLOR_TYPE_RGB, 8, true, rows), "image/png", im, error));
        bool same = im.width == 9 && im.height == 9;
        for (int y = 0; same && y < 9; ++y)
            for (int x = 0; x < 9; ++x) same = same && pixel(im, x, y)[0] == x * 20 && pixel(im, x, y)[1] == y * 20 && pixel(im, x, y)[3] == 255;
        CHECK(same);
    }
    // Neither PNG nor JPEG.
    {
        const uint8_t junk[] = {'G', 'I', 'F', '8', '9', 'a', 0, 0};
        Image im;
        std::string error;
        CHECK(!decodeImage(junk, "image/gif", im, error));
        CHECK(error.find("image/gif") != std::string::npos);
    }
    // JPEG: decoded when the build has libjpeg, refused with a clear message otherwise.
    {
        // A minimal valid 1x1 grey baseline JPEG.
        static const uint8_t kJpeg[] = {
            0xFF, 0xD8, 0xFF, 0xE0, 0x00, 0x10, 0x4A, 0x46, 0x49, 0x46, 0x00, 0x01, 0x01, 0x00, 0x00, 0x01, 0x00, 0x01, 0x00, 0x00, 0xFF, 0xDB,
            0x00, 0x43, 0x00, 0x08, 0x06, 0x06, 0x07, 0x06, 0x05, 0x08, 0x07, 0x07, 0x07, 0x09, 0x09, 0x08, 0x0A, 0x0C, 0x14, 0x0D, 0x0C, 0x0B,
            0x0B, 0x0C, 0x19, 0x12, 0x13, 0x0F, 0x14, 0x1D, 0x1A, 0x1F, 0x1E, 0x1D, 0x1A, 0x1C, 0x1C, 0x20, 0x24, 0x2E, 0x27, 0x20, 0x22, 0x2C,
            0x23, 0x1C, 0x1C, 0x28, 0x37, 0x29, 0x2C, 0x30, 0x31, 0x34, 0x34, 0x34, 0x1F, 0x27, 0x39, 0x3D, 0x38, 0x32, 0x3C, 0x2E, 0x33, 0x34,
            0x32, 0xFF, 0xC0, 0x00, 0x0B, 0x08, 0x00, 0x01, 0x00, 0x01, 0x01, 0x01, 0x11, 0x00, 0xFF, 0xC4, 0x00, 0x1F, 0x00, 0x00, 0x01, 0x05,
            0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08,
            0x09, 0x0A, 0x0B, 0xFF, 0xC4, 0x00, 0xB5, 0x10, 0x00, 0x02, 0x01, 0x03, 0x03, 0x02, 0x04, 0x03, 0x05, 0x05, 0x04, 0x04, 0x00, 0x00,
            0x01, 0x7D, 0x01, 0x02, 0x03, 0x00, 0x04, 0x11, 0x05, 0x12, 0x21, 0x31, 0x41, 0x06, 0x13, 0x51, 0x61, 0x07, 0x22, 0x71, 0x14, 0x32,
            0x81, 0x91, 0xA1, 0x08, 0x23, 0x42, 0xB1, 0xC1, 0x15, 0x52, 0xD1, 0xF0, 0x24, 0x33, 0x62, 0x72, 0x82, 0x09, 0x0A, 0x16, 0x17, 0x18,
            0x19, 0x1A, 0x25, 0x26, 0x27, 0x28, 0x29, 0x2A, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3A, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49,
            0x4A, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5A, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6A, 0x73, 0x74, 0x75, 0x76, 0x77,
            0x78, 0x79, 0x7A, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89, 0x8A, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9A, 0xA2, 0xA3,
            0xA4, 0xA5, 0xA6, 0xA7, 0xA8, 0xA9, 0xAA, 0xB2, 0xB3, 0xB4, 0xB5, 0xB6, 0xB7, 0xB8, 0xB9, 0xBA, 0xC2, 0xC3, 0xC4, 0xC5, 0xC6, 0xC7,
            0xC8, 0xC9, 0xCA, 0xD2, 0xD3, 0xD4, 0xD5, 0xD6, 0xD7, 0xD8, 0xD9, 0xDA, 0xE1, 0xE2, 0xE3, 0xE4, 0xE5, 0xE6, 0xE7, 0xE8, 0xE9, 0xEA,
            0xF1, 0xF2, 0xF3, 0xF4, 0xF5, 0xF6, 0xF7, 0xF8, 0xF9, 0xFA, 0xFF, 0xDA, 0x00, 0x08, 0x01, 0x01, 0x00, 0x00, 0x3F, 0x00, 0xD2, 0xCF,
            0x20, 0xFF, 0xD9};
        Image im;
        std::string error;
        const bool ok = decodeImage(kJpeg, "image/jpeg", im, error);
#if WX_HAVE_JPEG
        CHECK(jpegSupported());
        CHECK(ok && im.width == 1 && im.height == 1 && pixel(im, 0, 0)[3] == 255);
        Image bad;
        CHECK(!decodeImage(std::span<const uint8_t>(kJpeg, 40), "image/jpeg", bad, error));
#else
        CHECK(!jpegSupported());
        CHECK(!ok && error.find("no libjpeg") != std::string::npos);
#endif
    }
    if (failures) {
        std::printf("%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("all image tests passed\n");
    return 0;
}
