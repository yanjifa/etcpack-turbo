// SPDX-License-Identifier: Apache-2.0
// Numerical order compatible with the ETCPACK v4.0.1 scalar metrics.
#include "etcpack.hpp"
#include <cmath>
#include <iostream>
#include <stdexcept>
namespace ep {
namespace {
double psnr_value(double mse, double maximum) {
    return (std::log(maximum * maximum / mse) * 10.0) / std::log(10.0);
}
unsigned sample(const Bytes& plane, std::size_t position, int bits) {
    return bits == 8 ? plane.at(position) : (unsigned(plane.at(position * 2)) << 8) | plane.at(position * 2 + 1);
}
void channel_metric(double mse, const char* channel, int rmse_tag, int psnr_tag, int infinite_tag) {
    std::cout << "[malitc-" << rmse_tag << "]RMSE for " << channel << " channel: " << std::sqrt(mse) << '\n';
    std::cout << "[malitc-" << (mse < 1e-6 ? infinite_tag : psnr_tag) << "]PSNR for " << channel << " channel: ";
    if (mse < 1e-6) std::cout << "infinite\n";
    else std::cout << psnr_value(mse, rmse_tag == 13 ? 255.0 : 65535.0) << '\n';
}
}
void print_rgb_metrics(const Image& original, const Image& decoded) {
    const auto pixels = std::size_t(original.width) * original.height;
    if (original.rgb.size() != pixels * 3 || decoded.rgb.size() != pixels * 3)
        throw std::runtime_error("Invalid RGB metric image.");
    double mse = 0, weighted = 0;
    for (std::size_t p = 0; p < pixels * 3; p += 3) {
        const double dr = int(original.rgb[p]) - int(decoded.rgb[p]);
        const double dg = int(original.rgb[p + 1]) - int(decoded.rgb[p + 1]);
        const double db = int(original.rgb[p + 2]) - int(decoded.rgb[p + 2]);
        mse = ((mse + dr * dr / 3.0) + dg * dg / 3.0) + db * db / 3.0;
        weighted = ((weighted + 0.299 * dr * dr) + 0.587 * dg * dg) + 0.114 * db * db;
    }
    mse /= pixels; weighted /= pixels;
    std::cout << "[malitc-5]RMSE: " << std::sqrt(mse * 3) << '\n';
    if (mse < 1e-6) std::cout << "[malitc-9]PSNR: infinite\n";
    else std::cout << "[malitc-6]PSNR: " << psnr_value(mse, 255) << '\n';
    std::cout << "[malitc-7]Perceptually weighted RMSE: " << std::sqrt(weighted * 3) << '\n';
    if (weighted < 1e-6) std::cout << "[malitc-10]Perceptual PSNR: infinite\n";
    else std::cout << "[malitc-8]Perceptual PSNR: " << psnr_value(weighted, 255) << '\n';
}
void print_compression_metrics(const Image& original, const Image& decoded, const std::string& format) {
    const auto pixels = std::size_t(original.width) * original.height;
    const bool r = format == "R" || format == "R_signed";
    const bool rg = format == "RG" || format == "RG_signed";
    if (r || rg) {
        for (int c = 0; c < (rg ? 2 : 1); ++c) {
            double mse = 0;
            for (std::size_t p = 0; p < pixels; ++p) {
                double delta = double(sample(r ? original.alpha : original.rgb, rg ? p * 3 + c : p, 16)) -
                               sample(r ? decoded.alpha : decoded.rgb, rg ? p * 3 + c : p, 16);
                mse += delta * delta;
            }
            channel_metric(mse / pixels, c ? "green" : "red", c ? 17 : 15, c ? 18 : 16, c ? 22 : 21);
        }
    } else {
        print_rgb_metrics(original, decoded);
        if (format == "RGBA" || format == "RGBA8" || format == "RGBA1") {
            double mse = 0;
            for (std::size_t p = 0; p < pixels; ++p) {
                unsigned value = original.alpha.at(p);
                if (format == "RGBA1") value = value < 128 ? 0 : 255;
                const double delta = int(value) - int(decoded.alpha.at(p));
                mse += delta * delta;
            }
            channel_metric(mse / pixels, "alpha", 13, 14, 19);
        }
    }
}
}
