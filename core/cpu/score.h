// SPDX-License-Identifier: Apache-2.0
#pragma once
// H/T table scores contain only nonnegative integer pixel errors. A prefix
// whose sum reaches the incumbent cannot improve it. Rejected leaves may return
// the incumbent instead of the scalar leaf's particular rejected prefix sum;
// an improving leaf always returns the exact minimum over all eight distances.
#include <algorithm>
#include <cstdlib>
#include <cstring>
#if defined(__aarch64__) || defined(__ARM_NEON)
#include <arm_neon.h>
#endif
namespace etcpack_search {
inline bool neon_search_enabled() {
#if defined(__aarch64__) || defined(__ARM_NEON)
    static const bool enabled=[]() {
        const char* value=std::getenv("ETCPACK_NEON_SEARCH");
        return !value || !*value || std::strcmp(value,"0")!=0;
    }();
    return enabled;
#else
    return false;
#endif
}
namespace score_detail {
#if defined(__aarch64__) || defined(__ARM_NEON)
inline unsigned sum(uint32x4_t value) {
#if defined(__aarch64__)
    return vaddvq_u32(value);
#else
    const uint32x2_t halves=vadd_u32(vget_low_u32(value),vget_high_u32(value));
    return vget_lane_u32(vpadd_u32(halves,halves),0);
#endif
}
#endif
template<int OtherStride> inline unsigned rows(const unsigned* first,const unsigned* second,unsigned incumbent) {
    // This is also the initial sentinel in every original H/T score leaf.
    unsigned best=std::min(incumbent,255u*255u*16u*1000u);
    for(int distance=0;distance<8;++distance) {
        const unsigned* a=first+distance*16;
        const unsigned* b=second+distance*OtherStride;
        unsigned partial=0;
#if defined(__aarch64__) || defined(__ARM_NEON)
        uint32x4_t lanes=vdupq_n_u32(0);
        for(int pixel=0;pixel<16;pixel+=4) {
            lanes=vaddq_u32(lanes,vminq_u32(vld1q_u32(a+pixel),vld1q_u32(b+pixel)));
            partial=sum(lanes);
            if(partial>=best) break;
        }
#else
        for(int pixel=0;pixel<16;++pixel) {
            partial+=std::min(a[pixel],b[pixel]);
            if(partial>=best) break;
        }
#endif
        if(partial<best) best=partial;
    }
    return best;
}
}
inline unsigned score_h(const int* packed,const unsigned* table,int shift,unsigned incumbent) {
    return score_detail::rows<16>(table+(packed[0]>>shift)*128,table+(packed[1]>>shift)*128,incumbent);
}
inline unsigned score_t(const int* packed,const unsigned* table0,const unsigned* table1,int shift,unsigned incumbent) {
    return score_detail::rows<0>(table0+(packed[0]>>shift)*128,table1+(packed[1]>>shift)*16,incumbent);
}
}
