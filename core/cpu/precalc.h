// SPDX-License-Identifier: Apache-2.0
#pragma once
// Exact integer full-RGB H/T rows. The scalar precalc functions remain the
// reference and fallback; table offsets, channel weights and pixel order match.
#include <cstdlib>
#include <cstring>
#if defined(__aarch64__) || defined(__ARM_NEON)
#include <arm_neon.h>
#endif

namespace etcpack_search {
inline bool neon_precalc_enabled() {
    static const bool enabled=[]() {
        const char* value=std::getenv("ETCPACK_NEON_PRECALC");
        return !value || !*value || std::strcmp(value,"0")!=0;
    }();
    return enabled;
}
#if defined(__aarch64__) || defined(__ARM_NEON)
namespace precalc_detail {
struct Pixels8 {int16x8_t r,g,b;};
struct Errors8 {uint32x4_t low,high;};
inline Pixels8 load(const unsigned char* block) {
    const uint8x8x4_t pixels=vld4_u8(block);
    return {vreinterpretq_s16_u16(vmovl_u8(pixels.val[0])),
            vreinterpretq_s16_u16(vmovl_u8(pixels.val[1])),
            vreinterpretq_s16_u16(vmovl_u8(pixels.val[2]))};
}
template<bool Weighted> inline Errors8 error(const Pixels8& pixels,int r,int g,int b) {
    const int16x8_t dr=vsubq_s16(pixels.r,vdupq_n_s16(r));
    const int16x8_t dg=vsubq_s16(pixels.g,vdupq_n_s16(g));
    const int16x8_t db=vsubq_s16(pixels.b,vdupq_n_s16(b));
    int32x4_t low=vmull_s16(vget_low_s16(dr),vget_low_s16(dr));
    int32x4_t high=vmull_s16(vget_high_s16(dr),vget_high_s16(dr));
    const int32x4_t green_low=vmull_s16(vget_low_s16(dg),vget_low_s16(dg));
    const int32x4_t green_high=vmull_s16(vget_high_s16(dg),vget_high_s16(dg));
    const int32x4_t blue_low=vmull_s16(vget_low_s16(db),vget_low_s16(db));
    const int32x4_t blue_high=vmull_s16(vget_high_s16(db),vget_high_s16(db));
    // The largest weighted pixel error is 255^2*(299+587+114),
    // 65,025,000. Signed 32-bit lanes retain every scalar integer exactly.
    if(Weighted) {
        low=vmulq_n_s32(low,299); high=vmulq_n_s32(high,299);
        low=vmlaq_n_s32(low,green_low,587); high=vmlaq_n_s32(high,green_high,587);
        low=vmlaq_n_s32(low,blue_low,114); high=vmlaq_n_s32(high,blue_high,114);
    } else {
        low=vaddq_s32(low,green_low); high=vaddq_s32(high,green_high);
        low=vaddq_s32(low,blue_low); high=vaddq_s32(high,blue_high);
    }
    return {vreinterpretq_u32_s32(low),vreinterpretq_u32_s32(high)};
}
inline Errors8 minimum(const Errors8& a,const Errors8& b) {
    return {vminq_u32(a.low,b.low),vminq_u32(a.high,b.high)};
}
inline void store(unsigned* output,const Errors8& error) {
    vst1q_u32(output,error.low);vst1q_u32(output+4,error.high);
}
inline int lower(int color,int distance) {return color<distance?0:color-distance;}
inline int upper(int color,int distance) {return color+distance>255?255:color+distance;}
template<bool Weighted,bool T> inline void rows(const unsigned char* block,int key,
        const unsigned char* distances,unsigned* table) {
    const int r=((key>>8)&15)*17,g=((key>>4)&15)*17,b=(key&15)*17;
    const Pixels8 pixels[]={load(block),load(block+32)};
    Errors8 base[2];
    if(T) {base[0]=error<Weighted>(pixels[0],r,g,b);base[1]=error<Weighted>(pixels[1],r,g,b);}
    for(int d=0;d<8;++d) {
        const int distance=distances[d];
        for(int q=0;q<2;++q) {
            const Errors8 minus=error<Weighted>(pixels[q],lower(r,distance),lower(g,distance),lower(b,distance));
            const Errors8 plus=error<Weighted>(pixels[q],upper(r,distance),upper(g,distance),upper(b,distance));
            Errors8 result=minimum(minus,plus);
            if(T) result=minimum(result,base[q]);
            store(table+(key*8+d)*16+q*8,result);
        }
    }
}
template<bool Weighted> inline void single(const unsigned char* block,int key,unsigned* table) {
    const int r=((key>>8)&15)*17,g=((key>>4)&15)*17,b=(key&15)*17;
    store(table+key*16,error<Weighted>(load(block),r,g,b));
    store(table+key*16+8,error<Weighted>(load(block+32),r,g,b));
}
}
#endif
inline bool precalc_h(const unsigned char* block,int key,bool weighted,
        const unsigned char* distances,unsigned* table) {
#if defined(__aarch64__) || defined(__ARM_NEON)
    if(!neon_precalc_enabled()) return false;
    if(weighted) precalc_detail::rows<true,false>(block,key,distances,table);
    else precalc_detail::rows<false,false>(block,key,distances,table);
    return true;
#else
    (void)block;(void)key;(void)weighted;(void)distances;(void)table;
    return false;
#endif
}
inline bool precalc_t0(const unsigned char* block,int key,bool weighted,
        const unsigned char* distances,unsigned* table) {
#if defined(__aarch64__) || defined(__ARM_NEON)
    if(!neon_precalc_enabled()) return false;
    if(weighted) precalc_detail::rows<true,true>(block,key,distances,table);
    else precalc_detail::rows<false,true>(block,key,distances,table);
    return true;
#else
    (void)block;(void)key;(void)weighted;(void)distances;(void)table;
    return false;
#endif
}
inline bool precalc_t1(const unsigned char* block,int key,bool weighted,unsigned* table) {
#if defined(__aarch64__) || defined(__ARM_NEON)
    if(!neon_precalc_enabled()) return false;
    if(weighted) precalc_detail::single<true>(block,key,table);
    else precalc_detail::single<false>(block,key,table);
    return true;
#else
    (void)block;(void)key;(void)weighted;(void)table;
    return false;
#endif
}
}
