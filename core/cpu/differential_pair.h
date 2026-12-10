// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>

namespace etcpack_differential {
inline bool window_enabled() {
    static const bool value = [] {
        const char* setting = std::getenv("ETCPACK_DIFF_WINDOW");
        return !setting || std::strcmp(setting, "0") != 0;
    }();
    return value;
}
inline bool sparse_enabled() {
    static const bool value = [] {
        const char* setting = std::getenv("ETCPACK_DIFF_SPARSE");
        return !setting || std::strcmp(setting, "0") != 0;
    }();
    return value;
}
namespace detail {
constexpr unsigned colors = 32768;
using Key = std::uint64_t;
inline bool statistics_enabled() {
    static const bool value = [] {
        const char* setting=std::getenv("ETCPACK_DIFF_STATS");
        return setting && std::strcmp(setting,"0")!=0;
    }();
    return value;
}
struct PairStatistics {
    unsigned long long sparse=0,dense=0,noeligible=0,admitted_sum=0;
    ~PairStatistics() {
        std::fprintf(stderr,"[etcpack-differential] {\"sparse\":%llu,\"dense\":%llu,\"noeligible\":%llu,\"admitted_sum\":%llu}\n",
            sparse,dense,noeligible,admitted_sum);
    }
};
inline PairStatistics& pair_statistics() {static thread_local PairStatistics value;return value;}
// Filled in increasing RGB555 order during score precomputation. Reuse this
// storage without clearing it; only the caller's freshly written prefix is read.
inline unsigned* admitted_scratch() {
    static thread_local std::unique_ptr<unsigned[]> value(new unsigned[colors]);
    return value.get();
}
struct WindowScratch {
    std::array<std::unique_ptr<Key[]>, 3> plane;
    void acquire() {for (auto& p : plane) if (!p) p.reset(new Key[colors]);}
};
inline WindowScratch& window_scratch() {static thread_local WindowScratch value; return value;}
// A monotone deque finds the exact lexicographic minimum on the clipped
// interval [coordinate-4,coordinate+3]. Carry the original packed RGB index
// through every axis so equal scores retain vendor color2 enumeration order.
inline void filter_axis(const Key* input, Key* output, unsigned stride) {
    const unsigned slab = stride * 32;
    for (unsigned base = 0; base < colors; base += slab) {
        for (unsigned offset = 0; offset < stride; ++offset) {
            unsigned deque[32], begin = 0, end = 0, next = 0;
            for (unsigned x = 0; x < 32; ++x) {
                const unsigned limit = std::min(32u, x + 4);
                while (next < limit) {
                    const Key value = input[base + offset + next * stride];
                    while (end > begin && input[base + offset + deque[end-1]*stride] > value) --end;
                    deque[end++] = next++;
                }
                if (x >= 4) while (begin < end && deque[begin] < x - 4) ++begin;
                output[base + offset + x * stride] = input[base + offset + deque[begin]*stride];
            }
        }
    }
}
inline const Key* neighborhood(const unsigned* errors, WindowScratch& scratch) {
    Key* a = scratch.plane[0].get();
    Key* b = scratch.plane[1].get();
    for (unsigned i=0; i<colors; ++i) a[i] = (Key(errors[i]) << 15) | i;
    filter_axis(a,b,1);
    filter_axis(b,a,32);
    filter_axis(a,b,1024);
    return b;
}
inline void unpack(unsigned key, int* color) {
    color[0] = key >> 10; color[1] = (key >> 5) & 31; color[2] = key & 31;
}
}
// Equivalent to the original (color1,color2,lying-before-standing) loops.
// Incoming threshold and first-guess fields are preserved when no strict
// improvement exists; no first-guess tie is replaced by an exhaustive tie.
inline void pair_search(const unsigned* upper, const unsigned* lower,
                        const unsigned* left, const unsigned* right,
                        unsigned& threshold, unsigned& returned_error,
                        int& flip, int* color1, int* color2, bool strict_threshold,
                        const unsigned* admitted=nullptr, unsigned admitted_count=detail::colors) {
    auto* statistics=detail::statistics_enabled()?&detail::pair_statistics():nullptr;
    if(statistics && admitted) statistics->admitted_sum+=admitted_count;
    if (!threshold || (admitted && !admitted_count)) {
        if(statistics) ++statistics->noeligible;
        return;
    }
    // The separable filters have a fixed 32^3 cost. Smooth blocks often
    // admit only a few first colors; traverse their tiny neighborhoods in
    // vendor order instead. This changes work, never admission or tie order.
    // The list contains every color admitted by the INITIAL threshold. Later
    // thresholds only shrink, so checking that prefix omits no eligible color.
    if(admitted && admitted_count<=256 && sparse_enabled()) {
        if(statistics) ++statistics->sparse;
        for(unsigned index=0;index<admitted_count;++index) {
            const unsigned first=admitted[index];
            if(upper[first]>=threshold && left[first]>=threshold) continue;
            const int r=first>>10,g=(first>>5)&31,b=first&31;
            for(int rr=std::max(0,r-4);rr<std::min(32,r+4);++rr)
                for(int gg=std::max(0,g-4);gg<std::min(32,g+4);++gg)
                    for(int bb=std::max(0,b-4);bb<std::min(32,b+4);++bb) {
                        const unsigned second=(rr<<10)|(gg<<5)|bb;
                        const unsigned errors[]={upper[first]+lower[second],left[first]+right[second]};
                        for(unsigned orientation=0;orientation<2;++orientation)
                            if(errors[orientation]<(strict_threshold?threshold:returned_error)) {
                                returned_error=errors[orientation];
                                if(strict_threshold) threshold=returned_error;
                                flip=1-orientation;
                                detail::unpack(first,color1);detail::unpack(second,color2);
                            }
                    }
            threshold=std::min(threshold,returned_error);
        }
        return;
    }
    const unsigned minimum_lower = *std::min_element(lower, lower+detail::colors);
    const unsigned minimum_right = *std::min_element(right, right+detail::colors);
    bool possible = false;
    const unsigned count=admitted?admitted_count:detail::colors;
    for (unsigned index=0; index<count; ++index) {
        const unsigned i=admitted?admitted[index]:index;
        if ((upper[i] < threshold || left[i] < threshold) &&
            (std::uint64_t(upper[i])+minimum_lower < (strict_threshold ? threshold : returned_error) ||
             std::uint64_t(left[i])+minimum_right < (strict_threshold ? threshold : returned_error))) {possible=true; break;}
    }
    if (!possible) {
        if(statistics) ++statistics->noeligible;
        return;
    }
    if(statistics) ++statistics->dense;
    auto& scratch = detail::window_scratch(); scratch.acquire();
    const auto* filtered = detail::neighborhood(lower,scratch);
    std::copy_n(filtered,detail::colors,scratch.plane[2].get());
    const auto* lying = scratch.plane[2].get();
    const auto* standing = detail::neighborhood(right,scratch);
    for (unsigned index=0; index<count; ++index) {
        const unsigned i=admitted?admitted[index]:index;
        if (upper[i] >= threshold && left[i] >= threshold) continue;
        const unsigned a = upper[i] + unsigned(lying[i] >> 15);
        const unsigned b = left[i] + unsigned(standing[i] >> 15);
        // color2 is enumerated before orientation in the vendor loop.
        const auto key_a = (std::uint64_t(a) << 16) | ((lying[i] & 32767) << 1);
        const auto key_b = (std::uint64_t(b) << 16) | ((standing[i] & 32767) << 1) | 1;
        const bool horizontal = key_a <= key_b;
        const unsigned error = horizontal ? a : b;
        if (error < (strict_threshold ? threshold : returned_error)) {
            returned_error = error;
            threshold = std::min(threshold,error);
            flip = horizontal ? 1 : 0;
            detail::unpack(i,color1);
            detail::unpack(unsigned(horizontal ? lying[i] : standing[i]) & 32767,color2);
        }
    }
}
}
