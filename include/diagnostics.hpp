// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "etcpack.hpp"

namespace ep {
// Verbose prose only: callers own structured malitc markers and their order.
// A complete Image carries the active dimensions; alpha atlases already have 2H.
int diagnostic_pnm_bits(const fs::path& path, int fallback = 8);
void print_format_selection(const Options& options, bool decoding = false);
void print_encode_preparation(const Options& options, const Image& source,
                              int source_bits = 8, int alpha_bits = 8);
void print_encode_description(const Options& options, const Image& image,
                              int source_bits = 8, int alpha_bits = 8,
                              bool announce_compression = true);
// Later mip levels print expansion only; first-level description includes it.
void print_encode_expansion(const Options& options, const Image& image);
void print_mipmap_description(const Options& options, int level);
void print_encode_saved(const Options& options, const Image& image,
                        const fs::path& destination);
void print_decode_description(const Options& options, const Image& image);
void print_decode_saved(const Options& options, const Image& image,
                        const fs::path& destination, long long milliseconds = 0,
                        bool include_timing = true);
void print_decode_timing(const Options& options, long long milliseconds = 0);
void print_raw_alpha_read(const Options& options, int source_bits = 8);
void print_psnr_description(const Options& options);
void print_psnr_identical_description(const Options& options);
void print_raw_alpha_saved(const Options& options, const fs::path& destination);
} // namespace ep
