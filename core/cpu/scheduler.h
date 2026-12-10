// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdio>
#include <vector>
#include <utility>

namespace etcpack_cpu {
using Byte = unsigned char;
enum class BlockKind : Byte { rgb, punchthrough, alpha8, alpha16 };
struct BlockJob {
    BlockKind kind;
    // Compact row-major pixels; unused bytes are zero. For punchthrough the
    // final 16 bytes contain thresholded alpha. alpha16 is big-endian input.
    std::array<Byte, 64> pixels{};
    bool operator==(const BlockJob& other) const {
        return kind == other.kind && pixels == other.pixels;
    }
};
using BlockResult = std::array<Byte, 8>;
struct JobRange { std::size_t begin, end; };
struct EncoderConfiguration {
    // The vendor enums are retained: speed 0=slow, 1=fast, 2=medium;
    // metric 0=perceptual, 1=nonperceptual. Configuration is part of the queue's
    // identity: no dedup cache survives this image/configuration generation.
    int codec, format, speed, metric;
    bool signedChannels, neonAlpha;
};

// A backend claims disjoint ranges and writes the corresponding result slots.
// Jobs/configuration stay immutable until every backend has joined. CPU workers
// claim one job to balance exhaustive searches across P-cores and E-cores. A
// future GPU consumer may claim a batch from this same queue, without changing
// deduplication, container order or result ownership.
class BlockQueue {
public:
    BlockQueue(std::vector<BlockJob> jobs, EncoderConfiguration configuration)
        : jobs_(std::move(jobs)), results_(jobs_.size()), configuration_(configuration) {}
    JobRange claim(std::size_t count = 1) {
        const auto begin = next_.fetch_add(count, std::memory_order_relaxed);
        return {begin, begin >= jobs_.size() ? begin :
                begin + std::min(count, jobs_.size() - begin)};
    }
    const BlockJob& job(std::size_t i) const { return jobs_[i]; }
    BlockResult& result(std::size_t i) { return results_[i]; }
    const BlockResult& result(std::size_t i) const { return results_[i]; }
    std::size_t size() const { return jobs_.size(); }
    std::size_t remaining() const {
        const auto next=next_.load(std::memory_order_relaxed);
        return next<jobs_.size()?jobs_.size()-next:0;
    }
    const EncoderConfiguration& configuration() const { return configuration_; }
private:
    std::vector<BlockJob> jobs_;
    std::vector<BlockResult> results_;
    const EncoderConfiguration configuration_;
    std::atomic<std::size_t> next_{0};
};
}

void etcpack_encode_blocks(unsigned char* rgb, unsigned char* alpha,
                           int width, int height, FILE* output);
