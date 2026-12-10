// SPDX-License-Identifier: Apache-2.0
// Compare the adapted roots with untouched scalar roots in the same binary.
// A stale generation, metric mixup, changed bound or tie must change this result.
#include "search.h"
#include <array>
#include <limits>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <thread>
#include <vector>
#include <atomic>
#define DECLARE(name) unsigned name(unsigned char*,int,int,int,int,unsigned&,unsigned&,unsigned); \
    unsigned name##_scalar_reference(unsigned char*,int,int,int,int,unsigned&,unsigned&,unsigned)
DECLARE(compressBlockTHUMB58HExhaustive);
DECLARE(compressBlockTHUMB58HExhaustivePerceptual);
DECLARE(compressBlockTHUMB59TExhaustive);
DECLARE(compressBlockTHUMB59TExhaustivePerceptual);
int etcpack_report_progress = 0;
extern void setupAlphaTable();
using Root = unsigned(*)(unsigned char*,int,int,int,int,unsigned&,unsigned&,unsigned);
struct Pair { Root optimized, scalar; const char* label; bool weighted; };
static const Pair pairs[] = {
#define PAIR(name, metric) {name,name##_scalar_reference,#name,metric}
    PAIR(compressBlockTHUMB58HExhaustive,false),
    PAIR(compressBlockTHUMB58HExhaustivePerceptual,true),
    PAIR(compressBlockTHUMB59TExhaustive,false),
    PAIR(compressBlockTHUMB59TExhaustivePerceptual,true)
};
int main(int argc,char** argv) {
    int count=argc>1?std::atoi(argv[1]):96;
    setenv("ETCPACK_BACKEND","cpu",1);
    setupAlphaTable();
    // Reuse must keep allocations but invalidate both independent table roles.
    {
        etcpack_search::Scratch scratch;
        scratch.profile=false;
        scratch.begin();
        auto* allocation=scratch.table0;
        int computed0=0,computed1=0;
        auto generate0=[&](){++computed0;};
        auto generate1=[&](){++computed1;};
        scratch.ensure0(13,generate0,scratch.counters[0]);
        scratch.ensure0(13,generate0,scratch.counters[0]);
        scratch.ensure1(13,generate1,scratch.counters[0]);
        if(computed0!=1||computed1!=1) return 2;
        scratch.begin();
        scratch.ensure0(13,generate0,scratch.counters[0]);
        scratch.ensure1(13,generate1,scratch.counters[0]);
        if(computed0!=2||computed1!=2||allocation!=scratch.table0) return 3;
        // Generation 1 was previously valid; wrapping must erase it.
        scratch.valid0[13]=scratch.valid1[13]=1;
        scratch.generation=std::numeric_limits<std::uint32_t>::max();
        scratch.begin();
        scratch.ensure0(13,generate0,scratch.counters[0]);
        scratch.ensure1(13,generate1,scratch.counters[0]);
        if(computed0!=3||computed1!=3||scratch.generation!=1) return 4;
    }
    std::atomic<int> failures{0};
    auto run=[&](int worker) {
        std::mt19937 random(401+worker);
        // Offset and stride exercise the original image-to-block ordering too.
        std::array<unsigned char,8*8*3> image{};
        for(int fixture=0;fixture<count;++fixture) {
            for(size_t i=0;i<image.size();++i)
                image[i]=fixture==0?0:fixture==1?255:fixture==2?(i%2?128:127):
                    fixture==3?(i%2?255:0):fixture==4?17:fixture==5?((i/3)%4)*85:
                    fixture==6?(i%3==0?255:0):fixture==7?random()%17:random()%256;
            for(const auto& pair:pairs) {
                const unsigned maximum=pair.weighted?16u*255*255*1000:16u*255*255*3;
                // A tight incumbent tests pruning; max tests the full optimum.
                const unsigned bound=fixture%3==0?0:fixture%3==1?maximum/24:maximum;
                unsigned a=0xfeedface,b=0x12345678,c=a,d=b;
                const auto expected=pair.scalar(image.data(),8,8,2,3,c,d,bound);
                const auto actual=pair.optimized(image.data(),8,8,2,3,a,b,bound);
                if(expected!=actual||a!=c||b!=d) {
                    std::fprintf(stderr,"%s worker=%d fixture=%d bound=%u: scalar=%u %08x %08x adapted=%u %08x %08x\n",pair.label,worker,fixture,bound,expected,c,d,actual,a,b);
                    ++failures; return;
                }
            }
        }
    };
    run(0);
    if(!failures) {std::thread a(run,1),b(run,2);a.join();b.join();}
    if(failures) return 1;
    std::printf("{\"search_differential\":true,\"blocks\":%d,\"mode_metric_comparisons\":%d,\"threads\":3}\n",count*3,count*12);
}
