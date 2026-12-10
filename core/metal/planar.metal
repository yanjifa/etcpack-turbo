// SPDX-License-Identifier: Apache-2.0
#include "search_common.metal"
inline int expand_planar(uint v,uint c) {return c==1?int((v<<1)|(v>>6)):int((v<<2)|(v>>4));}
inline uint planar_pixel(device const Request& r,uint c,int o,int h,int v,uint x,uint y) {
    int approx=clamp((int(x)*(h-o)+int(y)*(v-o)+4*o+2)>>2,0,255);
    return square(channel(r.pixels[y*4+x],c)-approx)*(r.weighted?weights[c]:1);
}
kernel void planar_search(device const Request* requests [[buffer(0)]],
                          device Result* results [[buffer(1)]],
                          uint block [[threadgroup_position_in_grid]],
                          uint lane [[thread_index_in_threadgroup]]) {
    device const Request& r=requests[block];
    threadgroup ulong reduction[256];
    for(uint c=0;c<3;++c) {
        uint n=c==1?128:64;
        uint bound=min(r.threshold,r.args[c]);
        uint best=1040400000u,index=0xffffffffu;
        for(uint pair=lane;pair<n*n;pair+=256) {
            uint oo=pair/n,hh=pair%n;
            int o=expand_planar(oo,c),h=expand_planar(hh,c);
            uint oh=planar_pixel(r,c,o,h,0,0,0)+planar_pixel(r,c,o,h,0,1,0);
            if(oh>bound) continue;
            oh+=planar_pixel(r,c,o,h,0,2,0)+planar_pixel(r,c,o,h,0,3,0);
            if(oh>bound) continue;
            for(uint vv=0;vv<n;++vv) {
                int v=expand_planar(vv,c);
                uint e=oh;
                e+=planar_pixel(r,c,o,h,v,0,1)+planar_pixel(r,c,o,h,v,0,2)+planar_pixel(r,c,o,h,v,0,3);
                e+=planar_pixel(r,c,o,h,v,1,3)+planar_pixel(r,c,o,h,v,2,2)+planar_pixel(r,c,o,h,v,3,1);
                // Keep both vendor early-return boundaries. A rejected leaf's
                // partial error can win the routine's channel reduction.
                if(e<=bound) {
                    e+=planar_pixel(r,c,o,h,v,1,1)+planar_pixel(r,c,o,h,v,1,2)+planar_pixel(r,c,o,h,v,2,1);
                    if(e<=bound)
                        e+=planar_pixel(r,c,o,h,v,2,3)+planar_pixel(r,c,o,h,v,3,2)+planar_pixel(r,c,o,h,v,3,3);
                }
                uint candidate=pair*n+vv;
                if(less_pair(e,candidate,best,index)) {best=e;index=candidate;}
            }
        }
        reduction[lane]=(ulong(best)<<32)|index;
        threadgroup_barrier(mem_flags::mem_threadgroup);
        for(uint step=128;step;step>>=1) {
            if(lane<step) reduction[lane]=min(reduction[lane],reduction[lane+step]);
            threadgroup_barrier(mem_flags::mem_threadgroup);
        }
        if(lane==0) {
            results[block].v[c*2]=uint(reduction[0]>>32);
            results[block].v[c*2+1]=uint(reduction[0]);
        }
        threadgroup_barrier(mem_flags::mem_threadgroup);
    }
}
