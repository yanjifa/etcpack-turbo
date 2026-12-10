// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <string>
#include <vector>

namespace etcpack { namespace native {

// Planes contain the legacy padded dimensions, including its alpha edge rule.
// RGB uses 8-bit samples except RG, which uses big-endian 16-bit RGB samples.
// R uses a big-endian 16-bit alpha plane; RGBA/RGBA1 use an 8-bit alpha plane.
// The coordinator serializes image calls because the original codec settings
// and lookup tables are global. Workers see immutable settings for each image.
// Ownership permits punchthrough normalization without changing caller data.
std::vector<unsigned char> encode(int width, int height,
    std::vector<unsigned char> rgb, std::vector<unsigned char> alpha,
    const std::string& codec, const std::string& format,
    const std::string& speed, const std::string& metric, bool progress);

struct DecodedImage {
    int width = 0, height = 0, bits = 8;
    std::vector<unsigned char> rgb, alpha;
};

// A complete PKM level, decoded and cropped to its active dimensions. R has
// only alpha; RG has 16-bit RGB with blue zeroed; other formats use 8-bit RGB.
// EAC 16-bit samples remain big-endian, matching the legacy plane interface.
DecodedImage decodePKM(const std::vector<unsigned char>& pkm);

}}
