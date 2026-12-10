// SPDX-License-Identifier: Apache-2.0
// Native raw-plane command interface.
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>
#include "metal_backend.h"

int etcpack_legacy_main(int argc, char** argv);
extern int etcpack_report_progress;
extern int codec, format, formatSigned, speed, metric, verbose, ktxFile;
bool readCompressParams();
void setupAlphaTableAndValtab();
void compressImageFile(unsigned char*, unsigned char*, int, int, char*, int, int);

void decompressBlockAlpha(unsigned char*, unsigned char*, int, int, int, int);
void decompressBlockAlpha16bit(unsigned char*, unsigned char*, int, int, int, int);
void decompressBlockETC2(unsigned int, unsigned int, unsigned char*, int, int, int, int);
void decompressBlockETC21BitAlpha(unsigned int, unsigned int, unsigned char*, unsigned char*, int, int, int, int);

namespace {
int dimension(const char* text) {
    errno = 0;
    char* end = nullptr;
    long value = std::strtol(text, &end, 10);
    // Expanded PKM dimensions must also fit an unsigned 16-bit field.
    if (errno || end == text || *end || value < 1 || value > 65532)
        throw std::runtime_error("dimensions must be decimal integers in [1,65532]");
    return static_cast<int>(value);
}

std::vector<unsigned char> readPlane(const char* path, size_t expected) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file || file.tellg() != static_cast<std::streamoff>(expected))
        throw std::runtime_error(std::string("incorrect plane length or unreadable file: ") + path + "; expected " + std::to_string(expected) + " bytes");
    file.seekg(0);
    std::vector<unsigned char> result(expected);
    if (!file.read(reinterpret_cast<char*>(result.data()), static_cast<std::streamsize>(expected)))
        throw std::runtime_error(std::string("could not read plane: ") + path);
    return result;
}

int encodePlanes(int argc, char** argv) {
    if (argc != 11 && !(argc == 12 && std::string(argv[11]) == "--progress"))
        throw std::runtime_error("usage: etcpack-core --encode-planes WIDTH HEIGHT RGB_BIN ALPHA_BIN_OR_DASH DST CODEC FORMAT SPEED METRIC [--progress]");
    etcpack_report_progress = argc == 12;
    const int width = dimension(argv[2]), height = dimension(argv[3]);
    const int ew = (width + 3) / 4 * 4, eh = (height + 3) / 4 * 4;
    const size_t pixels = static_cast<size_t>(ew) * eh;
    if (pixels > static_cast<size_t>(std::numeric_limits<int>::max()) / 6)
        throw std::runtime_error("image too large for legacy core indexing");
    const std::string codecName = argv[7], fmt = argv[8], speedName = argv[9], metricName = argv[10];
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
    const std::string destination = argv[6];
    const size_t dot = destination.find_last_of('.');
    const std::string extension = dot == std::string::npos ? "" : destination.substr(dot);
    if (extension != ".pkm" && extension != ".ktx")
        throw std::runtime_error("destination extension must be .pkm or .ktx");
    ktxFile = extension == ".ktx";
    verbose = 0;
    const bool r = format == 5, rg = format == 6;
    const bool alpha = format == 3 || format == 4 || format == 10 || format == 11;
    std::vector<unsigned char> rgbPlane, alphaPlane;
    if (!r || std::string(argv[4]) != "-")
        rgbPlane = readPlane(argv[4], pixels * (rg ? 6 : 3));
    if (r || alpha)
        alphaPlane = readPlane(argv[5], pixels * (r ? 2 : 1));
    else if (std::string(argv[5]) != "-")
        throw std::runtime_error("this format requires ALPHA_BIN_OR_DASH to be -");
    // Match legacy readAlpha before candidate scoring, not only final opacity.
    if (format == 4 || format == 11)
        for (auto& value : alphaPlane) value = value < 128 ? 0 : 255;
    if (!readCompressParams())
        throw std::runtime_error("could not initialize compression parameters");
    if (r || alpha) setupAlphaTableAndValtab();
    // RG initializes its alpha tables after extracting the two 16-bit planes.
    compressImageFile(rgbPlane.empty() ? nullptr : rgbPlane.data(), alphaPlane.empty() ? nullptr : alphaPlane.data(), width, height, argv[6], ew, eh);
    const size_t blockBytes = (format == 3 || format == 6 || format == 10) ? 16 : 8;
    const size_t expectedSize = (ktxFile ? 68 : 16) + pixels / 16 * blockBytes;
    std::ifstream output(destination, std::ios::binary | std::ios::ate);
    if (!output || output.tellg() != static_cast<std::streamoff>(expectedSize))
        throw std::runtime_error("could not write complete compressed output");
    return 0;
}
struct Texture {
    int width, height, ew, eh, type, levels;
    size_t offset;
};

unsigned int be16(const unsigned char* p) { return (static_cast<unsigned int>(p[0]) << 8) | p[1]; }
unsigned int be32(const unsigned char* p) {
    return (static_cast<unsigned int>(p[0]) << 24) | (static_cast<unsigned int>(p[1]) << 16) | (static_cast<unsigned int>(p[2]) << 8) | p[3];
}
unsigned int u32(const unsigned char* p, bool reverse = false) {
    if (reverse) return be32(p);
    return (static_cast<unsigned int>(p[3]) << 24) | (static_cast<unsigned int>(p[2]) << 16) | (static_cast<unsigned int>(p[1]) << 8) | p[0];
}

Texture textureHeader(const std::vector<unsigned char>& bytes) {
    Texture result = {};
    result.levels = 1;
    static const unsigned char ktxMagic[] = {0xab,0x4b,0x54,0x58,0x20,0x31,0x31,0xbb,0x0d,0x0a,0x1a,0x0a};
    if (bytes.size() >= 16 && std::memcmp(bytes.data(), "PKM ", 4) == 0) {
        if (std::memcmp(bytes.data() + 4, "10", 2) != 0 && std::memcmp(bytes.data() + 4, "20", 2) != 0)
            throw std::runtime_error("unsupported PKM version");
        result.type = be16(bytes.data() + 6);
        result.ew = be16(bytes.data() + 8); result.eh = be16(bytes.data() + 10);
        result.width = be16(bytes.data() + 12); result.height = be16(bytes.data() + 14);
        result.offset = 16;
        if (bytes[4] == '1' && result.type != 0) throw std::runtime_error("PKM 1.0 requires ETC1 RGB");
    } else if (bytes.size() >= 68 && std::memcmp(bytes.data(), ktxMagic, 12) == 0) {
        const unsigned int marker = u32(bytes.data() + 12);
        if (marker != 0x04030201 && marker != 0x01020304) throw std::runtime_error("invalid KTX endianness");
        const bool reverse = marker == 0x01020304;
        auto field = [&](size_t at) { return u32(bytes.data() + at, reverse); };
        if (field(16) || field(24) || field(44) || field(48) || field(52) != 1)
            throw std::runtime_error("KTX must be a compressed 2D texture with one face");
        switch (field(28)) {
            case 0x8d64: result.type = 0; break;
            case 0x9274: result.type = 1; break;
            case 0x9278: result.type = 3; break;
            case 0x9276: result.type = 4; break;
            case 0x9270: result.type = 5; break;
            case 0x9272: result.type = 6; break;
            case 0x9271: result.type = 7; break;
            case 0x9273: result.type = 8; break;
            case 0x9275: result.type = 9; break;
            case 0x9279: result.type = 10; break;
            case 0x9277: result.type = 11; break;
            default: throw std::runtime_error("unsupported KTX compressed format");
        }
        if (field(36) > 65532 || field(40) > 65532) throw std::runtime_error("KTX dimensions too large");
        result.width = static_cast<int>(field(36)); result.height = static_cast<int>(field(40));
        result.ew = (result.width + 3) / 4 * 4; result.eh = (result.height + 3) / 4 * 4;
        result.levels = static_cast<int>(field(56) ? field(56) : 1);
        const size_t sizeOffset = 64 + static_cast<size_t>(field(60));
        if (sizeOffset > bytes.size() - 4) throw std::runtime_error("truncated KTX metadata");
        result.offset = sizeOffset + 4;
        const size_t blockBytes = (result.type == 3 || result.type == 6 || result.type == 8 || result.type == 10) ? 16 : 8;
        const size_t expected = static_cast<size_t>(result.ew) * result.eh / 16 * blockBytes;
        if (u32(bytes.data() + sizeOffset, reverse) != expected) throw std::runtime_error("incorrect KTX level-zero size");
    } else throw std::runtime_error("input is not a complete PKM or KTX texture");
    if (result.type < 0 || result.type > 11 || result.type == 2) throw std::runtime_error("unsupported PKM compressed format");
    if (result.width < 1 || result.height < 1 || result.width > 65532 || result.height > 65532 || result.ew != (result.width + 3) / 4 * 4 || result.eh != (result.height + 3) / 4 * 4)
        throw std::runtime_error("invalid active or expanded texture dimensions");
    const size_t pixels = static_cast<size_t>(result.ew) * result.eh;
    if (pixels > static_cast<size_t>(std::numeric_limits<int>::max()) / 6) throw std::runtime_error("image too large for legacy decoder indexing");
    const size_t blockBytes = (result.type == 3 || result.type == 6 || result.type == 8 || result.type == 10) ? 16 : 8;
    if (pixels / 16 * blockBytes > bytes.size() - result.offset) throw std::runtime_error("truncated compressed blocks");
    return result;
}

void writeBytes(const char* path, const unsigned char* bytes, size_t length) {
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file || !file.write(reinterpret_cast<const char*>(bytes), static_cast<std::streamsize>(length)))
        throw std::runtime_error(std::string("could not write output: ") + path);
}

void writeCropped(const char* path, const std::vector<unsigned char>& plane, const Texture& texture, int bytesPerPixel) {
    std::vector<unsigned char> active(static_cast<size_t>(texture.width) * texture.height * bytesPerPixel);
    for (int y = 0; y < texture.height; ++y)
        std::memcpy(active.data() + static_cast<size_t>(y) * texture.width * bytesPerPixel, plane.data() + static_cast<size_t>(y) * texture.ew * bytesPerPixel, static_cast<size_t>(texture.width) * bytesPerPixel);
    writeBytes(path, active.data(), active.size());
}

int decodePlanes(int argc, char** argv) {
    if (argc != 6) throw std::runtime_error("usage: etcpack-core --decode-planes INPUT RGB_BIN_OR_DASH ALPHA_BIN_OR_DASH META_JSON");
    std::ifstream input(argv[2], std::ios::binary | std::ios::ate);
    if (!input || input.tellg() < 0) throw std::runtime_error("could not open compressed input");
    const size_t length = static_cast<size_t>(input.tellg());
    std::vector<unsigned char> bytes(length);
    input.seekg(0);
    if (!input.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(length))) throw std::runtime_error("could not read compressed input");
    const Texture texture = textureHeader(bytes);
    const int type = texture.type;
    const bool r = type == 5 || type == 7, rg = type == 6 || type == 8;
    const bool alpha8 = type == 3 || type == 4 || type == 10 || type == 11;
    const bool rgba1 = type == 4 || type == 11;
    if ((!r && std::string(argv[3]) == "-") || ((r || alpha8) && std::string(argv[4]) == "-")) throw std::runtime_error("required output plane cannot be -");
    if ((r && std::string(argv[3]) != "-") || (!(r || alpha8) && std::string(argv[4]) != "-")) throw std::runtime_error("irrelevant output plane must be -");
    formatSigned = type == 7 || type == 8;
    codec = type == 0 ? 0 : 1;
    format = type == 7 ? 5 : type == 8 ? 6 : type;
    verbose = 0;
    readCompressParams();
    setupAlphaTableAndValtab();
    const size_t pixels = static_cast<size_t>(texture.ew) * texture.eh;
    std::vector<unsigned char> rgb(r ? 0 : pixels * (rg ? 6 : 3));
    std::vector<unsigned char> alpha((r || rg) ? pixels * 2 : alpha8 ? pixels : 0);
    std::vector<unsigned char> green(rg ? pixels * 2 : 0);
    size_t offset = texture.offset;
    for (int y = 0; y < texture.eh; y += 4) {
        for (int x = 0; x < texture.ew; x += 4) {
            if (type == 3 || type == 10) {
                decompressBlockAlpha(bytes.data() + offset, alpha.data(), texture.ew, texture.eh, x, y); offset += 8;
            }
            if (r || rg) {
                decompressBlockAlpha16bit(bytes.data() + offset, alpha.data(), texture.ew, texture.eh, x, y); offset += 8;
                if (rg) { decompressBlockAlpha16bit(bytes.data() + offset, green.data(), texture.ew, texture.eh, x, y); offset += 8; }
            } else {
                const unsigned int first = be32(bytes.data() + offset), second = be32(bytes.data() + offset + 4); offset += 8;
                if (rgba1) decompressBlockETC21BitAlpha(first, second, rgb.data(), alpha.data(), texture.ew, texture.eh, x, y);
                else decompressBlockETC2(first, second, rgb.data(), texture.ew, texture.eh, x, y);
            }
        }
    }
    if (rg) for (size_t pixel = 0; pixel < pixels; ++pixel) {
        rgb[pixel * 6] = alpha[pixel * 2]; rgb[pixel * 6 + 1] = alpha[pixel * 2 + 1];
        rgb[pixel * 6 + 2] = green[pixel * 2]; rgb[pixel * 6 + 3] = green[pixel * 2 + 1];
    }
    if (!r) writeCropped(argv[3], rgb, texture, rg ? 6 : 3);
    if (r || alpha8) writeCropped(argv[4], alpha, texture, r ? 2 : 1);
    static const char* names[] = {"RGB","RGB","unsupported","RGBA","RGBA1","R","RG","R_signed","RG_signed","sRGB","sRGBA","sRGBA1"};
    const std::string metadata = "{\"width\":" + std::to_string(texture.width) + ",\"height\":" + std::to_string(texture.height) + ",\"format\":\"" + names[type] + "\",\"codec\":\"" + (type == 0 ? "etc1" : "etc2") + "\",\"rgb_bits\":" + std::to_string(r ? 0 : rg ? 16 : 8) + ",\"alpha_bits\":" + std::to_string(r ? 16 : alpha8 ? 8 : 0) + ",\"signed\":" + (formatSigned ? "true" : "false") + ",\"mip_levels\":" + std::to_string(texture.levels) + "}\n";
    writeBytes(argv[5], reinterpret_cast<const unsigned char*>(metadata.data()), metadata.size());
    return 0;
}
} // namespace

int main(int argc, char** argv) {
    try {
        etcpack_metal_begin();
        const bool raw=argc>=2 && (std::string(argv[1])=="--encode-planes" || std::string(argv[1])=="--decode-planes");
        const int result=raw ? (std::string(argv[1])=="--decode-planes" ? decodePlanes(argc,argv) : encodePlanes(argc,argv)) : etcpack_legacy_main(argc,argv);
        etcpack_metal_report();
        return result;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "etcpack-core: %s\n", error.what());
        etcpack_metal_report();
        return 1;
    }
}
