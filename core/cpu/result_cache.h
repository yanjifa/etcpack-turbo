// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "scheduler.h"
#include <atomic>
#include <string>

namespace etcpack_cpu {
struct CacheStatistics { unsigned long long hits = 0, misses = 0, writes = 0; };
// Optional persistent exact block results. Each published record stores the
// entire canonical key and SHA-256 integrity digest, not just a hash lookup.
// I/O failures and malformed records are misses; the encoder remains usable.
class ResultCache {
public:
    explicit ResultCache(const EncoderConfiguration& configuration);
    bool enabled() const { return enabled_; }
    bool lookup(const BlockJob& job, BlockResult& result) noexcept;
    void store(const BlockJob& job, const BlockResult& result) noexcept;
    CacheStatistics statistics() const;
private:
    const EncoderConfiguration configuration_;
    bool enabled_ = false;
    std::string directory_;
    std::atomic<unsigned long long> hits_{0}, misses_{0}, writes_{0};
};
}
