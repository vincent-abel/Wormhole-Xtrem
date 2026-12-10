#include "image/image_decode.h"

#include <csetjmp>
#include <cstring>

#include <png.h>

#if WX_HAVE_JPEG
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

// libpng's plain reader, not its simplified one: that one applies the gAMA, sRGB and iCCP chunks, and
// takes 16-bit files for linear light. A picture of a model holds values (normals, roughness, colour as
// drawn) that glTF wants read as they are.
struct PngSource {
    const uint8_t* data;
    size_t size, at;
    char message[128];
};

extern "C" void wxPngError(png_structp png, png_const_charp what) {
    PngSource* source = static_cast<PngSource*>(png_get_error_ptr(png));
    std::strncpy(source->message, what, sizeof source->message - 1);
    png_longjmp(png, 1);
}
extern "C" void wxPngWarning(png_structp, png_const_charp) {}
extern "C" void wxPngRead(png_structp png, png_bytep to, png_size_t count) {
    PngSource* source = static_cast<PngSource*>(png_get_io_ptr(png));
    if (count > source->size - source->at) png_error(png, "the file is cut short");
    std::memcpy(to, source->data + source->at, count);
    source->at += count;
}

// Only plain C objects live in this function, so the longjmp out of libpng skips no destructor. With
// `pixels` null it stops after the size; otherwise the caller sized them from it (RGBA, 8 bits). Returns
// 0 on success, 1 on an error, whose message is then in `source`.
int readPngC(PngSource* source, uint8_t* pixels, png_uint_32* width, png_uint_32* height) {
    png_structp png = png_create_read_struct(PNG_LIBPNG_VER_STRING, source, wxPngError, wxPngWarning);
    if (!png) return 1;
    png_infop info = png_create_info_struct(png);
    if (!info || setjmp(png_jmpbuf(png))) {
        png_destroy_read_struct(&png, &info, nullptr);
        return 1;
    }
    png_set_read_fn(png, source, wxPngRead);
    png_set_benign_errors(png, 1);   // a damaged chunk that the pixels do not need is no reason to refuse
    png_read_info(png, info);
    if (!pixels) {
        *width = png_get_image_width(png, info);
        *height = png_get_image_height(png, info);
        png_destroy_read_struct(&png, &info, nullptr);
        return 0;
    }
    png_set_expand(png);             // palettes, less than 8 bits, and tRNS to alpha
    png_set_scale_16(png);
    png_set_gray_to_rgb(png);
    png_set_add_alpha(png, 0xFF, PNG_FILLER_AFTER);
    const int passes = png_set_interlace_handling(png);
    png_read_update_info(png, info);
    if (png_get_rowbytes(png, info) != size_t(*width) * 4) png_error(png, "unexpected layout");
    for (int pass = 0; pass < passes; ++pass)
        for (png_uint_32 y = 0; y < *height; ++y) png_read_row(png, pixels + size_t(y) * *width * 4, nullptr);
    png_read_end(png, nullptr);
    png_destroy_read_struct(&png, &info, nullptr);
    return 0;
}

bool decodePng(std::span<const uint8_t> bytes, Image& out, std::string& error) {
    PngSource source{bytes.data(), bytes.size(), 0, {}};
    png_uint_32 width = 0, height = 0;
    if (readPngC(&source, nullptr, &width, &height) != 0) {
        error = std::string("PNG: ") + source.message;
        return false;
    }
    if (width < 1 || height < 1 || width > png_uint_32(kImageMaxSide) || height > png_uint_32(kImageMaxSide)) {
        error = "PNG: size " + std::to_string(width) + "x" + std::to_string(height) + " out of 1..16384";
        return false;
    }
    std::vector<uint8_t> pixels(size_t(width) * height * 4);
    source.at = 0;
    if (readPngC(&source, pixels.data(), &width, &height) != 0) {
        error = std::string("PNG: ") + source.message;
        return false;
    }
    out.width = int(width);
    out.height = int(height);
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
