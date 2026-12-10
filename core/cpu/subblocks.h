// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <algorithm>
#include <cstdlib>
#include <cstring>
#if defined(__aarch64__)
#include <arm_neon.h>
#endif

namespace etcpack_differential {
inline bool neon_subblocks_enabled() {
    static const bool value = [] {const char* p=std::getenv("ETCPACK_NEON_SUBBLOCKS"); return !p || std::strcmp(p,"0");}();
    return value;
}
#if defined(__aarch64__)
inline unsigned quadrant_error(const unsigned char* block, unsigned first,
                               const unsigned* rg, int32x4_t palette, unsigned weight) {
    unsigned sum = 0;
    for (unsigned p=0; p<4; ++p) {
        const int32x4_t delta = vsubq_s32(palette,vdupq_n_s32(block[(first+p)*4+2]));
        const uint32x4_t blue = vreinterpretq_u32_s32(vmulq_s32(delta,delta));
        const uint32x4_t rgb = vaddq_u32(vld1q_u32(rg+p*4),vmulq_n_u32(blue,weight));
        sum += vminvq_u32(rgb);
    }
    return sum;
}
#endif
inline bool simd_available() {
#if defined(__aarch64__)
    return neon_subblocks_enabled();
#else
    return false;
#endif
}
// The R and RG guards must write every palette-index entry even when the
// guard fails. Later stages consume the exact original table layout.
template<unsigned Component>
inline bool precompute_component(const unsigned char* block,const unsigned char* color,
                                 const unsigned* const* previous,unsigned* const* output,
                                 unsigned threshold,bool weighted,const int* modifiers) {
#if defined(__aarch64__)
    const unsigned weight=weighted?(Component==0?299:587):1;
    bool good=false;
    for(unsigned table=0;table<8;++table) {
        auto palette=vaddq_s32(vdupq_n_s32(color[Component]),vld1q_s32(modifiers+table*4));
        palette=vmaxq_s32(vdupq_n_s32(0),vminq_s32(vdupq_n_s32(255),palette));
        unsigned quadrant[4]={};
        for(unsigned q=0;q<4;++q) for(unsigned p=0;p<4;++p) {
            const unsigned index=table*16+p*4;
            const auto delta=vsubq_s32(palette,vdupq_n_s32(block[(q*4+p)*4+Component]));
            auto error=vmulq_n_u32(vreinterpretq_u32_s32(vmulq_s32(delta,delta)),weight);
            if constexpr (Component==1) error=vaddq_u32(error,vld1q_u32(previous[q]+index));
            vst1q_u32(output[q]+index,error);
            quadrant[q]+=vminvq_u32(error);
        }
        good=good || quadrant[0]+quadrant[1]<threshold || quadrant[2]+quadrant[3]<threshold ||
                     quadrant[0]+quadrant[2]<threshold || quadrant[1]+quadrant[3]<threshold;
    }
    return good;
#else
    (void)block;(void)color;(void)previous;(void)output;(void)threshold;(void)weighted;(void)modifiers;
    return false;
#endif
}
inline bool precompute_r(const unsigned char* block,const unsigned char* color,
                         unsigned* ul,unsigned* ur,unsigned* ll,unsigned* lr,
                         unsigned threshold,bool weighted,const int* modifiers) {
    unsigned* output[]={ul,ur,ll,lr};
    return precompute_component<0>(block,color,nullptr,output,threshold,weighted,modifiers);
}
inline bool precompute_rg(const unsigned char* block,const unsigned char* color,
                          const unsigned* ulr,const unsigned* urr,const unsigned* llr,const unsigned* lrr,
                          unsigned* ul,unsigned* ur,unsigned* ll,unsigned* lr,
                          unsigned threshold,bool weighted,const int* modifiers) {
    const unsigned* previous[]={ulr,urr,llr,lrr};
    unsigned* output[]={ul,ur,ll,lr};
    return precompute_component<1>(block,color,previous,output,threshold,weighted,modifiers);
}
// RG tables and pixel order are the original vendor inputs. SIMD lanes are
// the four palette indices for a single pixel, so table/quarter pruning and
// all four returned values are bit-for-bit equivalent, even for rejected
// colors whose sentinel is observable by individual mode.
inline bool score_subblocks(const unsigned char* block, const unsigned char* color,
                            const unsigned* ul, const unsigned* ur,
                            const unsigned* ll, const unsigned* lr,
                            unsigned& upper, unsigned& lower, unsigned& left, unsigned& right,
                            unsigned threshold, bool weighted, const int* modifiers) {
#if defined(__aarch64__)
    if (!neon_subblocks_enabled()) return false;
    upper = lower = left = right = 16u*255*255*(weighted ? 1000 : 3);
    const unsigned weight = weighted ? 114 : 1;
    for (unsigned table=0; table<8; ++table) {
        auto palette = vaddq_s32(vdupq_n_s32(color[2]),vld1q_s32(modifiers+table*4));
        palette = vmaxq_s32(vdupq_n_s32(0),vminq_s32(vdupq_n_s32(255),palette));
        const unsigned a = quadrant_error(block,0,ul+table*16,palette,weight);
        const unsigned d = quadrant_error(block,12,lr+table*16,palette,weight);
        if (a < threshold || d < threshold) {
            const unsigned b = quadrant_error(block,4,ur+table*16,palette,weight);
            const unsigned c = quadrant_error(block,8,ll+table*16,palette,weight);
            upper = std::min(upper,a+b); lower = std::min(lower,c+d);
            left = std::min(left,a+c); right = std::min(right,b+d);
        }
    }
    return true;
#else
    (void)block;(void)color;(void)ul;(void)ur;(void)ll;(void)lr;
    (void)upper;(void)lower;(void)left;(void)right;(void)threshold;(void)weighted;(void)modifiers;
    return false;
#endif
}
}
