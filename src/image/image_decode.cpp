#include "image/image_decode.h"

#include <algorithm>
#include <cstring>

#include <png.h>

#if WX_HAVE_JPEG
#include <csetjmp>
#include <cstdio>
#include <jpeglib.h>
#endif

namespace wx {

namespace {

bool isPng(std::span<const uint8_t> b) {
    static const uint8_t kMagic[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    return b.size() >= 8 && std::memcmp(b.data(), kMagic, 8) == 0;
}
bool isJpeg(std::span<const uint8_t> b) { return b.size() >= 3 && b[0] == 0xFF && b[1] == 0xD8 && b[2] == 0xFF; }

bool decodePng(std::span<const uint8_t> bytes, Image& out, std::string& error) {
    png_image image;
    std::memset(&image, 0, sizeof image);
    image.version = PNG_IMAGE_VERSION;
    if (!png_image_begin_read_from_memory(&image, bytes.data(), bytes.size())) {
        error = std::string("PNG: ") + image.message;
        return false;
    }
    if (image.width < 1 || image.height < 1 || image.width > uint32_t(kImageMaxSide) || image.height > uint32_t(kImageMaxSide)) {
        png_image_free(&image);
        error = "PNG: size " + std::to_string(image.width) + "x" + std::to_string(image.height) + " out of 1..16384";
        return false;
    }
    // 16-bit files: libpng's simplified reader takes them for linear light and would turn them to sRGB
    // on the way to 8 bits. A picture of a model holds values (normals, roughness, or sRGB colour as
    // drawn), so they are read at 16 bits as they are and only shortened.
    const bool wide = (image.format & PNG_FORMAT_FLAG_LINEAR) != 0;
    image.format = wide ? PNG_FORMAT_LINEAR_RGB_ALPHA : PNG_FORMAT_RGBA;
    std::vector<uint8_t> pixels(size_t(image.width) * image.height * 4);
    std::vector<uint16_t> wideRows;
    if (wide) wideRows.resize(pixels.size());
    void* buffer = wide ? static_cast<void*>(wideRows.data()) : static_cast<void*>(pixels.data());
    if (!png_image_finish_read(&image, nullptr, buffer, 0, nullptr)) {
        error = std::string("PNG: ") + image.message;
        png_image_free(&image);
        return false;
    }
    if (wide) {
        // The linear format comes with its colour multiplied by alpha: divide it back out.
        for (size_t i = 0; i < pixels.size(); i += 4) {
            const uint32_t a = wideRows[i + 3];
            for (int k = 0; k < 3; ++k) {
                uint32_t c = wideRows[i + size_t(k)];
                if (a != 0 && a != 65535) c = std::min<uint32_t>(65535u, (c * 65535u + a / 2) / a);
                pixels[i + size_t(k)] = uint8_t((c * 255u + 32767u) / 65535u);
            }
            pixels[i + 3] = uint8_t((a * 255u + 32767u) / 65535u);
        }
    }
    out.width = int(image.width);
    out.height = int(image.height);
    out.rgba = std::move(pixels);
    return true;
}

#if WX_HAVE_JPEG
struct JpegError {
    jpeg_error_mgr mgr;
    std::jmp_buf jump;
    char message[JMSG_LENGTH_MAX];
};

extern "C" void wxJpegErrorExit(j_common_ptr info) {
    JpegError* e = reinterpret_cast<JpegError*>(info->err);
    (*info->err->format_message)(info, e->message);
    std::longjmp(e->jump, 1);
}
extern "C" void wxJpegNoOutput(j_common_ptr) {}

// Only plain C objects live in this function, so the longjmp out of libjpeg skips no destructor. The
// pixels go to a buffer the caller sized from the header; returns 0 on success, 1 on a decoding error.
int decodeJpegC(const uint8_t* data, unsigned long size, uint8_t* pixels, unsigned width, unsigned height, char* message) {
    jpeg_decompress_struct info;
    JpegError err;
    std::memset(&err, 0, sizeof err);
    info.err = jpeg_std_error(&err.mgr);
    err.mgr.error_exit = wxJpegErrorExit;
    err.mgr.output_message = wxJpegNoOutput;
    if (setjmp(err.jump)) {
        jpeg_destroy_decompress(&info);
        std::memcpy(message, err.message, JMSG_LENGTH_MAX);
        return 1;
    }
    jpeg_create_decompress(&info);
    jpeg_mem_src(&info, const_cast<unsigned char*>(data), size);
    jpeg_read_header(&info, TRUE);
    info.out_color_space = JCS_RGB;
    jpeg_start_decompress(&info);
    if (info.output_width != width || info.output_height != height || info.output_components != 3) {
        jpeg_destroy_decompress(&info);
        std::strcpy(message, "unexpected layout");
        return 1;
    }
    while (info.output_scanline < info.output_height) {
        uint8_t* row = pixels + size_t(info.output_scanline) * width * 4;
        // Read RGB into the end of the RGBA row, then spread it out from the front.
        uint8_t* rgb = row + size_t(width);
        JSAMPROW rows[1] = {rgb};
        jpeg_read_scanlines(&info, rows, 1);
        for (unsigned x = 0; x < width; ++x) {
            const uint8_t r = rgb[x * 3 + 0], g = rgb[x * 3 + 1], b = rgb[x * 3 + 2];
            row[x * 4 + 0] = r;
            row[x * 4 + 1] = g;
            row[x * 4 + 2] = b;
            row[x * 4 + 3] = 255;
        }
    }
    jpeg_finish_decompress(&info);
    jpeg_destroy_decompress(&info);
    return 0;
}

// Reads the size from the header, in the same C-style way.
int jpegSizeC(const uint8_t* data, unsigned long size, unsigned* width, unsigned* height, char* message) {
    jpeg_decompress_struct info;
    JpegError err;
    std::memset(&err, 0, sizeof err);
    info.err = jpeg_std_error(&err.mgr);
    err.mgr.error_exit = wxJpegErrorExit;
    err.mgr.output_message = wxJpegNoOutput;
    if (setjmp(err.jump)) {
        jpeg_destroy_decompress(&info);
        std::memcpy(message, err.message, JMSG_LENGTH_MAX);
        return 1;
    }
    jpeg_create_decompress(&info);
    jpeg_mem_src(&info, const_cast<unsigned char*>(data), size);
    jpeg_read_header(&info, TRUE);
    *width = info.image_width;
    *height = info.image_height;
    jpeg_destroy_decompress(&info);
    return 0;
}

bool decodeJpeg(std::span<const uint8_t> bytes, Image& out, std::string& error) {
    char message[JMSG_LENGTH_MAX] = {};
    unsigned width = 0, height = 0;
    if (jpegSizeC(bytes.data(), (unsigned long)bytes.size(), &width, &height, message) != 0) {
        error = std::string("JPEG: ") + message;
        return false;
    }
    if (width < 1 || height < 1 || width > unsigned(kImageMaxSide) || height > unsigned(kImageMaxSide)) {
        error = "JPEG: size " + std::to_string(width) + "x" + std::to_string(height) + " out of 1..16384";
        return false;
    }
    std::vector<uint8_t> pixels(size_t(width) * height * 4);
    if (decodeJpegC(bytes.data(), (unsigned long)bytes.size(), pixels.data(), width, height, message) != 0) {
        error = std::string("JPEG: ") + message;
        return false;
    }
    out.width = int(width);
    out.height = int(height);
    out.rgba = std::move(pixels);
    return true;
}
#endif

}  // namespace

bool jpegSupported() {
#if WX_HAVE_JPEG
    return true;
#else
    return false;
#endif
}

bool decodeImage(std::span<const uint8_t> bytes, std::string_view mime, Image& out, std::string& error) {
    out = Image();
    if (isPng(bytes)) return decodePng(bytes, out, error);
    if (isJpeg(bytes)) {
#if WX_HAVE_JPEG
        return decodeJpeg(bytes, out, error);
#else
        error = "JPEG: this build has no libjpeg";
        return false;
#endif
    }
    error = "not a PNG or JPEG picture" + (mime.empty() ? std::string() : " (declared " + std::string(mime) + ")");
    return false;
}

}  // namespace wx
