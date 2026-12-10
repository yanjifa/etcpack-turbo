// SPDX-License-Identifier: Apache-2.0
#include "search_common.metal"

// The nonperceptual vendor routine can return a losing error ABOVE its
// incoming threshold. Therefore preserve its R/RG and UL/LR table rejection
// values exactly, instead of replacing rejected half errors by a bound.
inline uint4 diff_quarters(const device Request& r, uint packed, uint table, uint channels) {
    int3 base=int3(int(packed>>10),int((packed>>5)&31),int(packed&31));
    base=(base<<3)|(base>>2);
    uint4 sum=uint4(0);
    for(uint y=0;y<4;++y) for(uint x=0;x<4;++x) {
        uint best=0xffffffffu;
        for(uint i=0;i<4;++i) {
            uint error=0;
            for(uint c=0;c<channels;++c) {
                int value=clamp(base[c]+modifiers[table*4+i],0,255);
                error+=square(value-channel(r.pixels[y*4+x],c))*(r.weighted?weights[c]:1u);
            }
            best=min(best,error);
        }
        sum[(y>=2?2u:0u)+(x>=2?1u:0u)]+=best;
    }
    return sum;
}
inline uint4 diff_halves(uint4 q) {return uint4(q.x+q.y,q.z+q.w,q.x+q.z,q.y+q.w);}
inline bool diff_guard(const device Request& r,uint packed,uint channels) {
    for(uint table=0;table<8;++table) if(any(diff_halves(diff_quarters(r,packed,table,channels))<r.threshold)) return true;
    return false;
}

// scores layout: [block][RGB555], uint4 = upper,lower,left,right.
// Dispatch (32768,count,1) threads. Device scratch is bounded by the host's
// subbatch size and never contains an H/T full-pixel table.
kernel void differential_scores(const device Request* requests [[buffer(0)]],
                                device uint4* scores [[buffer(1)]],
                                uint2 gid [[thread_position_in_grid]]) {
    const device Request& r=requests[gid.y];
    uint color=gid.x;
    uint4 best=uint4(maximum(r.weighted));
    if(r.threshold && (r.weighted || (diff_guard(r,color,1)&&diff_guard(r,color,2)))) {
        for(uint table=0;table<8;++table) {
            uint4 q=diff_quarters(r,color,table,3);
            if(q.x<r.threshold || q.w<r.threshold) best=min(best,diff_halves(q));
        }
    }
    scores[gid.y*32768+color]=best;
}

inline ulong2 diff_minimum(ulong2 a,ulong2 b) {return ulong2(min(a.x,b.x),min(a.y,b.y));}
// Seed lower/right lexicographic keys and apply the blue interval. Remaining
// axes retain the ORIGINAL RGB555 index in the low 15 bits of each key.
kernel void differential_window_blue(const device uint4* scores [[buffer(0)]],
                                     device ulong2* output [[buffer(1)]],
                                     uint2 gid [[thread_position_in_grid]]) {
    uint color=gid.x,b=color&31,base=color-b;
    ulong2 best=ulong2(0xfffffffffffffffful);
    for(uint q=(b>4?b-4:0);q<min(b+4,32u);++q) {
        uint index=base+q;uint4 errors=scores[gid.y*32768+index];
        best=diff_minimum(best,ulong2((ulong(errors.y)<<15)|index,(ulong(errors.w)<<15)|index));
    }
    output[gid.y*32768+color]=best;
}
kernel void differential_window_axis(const device ulong2* input [[buffer(0)]],
                                     device ulong2* output [[buffer(1)]],
                                     constant uint& shift [[buffer(2)]],
                                     uint2 gid [[thread_position_in_grid]]) {
    uint color=gid.x,coordinate=(color>>shift)&31,base=color-(coordinate<<shift);
    ulong2 best=ulong2(0xfffffffffffffffful);
    for(uint q=(coordinate>4?coordinate-4:0);q<min(coordinate+4,32u);++q)
        best=diff_minimum(best,input[gid.y*32768+base+(q<<shift)]);
    output[gid.y*32768+color]=best;
}

// r.args[0] is the CPU first-guess error. Weighted mode admits only values
// strictly below r.threshold; unweighted mode gates color1 by the threshold
// but admits values strictly below args[0], matching the original routine.
// Dispatch one 256-thread group per block. No 64-bit atomic support required.
kernel void differential_reduce(const device Request* requests [[buffer(0)]],
                                const device uint4* scores [[buffer(1)]],
                                const device ulong2* windows [[buffer(2)]],
                                device Result* output [[buffer(3)]],
                                uint group [[threadgroup_position_in_grid]],
                                uint tid [[thread_index_in_threadgroup]],
                                uint size [[threads_per_threadgroup]]) {
    const device Request& r=requests[group];
    ulong best=0xfffffffffffffffful;
    uint admission=r.weighted?r.threshold:r.args[0];
    for(uint color=tid;color<32768;color+=size) {
        uint4 error=scores[group*32768+color];
        if(error.x>=r.threshold && error.z>=r.threshold) continue;
        ulong2 window=windows[group*32768+color];
        uint a=error.x+uint(window.x>>15),b=error.z+uint(window.y>>15);
        if(a<admission) best=min(best,(ulong(a)<<31)|(ulong(color)<<16)|((window.x&32767ul)<<1));
        if(b<admission) best=min(best,(ulong(b)<<31)|(ulong(color)<<16)|((window.y&32767ul)<<1)|1ul);
    }
    threadgroup ulong partial[256];
    partial[tid]=best;threadgroup_barrier(mem_flags::mem_threadgroup);
    for(uint step=size/2;step;step/=2) {
        if(tid<step) partial[tid]=min(partial[tid],partial[tid+step]);
        threadgroup_barrier(mem_flags::mem_threadgroup);
    }
    if(!tid) {
        best=partial[0];
        output[group].v[0]=best==0xfffffffffffffffful?0xffffffffu:uint(best>>31);
        output[group].v[1]=uint((best>>16)&32767ul);
        output[group].v[2]=uint((best>>1)&32767ul);
        output[group].v[3]=1u-uint(best&1ul);
    }
}
