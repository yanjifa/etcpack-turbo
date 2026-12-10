// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <array>
#include "differential_pair.h"
#include "subblocks.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>

namespace etcpack_differential {
constexpr std::size_t entries = 32 * 32 * 32;

struct Scratch {
    std::array<std::unique_ptr<unsigned[]>, 4> planes;
    void acquire() {
        // Every entry is overwritten or explicitly marked with the original
        // maximum-error sentinel by the vendor loops before it is consumed.
        // Value initialization/clearing would add unnecessary per-block work.
        for (auto& plane : planes) if (!plane) plane.reset(new unsigned[entries]);
    }
};
inline Scratch& scratch() { static thread_local Scratch value; return value; }

struct Buffers {
    unsigned *upper, *lower, *left, *right;
    bool reuse;
    Buffers() {
        const char* value = std::getenv("ETCPACK_REUSE_DIFF");
        reuse = !value || std::strcmp(value, "0") != 0;
        if (reuse) {
            auto& storage = scratch();
            storage.acquire();
            upper = storage.planes[0].get(); lower = storage.planes[1].get();
            left = storage.planes[2].get(); right = storage.planes[3].get();
        } else {
            // The ablation retains the original four allocation sizes/order.
            upper = allocate(); lower = allocate(); left = allocate(); right = allocate();
        }
    }
    ~Buffers() {
        if (!reuse) {std::free(upper); std::free(lower); std::free(left); std::free(right);}
    }
    Buffers(const Buffers&) = delete;
    Buffers& operator=(const Buffers&) = delete;
private:
    static unsigned* allocate() {
        auto* result = static_cast<unsigned*>(std::malloc(entries * sizeof(unsigned)));
        if (!result) {std::printf("Out of memory allocating \n"); std::exit(1);}
        return result;
    }
};
}
