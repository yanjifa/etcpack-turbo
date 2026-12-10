// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace ep {
namespace fs = std::filesystem;
using Bytes = std::vector<std::uint8_t>;

struct Image {
    int width = 0;
    int height = 0;
    int bits = 8;
    // Active dimensions, row-major, three RGB and one alpha component.
    // 16-bit components are stored in big-endian PNM order.
    Bytes rgb;
    Bytes alpha;
};

struct Options {
    fs::path input;
    fs::path output;
    std::string codec = "etc2";
    std::string format = "RGB";
    std::string speed = "fast";
    std::string metric = "perceptual";
    std::string extension = "PPM";
    std::string alpha_mode;
    bool mipmaps = false;
    bool ktx = false;
    bool verbose = false;
    bool progress = false;
    bool psnr = false;
    bool quiet = false;
    bool signed_format = false;
};

struct ProcessResult {
    int exit_code = -1;
    std::string output;
};

ProcessResult run_process(const std::vector<std::string>& arguments,
                          const fs::path& cwd,
                          const std::function<void(const std::string&)>& on_output = {});
Bytes read_bytes(const fs::path& path);
void write_bytes(const fs::path& path, const Bytes& bytes);

// Image module: original active pixels, no edge expansion.
Image load_image(const fs::path& source, const fs::path& scratch, bool sixteen_bit,
                 bool luminance = false);
Image alpha_atlas(const Image& source);
Image alpha_as_rgb(const Image& source);
Bytes pad_plane(const Bytes& active, int width, int height, int components,
                int bits);
void write_ppm(const fs::path& path, const Image& image);
void write_pgm(const fs::path& path, const Image& image);
void save_image(const fs::path& destination, const Image& image,
                const fs::path& scratch);

void print_rgb_metrics(const Image& original, const Image& decoded);
void print_compression_metrics(const Image& original, const Image& decoded, const std::string& format);

// Mipmap module: every level is sampled directly from the original image.
int mipmap_count(int width, int height);
Image resample_image(const Image& original, int width, int height);
// Raw-alpha mipmaps retain every nonzero boundary weight.
Image resample_raw_alpha(const Image& original, int width, int height);

struct Level {
    int width = 0;
    int height = 0;
    Bytes pkm;
};

// Container module: full PKM files form each level; KTX wraps their payloads.
Bytes make_ktx(const std::vector<Level>& levels, const std::string& codec,
               const std::string& format);
std::vector<Level> parse_texture(const Bytes& contents);
std::string texture_format(const Bytes& pkm);
std::string texture_codec(const Bytes& pkm);
Bytes make_raw_alpha_ktx(const std::vector<Image>& levels);
std::vector<Image> parse_raw_alpha_ktx(const Bytes& contents);

} // namespace ep
