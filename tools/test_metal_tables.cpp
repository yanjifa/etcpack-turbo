// SPDX-License-Identifier: Apache-2.0
// Compare every GPU table entry to the unchanged original scalar functions.
// This catches wrong metric weights, clamp, channel/pixel/table layout or an
// implementation that reports acceleration without dispatching a command.
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <stdexcept>
#include <vector>
void precalcError58H(unsigned char*, unsigned char (*)[3], int, unsigned int*);
void precalcError58Hperceptual1000(unsigned char*, unsigned char (*)[3], int, unsigned int*);
bool etcpack_metal_h_table(const unsigned char*, int, int, int, int, bool, unsigned int*);
void etcpack_metal_begin();
void etcpack_metal_report();
int etcpack_report_progress = 0;
int main() {
    try {
        setenv("ETCPACK_BACKEND", "metal", 1);
        etcpack_metal_begin();
        constexpr size_t entries = 4096 * 8 * 16;
        std::vector<unsigned int> expected(entries), actual(entries);
        auto scalar = [&](const unsigned char* image,int width,int x,int y,bool perceptual) {
            unsigned char block[64]{};
            for (int xx=0; xx<4; ++xx) for (int yy=0; yy<4; ++yy)
                for(int c=0;c<3;++c) block[(xx*4+yy)*4+c]=image[((y+yy)*width+x+xx)*3+c];
            for(int color=0;color<4096;++color) {
                unsigned char colors[2][3]={{static_cast<unsigned char>(color>>8),static_cast<unsigned char>((color>>4)&15),static_cast<unsigned char>(color&15)},{0,0,0}};
                if(perceptual) precalcError58Hperceptual1000(block,colors,color,expected.data());
                else precalcError58H(block,colors,color,expected.data());
            }
        };
        auto compare = [&](const unsigned char* image,int width,int height,int x,int y,bool perceptual) {
            scalar(image,width,x,y,perceptual);
            if(!etcpack_metal_h_table(image,width,height,x,y,perceptual,actual.data()))
                throw std::runtime_error("Metal request used CPU fallback");
            for(size_t i=0;i<entries;++i) if(actual[i]!=expected[i]) {
                std::fprintf(stderr,"metric=%d x=%d y=%d entry=%zu GPU=%u scalar=%u\n",perceptual,x,y,i,actual[i],expected[i]);
                throw std::runtime_error("complete H table differs from original scalar");
            }
        };
        std::mt19937 random(401);
        std::array<unsigned char, 4*4*3> image{};
        for (bool perceptual : {false, true}) {
            unsigned long compared = 0;
            for (int fixture=0; fixture<4; ++fixture) {
                for (size_t i=0; i<image.size(); ++i)
                    image[i] = fixture==0 ? 0 : fixture==1 ? 255 : fixture==2 ? (i%2 ? 128 : 127) : random()%256;
                compare(image.data(),4,4,0,0,perceptual);
                // Same block must be served from the bounded exact-data cache.
                if(!etcpack_metal_h_table(image.data(),4,4,0,0,perceptual,actual.data()) || actual!=expected)
                    throw std::runtime_error("cached table differs from scalar");
                compared+=entries;
            }
            std::printf("{\"metric\":\"%s\",\"fixtures\":4,\"entries_compared\":%lu}\n",perceptual?"perceptual":"nonperceptual",compared);
        }
        // Twelve distinct blocks cross the eight-block window and evict it.
        std::vector<unsigned char> large(12*16*3);
        for(auto& value:large) value=random()%256;
        for(bool perceptual:{false,true}) {
            for(int block=0;block<12;++block)
                compare(large.data(),12,16,(block%3)*4,(block/3)*4,perceptual);
            // The first block was evicted, and the pointer/coordinates repeat
            // after content mutation; either stale-cache bug changes entries.
            large[0]^=255;
            compare(large.data(),12,16,0,0,perceptual);
            std::printf("{\"metric\":\"%s\",\"batch_blocks\":12,\"entries_compared\":%zu}\n",perceptual?"perceptual":"nonperceptual",13*entries);
        }
        etcpack_metal_report();
        // Reuse the same allocation, dimensions and coordinates in a new input
        // generation. Resetting must require an actual new dispatch.
        etcpack_metal_begin();
        compare(large.data(),12,16,0,0,true);
        std::printf("{\"generation_reset\":true,\"entries_compared\":%zu}\n",entries);
        etcpack_metal_report();
    } catch(const std::exception& e) {std::fprintf(stderr,"%s\n",e.what());return 1;}
}
