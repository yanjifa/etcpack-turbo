// SPDX-License-Identifier: Apache-2.0
#include "diagnostics.hpp"

#include <algorithm>
#include <cctype>
#include <iostream>
#include <fstream>
#include <sstream>

namespace ep {
namespace {
std::string upper(std::string text) {
    std::transform(text.begin(),text.end(),text.begin(),[](unsigned char c){return std::toupper(c);});
    return text;
}
bool ppm_source(const fs::path& source) {
    auto extension=source.extension().string();return extension==".ppm"||extension==".PPM";
}
void conversion(const fs::path& source,bool copy_ppm=false) {
    if(ppm_source(source)) {
        if(copy_ppm)std::cout<<"Copying source file to tmp.ppm\n";
    } else std::cout<<"Converting source file from "<<source.string()<<" to .ppm\n";
}
void precision(int source,int target) {
    if(source!=target)std::cout<<"converting "<<source<<" bit input to "<<target<<" bits\n";
}
void alpha_read(int source,int target) {
    std::cout<<"read "<<source<<"-bit alpha channel";
    if(source!=target)std::cout<<", converting to "<<target<<"-bit!\n";
}
int expanded(int value){return (value+3)/4*4;}
}
int diagnostic_pnm_bits(const fs::path& path,int fallback) {
    try {
        std::ifstream stream(path,std::ios::binary);
        auto next=[&]() {
            std::string token;
            while(stream>>token) {
                if(!token.empty()&&token[0]=='#'){std::getline(stream,token);continue;}
                return token;
            }
            return std::string();
        };
        auto magic=next();if(magic!="P5"&&magic!="P6")return fallback;
        next();next();auto maximum=next();
        return maximum=="65535"?16:maximum=="255"?8:fallback;
    } catch(...) {return fallback;}
}
void print_format_selection(const Options& options,bool decoding) {
    if(options.verbose&&options.ktx)std::cout<<(decoding?"Decompressing ktx\n":"Compressing to ktx\n");
}
void print_encode_preparation(const Options& options,const Image& source,int source_bits,int alpha_bits) {
    if(!options.verbose||options.alpha_mode.empty())return;
    if(ppm_source(options.input)&&options.alpha_mode!="-aa") {
        precision(source_bits,8);
        std::cout<<"Successfully read "<<options.input.string()<<" file. Active pixels: "<<source.width<<"x"<<source.height<<".\n";
    } else {conversion(options.input,true);precision(source_bits,8);}
    std::cout<<"Successfully extracted alpha channel from input image file "<<options.input.string()<<".\n";
    if(options.alpha_mode!="-ar")alpha_read(alpha_bits,8);
}
void print_encode_expansion(const Options& options,const Image& image) {
    if(!options.verbose)return;
    if(image.width%4)std::cout<<"Width = "<<image.width<<" is not divisible by four...  expanding image in x-dir... OK.\n";
    if(image.height%4)std::cout<<"Height = "<<image.height<<" is not divisible by four...  expanding image in y-dir... OK.\n";
    if(image.width%4||image.height%4)std::cout<<"Active pixels: "<<image.width<<"x"<<image.height<<". Expanded image: "<<expanded(image.width)<<"x"<<expanded(image.height)<<"\n";
}
void print_encode_description(const Options& options,const Image& image,int source_bits,int alpha_bits,bool announce_compression) {
    if(!options.verbose)return;
    bool etc1=options.codec=="etc"||options.codec=="etc1";
    std::cout<<"\n"<<(etc1?"ETC":"ETC2")<<" codec, ";
    if(etc1) {
        if(options.alpha_mode=="-aa")std::cout<<"create atlas, ";
        else if(options.alpha_mode=="-as")std::cout<<"create separate compressed image, ";
        else if(options.alpha_mode=="-ar")std::cout<<"create separate uncompressed image, ";
        else std::cout<<"discard alpha channel, ";
    }
    std::string format=options.format;
    if(format=="RGBA8")format="RGBA";
    if(format=="RGBA1")format="RGB + punch-through alpha";
    if(format=="R_signed")format="R";
    if(format=="RG_signed")format="RG";
    std::cout<<"using "<<upper(options.speed)<<" compression mode and "<<upper(options.metric)<<" error metric, in "<<format<<" format\n";
    if(options.alpha_mode.empty()||options.alpha_mode=="-ar") {
        conversion(options.input);
        precision(source_bits,(format=="RG"?16:8));
    }
    print_encode_expansion(options,image);
    if(format=="RGBA"||format=="RGB + punch-through alpha") {
        std::cout<<"reading alpha channel....\nSuccessfully extracted alpha channel from input image file "<<options.input.string()<<".\n";
        alpha_read(alpha_bits,8);std::cout<<" ok!\n";
    } else if(format=="R") {
        alpha_read(alpha_bits,16);
        std::cout<<"read alpha ok, size is "<<image.width<<","<<image.height<<" ("<<expanded(image.width)<<","<<expanded(image.height)<<")";
    }
    if(announce_compression)std::cout<<"Compressing...\n";
}
void print_mipmap_description(const Options& options,int level) {
    if(options.verbose&&options.mipmaps)std::cout<<"\nCreating mipmap level "<<level<<".\n";
}
void print_encode_saved(const Options& options,const Image& image,const fs::path& destination) {
    if(!options.verbose)return;
    std::cout<<"Saved file <"<<destination.string()<<">.\n";
    if(options.ktx&&options.mipmaps)return;
    std::cout<<"Width = "<<expanded(image.width)<<", Height = "<<expanded(image.height)<<"\nActive pixel area: top left "<<image.width<<" x "<<image.height<<" area.\n";
}
void print_decode_description(const Options& options,const Image& image) {
    if(!options.verbose)return;
    std::cout<<"Decompressing .pkm/.ktx file ...\nWidth = "<<expanded(image.width)<<", Height = "<<expanded(image.height)<<"\nactive pixel area: top left "<<image.width<<" x "<<image.height<<" area.\n";
}
void print_decode_saved(const Options& options,const Image& image,const fs::path& destination,long long milliseconds,bool include_timing) {
    if(!options.verbose)return;
    auto extension=upper(destination.extension().string());
    if(!image.rgb.empty()&&image.bits==8)std::cout<<"Saved file tmp.ppm \n\n";
    if(extension==".PPM"&&!image.rgb.empty())std::cout<<"Renaming destination file to "<<destination.string()<<"\n";
    else if(extension!=".PGM") {
        if(!image.rgb.empty()&&!image.alpha.empty())std::cout<<"Converting destination file from .ppm/.pgm to "<<destination.string()<<" with alpha\n";
        else std::cout<<"Converting destination file from "<<(image.rgb.empty()?".pgm":".ppm")<<" to "<<destination.string()<<"\n";
    }
    std::cout<<"Saved file <"<<destination.string()<<">.\n";
    if(include_timing)print_decode_timing(options,milliseconds);
}
void print_decode_timing(const Options& options,long long milliseconds) {
    if(options.verbose)std::cout<<"It took "<<milliseconds<<" milliseconds to uncompress.\n";
}
void print_raw_alpha_read(const Options& options,int source_bits) {
    if(options.verbose)alpha_read(source_bits,8);
}
void print_psnr_description(const Options& options) {
    if(!options.verbose)return;
    conversion(options.input,true);conversion(options.output,true);
}
void print_psnr_identical_description(const Options& options) {
    if(options.verbose)std::cout<<"********************************************************************\nThere is no difference at all between image files --- infinite PSNR.\n********************************************************************\n";
}
void print_raw_alpha_saved(const Options& options,const fs::path& destination) {
    if(options.verbose)std::cout<<"Successfully copied alphaRaw.pgm to "<<destination.string()<<"\n";
}
} // namespace ep
