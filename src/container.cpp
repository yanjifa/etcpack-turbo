// SPDX-License-Identifier: Apache-2.0
// PKM and KTX containers compatible with ETCPACK v4.0.1.
#include "etcpack.hpp"
#include <algorithm>
#include <array>
#include <climits>
#include <limits>
#include <stdexcept>

namespace ep {
namespace {
constexpr std::array<std::uint8_t,12> identifier = {{0xab,0x4b,0x54,0x58,0x20,0x31,0x31,0xbb,0x0d,0x0a,0x1a,0x0a}};
struct Encoding { unsigned pkm, internal, base, block; const char* format; };
constexpr Encoding encodings[] = {
    {0,0x8d64,0x1907,8,"RGB"}, {1,0x9274,0x1907,8,"RGB"},
    {3,0x9278,0x1908,16,"RGBA8"}, {4,0x9276,0x1908,8,"RGBA1"},
    {5,0x9270,0x1903,8,"R"}, {6,0x9272,0x8227,16,"RG"},
    {7,0x9271,0x1903,8,"R_signed"}, {8,0x9273,0x8227,16,"RG_signed"}
};
[[noreturn]] void fail(const char* message) { throw std::runtime_error(message); }
void need(const Bytes& b,size_t offset,size_t count) {
    if (offset > b.size() || count > b.size() - offset) fail("Truncated texture.");
}
unsigned be16(const Bytes& b,size_t off) {need(b,off,2);return (unsigned(b[off])<<8)|b[off+1];}
std::uint32_t word(const Bytes& b,size_t off,bool big=false) {
    need(b,off,4);std::uint32_t v=0;
    if(big)for(int i=0;i<4;++i)v=(v<<8)|b[off+i];
    else for(int i=3;i>=0;--i)v=(v<<8)|b[off+i];
    return v;
}
void put32(Bytes& b,std::uint32_t value) {for(int i=0;i<4;++i)b.push_back(std::uint8_t(value>>(i*8)));}
void put16(Bytes& b,unsigned value) {b.push_back(std::uint8_t(value>>8));b.push_back(std::uint8_t(value));}
const Encoding& by_pkm(unsigned value) {for(const auto& e:encodings)if(e.pkm==value)return e;fail("Unsupported PKM format.");}
const Encoding& by_internal(unsigned value) {for(const auto& e:encodings)if(e.internal==value)return e;fail("Unsupported KTX format.");}
const Encoding& by_options(const std::string& codec,const std::string& format) {
    if(codec=="etc"||codec=="etc1") {if(format!="RGB")fail("ETC1 requires RGB format.");return encodings[0];}
    if(codec!="etc2")fail("Unsupported codec.");
    const std::string canonical = format=="RGBA" ? "RGBA8" : format;
    for(const auto& e:encodings)if(e.pkm!=0 && canonical==e.format)return e;
    fail("Unsupported compressed format.");
}
void dimensions(unsigned w,unsigned h) {if(!w||!h||w>65532||h>65532)fail("Invalid texture dimensions.");}
size_t payload_size(unsigned w,unsigned h,const Encoding& e) {dimensions(w,h);return size_t((w+3)/4)*((h+3)/4)*e.block;}
Bytes pkm_header(unsigned w,unsigned h,const Encoding& e) {
    dimensions(w,h);Bytes b={'P','K','M',' ',std::uint8_t(e.pkm?'2':'1'),'0'};
    put16(b,e.pkm);put16(b,(w+3)&~3u);put16(b,(h+3)&~3u);put16(b,w);put16(b,h);return b;
}
Level parse_pkm(const Bytes& b) {
    need(b,0,16);if(!std::equal(b.begin(),b.begin()+4,"PKM "))fail("Invalid PKM signature.");
    const Encoding& e=by_pkm(be16(b,6));
    if(b[5]!='0'||b[4]!=(e.pkm?'2':'1'))fail("Invalid PKM version.");
    unsigned w=be16(b,12),h=be16(b,14);size_t n=payload_size(w,h,e);
    if(be16(b,8)!=((w+3)&~3u)||be16(b,10)!=((h+3)&~3u))fail("Invalid padded PKM dimensions.");
    need(b,16,n);if(b.size()!=16+n)fail("Unexpected bytes after PKM payload.");
    return {int(w),int(h),b};
}
Bytes ktx_header(unsigned w,unsigned h,unsigned count,unsigned type,unsigned format,unsigned internal,unsigned base) {
    dimensions(w,h);Bytes b(identifier.begin(),identifier.end());
    for(auto v:{0x04030201u,type,1u,format,internal,base,w,h,0u,0u,1u,count,0u})put32(b,v);
    return b;
}
}
std::string texture_format(const Bytes& pkm) {auto l=parse_pkm(pkm);(void)l;return by_pkm(be16(pkm,6)).format;}
std::string texture_codec(const Bytes& pkm) {auto l=parse_pkm(pkm);(void)l;return be16(pkm,6)==0?"etc1":"etc2";}
Bytes make_ktx(const std::vector<Level>& levels,const std::string& codec,const std::string& format) {
    if(levels.empty()||levels.size()>32)fail("Invalid mipmap count.");
    const Encoding& e=by_options(codec,format);
    Bytes b=ktx_header(levels[0].width,levels[0].height,unsigned(levels.size()),0,0,e.internal,e.base);
    unsigned w=levels[0].width,h=levels[0].height;
    for(const auto& level:levels) {
        auto parsed=parse_pkm(level.pkm);
        if(level.width!=int(w)||level.height!=int(h)||parsed.width!=int(w)||parsed.height!=int(h)||be16(level.pkm,6)!=e.pkm)fail("Inconsistent mipmap format or dimensions.");
        put32(b,std::uint32_t(level.pkm.size()-16));b.insert(b.end(),level.pkm.begin()+16,level.pkm.end());
        while(b.size()%4)b.push_back(0);w=std::max(1u,w>>1);h=std::max(1u,h>>1);
    }
    return b;
}
std::vector<Level> parse_texture(const Bytes& b) {
    if(b.size()>=4&&std::equal(b.begin(),b.begin()+4,"PKM "))return {parse_pkm(b)};
    need(b,0,64);if(!std::equal(identifier.begin(),identifier.end(),b.begin()))fail("Invalid texture signature.");
    auto endian=word(b,12);if(endian!=0x04030201&&endian!=0x01020304)fail("Invalid KTX endianness.");
    bool big=endian==0x01020304;auto get=[&](size_t off){return word(b,off,big);};
    if(get(16)!=0||get(20)!=1||get(24)!=0)fail("KTX is not compressed.");
    const Encoding& e=by_internal(get(28));unsigned w=get(36),h=get(40);dimensions(w,h);
    if(get(32)!=e.base||get(44)!=0||get(48)!=0||get(52)!=1)fail("Unsupported KTX texture shape.");
    unsigned count=get(56);if(count==0)count=1;if(count>32)fail("Invalid KTX mipmap count.");
    size_t off=64;need(b,off,get(60));off+=get(60);std::vector<Level> levels;
    for(unsigned i=0;i<count;++i) {
        size_t n=get(off);off+=4;if(n!=payload_size(w,h,e))fail("Invalid KTX mipmap byte count.");need(b,off,n);
        Bytes pkm=pkm_header(w,h,e);pkm.insert(pkm.end(),b.begin()+off,b.begin()+off+n);levels.push_back({int(w),int(h),std::move(pkm)});
        off+=n;size_t padding=(4-n%4)%4;need(b,off,padding);off+=padding;w=std::max(1u,w>>1);h=std::max(1u,h>>1);
    }
    if(off!=b.size())fail("Unexpected bytes after KTX payload.");return levels;
}
Bytes make_raw_alpha_ktx(const std::vector<Image>& levels) {
    if(levels.empty()||levels.size()>32)fail("Invalid raw alpha mipmap count.");
    Bytes b=ktx_header(levels[0].width,levels[0].height,unsigned(levels.size()),0x1401,0x1906,0x1906,0x1906);
    unsigned w=levels[0].width,h=levels[0].height;
    for(const auto& im:levels) {
        if(im.bits!=8||im.width!=int(w)||im.height!=int(h)||im.alpha.size()!=size_t(w)*h)fail("Invalid raw alpha image.");
        put32(b,std::uint32_t(im.alpha.size()));b.insert(b.end(),im.alpha.begin(),im.alpha.end());while(b.size()%4)b.push_back(0);
        w=std::max(1u,w>>1);h=std::max(1u,h>>1);
    }
    return b;
}
std::vector<Image> parse_raw_alpha_ktx(const Bytes& b) {
    need(b,0,64);if(!std::equal(identifier.begin(),identifier.end(),b.begin()))fail("Invalid KTX signature.");
    auto endian=word(b,12);if(endian!=0x04030201&&endian!=0x01020304)fail("Invalid KTX endianness.");
    bool big=endian==0x01020304;auto get=[&](size_t off){return word(b,off,big);};
    if(get(16)!=0x1401||get(20)!=1||get(24)!=0x1906||get(28)!=0x1906||get(32)!=0x1906)fail("KTX is not raw alpha.");
    unsigned w=get(36),h=get(40);dimensions(w,h);
    if(get(44)||get(48)||get(52)!=1)fail("Unsupported KTX texture shape.");
    unsigned count=get(56);if(!count)count=1;if(count>32)fail("Invalid KTX mipmap count.");
    size_t off=64;need(b,off,get(60));off+=get(60);std::vector<Image> levels;
    for(unsigned i=0;i<count;++i) {
        size_t n=get(off);off+=4;if(n!=size_t(w)*h)fail("Invalid raw alpha mipmap byte count.");need(b,off,n);
        Image im;im.width=int(w);im.height=int(h);im.bits=8;
        im.alpha=Bytes(b.begin()+off,b.begin()+off+n);im.rgb.reserve(n*3);
        for(auto value:im.alpha)for(int c=0;c<3;++c)im.rgb.push_back(value);
        levels.push_back(std::move(im));off+=n;size_t padding=(4-n%4)%4;need(b,off,padding);off+=padding;
        w=std::max(1u,w>>1);h=std::max(1u,h>>1);
    }
    if(off!=b.size())fail("Unexpected bytes after KTX payload.");return levels;
}
} // namespace ep
