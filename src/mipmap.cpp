// SPDX-License-Identifier: Apache-2.0
// Mipmap behavior compatible with ETCPACK v4.0.1.
#include "etcpack.hpp"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace ep {
int mipmap_count(int width, int height) {
    if (width <= 0 || height <= 0) throw std::runtime_error("Invalid image dimensions.");
    if (width < 4 && height < 4) return 1;
    int count = 1;
    while ((width >> count) > 1 || (height >> count) > 1) ++count;
    return count + 1;
}
namespace {
Bytes sample_plane(const Bytes& source, int sw, int sh, int dw, int dh,
                   int components, int bits, double epsilon) {
    if (source.empty()) return {};
    const size_t stride = size_t(components) * (bits / 8);
    if (source.size() != size_t(sw) * sh * stride)
        throw std::runtime_error("Image plane size does not match dimensions.");
    Bytes destination(size_t(dw) * dh * stride);
    const double rx = double(sw) / dw, ry = double(sh) / dh;
    for (int y = 0; y < dh; ++y) {
        const double y0 = y * ry, y1 = (y + 1) * ry;
        const int top = int(std::ceil(y0)), bottom = int(std::floor(y1));
        for (int x = 0; x < dw; ++x) {
            const double x0 = x * rx, x1 = (x + 1) * rx;
            const int left = int(std::ceil(x0)), right = int(std::floor(x1));
            const double lw = left - x0, rw = x1 - right;
            double sums[3] = {};
            auto add = [&](int sx, int sy, double weight) {
                if (sx < 0 || sx >= sw || sy < 0 || sy >= sh)
                    throw std::runtime_error("Mipmap sample is outside the image.");
                size_t pos = (size_t(sy) * sw + sx) * stride;
                for (int c = 0; c < components; ++c) {
                    unsigned value = source[pos + c * (bits / 8)];
                    if (bits == 16) value = (value << 8) | source[pos + c * 2 + 1];
                    sums[c] += value * weight;
                }
            };
            auto row = [&](int sy, double weight) {
                if (lw > epsilon) add(int(std::floor(x0)), sy, weight * lw);
                for (int sx = left; sx < right; ++sx) add(sx, sy, weight);
                if (rw > epsilon) add(right, sy, weight * rw);
            };
            const double tw = top - y0, bw = y1 - bottom;
            if (tw > epsilon) row(int(std::floor(y0)), tw);
            for (int sy = top; sy < bottom; ++sy) row(sy, 1.0);
            if (bw > epsilon) row(bottom, bw);
            size_t pos = (size_t(y) * dw + x) * stride;
            for (int c = 0; c < components; ++c) {
                unsigned value = unsigned(sums[c] / (rx * ry) + 0.5);
                if (bits == 16) {
                    destination[pos + c * 2] = std::uint8_t(value >> 8);
                    destination[pos + c * 2 + 1] = std::uint8_t(value);
                } else destination[pos + c] = std::uint8_t(value);
            }
        }
    }
    return destination;
}
}
Image resample_image(const Image& original, int width, int height) {
    if (original.width <= 0 || original.height <= 0 || width <= 0 || height <= 0 ||
        width > original.width || height > original.height)
        throw std::runtime_error("Invalid mipmap dimensions.");
    if (original.bits != 8 && original.bits != 16)
        throw std::runtime_error("Unsupported image component depth.");
    Image out;
    out.width = width; out.height = height; out.bits = original.bits;
    out.rgb = sample_plane(original.rgb, original.width, original.height, width, height, 3, original.bits, 0.001);
    out.alpha = sample_plane(original.alpha, original.width, original.height, width, height, 1, original.bits, 0.001);
    return out;
}
Image resample_raw_alpha(const Image& original, int width, int height) {
    Image out = resample_image(original, width, height);
    out.alpha = sample_plane(original.alpha, original.width, original.height, width, height, 1, original.bits, 0.0);
    return out;
}
} // namespace ep
