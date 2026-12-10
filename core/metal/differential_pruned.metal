// SPDX-License-Identifier: Apache-2.0
#include "search_common.metal"
// Concatenate after differential.metal: reuse diff_quarters/diff_halves so
// palette arithmetic, half ordering and full-table rejection stay identical.
// ABI and launch geometry match differential_scores:
// buffers 0=Request[count], 1=uint4[count*32768]; dispatchThreads(32768,count,1)
// with exactly (256,1,1) threads per group. Each group fixes R and eight Gs.
kernel void differential_scores_pruned(const device Request* requests [[buffer(0)]],
                                       device uint4* scores [[buffer(1)]],
                                       uint2 gid [[thread_position_in_grid]],
                                       uint lane [[thread_index_in_threadgroup]]) {
    const device Request& r=requests[gid.y];
    const uint color=gid.x,base=color&~255u;
    const uint4 sentinel=uint4(maximum(r.weighted));
    const uint destination=gid.y*32768+color;
    if(!r.threshold) {scores[destination]=sentinel;return;}

    threadgroup uint redAdmit[8],rgAdmit[64],tableAdmit[64],greenAdmit[8],redAllowed;
    // Only R participates in this bound, so all 256 colors have the same
    // result. One lane owns each modifier table and computes all four halves.
    if(lane<8)
        redAdmit[lane]=any(diff_halves(diff_quarters(r,base,lane,1))<r.threshold);
    threadgroup_barrier(mem_flags::mem_threadgroup);
    if(lane==0) {
        uint allowed=0;
        for(uint table=0;table<8;++table) allowed|=redAdmit[table];
        redAllowed=allowed;
    }
    threadgroup_barrier(mem_flags::mem_threadgroup);
    // This branch is uniform. Every rejected color receives the same original
    // MAXERR sentinel before the complete group returns.
    if(!redAllowed) {scores[destination]=sentinel;return;}

    // RG is independent of blue. Sixty-four lanes cover eight green colors
    // times eight modifier tables; the same 32 blue-color lanes reuse each
    // result. The guard is strict less, exactly as in the original CPU code.
    if(lane<64) {
        const uint green=lane>>3,table=lane&7;
        const uint4 q=diff_quarters(r,base+(green<<5),table,2);
        rgAdmit[lane]=any(diff_halves(q)<r.threshold);
        // The full leaf only accepts a table if UL or LR is below the
        // threshold. Blue adds a nonnegative square, so an RG quarter
        // already at the threshold cannot become admissible in RGB.
        tableAdmit[lane]=q.x<r.threshold || q.w<r.threshold;
    }
    threadgroup_barrier(mem_flags::mem_threadgroup);
    if(lane<8) {
        uint allowed=0;
        for(uint table=0;table<8;++table) allowed|=rgAdmit[lane*8+table];
        greenAdmit[lane]=allowed;
    }
    threadgroup_barrier(mem_flags::mem_threadgroup);
    // No further group barriers occur, so independent green-color regions may
    // now return without leaving other lanes waiting at a barrier.
    if(!greenAdmit[lane>>5]) {scores[destination]=sentinel;return;}

    uint4 best=sentinel;
    for(uint table=0;table<8;++table) {
        if(!tableAdmit[(lane>>5)*8+table]) continue;
        const uint4 q=diff_quarters(r,color,table,3);
        if(q.x<r.threshold || q.w<r.threshold) best=min(best,diff_halves(q));
    }
    scores[destination]=best;
}
