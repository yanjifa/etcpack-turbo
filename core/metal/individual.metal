// SPDX-License-Identifier: Apache-2.0
#include "search_common.metal"
inline uint4 quadrants(device const Request& r,uint packed,uint table,uint channels) {
    int3 base=int3((packed>>8)&15,(packed>>4)&15,packed&15)*17;
    uint4 q=uint4(0);
    for(uint y=0;y<4;++y) for(uint x=0;x<4;++x) {
        uint best=0xffffffffu,p=r.pixels[y*4+x];
        for(uint i=0;i<4;++i) {
            int3 v=clamp(base+modifiers[table*4+i],int3(0),int3(255));
            uint e=0;
            for(uint c=0;c<channels;++c)
                e+=(r.weighted?weights[c]:1)*square(channel(p,c)-v[c]);
            best=min(best,e);
        }
        q[(y/2)*2+x/2]+=best;
    }
    return q;
}
inline bool admits(uint4 q,uint bound) {
    return q.x+q.y<bound || q.z+q.w<bound || q.x+q.z<bound || q.y+q.w<bound;
}
kernel void individual_search(device const Request* requests [[buffer(0)]],
                              device Result* results [[buffer(1)]],
                              uint block [[threadgroup_position_in_grid]],
                              uint lane [[thread_index_in_threadgroup]]) {
    device const Request& r=requests[block];
    threadgroup uint4 leaves[128];
    threadgroup uint bound,best[4],colors[4],admit[8],test;
    if(lane==0) {
        bound=r.threshold;
        for(uint i=0;i<4;++i) {best[i]=r.args[i];colors[i]=r.args[4+i];}
    }
    threadgroup_barrier(mem_flags::mem_threadgroup);
    for(uint red=0;red<16;++red) {
        if(lane<8) admit[lane]=admits(quadrants(r,red<<8,lane,1),bound);
        threadgroup_barrier(mem_flags::mem_threadgroup);
        if(lane==0) {test=0;for(uint i=0;i<8;++i)test|=admit[i];}
        threadgroup_barrier(mem_flags::mem_threadgroup);
        if(!test) continue;
        for(uint green=0;green<16;++green) {
            uint packed=(red<<8)|(green<<4);
            if(lane<8) admit[lane]=admits(quadrants(r,packed,lane,2),bound);
            threadgroup_barrier(mem_flags::mem_threadgroup);
            if(lane==0) {test=0;for(uint i=0;i<8;++i)test|=admit[i];}
            threadgroup_barrier(mem_flags::mem_threadgroup);
            if(!test) continue;
            leaves[lane]=quadrants(r,packed|(lane/8),lane%8,3);
            threadgroup_barrier(mem_flags::mem_threadgroup);
            if(lane==0) {
                bool changed=false;
                for(uint blue=0;blue<16;++blue) {
                    uint4 e=uint4(maximum(r.weighted));
                    for(uint table=0;table<8;++table) {
                        uint4 q=leaves[blue*8+table];
                        // Vendor tests UL and LR before computing UR and LL.
                        if(q.x<bound || q.w<bound)
                            e=min(e,uint4(q.x+q.y,q.z+q.w,q.x+q.z,q.y+q.w));
                    }
                    for(uint side=0;side<4;++side) if(e[side]<best[side]) {
                        best[side]=e[side];colors[side]=packed|blue;changed=true;
                    }
                }
                if(changed) bound=min(bound,min(best[0]+best[1],best[2]+best[3]));
            }
            threadgroup_barrier(mem_flags::mem_threadgroup);
        }
    }
    if(lane==0) for(uint i=0;i<4;++i) {
        results[block].v[i]=best[i];results[block].v[4+i]=colors[i];
    }
}
