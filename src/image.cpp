// SPDX-License-Identifier: Apache-2.0
#include "etcpack.hpp"

#include <algorithm>
#include <cctype>
#include <limits>
#include <stdexcept>

namespace ep {
namespace {
struct Pnm {int width=0,height=0,bits=8,channels=3;Bytes pixels;};
std::size_t pixel_count(int w,int h) {
    if(w<=0||h<=0||std::uint64_t(w)*h>std::numeric_limits<std::size_t>::max()/6)
        throw std::runtime_error("Invalid image dimensions");
    return std::size_t(w)*h;
}
Pnm read_pnm(const fs::path& path,int target_bits) {
    auto data=read_bytes(path);std::size_t pos=0;
    auto token=[&]() {
        while(pos<data.size()) {
            if(std::isspace(data[pos])){++pos;continue;}
            if(data[pos]=='#'){while(pos<data.size()&&data[pos]!='\n')++pos;continue;}
            break;
        }
        auto first=pos;while(pos<data.size()&&!std::isspace(data[pos])&&data[pos]!='#')++pos;
        if(first==pos)throw std::runtime_error("Truncated PNM header: "+path.string());
        return std::string(data.begin()+first,data.begin()+pos);
    };
    auto magic=token();Pnm image;
    if(magic!="P6"&&magic!="P5")throw std::runtime_error("Expected binary PPM/PGM: "+path.string());
    image.channels=magic=="P6"?3:1;
    image.width=std::stoi(token());image.height=std::stoi(token());int maximum=std::stoi(token());
    if(maximum!=255&&maximum!=65535)throw std::runtime_error("PNM maximum must be 255 or 65535");
    // ETCPACK consumes through the newline after maximum, then raw bytes.
    while(pos<data.size()&&data[pos]!='\n')++pos;
    if(pos==data.size())throw std::runtime_error("Missing PNM pixel data");++pos;
    int source_bits=maximum==255?8:16;image.bits=target_bits;
    auto count=pixel_count(image.width,image.height)*image.channels;
    if(data.size()-pos<count*(source_bits/8))throw std::runtime_error("Truncated PNM pixel data");
    image.pixels.reserve(count*(target_bits/8));
    for(std::size_t i=0;i<count;++i) {
        auto high=data[pos+i*(source_bits/8)];image.pixels.push_back(high);
        if(target_bits==16)image.pixels.push_back(source_bits==16?data[pos+2*i+1]:high);
    }
    return image;
}
void checked_process(const std::vector<std::string>& args,const fs::path& cwd) {
    auto result=run_process(args,cwd);
    if(result.exit_code)throw std::runtime_error("Image conversion failed: "+result.output);
}
void write_pnm(const fs::path& path,const Image& image,bool alpha) {
    auto count=pixel_count(image.width,image.height)*(alpha?1:3)*(image.bits/8);
    const auto& pixels=alpha?image.alpha:image.rgb;
    if((image.bits!=8&&image.bits!=16)||pixels.size()!=count)throw std::runtime_error("Invalid image plane length");
    auto header=std::string(alpha?"P5\n":"P6\n")+std::to_string(image.width)+" "+std::to_string(image.height)+"\n"+(image.bits==16?"65535\n":"255\n");
    Bytes data(header.begin(),header.end());data.insert(data.end(),pixels.begin(),pixels.end());write_bytes(path,data);
}
}
Image load_image(const fs::path& source,const fs::path& scratch,bool sixteen_bit,bool luminance) {
    fs::create_directories(scratch);auto input=fs::absolute(source);int bits=sixteen_bit?16:8;
    fs::path ppm=input;auto ext=input.extension().string();
    if(ext!=".ppm"&&ext!=".PPM") {
        ppm=fs::absolute(scratch/"tmp.ppm");checked_process({"convert",input.string(),"tmp.ppm"},scratch);
    }
    auto color=read_pnm(ppm,bits);
    if(color.channels!=3)throw std::runtime_error("Expected RGB PPM");
    Image image;image.width=color.width;image.height=color.height;image.bits=bits;image.rgb=std::move(color.pixels);
    std::vector<std::string> args={"convert",input.string()};
    if(!luminance){args.push_back("-alpha");args.push_back("extract");}
    args.push_back("alpha.pgm");checked_process(args,scratch);
    auto gray=read_pnm(scratch/"alpha.pgm",bits);
    if(gray.width!=image.width||gray.height!=image.height||gray.channels!=1)throw std::runtime_error("Alpha dimensions differ from color");
    image.alpha=std::move(gray.pixels);return image;
}
Image alpha_as_rgb(const Image& source) {
    auto count=pixel_count(source.width,source.height),stride=std::size_t(source.bits/8);
    if(source.alpha.size()!=count*stride)throw std::runtime_error("Missing alpha plane");
    Image result;result.width=source.width;result.height=source.height;result.bits=source.bits;
    result.rgb.reserve(count*stride*3);
    for(std::size_t p=0;p<count;++p)for(int c=0;c<3;++c)
        result.rgb.insert(result.rgb.end(),source.alpha.begin()+p*stride,source.alpha.begin()+(p+1)*stride);
    return result;
}
Image alpha_atlas(const Image& source) {
    Image result=source;auto gray=alpha_as_rgb(source);
    result.height*=2;result.rgb.insert(result.rgb.end(),gray.rgb.begin(),gray.rgb.end());result.alpha.clear();return result;
}
Bytes pad_plane(const Bytes& active,int width,int height,int components,int bits) {
    auto count=pixel_count(width,height),stride=std::size_t(components*(bits/8));
    if((bits!=8&&bits!=16)||components<=0||active.size()!=count*stride)throw std::runtime_error("Invalid image plane");
    int ew=(width+3)/4*4,eh=(height+3)/4*4;Bytes expanded(std::size_t(ew)*eh*stride);
    for(int y=0;y<eh;++y)for(int x=0;x<ew;++x) {
        auto from=(std::size_t(std::min(y,height-1))*width+std::min(x,width-1))*stride;
        auto to=(std::size_t(y)*ew+x)*stride;std::copy_n(active.begin()+from,stride,expanded.begin()+to);
    }
    return expanded;
}
void write_ppm(const fs::path& path,const Image& image){write_pnm(path,image,false);}
void write_pgm(const fs::path& path,const Image& image){write_pnm(path,image,true);}
void save_image(const fs::path& destination,const Image& image,const fs::path& scratch) {
    fs::create_directories(scratch);auto output=fs::absolute(destination);auto ext=output.extension().string();
    std::transform(ext.begin(),ext.end(),ext.begin(),[](unsigned char c){return std::tolower(c);});
    if(ext==".ppm"&&!image.rgb.empty()){write_ppm(output,image);return;}
    if(ext==".pgm"){write_pgm(output,image);return;}
    if(!image.rgb.empty())write_ppm(scratch/"tmp.ppm",image);
    if(!image.alpha.empty())write_pgm(scratch/"alphaout.pgm",image);
    if(!image.rgb.empty()&&!image.alpha.empty())
        checked_process({"composite","-compose","CopyOpacity","alphaout.pgm","tmp.ppm",output.string()},scratch);
    else checked_process({"convert",image.rgb.empty()?"alphaout.pgm":"tmp.ppm",output.string()},scratch);
}
} // namespace ep
