// SPDX-License-Identifier: Apache-2.0
// Verify every full-RGB table entry against the unchanged integer scalar code.
#include "precalc.h"
#include <array>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <vector>
void precalcError58H(unsigned char*, unsigned char (*)[3], int, unsigned*);
void precalcError58Hperceptual1000(unsigned char*, unsigned char (*)[3], int, unsigned*);
void precalcError59T_col0_RGB(unsigned char*, int, unsigned*);
void precalcError59T_col0_RGBpercep1000(unsigned char*, int, unsigned*);
void precalcError59T_col1_RGB(unsigned char*, int, unsigned*);
void precalcError59T_col1_RGBpercep1000(unsigned char*, int, unsigned*);
int etcpack_report_progress=0;
int main(int argc,char** argv) {
    setenv("ETCPACK_NEON_PRECALC","1",1);
    const int fixtures=argc>1?std::atoi(argv[1]):12;
    const int colors=argc>2?std::atoi(argv[2]):4096;
    const unsigned char distances[]={3,6,11,16,23,32,41,64};
    std::mt19937 random(401);
    std::array<unsigned char,64> block{};
    std::vector<unsigned> expected(4096*8*16),actual(expected.size());
    unsigned long long compared=0;
    for(int fixture=0;fixture<fixtures;++fixture) {
        for(size_t i=0;i<block.size();++i)
            block[i]=fixture==0?0:fixture==1?255:fixture==2?(i%2?128:127):
                fixture==3?(i%2?255:0):fixture==4?17:fixture==5?((i/4)%4)*85:
                fixture==6?(i%4==0?255:0):fixture==7?random()%17:random()%256;
        for(bool weighted:{false,true}) for(int mode=0;mode<3;++mode) {
            // Sentinel coverage detects missing writes as well as wrong values.
            std::fill(expected.begin(),expected.end(),0xfeedfaceu);
            std::fill(actual.begin(),actual.end(),0x12345678u);
            for(int key=0;key<colors;++key) {
                bool available;
                if(mode==0) {
                    unsigned char rgb[2][3]={{static_cast<unsigned char>((key>>8)&15),static_cast<unsigned char>((key>>4)&15),static_cast<unsigned char>(key&15)},{0,0,0}};
                    if(weighted) precalcError58Hperceptual1000(block.data(),rgb,key,expected.data());
                    else precalcError58H(block.data(),rgb,key,expected.data());
                    available=etcpack_search::precalc_h(block.data(),key,weighted,distances,actual.data());
                } else if(mode==1) {
                    if(weighted) precalcError59T_col0_RGBpercep1000(block.data(),key,expected.data());
                    else precalcError59T_col0_RGB(block.data(),key,expected.data());
                    available=etcpack_search::precalc_t0(block.data(),key,weighted,distances,actual.data());
                } else {
                    if(weighted) precalcError59T_col1_RGBpercep1000(block.data(),key,expected.data());
                    else precalcError59T_col1_RGB(block.data(),key,expected.data());
                    available=etcpack_search::precalc_t1(block.data(),key,weighted,actual.data());
                }
                if(!available) {
#if defined(__aarch64__) || defined(__ARM_NEON)
                    std::fprintf(stderr,"NEON precalc unexpectedly unavailable\n");return 2;
#else
                    std::puts("{\"neon_precalc\":\"unavailable\"}");return 0;
#endif
                }
            }
            const size_t entries=colors*(mode==2?16:8*16);
            for(size_t i=0;i<entries;++i) if(actual[i]!=expected[i]) {
                std::fprintf(stderr,"fixture=%d weighted=%d mode=%d entry=%zu scalar=%u neon=%u\n",fixture,weighted,mode,i,expected[i],actual[i]);
                return 1;
            }
            compared+=entries;
        }
    }
    std::printf("{\"neon_precalc\":true,\"fixtures\":%d,\"colors\":%d,\"entries_compared\":%llu}\n",fixtures,colors,compared);
}
