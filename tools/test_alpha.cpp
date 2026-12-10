// SPDX-License-Identifier: Apache-2.0
// Byte differential against the original slow alpha encoder, plus the libc
// sequence contract required by independent block-local LBG random streams.
#include "alpha.h"
#include "random.h"
#include <array>
#include <atomic>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <thread>
#include <vector>

void setupAlphaTable();
void compressBlockAlphaSlow(unsigned char*, int, int, int, int, unsigned char*);

namespace {
using Pixels = std::array<unsigned char, 16>;
bool compare(const Pixels& pixels, std::size_t fixture) {
    // Compare an offset, strided scalar source with the compact optimized input.
    std::array<unsigned char, 8 * 8> image{};
    for (int y = 0; y < 4; ++y) for (int x = 0; x < 4; ++x)
        image[(y + 2) * 8 + x + 1] = pixels[y * 4 + x];
    std::array<unsigned char, 8> expected{}, actual{};
    compressBlockAlphaSlow(image.data(), 1, 2, 8, 8, expected.data());
    etcpack_cpu::encodeAlphaSlow(pixels.data(), actual.data());
    if (expected == actual) return true;
    std::fprintf(stderr, "alpha mismatch fixture=%zu input=", fixture);
    for (auto byte : pixels) std::fprintf(stderr, "%02x", byte);
    std::fprintf(stderr, " scalar=");
    for (auto byte : expected) std::fprintf(stderr, "%02x", byte);
    std::fprintf(stderr, " adapted=");
    for (auto byte : actual) std::fprintf(stderr, "%02x", byte);
    std::fprintf(stderr, "\n");
    return false;
}
bool randomSequences() {
    const unsigned seeds[] = {0, 1, 10000, UINT_MAX, 0x80000000u, 401};
    std::vector<std::array<int, 1024>> expected(6);
    for (std::size_t i = 0; i < 6; ++i) {
        std::srand(seeds[i]);
        for (auto& value : expected[i]) value = std::rand();
    }
    std::atomic<bool> okay{true};
    auto run = [&](int worker) {
        for (std::size_t offset = 0; offset < 6; ++offset) {
            const auto index = (offset + worker) % 6;
            etcpack_rng::seed(seeds[index]);
            for (int value : expected[index]) {
                if (etcpack_rng::next() != value) okay = false;
                std::this_thread::yield();
            }
        }
    };
    run(0);
    std::thread a(run, 0), b(run, 1), c(run, 2);
    a.join(); b.join(); c.join();
    if (!okay) std::fprintf(stderr, "thread-local RNG diverges from libc rand sequence\n");
    return okay;
}
}

int main(int argc, char** argv) {
    const int randomCount = argc > 1 ? std::atoi(argv[1]) : 2048;
    if (randomCount < 0) return 2;
    if (!randomSequences()) return 1;
    setupAlphaTable();
    std::vector<Pixels> fixtures;
    for (int value = 0; value < 256; ++value) {
        Pixels block; block.fill(static_cast<unsigned char>(value));
        fixtures.push_back(block);
    }
    const unsigned char boundaries[] = {0, 1, 2, 7, 8, 15, 16, 31, 32, 63, 64,
                                       126, 127, 128, 129, 191, 192, 223, 224,
                                       239, 240, 247, 248, 253, 254, 255};
    for (auto low : boundaries) for (auto high : boundaries) {
        Pixels alternating, single;
        alternating.fill(low); single.fill(low); single[7] = high;
        for (int i = 0; i < 16; ++i) if (i % 2) alternating[i] = high;
        fixtures.push_back(alternating); fixtures.push_back(single);
    }
    std::mt19937 random(0x401eac);
    for (int fixture = 0; fixture < randomCount; ++fixture) {
        Pixels block;
        for (int i = 0; i < 16; ++i) {
            const auto value = random();
            block[i] = fixture % 4 == 0 ? value % 17 : fixture % 4 == 1 ? 239 + value % 17 :
                       fixture % 4 == 2 ? boundaries[value % (sizeof boundaries)] : value % 256;
        }
        fixtures.push_back(block);
    }
    for (std::size_t i = 0; i < fixtures.size(); ++i)
        if (!compare(fixtures[i], i)) return 1;
    std::atomic<bool> okay{true};
    auto run = [&](int offset) {
        for (std::size_t i = offset; i < fixtures.size(); i += 3)
            if (!compare(fixtures[i], i)) { okay = false; return; }
    };
    std::thread a(run, 0), b(run, 1), c(run, 2);
    a.join(); b.join(); c.join();
    if (!okay) return 1;
    std::printf("{\"alpha_differential\":true,\"blocks\":%zu,\"comparisons\":%zu,\"rng_libc_equal\":true,\"threads\":3}\n",
                fixtures.size(), fixtures.size() * 2);
}
