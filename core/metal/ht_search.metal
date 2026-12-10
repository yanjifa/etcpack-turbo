// SPDX-License-Identifier: Apache-2.0
#include "search_common.metal"
// 26,112 bytes of channel-square tables, reused by all candidates in a group.
// Each square fits ushort (255^2); weighting and accumulation are uint32.
inline uint ht_score(threadgroup const ushort* sq,uint a,uint b,uint channels,
                     uint weighted,bool isT,uint bound) {
    uint best=0xffffffffu;
    for(uint d=0;d<8;++d) {
        uint sum=0;
        for(uint p=0;p<16;++p) {
            uint ap=0,am=0,bp=0,bm=0,ac=0;
            for(uint c=0;c<channels;++c) {
                uint shift=(2-c)*4;
                uint na=(a>>shift)&15,nb=(b>>shift)&15;
                uint w=weighted?weights[c]:1;
                uint ia=((c*16+na)*17)*16+p,ib=((c*16+nb)*17)*16+p;
                am+=w*sq[ia+(2*d)*16];ap+=w*sq[ia+(2*d+1)*16];
                if(isT) {
                    ac+=w*sq[ia+16*16];
                    bm+=w*sq[ib+16*16];
                } else {
                    bm+=w*sq[ib+(2*d)*16];bp+=w*sq[ib+(2*d+1)*16];
                }
            }
            sum+=isT?min(min(am,ap),min(ac,bm)):min(min(am,ap),min(bm,bp));
            if(sum>bound) break;
        }
        best=min(best,sum);
    }
    return best;
}
kernel void ht_search(device const Request* requests [[buffer(0)]],
                      device Result* results [[buffer(1)]],
                      uint block [[threadgroup_position_in_grid]],
                      uint lane [[thread_index_in_threadgroup]]) {
    device const Request& r=requests[block];
    if(r.threshold==0) {if(lane==0) {results[block].v[0]=0;results[block].v[3]=0xffffffffu;}return;}
    threadgroup ushort squares[3*16*17*16];
    threadgroup atomic_uint sharedBest;
    threadgroup ulong reduction[256];
    for(uint i=lane;i<3*16*17*16;i+=256) {
        uint p=i%16,q=i/16,variant=q%17,nibble=(q/17)%16,c=q/(17*16);
        int v=int(nibble)*17;
        if(variant<16) v+=((variant&1)?1:-1)*distances[variant/2];
        squares[i]=ushort(square(channel(r.pixels[p],c)-clamp(v,0,255)));
    }
    if(lane==0) atomic_store_explicit(&sharedBest,r.threshold,memory_order_relaxed);
    threadgroup_barrier(mem_flags::mem_threadgroup);
    uint best=r.threshold,bestIndex=0xffffffffu;
    uint r0=lane/16,r1=lane%16;
    bool isT=r.kind==1;
    if(isT || r0<=r1) {
        uint a=r0<<8,b=r1<<8;
        if(ht_score(squares,a,b,1,r.weighted,isT,atomic_load_explicit(&sharedBest,memory_order_relaxed))<=atomic_load_explicit(&sharedBest,memory_order_relaxed)) {
            for(uint g0=0;g0<16;++g0) for(uint g1=0;g1<16;++g1) {
                a=(r0<<8)|(g0<<4);b=(r1<<8)|(g1<<4);
                if(!isT && a>b) continue;
                uint bound=atomic_load_explicit(&sharedBest,memory_order_relaxed);
                if(ht_score(squares,a,b,2,r.weighted,isT,bound)>bound) continue;
                for(uint b0=0;b0<16;++b0) for(uint b1=0;b1<16;++b1) {
                    uint aa=a|b0,bb=b|b1;
                    if(!isT && aa>=bb) continue;
                    bound=atomic_load_explicit(&sharedBest,memory_order_relaxed);
                    uint e=ht_score(squares,aa,bb,3,r.weighted,isT,bound);
                    uint index=(r0<<20)|(r1<<16)|(g0<<12)|(g1<<8)|(b0<<4)|b1;
                    if(e<r.threshold && less_pair(e,index,best,bestIndex)) {
                        best=e;bestIndex=index;
                        atomic_fetch_min_explicit(&sharedBest,e,memory_order_relaxed);
                    }
                }
            }
        }
    }
    reduction[lane]=(ulong(best)<<32)|bestIndex;
    threadgroup_barrier(mem_flags::mem_threadgroup);
    for(uint step=128;step;step>>=1) {
        if(lane<step) reduction[lane]=min(reduction[lane],reduction[lane+step]);
        threadgroup_barrier(mem_flags::mem_threadgroup);
    }
    if(lane==0) {
        uint index=uint(reduction[0]);
        results[block].v[0]=uint(reduction[0]>>32);
        results[block].v[1]=((index>>20)<<8)|(((index>>12)&15)<<4)|((index>>4)&15);
        results[block].v[2]=(((index>>16)&15)<<8)|(((index>>8)&15)<<4)|(index&15);
        results[block].v[3]=index;
    }
}
