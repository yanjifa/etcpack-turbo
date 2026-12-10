// SPDX-License-Identifier: Apache-2.0
#include "native_api.h"
#include "metal_backend.h"

#include <cstdio>
#include <cstdlib>
#include <array>
#include <cstring>
#include <limits>
#include <mutex>
#include <stdexcept>

extern int codec, format, formatSigned, speed, metric, verbose, ktxFile;
extern int* valtab;
int etcpack_report_progress = 0;
bool readCompressParams();
void setupAlphaTable();
void setupAlphaTableAndValtab();
void compressImageToStream(unsigned char*, unsigned char*, int, int, FILE*, int, int);
void decompressBlockAlpha(unsigned char*, unsigned char*, int, int, int, int);
void decompressBlockAlpha16bit(unsigned char*, unsigned char*, int, int, int, int);
void decompressBlockETC2(unsigned int, unsigned int, unsigned char*, int, int, int, int);
void decompressBlockETC21BitAlpha(unsigned int, unsigned int, unsigned char*, unsigned char*, int, int, int, int);

namespace etcpack { namespace native {
namespace {
std::mutex coordinator;

struct ImageState {
    ImageState() { etcpack_metal_begin(); }
    ~ImageState() {
        delete[] valtab;
        valtab = nullptr;
        etcpack_report_progress = 0;
        etcpack_metal_report();
    }
};

struct MemoryOutput {
    char* bytes = nullptr;
    std::size_t size = 0;
    FILE* stream;
    MemoryOutput() : stream(open_memstream(&bytes, &size)) {
        if (!stream) throw std::runtime_error("could not create compressed memory stream");
    }
    ~MemoryOutput() {
        if (stream) std::fclose(stream);
        std::free(bytes);
    }
    void close() {
        const int status = std::fclose(stream);
        stream = nullptr;
        if (status) throw std::runtime_error("could not write complete compressed output");
    }
};

unsigned be16(const unsigned char* bytes) {
    return (static_cast<unsigned>(bytes[0]) << 8) | bytes[1];
}
unsigned be32(const unsigned char* bytes) {
    return (static_cast<unsigned>(bytes[0]) << 24) | (static_cast<unsigned>(bytes[1]) << 16) |
           (static_cast<unsigned>(bytes[2]) << 8) | bytes[3];
}

std::vector<unsigned char> cropped(const std::vector<unsigned char>& plane,
                                  int width, int height, int expandedWidth, int bytesPerPixel) {
    std::vector<unsigned char> result(static_cast<std::size_t>(width) * height * bytesPerPixel);
    const auto rowBytes = static_cast<std::size_t>(width) * bytesPerPixel;
    for (int y = 0; y < height; ++y)
        std::memcpy(result.data() + static_cast<std::size_t>(y) * rowBytes,
                    plane.data() + static_cast<std::size_t>(y) * expandedWidth * bytesPerPixel, rowBytes);
    return result;
}
}

std::vector<unsigned char> encode(int width, int height,
    std::vector<unsigned char> rgb, std::vector<unsigned char> alpha,
    const std::string& codecName, const std::string& fmt,
    const std::string& speedName, const std::string& metricName, bool progress) {
    const std::lock_guard<std::mutex> lock(coordinator);
    ImageState state;
    if (width < 1 || height < 1 || width > 65532 || height > 65532)
        throw std::runtime_error("dimensions must be decimal integers in [1,65532]");
    const int ew = (width + 3) / 4 * 4, eh = (height + 3) / 4 * 4;
    const std::size_t pixels = static_cast<std::size_t>(ew) * eh;
    if (pixels > static_cast<std::size_t>(std::numeric_limits<int>::max()) / 6)
        throw std::runtime_error("image too large for legacy core indexing");
    if (codecName == "etc" || codecName == "etc1") codec = 0;
    else if (codecName == "etc2") codec = 1;
    else throw std::runtime_error("unsupported codec: " + codecName);
    formatSigned = fmt == "R_signed" || fmt == "RG_signed";
    if (fmt == "RGB") format = codec == 0 ? 0 : 1;
    else if (fmt == "RGBA" || fmt == "RGBA8") format = 3;
    else if (fmt == "RGBA1") format = 4;
    else if (fmt == "R" || fmt == "R_signed") format = 5;
    else if (fmt == "RG" || fmt == "RG_signed") format = 6;
    else if (fmt == "sRGB") format = 9;
    else if (fmt == "sRGBA" || fmt == "sRGBA8") format = 10;
    else if (fmt == "sRGBA1") format = 11;
    else throw std::runtime_error("unsupported format: " + fmt);
    if (codec == 0 && fmt != "RGB")
        throw std::runtime_error("etc1 planes require RGB format");
    if (speedName == "slow") speed = 0;
    else if (speedName == "fast") speed = 1;
    else if (speedName == "medium") speed = 2;
    else throw std::runtime_error("unsupported speed: " + speedName);
    if (metricName == "perceptual") metric = 0;
    else if (metricName == "nonperceptual") metric = 1;
    else throw std::runtime_error("unsupported metric: " + metricName);
    ktxFile = 0;
    verbose = 0;
    etcpack_report_progress = progress;
    const bool r = format == 5, rg = format == 6;
    const bool alpha8 = format == 3 || format == 4 || format == 10 || format == 11;
    if ((!r || !rgb.empty()) && rgb.size() != pixels * (rg ? 6 : 3))
        throw std::runtime_error("incorrect RGB plane length");
    if (alpha.size() != ((r || alpha8) ? pixels * (r ? 2 : 1) : 0))
        throw std::runtime_error("incorrect alpha plane length");
    if (format == 4 || format == 11)
        for (auto& value : alpha) value = value < 128 ? 0 : 255;
    if (!readCompressParams())
        throw std::runtime_error("could not initialize compression parameters");
    if (r || rg || alpha8) {
        delete[] valtab;
        valtab = nullptr;
        setupAlphaTableAndValtab();
    }
    MemoryOutput output;
    compressImageToStream(rgb.empty() ? nullptr : rgb.data(), alpha.empty() ? nullptr : alpha.data(),
                          width, height, output.stream, ew, eh);
    output.close();
    const std::size_t blockBytes = (format == 3 || rg || format == 10) ? 16 : 8;
    if (output.size != 16 + pixels / 16 * blockBytes)
        throw std::runtime_error("could not write complete compressed output");
    return std::vector<unsigned char>(output.bytes, output.bytes + output.size);
}

DecodedImage decodePKM(const std::vector<unsigned char>& bytes) {
    const std::lock_guard<std::mutex> lock(coordinator);
    if (bytes.size() < 16 || std::memcmp(bytes.data(), "PKM ", 4) != 0)
        throw std::runtime_error("input is not a complete PKM texture");
    if (std::memcmp(bytes.data() + 4, "10", 2) != 0 && std::memcmp(bytes.data() + 4, "20", 2) != 0)
        throw std::runtime_error("unsupported PKM version");
    const unsigned type = be16(bytes.data() + 6);
    if (type > 11 || type == 2) throw std::runtime_error("unsupported PKM compressed format");
    if (bytes[4] == '1' && type != 0) throw std::runtime_error("PKM 1.0 requires ETC1 RGB");
    const int ew = be16(bytes.data() + 8), eh = be16(bytes.data() + 10);
    const int width = be16(bytes.data() + 12), height = be16(bytes.data() + 14);
    if (width < 1 || height < 1 || width > 65532 || height > 65532 ||
        ew != (width + 3) / 4 * 4 || eh != (height + 3) / 4 * 4)
        throw std::runtime_error("invalid active or expanded texture dimensions");
    const std::size_t pixels = static_cast<std::size_t>(ew) * eh;
    if (pixels > static_cast<std::size_t>(std::numeric_limits<int>::max()) / 6)
        throw std::runtime_error("image too large for legacy decoder indexing");
    const bool r = type == 5 || type == 7, rg = type == 6 || type == 8;
    const bool alpha8 = type == 3 || type == 4 || type == 10 || type == 11;
    const bool rgba1 = type == 4 || type == 11;
    const std::size_t blockBytes = (type == 3 || rg || type == 10) ? 16 : 8;
    const std::size_t expectedSize = 16 + pixels / 16 * blockBytes;
    if (bytes.size() < expectedSize) throw std::runtime_error("truncated compressed blocks");
    if (bytes.size() != expectedSize) throw std::runtime_error("unexpected bytes after PKM payload");
    formatSigned = type == 7 || type == 8;
    codec = type == 0 ? 0 : 1;
    format = type == 7 ? 5 : type == 8 ? 6 : type;
    verbose = 0;
    if (!readCompressParams()) throw std::runtime_error("could not initialize compression parameters");
    setupAlphaTable();
    std::vector<unsigned char> rgb(r ? 0 : pixels * (rg ? 6 : 3));
    std::vector<unsigned char> alpha((r || rg) ? pixels * 2 : alpha8 ? pixels : 0);
    std::vector<unsigned char> green(rg ? pixels * 2 : 0);
    std::size_t offset = 16;
    // The vendor alpha signatures aren't const. Copy each small block rather
    // than casting away the caller's constness or copying the entire texture.
    auto alphaBlock = [&]() {
        std::array<unsigned char, 8> block;
        std::memcpy(block.data(), bytes.data() + offset, block.size());
        offset += block.size();
        return block;
    };
    for (int y = 0; y < eh; y += 4) for (int x = 0; x < ew; x += 4) {
        if (type == 3 || type == 10) {
            auto block = alphaBlock();
            decompressBlockAlpha(block.data(), alpha.data(), ew, eh, x, y);
        }
        if (r || rg) {
            auto block = alphaBlock();
            decompressBlockAlpha16bit(block.data(), alpha.data(), ew, eh, x, y);
            if (rg) {
                block = alphaBlock();
                decompressBlockAlpha16bit(block.data(), green.data(), ew, eh, x, y);
            }
        } else {
            const unsigned first = be32(bytes.data() + offset), second = be32(bytes.data() + offset + 4);
            offset += 8;
            if (rgba1) decompressBlockETC21BitAlpha(first, second, rgb.data(), alpha.data(), ew, eh, x, y);
            else decompressBlockETC2(first, second, rgb.data(), ew, eh, x, y);
        }
    }
    if (rg) for (std::size_t pixel = 0; pixel < pixels; ++pixel) {
        rgb[pixel * 6] = alpha[pixel * 2]; rgb[pixel * 6 + 1] = alpha[pixel * 2 + 1];
        rgb[pixel * 6 + 2] = green[pixel * 2]; rgb[pixel * 6 + 3] = green[pixel * 2 + 1];
    }
    DecodedImage result;
    result.width = width; result.height = height; result.bits = (r || rg) ? 16 : 8;
    if (!r) result.rgb = cropped(rgb, width, height, ew, rg ? 6 : 3);
    if (r || alpha8) result.alpha = cropped(alpha, width, height, ew, r ? 2 : 1);
    return result;
}

}}
