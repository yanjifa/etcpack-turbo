// SPDX-License-Identifier: Apache-2.0
#include "etcpack.hpp"
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
using namespace ep;
static Bytes read(const fs::path& p) { std::ifstream f(p,std::ios::binary);if(!f)throw std::runtime_error("read failed");return Bytes(std::istreambuf_iterator<char>(f),{}); }
static void write(const fs::path& p,const Bytes& b) { std::ofstream f(p,std::ios::binary);f.write(reinterpret_cast<const char*>(b.data()),b.size()); }
static unsigned u32(const Bytes& b,size_t o) {return b.at(o)|(b.at(o+1)<<8)|(b.at(o+2)<<16)|(b.at(o+3)<<24);}
int main(int argc,char** argv) { try {
 std::string op=argv[1];
 if(op=="count")std::cout<<mipmap_count(std::stoi(argv[2]),std::stoi(argv[3]));
 else if(op=="pack") {std::vector<Level> levels;for(int i=5;i<argc;i++){auto v=parse_texture(read(argv[i]));levels.push_back(v.at(0));}write(argv[4],make_ktx(levels,argv[2],argv[3]));}
 else if(op=="unpack") {auto b=read(argv[2]);auto levels=parse_texture(b);fs::create_directories(argv[3]);for(size_t i=0;i<levels.size();i++)write(fs::path(argv[3])/(std::to_string(i)+".pkm"),levels[i].pkm);std::cout<<texture_codec(levels.at(0).pkm)<<" "<<texture_format(levels.at(0).pkm);}
 else if(op=="rawunpack") {auto images=parse_raw_alpha_ktx(read(argv[2]));fs::create_directories(argv[3]);for(size_t i=0;i<images.size();i++)write(fs::path(argv[3])/(std::to_string(i)+".alpha"),images[i].alpha);}
 else if(op=="sample"||op=="raw"||op=="rawmip"||op=="sampleraw") {auto b=read(argv[2]);Image im;im.width=u32(b,0);im.height=u32(b,4);im.bits=u32(b,8);size_t n=u32(b,12);im.rgb=Bytes(b.begin()+20,b.begin()+20+n);im.alpha=Bytes(b.begin()+20+n,b.end());if(op=="raw"||op=="rawmip") {std::vector<Image> images={im};if(op=="rawmip")for(int i=1;i<mipmap_count(im.width,im.height);i++)images.push_back(resample_raw_alpha(im,std::max(1,im.width>>i),std::max(1,im.height>>i)));write(argv[3],make_raw_alpha_ktx(images));}else {auto d=op=="sampleraw"?resample_raw_alpha(im,std::stoi(argv[3]),std::stoi(argv[4])):resample_image(im,std::stoi(argv[3]),std::stoi(argv[4]));Bytes out=d.rgb;out.insert(out.end(),d.alpha.begin(),d.alpha.end());write(argv[5],out);}}
 else throw std::runtime_error("unknown operation");
 return 0;
 }catch(const std::exception& e){std::cerr<<e.what()<<"\n";return 2;}}
