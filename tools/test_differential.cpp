// SPDX-License-Identifier: Apache-2.0
#include "differential.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <thread>
#include <vector>

#define DECLARE(name) unsigned name(unsigned char*,int,int,int,int,unsigned&,unsigned&,unsigned); \
    unsigned name##_scalar_reference(unsigned char*,int,int,int,int,unsigned&,unsigned&,unsigned)
DECLARE(compressBlockDifferentialExhaustive);
DECLARE(compressBlockDifferentialExhaustivePerceptual);
DECLARE(compressBlockIndividualExhaustive);
DECLARE(compressBlockIndividualExhaustivePerceptual);
bool readCompressParams();
static bool test_pair_search() {
    // Empty admission must return before scanning or dereferencing any plane.
    unsigned unused=0,empty_bound=100,empty_error=200;
    int empty_flip=1,empty_first[3]={1,2,3},empty_second[3]={4,5,6};
    etcpack_differential::pair_search(nullptr,nullptr,nullptr,nullptr,
        empty_bound,empty_error,empty_flip,empty_first,empty_second,false,&unused,0);
    if(empty_bound!=100 || empty_error!=200 || empty_flip!=1 || empty_first[0]!=1 || empty_second[0]!=4) return false;
    std::mt19937 random(772401);
    constexpr unsigned n=etcpack_differential::detail::colors;
    std::array<std::vector<unsigned>,4> plane;
    for(auto& p:plane) p.resize(n);
    for(unsigned fixture=0;fixture<72;++fixture) {
        for(unsigned i=0;i<n;++i) for(unsigned p=0;p<4;++p)
            plane[p][i] = fixture<4 ? fixture*29 : fixture==4 ? 1040400000u :
                          fixture==5 ? (i%17)*11 : random()%10000;
        // Sparse colors exercise the direct-search path, including clipped
        // neighborhoods, equal scores, and winners above the incoming bound.
        if(fixture>=48) {
            for(auto& p:plane) std::fill(p.begin(),p.end(),1040400000u);
            for(unsigned i=0;i<16;++i) {
                const auto color=random()%n;
                for(unsigned side=0;side<4;++side) plane[side][color]=random()%1500;
            }
        }
        if(fixture>=64) {
            std::fill(plane[0].begin(),plane[0].end(),10000);
            std::fill(plane[2].begin(),plane[2].end(),10000);
            const unsigned counts[]={0,1,4,128,256,257,512,2};
            const auto count=counts[fixture-64];
            for(unsigned i=0;i<count;++i) {
                const unsigned index=count==1?n-1:i*(n-1)/std::max(1u,count-1);
                plane[0][index]=plane[2][index]=50;
            }
            if(fixture==65 || fixture==71) {
                // All eligible sums exceed the incoming bound but improve
                // the nonperceptual first guess. Ties retain the first second
                // color and lying orientation, even though they lose globally.
                std::fill(plane[1].begin(),plane[1].end(),1200);
                std::fill(plane[3].begin(),plane[3].end(),1200);
            }
        }
        for(bool strict:{false,true}) {
            unsigned expected_bound=(fixture>=64 || fixture%3) ? 1000 : 0, actual_bound=expected_bound;
            const unsigned initial_bound=expected_bound;
            std::vector<unsigned> admitted;
            for(unsigned i=0;i<n;++i)
                if(plane[0][i]<initial_bound || plane[2][i]<initial_bound) admitted.push_back(i);
            unsigned expected_error=25000,actual_error=expected_error;
            int expected_flip=0,actual_flip=0;
            int expected_first[3]={31,30,29},expected_second[3]={28,27,26};
            int actual_first[3]={31,30,29},actual_second[3]={28,27,26};
            for(unsigned first=0;first<n;++first) {
                if(plane[0][first]>=expected_bound && plane[2][first]>=expected_bound) continue;
                const int r=first>>10,g=(first>>5)&31,b=first&31;
                for(int rr=std::max(0,r-4);rr<std::min(32,r+4);++rr)
                    for(int gg=std::max(0,g-4);gg<std::min(32,g+4);++gg)
                        for(int bb=std::max(0,b-4);bb<std::min(32,b+4);++bb) {
                            const unsigned second=(rr<<10)|(gg<<5)|bb;
                            for(int orientation=0;orientation<2;++orientation) {
                                const unsigned error=plane[orientation*2][first]+plane[orientation*2+1][second];
                                if(error<(strict?expected_bound:expected_error)) {
                                    expected_error=error;
                                    if(strict) expected_bound=error;
                                    expected_flip=1-orientation;
                                    etcpack_differential::detail::unpack(first,expected_first);
                                    etcpack_differential::detail::unpack(second,expected_second);
                                }
                            }
                        }
                expected_bound=std::min(expected_bound,expected_error);
            }
            for(bool use_list:{false,true}) {
                actual_bound=initial_bound;actual_error=25000;actual_flip=0;
                for(unsigned c=0;c<3;++c) {actual_first[c]=31-c;actual_second[c]=28-c;}
                etcpack_differential::pair_search(plane[0].data(),plane[1].data(),plane[2].data(),plane[3].data(),
                    actual_bound,actual_error,actual_flip,actual_first,actual_second,strict,
                    use_list?(admitted.empty()?&unused:admitted.data()):nullptr,unsigned(admitted.size()));
                if(expected_bound!=actual_bound || expected_error!=actual_error || expected_flip!=actual_flip ||
                   !std::equal(expected_first,expected_first+3,actual_first) || !std::equal(expected_second,expected_second+3,actual_second)) {
                    std::fprintf(stderr,"pair-search mismatch fixture=%u strict=%d list=%d expected=%u actual=%u\n",fixture,strict,use_list,expected_error,actual_error);
                    return false;
                }
            }
        }
    }
    return true;
}
using Root = unsigned(*)(unsigned char*,int,int,int,int,unsigned&,unsigned&,unsigned);

int main(int argc, char** argv) {
    const int count = argc > 1 ? std::atoi(argv[1]) : 32;
    if (!test_pair_search()) return 1;
    readCompressParams();
    const Root adapted[] = {compressBlockDifferentialExhaustive, compressBlockDifferentialExhaustivePerceptual,
                            compressBlockIndividualExhaustive,compressBlockIndividualExhaustivePerceptual};
    const Root scalar[] = {compressBlockDifferentialExhaustive_scalar_reference, compressBlockDifferentialExhaustivePerceptual_scalar_reference,
                           compressBlockIndividualExhaustive_scalar_reference,compressBlockIndividualExhaustivePerceptual_scalar_reference};
    std::atomic<bool> okay{true};
    auto run = [&](int worker) {
        std::mt19937 random(401 + worker);
        std::array<unsigned char, 8 * 8 * 3> image;
        auto& scratch = etcpack_differential::scratch();
        scratch.acquire();
        const auto* allocation = scratch.planes[0].get();
        for (int fixture = 0; fixture < count && okay; ++fixture) {
            for (std::size_t i = 0; i < image.size(); ++i)
                image[i] = fixture == 0 ? 0 : fixture == 1 ? 255 : fixture == 2 ? (i % 2 ? 127 : 128) :
                           fixture == 3 ? (i % 2 ? 0 : 255) : fixture == 4 ? 17 :
                           fixture == 5 ? ((i / 3) % 4) * 85 : random() % 256;
            for (int mode = 0; mode < 2; ++mode) for (int metric = 0; metric < 2; ++metric) for (int bound = 0; bound < 3; ++bound) {
                const unsigned maximum = metric ? 16u * 255 * 255 * 1000 : 16u * 255 * 255 * 3;
                const unsigned incumbent = bound == 0 ? 0 : bound == 1 ? maximum / 24 : maximum;
                unsigned expectedHi = 0xfeedface, expectedLo = 0x12345678;
                unsigned actualHi = expectedHi, actualLo = expectedLo;
                const auto expected = scalar[mode*2+metric](image.data(), 8, 8, 2, 3, expectedHi, expectedLo, incumbent);
                // A real counterexample to treating incoming threshold as
                // the nonperceptual routine's candidate admission threshold.
                if (worker==0 && fixture==8 && mode==0 && metric==0 && bound==1 &&
                    !(expected==198678 && expected>incumbent)) {
                    std::fprintf(stderr,"nonperceptual threshold-history fixture changed: %u > %u\n",expected,incumbent);
                    okay=false; return;
                }
                // Reused buffers must never read a previous block/metric's
                // entries, even when lower bounds skip whole R/RG regions.
                for (auto& plane : scratch.planes)
                    std::fill_n(plane.get(), etcpack_differential::entries, fixture % 2 ? 0u : 0xdeadbeefu);
                const auto actual = adapted[mode*2+metric](image.data(), 8, 8, 2, 3, actualHi, actualLo, incumbent);
                if (actual != expected || actualHi != expectedHi || actualLo != expectedLo ||
                    allocation != scratch.planes[0].get()) {
                    std::fprintf(stderr, "differential mismatch worker=%d fixture=%d metric=%d bound=%u scalar=%u %08x %08x adapted=%u %08x %08x\n",
                                 worker, fixture, metric, incumbent, expected, expectedHi, expectedLo, actual, actualHi, actualLo);
                    okay = false; return;
                }
            }
        }
    };
    run(0);
    if (okay) {std::thread a(run, 1), b(run, 2); a.join(); b.join();}
    if (!okay) return 1;
    std::printf("{\"differential_and_individual_byte_equal\":true,\"synthetic_pair_cases\":289,\"blocks\":%d,\"comparisons\":%d,\"threads\":3}\n", count * 3, count * 36);
}
