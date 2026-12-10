// SPDX-License-Identifier: Apache-2.0
#include "alpha.h"
#include <algorithm>
#include <climits>
#ifdef __aarch64__
#include <arm_neon.h>
#endif

extern int alphaTable[256][8];

namespace etcpack_cpu {
namespace {
int paletteValue(int base, int table, int index) {
    return std::clamp(base + alphaTable[table][index], 0, 255);
}

int candidateError(const std::uint8_t* pixels, int base, int table) {
#ifdef __aarch64__
    const auto input = vld1q_u8(pixels);
    auto negative = vabdq_u8(input, vdupq_n_u8(paletteValue(base, table, 0)));
    auto positive = vabdq_u8(input, vdupq_n_u8(paletteValue(base, table, 7)));
    auto negativeActive = vdupq_n_u8(255);
    auto positiveActive = vdupq_n_u8(255);
    // The scalar negative loop visits 0..4 and stops on the first tie. In
    // particular, clipped duplicate entries can stop it before a later entry.
    // Lane masks retain that behavior rather than minimizing all offsets.
    for (int index = 1; index < 5; ++index) {
        const auto distance = vabdq_u8(input, vdupq_n_u8(paletteValue(base, table, index)));
        negativeActive = vandq_u8(negativeActive, vcltq_u8(distance, negative));
        negative = vbslq_u8(negativeActive, distance, negative);
    }
    // The positive loop visits 7..4 and permits equal distances to continue.
    for (int index = 6; index > 3; --index) {
        const auto distance = vabdq_u8(input, vdupq_n_u8(paletteValue(base, table, index)));
        positiveActive = vandq_u8(positiveActive, vcleq_u8(distance, positive));
        positive = vbslq_u8(positiveActive, distance, positive);
    }
    const auto distance = vbslq_u8(vcgtq_u8(input, vdupq_n_u8(base)), positive, negative);
    const auto low = vget_low_u8(distance), high = vget_high_u8(distance);
    return static_cast<int>(vaddlvq_u16(vmull_u8(low, low)) + vaddlvq_u16(vmull_u8(high, high)));
#else
    int sum = 0;
    for (int p = 0; p < 16; ++p) {
        int best = INT_MAX;
        if (pixels[p] > base) {
            for (int index = 7; index > 3; --index) {
                const int difference = paletteValue(base, table, index) - pixels[p];
                const int error = difference * difference;
                if (error <= best) best = error;
                else break;
            }
        } else {
            for (int index = 0; index < 5; ++index) {
                const int difference = paletteValue(base, table, index) - pixels[p];
                const int error = difference * difference;
                if (error < best) best = error;
                else break;
            }
        }
        sum += best;
    }
    return sum;
#endif
}
}

void encodeAlphaSlow(const std::uint8_t* pixels, std::uint8_t* encoded) {
    int sum = 0;
    for (int p = 0; p < 16; ++p) sum += pixels[p];
    const int average = (sum + 8) / 16;
    int bestError = 1000000000, bestTable = 0, bestBase = 128;
    for (int table = 0; table < 256 && bestError > 0; ++table) {
        int tableBase = average, tableError = 1000000000;
        // Retain original table/base order and strict improvements for ties.
        for (int scale : {32, 4, 1}) {
            const int first = std::clamp(tableBase - scale * 4, 0, 255);
            const int last = std::clamp(tableBase + scale * 4, 0, 255);
            for (int base = first; base <= last; base += scale) {
                const int error = candidateError(pixels, base, table);
                // Integer sums cannot overflow. Completing a losing candidate
                // instead of exiting on a partial sum cannot create a winner.
                if (error < tableError) { tableError = error; tableBase = base; }
                if (error < bestError) { bestError = error; bestTable = table; bestBase = base; }
            }
        }
    }
    encoded[0] = static_cast<std::uint8_t>(bestBase);
    encoded[1] = static_cast<std::uint8_t>(bestTable);
    std::uint64_t selectors = 0;
    for (int x = 0; x < 4; ++x) for (int y = 0; y < 4; ++y) {
        int best = INT_MAX, index = 0;
        for (int i = 0; i < 8; ++i) {
            const int difference = paletteValue(bestBase, bestTable, i) - pixels[y * 4 + x];
            if (difference * difference < best) { best = difference * difference; index = i; }
        }
        selectors = (selectors << 3) | static_cast<unsigned>(index);
    }
    for (int i = 0; i < 6; ++i) encoded[i + 2] = static_cast<std::uint8_t>(selectors >> (40 - 8 * i));
}
}
