// SPDX-License-Identifier: Apache-2.0
#include "etcpack.hpp"
#include "usage.hpp"
#include "diagnostics.hpp"
#include "native_api.h"

#include <algorithm>
#include <cmath>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <unistd.h>

namespace {
using namespace ep;

struct TempDirectory {
    fs::path path;
    TempDirectory() {
        std::string pattern = (fs::temp_directory_path() / "etcpack-native-XXXXXX").string();
        std::vector<char> storage(pattern.begin(), pattern.end());
        storage.push_back(0);
        char* created = mkdtemp(storage.data());
        if (!created) throw std::runtime_error("could not create temporary directory");
        path = created;
    }
    ~TempDirectory() { std::error_code ignored; fs::remove_all(path, ignored); }
};

void require_choice(const std::string& value, std::initializer_list<const char*> choices,
                    const std::string& flag) {
    for (auto choice : choices) if (value == choice) return;
    throw std::runtime_error(value + " not part of flag " + flag);
}

Options parse_options(int argc, char** argv) {
    if (argc < 3 || argv[1][0] == '-' || argv[2][0] == '-')
        throw std::runtime_error("Bad usage.");
    Options options;
    options.input = argv[1];
    options.output = argv[2];
    for (int i = 3; i < argc; ++i) {
        const std::string flag = argv[i];
        auto value = [&]() {
            if (i + 1 >= argc) throw std::runtime_error("Missing value for " + flag);
            return std::string(argv[++i]);
        };
        if (flag == "-s") {
            options.speed = value();
            require_choice(options.speed, {"fast", "slow", "medium"}, flag);
        } else if (flag == "-e") {
            options.metric = value();
            require_choice(options.metric, {"perceptual", "nonperceptual"}, flag);
        } else if (flag == "-c") {
            options.codec = value();
            require_choice(options.codec, {"etc", "etc1", "etc2"}, flag);
            if (options.codec == "etc") options.codec = "etc1";
        } else if (flag == "-f") {
            options.format = value();
            require_choice(options.format, {"R", "R_signed", "RG", "RG_signed", "RGB", "RGBA1", "RGBA", "RGBA8"}, flag);
            if (options.format.find("signed") != std::string::npos) options.signed_format = true;
            if (options.format == "RGBA8") options.format = "RGBA";
        } else if (flag == "-ext") {
            options.extension = value();
            require_choice(options.extension, {"PPM", "PGM", "JPG", "JPEG", "PNG", "GIF", "BMP", "TIF", "TIFF", "PSD", "TGA", "RAW", "PCT", "SGI", "XPM"}, flag);
        } else if (flag == "-aa" || flag == "-as" || flag == "-ar") options.alpha_mode = flag;
        else if (flag == "-mipmaps") options.mipmaps = true;
        else if (flag == "-ktx") options.ktx = true;
        else if (flag == "-progress") options.progress = true;
        else if (flag == "-v") options.verbose = true;
        else if (flag == "-quiet") options.quiet = true;
        else if (flag == "-p") options.psnr = true;
        else if (flag.empty() || flag[0] != '-') throw std::pair<int, std::string>{0, "Bad usage."};
        else throw std::runtime_error("Cannot interpret flag " + flag + " " + (i + 1 < argc ? argv[i + 1] : "(null)"));
    }
    if (!options.psnr && options.codec == "etc1" && options.format != "RGB")
        throw std::runtime_error("ETC1 codec only supports RGB format");
    if (!options.psnr && !options.alpha_mode.empty() && options.codec != "etc1")
        throw std::runtime_error(options.alpha_mode + " option is only supported for etc codec.");
    if (options.signed_format && options.format == "R") options.format = "R_signed";
    if (options.signed_format && options.format == "RG") options.format = "RG_signed";
    return options;
}

Image decode_level(const Level& level, const fs::path&) {
    try {
        auto decoded = etcpack::native::decodePKM(level.pkm);
        Image image;
        image.width = decoded.width; image.height = decoded.height; image.bits = decoded.bits;
        image.rgb = std::move(decoded.rgb); image.alpha = std::move(decoded.alpha);
        return image;
    } catch (const std::exception& error) {
        throw std::runtime_error("Native decoding failed: etcpack-core: " + std::string(error.what()) + "\n");
    }
}

// The legacy alpha reader traverses columns first. Added columns inherit
// its final bottom-right sample, rather than each row's rightmost sample.
Bytes pad_alpha_plane(const Image& image) {
    const int ew = (image.width + 3) / 4 * 4, eh = (image.height + 3) / 4 * 4;
    const int stride = image.bits / 8;
    if (image.alpha.size() != std::size_t(image.width) * image.height * stride)
        throw std::runtime_error("Invalid alpha plane length.");
    Bytes out(std::size_t(ew) * eh * stride);
    for (int y = 0; y < eh; ++y) for (int x = 0; x < ew; ++x) {
        const int sy = x >= image.width ? image.height - 1 : std::min(y, image.height - 1);
        const int sx = std::min(x, image.width - 1);
        std::copy_n(image.alpha.begin() + (std::size_t(sy) * image.width + sx) * stride, stride,
                    out.begin() + (std::size_t(y) * ew + x) * stride);
    }
    return out;
}

Level encode_level(const Image& image, const Options& options, const fs::path& scratch,
                   const std::string& name, const fs::path& displayed, int index, int source_bits, int alpha_bits, bool alpha_component) {
    fs::create_directories(scratch);
    if (!options.quiet) std::cout << (alpha_component ? "[malitc-2]Compressing alpha component. Output file: " : "[malitc-1]Compressing. Output file: ") << displayed.string() << '\n';
    const bool combined_mipmaps = options.ktx && options.mipmaps;
    if (index == 0) {
        print_encode_description(options, image, source_bits, alpha_bits, !combined_mipmaps);
        if (combined_mipmaps) {
            print_mipmap_description(options, 0);
            if (options.verbose) std::cout << "Compressing...\n";
        }
    } else print_encode_expansion(options, image);
    const auto start = std::chrono::steady_clock::now();
    const bool one_channel = options.format == "R" || options.format == "R_signed";
    const bool alpha = one_channel || options.format == "RGBA" || options.format == "RGBA1";
    Bytes rgb, alpha_plane;
    if (!one_channel) rgb = pad_plane(image.rgb, image.width, image.height, 3, image.bits);
    if (alpha) alpha_plane = pad_alpha_plane(image);
    Level level{image.width, image.height, {}};
    // Flush wrapper descriptions before the native codec's C stdio progress.
    std::cout << std::flush;
    try {
        level.pkm = etcpack::native::encode(image.width, image.height, std::move(rgb), std::move(alpha_plane),
            options.codec, options.format, options.speed, options.metric, options.progress && !options.quiet);
    } catch (const std::exception& error) {
        throw std::runtime_error("Native encoding failed: etcpack-core: " + std::string(error.what()) + "\n");
    }
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
    if (!combined_mipmaps) {
        if (!options.quiet) std::cout << "[malitc-4]Compression time: " << elapsed << " ms\n";
        print_encode_saved(options, image, displayed);
    }
    if (!options.quiet) print_compression_metrics(image, decode_level(level, scratch / (name + "-decoded")), options.format);
    if (combined_mipmaps && !options.quiet) std::cout << "[malitc-4]Compression time: " << elapsed << " ms\n";
    return level;
}

std::vector<Level> encode_chain(const Image& source, const Options& options,
                               const fs::path& scratch, const std::string& label, const std::string& stem, int source_bits, int alpha_bits, const std::string& tail = "") {
    const int count = options.mipmaps ? mipmap_count(source.width, source.height) : 1;
    std::vector<Level> result;
    for (int index = 0; index < count; ++index) {
        Image image = index == 0 ? source : resample_image(source, std::max(1, source.width >> index),
                                                          std::max(1, source.height >> index));
        if (!(options.ktx && index == 0)) print_mipmap_description(options, index);
        if (options.mipmaps && !options.quiet) std::cout << "[malitc-11]Mipmap level: " << index << '\n';
        const std::string suffix = options.mipmaps && !options.ktx ? "_mip_" + std::to_string(index) : "";
        result.push_back(encode_level(image, options, scratch, label + std::to_string(index),
            options.output / (stem + suffix + tail + (options.ktx ? ".ktx" : ".pkm")), index, source_bits, alpha_bits, !tail.empty()));
    }
    if (options.ktx && options.mipmaps) print_encode_saved(options, source, options.output / (stem + tail + ".ktx"));
    return result;
}

void save_chain(const std::vector<Level>& levels, const Options& options, const std::string& stem, const std::string& tail = "") {
    if (options.ktx) {
        write_bytes(options.output / (stem + tail + ".ktx"), make_ktx(levels, options.codec, options.format));
    } else {
        for (std::size_t index = 0; index < levels.size(); ++index) {
            const std::string suffix = options.mipmaps ? "_mip_" + std::to_string(index) : "";
            write_bytes(options.output / (stem + suffix + tail + ".pkm"), levels[index].pkm);
        }
    }
}

void compress(const Options& options, const fs::path& scratch) {
    const bool sixteen = options.format == "R" || options.format == "R_signed" ||
                         options.format == "RG" || options.format == "RG_signed";
    const bool luminance = options.format == "R" || options.format == "R_signed";
    Image source = load_image(options.input, scratch, sixteen, luminance);
    print_format_selection(options);
    const auto source_extension = options.input.extension().string();
    const int source_bits = diagnostic_pnm_bits(source_extension == ".ppm" || source_extension == ".PPM" ? options.input : scratch / "tmp.ppm");
    const int alpha_bits = diagnostic_pnm_bits(scratch / "alpha.pgm");
    print_encode_preparation(options, source, source_bits, alpha_bits);
    const std::string stem = options.input.stem().string();
    fs::create_directories(options.output);
    Options color = options;
    if (!options.alpha_mode.empty()) color.format = "RGB";
    const Image color_source = options.alpha_mode == "-aa" ? alpha_atlas(source) : source;
    save_chain(encode_chain(color_source, color, scratch / "color", "color", stem, source_bits, alpha_bits), color, stem);
    if (options.alpha_mode == "-as") {
        save_chain(encode_chain(alpha_as_rgb(source), color, scratch / "alpha", "alpha", stem, 8, 8, "_alpha"), color, stem, "_alpha");
    } else if (options.alpha_mode == "-ar") {
        if (options.ktx) {
            std::vector<Image> images;
            const int count = options.mipmaps ? mipmap_count(source.width, source.height) : 1;
            for (int index = 0; index < count; ++index)
                images.push_back(index == 0 ? source : resample_raw_alpha(source, std::max(1, source.width >> index),
                                                                      std::max(1, source.height >> index)));
            const auto raw_destination = options.output / (stem + "_alpha.ktx");
            if (!options.quiet) std::cout << "[malitc-3]Writing uncompressed alpha. Output file: " << raw_destination.string() << '\n';
            print_raw_alpha_read(options, alpha_bits);
            write_bytes(raw_destination, make_raw_alpha_ktx(images));
            if (options.verbose) std::cout << "Saved file <" << raw_destination.string() << ">.\n";
        } else if (options.mipmaps) {
            const int count = mipmap_count(source.width, source.height);
            print_raw_alpha_read(options, alpha_bits);
            for (int index = 0; index < count; ++index) {
                auto image = index == 0 ? source : resample_raw_alpha(source, std::max(1, source.width >> index),
                                                                std::max(1, source.height >> index));
                const auto raw_destination = options.output / (stem + "_mip_" + std::to_string(index) + "_alpha.pgm");
                if (!options.quiet) std::cout << "[malitc-3]Writing uncompressed alpha. Output file: " << raw_destination.string() << '\n';
                write_pgm(raw_destination, image);
            }
        } else {
            const auto raw = fs::absolute(scratch / "alphaRaw.pgm");
            auto converted = run_process({"convert", fs::absolute(options.input).string(), "-alpha", "extract", raw.string()}, scratch);
            if (converted.exit_code != 0) throw std::runtime_error("Raw alpha conversion failed: " + converted.output);
            if (!options.quiet) std::cout << "[malitc-3]Writing uncompressed alpha. Output file: " << (options.output / (stem + "_alpha.pgm")).string() << '\n';
            write_bytes(options.output / (stem + "_alpha.pgm"), read_bytes(raw));
            print_raw_alpha_saved(options, options.output / (stem + "_alpha.pgm"));
        }
    }
}

void decompress(const Options& options, const fs::path& scratch) {
    const auto contents = read_bytes(options.input);
    const bool raw_alpha = contents.size() >= 64 && contents[0] == 0xab &&
                           (contents[16] != 0 || contents[17] != 0 || contents[18] != 0 || contents[19] != 0);
    std::string ext = options.extension;
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    fs::create_directories(options.output);
    Options display_options = options;
    display_options.ktx = contents.size() >= 12 && contents[0] == 0xab;
    print_format_selection(display_options, true);
    if (raw_alpha) {
        const auto images = parse_raw_alpha_ktx(contents);
        if (!images.empty()) print_decode_description(options, images.front());
        for (std::size_t index = 0; index < images.size(); ++index) {
            const std::string suffix = images.size() > 1 ? "_mip_" + std::to_string(index) : "";
            const auto destination = options.output / (options.input.stem().string() + suffix + ".pgm");
            if (images.size() > 1 && !options.quiet) std::cout << "[malitc-11]Mipmap level: " << index << '\n';
            if (!options.quiet) std::cout << "[malitc-1]Decompressing. Output file: " << destination.string() << '\n';
            write_pgm(destination, images[index]);
            auto diagnostic_image = images[index];
            diagnostic_image.rgb.clear();
            print_decode_saved(options, diagnostic_image, destination, 0, false);
        }
        print_decode_timing(options);
        return;
    }
    const auto levels = parse_texture(contents);
    for (std::size_t index = 0; index < levels.size(); ++index) {
        const auto level_scratch = scratch / ("decode" + std::to_string(index));
        auto image = decode_level(levels[index], level_scratch);
        const std::string suffix = levels.size() > 1 ? "_mip_" + std::to_string(index) : "";
        const fs::path destination = options.output / (options.input.stem().string() + suffix + "." + ext);
        if (index == 0) print_decode_description(options, image);
        if (levels.size() > 1 && !options.quiet) std::cout << "[malitc-11]Mipmap level: " << index << '\n';
        if (!options.quiet) std::cout << "[malitc-1]Decompressing. Output file: " << destination.string() << '\n';
        save_image(destination, image, level_scratch);
        print_decode_saved(options, image, destination, 0, false);
    }
    print_decode_timing(options);
}

void psnr(const Options& options, const fs::path& scratch) {
    print_psnr_description(options);
    Image first = load_image(options.input, scratch / "first", false);
    Image second = load_image(options.output, scratch / "second", false);
    if (first.width != second.width || first.height != second.height) {
        std::cout << "Error: Width and height do no not match for image: width, height = (" << first.width << ", " << first.height << ") and (" << second.width << ", " << second.height << ")\n";
        return;
    }
    if (first.rgb == second.rgb) print_psnr_identical_description(options);
    if (!options.quiet) print_rgb_metrics(first, second);
}

void usage() { std::cout << etcpack_usage; }

}

int main(int argc, char** argv) {
    if (argc == 2 && std::string(argv[1]) == "-version") {
        std::cout << "etcpack version 4.0.1\n";
        return 0;
    }
    if (argc == 2 && (std::string(argv[1]) == "-help")) {
        usage(); std::cout << etcpack_backend_usage; return 0;
    }
    if (argc < 3 || argv[1][0] == '-' || argv[2][0] == '-') { usage(); return 1; }
    try {
        const auto options = parse_options(argc, argv);
        if (!options.psnr && options.input.extension().empty()) throw std::runtime_error("Invalid source file: " + options.input.string());
        if (!fs::is_regular_file(options.input)) throw std::runtime_error("file <" + options.input.string() + "> does not exist.");
        if (!options.psnr && !fs::exists(options.output) && !fs::is_directory(fs::absolute(options.output).parent_path())) {
            std::cerr << "Error: path to output directory " << options.output.string() << " is not valid\n";
            usage();
            TempDirectory failed_scratch;
            auto image = load_image(options.input, failed_scratch.path, options.format == "RG" || options.format == "RG_signed");
            auto destination = options.output / (options.input.stem().string() + (options.ktx ? ".ktx" : ".pkm"));
            if (!options.quiet) std::cout << "[malitc-1]Compressing. Output file: " << destination.string() << '\n';
            const int source_bits = diagnostic_pnm_bits(options.input.extension() == ".ppm" || options.input.extension() == ".PPM" ? options.input : failed_scratch.path / "tmp.ppm");
            print_encode_description(options, image, source_bits, diagnostic_pnm_bits(failed_scratch.path / "alpha.pgm"));
            std::cout << "Error: Could not open " << destination.string() << " for writing compressed image!\n";
            return 1;
        }
        TempDirectory scratch;
        if (options.psnr) psnr(options, scratch.path);
        else {
            std::string extension = options.input.extension().string();
            const bool pkm = extension.rfind(".pkm", 0) == 0 || extension.rfind(".PKM", 0) == 0;
            const bool ktx = extension.rfind(".ktx", 0) == 0 || extension.rfind(".KTX", 0) == 0;
            if (pkm || ktx) {
                const auto header = read_bytes(options.input);
                if ((pkm && (header.size() < 4 || header[0] != 'P')) || (ktx && (header.empty() || header[0] != 0xab)))
                    throw std::runtime_error("Invalid texture header.");
                decompress(options, scratch.path);
            }
            else compress(options, scratch.path);
        }
        return 0;
    } catch (const std::pair<int, std::string>& error) {
        if (!error.second.empty()) std::cout << "Error: " << error.second << '\n';
        usage();
        return error.first;
    } catch (const std::exception& exception) {
        std::cout << "Error: " << exception.what() << '\n';
        return 1;
    }
}
