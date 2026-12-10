// SPDX-License-Identifier: Apache-2.0
// A rejected scalar leaf may return a partial sum. Only improving scores must
// be numerically identical; every other result must reject the same candidate.
#include "score.h"
#include <algorithm>
#include <array>
#include <cstdio>
#include <random>
#include <vector>
#define H(name) unsigned name(int*,unsigned*,unsigned)
H(calculateErrorFromPrecalcR58H);H(calculateErrorFromPrecalcR58Hperceptual1000);
H(calculateErrorFromPrecalcRG58H);H(calculateErrorFromPrecalcRG58Hperceptual1000);
H(calculateErrorFromPrecalc58H);H(calculateErrorFromPrecalc58Hperceptual1000);
#define T(name) unsigned name(unsigned char*,int*,unsigned*,unsigned*,unsigned)
T(calculateError59TusingPrecalcR);T(calculateError59TusingPrecalcRperceptual1000);
T(calculateError59TusingPrecalcRG);T(calculateError59TusingPrecalcRGperceptual1000);
T(calculateError59TusingPrecalcRGB);T(calculateError59TusingPrecalcRGBperceptual1000);
int etcpack_report_progress=0;
int main() {
    using HRoot=unsigned(*)(int*,unsigned*,unsigned);
    using TRoot=unsigned(*)(unsigned char*,int*,unsigned*,unsigned*,unsigned);
    const HRoot h[2][3]={{calculateErrorFromPrecalcR58H,calculateErrorFromPrecalcRG58H,calculateErrorFromPrecalc58H},
        {calculateErrorFromPrecalcR58Hperceptual1000,calculateErrorFromPrecalcRG58Hperceptual1000,calculateErrorFromPrecalc58Hperceptual1000}};
    const TRoot t[2][3]={{calculateError59TusingPrecalcR,calculateError59TusingPrecalcRG,calculateError59TusingPrecalcRGB},
        {calculateError59TusingPrecalcRperceptual1000,calculateError59TusingPrecalcRGperceptual1000,calculateError59TusingPrecalcRGBperceptual1000}};
    std::mt19937 random(401);
    std::vector<unsigned> a(16*128),b(16*16);
    unsigned char block[64]{};
    unsigned long compared=0;
    for(int fixture=0;fixture<2048;++fixture) {
        for(auto& v:a)v=fixture==0?0:fixture==1?65025000:fixture==2?1:random()%65025001;
        for(auto& v:b)v=fixture==0?0:fixture==1?65025000:fixture==2?1:random()%65025001;
        for(int weighted=0;weighted<2;++weighted) for(int channels=0;channels<3;++channels) {
            const int shift=channels==0?8:channels==1?4:0;
            int keys[]={int(random()%16)<<shift,int(random()%16)<<shift};
            for(int mode=0;mode<2;++mode) {
                // Full sums supply exact boundary fixtures, including ties.
                unsigned full=1040400000u;
                for(int distance=0;distance<8;++distance) {
                    unsigned sum=0;
                    for(int pixel=0;pixel<16;++pixel)sum+=std::min(a[(keys[0]>>shift)*128+distance*16+pixel],
                        mode?b[(keys[1]>>shift)*16+pixel]:a[(keys[1]>>shift)*128+distance*16+pixel]);
                    full=std::min(full,sum);
                }
                const unsigned bounds[]={0u,1u,full,full+1,1040400000u,random()%1040400001u};
                for(unsigned bound:bounds) {
                    const auto expected=mode?t[weighted][channels](block,keys,a.data(),b.data(),bound):h[weighted][channels](keys,a.data(),bound);
                    const auto actual=mode?etcpack_search::score_t(keys,a.data(),b.data(),shift,bound):etcpack_search::score_h(keys,a.data(),shift,bound);
                    if((expected<bound)!=(actual<bound)||(expected<bound&&expected!=actual)) {
                        std::fprintf(stderr,"fixture=%d weighted=%d channels=%d mode=%d bound=%u scalar=%u vector=%u full=%u\n",fixture,weighted,channels,mode,bound,expected,actual,full);
                        return 1;
                    }
                    ++compared;
                }
            }
        }
    }
    std::printf("{\"score_leaf_differential\":true,\"comparisons\":%lu}\n",compared);
}
