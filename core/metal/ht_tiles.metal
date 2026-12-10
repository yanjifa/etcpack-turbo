// SPDX-License-Identifier: Apache-2.0
#include "search_common.metal"

inline uint ht_tile_component(uint pixel,uint component,int nibble,int delta,uint weighted) {
    return square(channel(pixel,component)-clamp(nibble*17+delta,0,255))*(weighted?weights[component]:1u);
}
inline uint ht_tile_rg(uint pixel,int red,int green,int delta,uint weighted) {
    return ht_tile_component(pixel,0,red,delta,weighted)+ht_tile_component(pixel,1,green,delta,weighted);
}
// One group owns a fixed (R0,R1) pair. Threadgroup rows contain only the 16
// blue colors of the current RG tile, not a full 4096-color/pixel table.
// Host dispatch: threadgroups=(256,request_count,1), threads=(256,1,1).
// bounds[block] MUST be initialized to requests[block].threshold by the host.
// partial has request_count*256 ulong entries. Full-row layout [d][p][blue]
// keeps blue1 accesses contiguous across SIMD lanes and blue0 broadcasts local.
kernel void ht_tiles_search(const device Request* requests [[buffer(0)]],
                            device atomic_uint* bounds [[buffer(1)]],
                            device ulong* partial [[buffer(2)]],
                            uint2 group [[threadgroup_position_in_grid]],
                            uint lane [[thread_index_in_threadgroup]]) {
    const uint block=group.y,rpair=group.x;
    const device Request& r=requests[block];
    const uint r0=rpair>>4,r1=rpair&15;
    const bool isT=r.kind==1;
    const ulong fallback=(ulong(r.threshold)<<32)|0xfffffffful;
    if(lane==0) partial[block*256+rpair]=fallback;
    if(r.threshold==0 || (!isT && r0>r1)) return;

    threadgroup uint rows0[2048],rows1[2048];
    threadgroup uint rg0minus[128],rg0plus[128],rg1minus[128],rg1plus[128];
    threadgroup uint center0[16],center1[16];
    threadgroup uint distanceLower[8],proceed;
    threadgroup ulong reduction[256];

    // Red-only bound: minima across the four H or four T palette colors.
    if(lane<128) {
        const uint p=lane&15,d=lane>>4,pixel=r.pixels[p];
        const int distance=distances[d];
        uint a=min(ht_tile_component(pixel,0,int(r0),-distance,r.weighted),ht_tile_component(pixel,0,int(r0),distance,r.weighted));
        uint b;
        if(isT) {
            a=min(a,ht_tile_component(pixel,0,int(r0),0,r.weighted));
            b=ht_tile_component(pixel,0,int(r1),0,r.weighted);
        } else b=min(ht_tile_component(pixel,0,int(r1),-distance,r.weighted),ht_tile_component(pixel,0,int(r1),distance,r.weighted));
        rg0minus[lane]=min(a,b);
    }
    threadgroup_barrier(mem_flags::mem_threadgroup);
    if(lane<8) {
        uint sum=0;
        for(uint p=0;p<16;++p) sum+=rg0minus[lane*16+p];
        distanceLower[lane]=sum;
    }
    threadgroup_barrier(mem_flags::mem_threadgroup);
    if(lane==0) {
        uint lower=0xffffffffu;
        for(uint d=0;d<8;++d) lower=min(lower,distanceLower[d]);
        proceed=lower<=atomic_load_explicit(&bounds[block],memory_order_relaxed);
    }
    threadgroup_barrier(mem_flags::mem_threadgroup);
    if(!proceed) return;

    uint best=r.threshold,bestIndex=0xffffffffu;
    for(uint g0=0;g0<16;++g0) {
        if(lane<128) {
            const uint d=lane>>4,p=lane&15,pixel=r.pixels[p];
            rg0minus[lane]=ht_tile_rg(pixel,int(r0),int(g0),-distances[d],r.weighted);
            rg0plus[lane]=ht_tile_rg(pixel,int(r0),int(g0),distances[d],r.weighted);
        }
        if(isT && lane<16) center0[lane]=ht_tile_rg(r.pixels[lane],int(r0),int(g0),0,r.weighted);
        threadgroup_barrier(mem_flags::mem_threadgroup);
        bool row0Ready=false;
        for(uint g1=(!isT && r0==r1?g0:0u);g1<16;++g1) {
            if(lane<128 && !isT) {
                const uint d=lane>>4,p=lane&15,pixel=r.pixels[p];
                rg1minus[lane]=ht_tile_rg(pixel,int(r1),int(g1),-distances[d],r.weighted);
                rg1plus[lane]=ht_tile_rg(pixel,int(r1),int(g1),distances[d],r.weighted);
            }
            if(isT && lane<16) center1[lane]=ht_tile_rg(r.pixels[lane],int(r1),int(g1),0,r.weighted);
            threadgroup_barrier(mem_flags::mem_threadgroup);
            if(lane<8) {
                uint sum=0;
                for(uint p=0;p<16;++p) {
                    const uint dp=lane*16+p;
                    uint a=min(rg0minus[dp],rg0plus[dp]);
                    uint b;
                    if(isT) {a=min(a,center0[p]);b=center1[p];}
                    else b=min(rg1minus[dp],rg1plus[dp]);
                    sum+=min(a,b);
                }
                distanceLower[lane]=sum;
            }
            threadgroup_barrier(mem_flags::mem_threadgroup);
            if(lane==0) {
                uint lower=0xffffffffu;
                for(uint d=0;d<8;++d) lower=min(lower,distanceLower[d]);
                proceed=lower<=atomic_load_explicit(&bounds[block],memory_order_relaxed);
            }
            threadgroup_barrier(mem_flags::mem_threadgroup);
            if(!proceed) continue;
            if(!row0Ready) {
                for(uint i=lane;i<2048;i+=256) {
                    const uint blue=i&15,p=(i>>4)&15,d=i>>8,dp=d*16+p,pixel=r.pixels[p];
                    uint value=min(rg0minus[dp]+ht_tile_component(pixel,2,int(blue),-distances[d],r.weighted),
                                   rg0plus[dp]+ht_tile_component(pixel,2,int(blue),distances[d],r.weighted));
                    if(isT) value=min(value,center0[p]+ht_tile_component(pixel,2,int(blue),0,r.weighted));
                    rows0[i]=value;
                }
                row0Ready=true;
            }
            if(isT) {
                const uint blue=lane&15,p=lane>>4;
                rows1[lane]=center1[p]+ht_tile_component(r.pixels[p],2,int(blue),0,r.weighted);
            } else {
                for(uint i=lane;i<2048;i+=256) {
                    const uint blue=i&15,p=(i>>4)&15,d=i>>8,dp=d*16+p,pixel=r.pixels[p];
                    rows1[i]=min(rg1minus[dp]+ht_tile_component(pixel,2,int(blue),-distances[d],r.weighted),
                                 rg1plus[dp]+ht_tile_component(pixel,2,int(blue),distances[d],r.weighted));
                }
            }
            threadgroup_barrier(mem_flags::mem_threadgroup);
            const uint b0=lane>>4,b1=lane&15;
            const uint a=(r0<<8)|(g0<<4)|b0,b=(r1<<8)|(g1<<4)|b1;
            if(isT || a<b) {
                const uint bound=atomic_load_explicit(&bounds[block],memory_order_relaxed);
                uint error=0xffffffffu;
                for(uint d=0;d<8;++d) {
                    uint sum=0,p=0;
                    for(;p<16;++p) {
                        const uint offset=(d*16+p)*16;
                        sum+=min(rows0[offset+b0],rows1[isT?p*16+b1:offset+b1]);
                        if(sum>bound) break;
                    }
                    // Only completed distances contribute a candidate score.
                    // Equal-error candidates survive every pruning stage.
                    if(p==16) error=min(error,sum);
                }
                const uint index=(r0<<20)|(r1<<16)|(g0<<12)|(g1<<8)|(b0<<4)|b1;
                if(error<r.threshold && less_pair(error,index,best,bestIndex)) {
                    best=error;bestIndex=index;
                    atomic_fetch_min_explicit(&bounds[block],error,memory_order_relaxed);
                }
            }
            threadgroup_barrier(mem_flags::mem_threadgroup);
        }
    }
    reduction[lane]=(ulong(best)<<32)|bestIndex;
    threadgroup_barrier(mem_flags::mem_threadgroup);
    for(uint step=128;step;step>>=1) {
        if(lane<step) reduction[lane]=min(reduction[lane],reduction[lane+step]);
        threadgroup_barrier(mem_flags::mem_threadgroup);
    }
    if(lane==0) partial[block*256+rpair]=reduction[0];
}

// Host dispatch: one 256-thread group per request, after a buffer barrier.
kernel void ht_tiles_reduce(const device Request* requests [[buffer(0)]],
                            const device ulong* partial [[buffer(1)]],
                            device Result* results [[buffer(2)]],
                            uint block [[threadgroup_position_in_grid]],
                            uint lane [[thread_index_in_threadgroup]]) {
    threadgroup ulong reduction[256];
    reduction[lane]=partial[block*256+lane];
    threadgroup_barrier(mem_flags::mem_threadgroup);
    for(uint step=128;step;step>>=1) {
        if(lane<step) reduction[lane]=min(reduction[lane],reduction[lane+step]);
        threadgroup_barrier(mem_flags::mem_threadgroup);
    }
    if(lane==0) {
        const uint index=uint(reduction[0]);
        results[block].v[0]=uint(reduction[0]>>32);
        results[block].v[1]=((index>>20)<<8)|(((index>>12)&15)<<4)|((index>>4)&15);
        results[block].v[2]=(((index>>16)&15)<<8)|(((index>>8)&15)<<4)|(index&15);
        results[block].v[3]=index;
    }
    (void)requests;
}
