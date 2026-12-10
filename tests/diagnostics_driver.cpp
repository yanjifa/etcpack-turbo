// SPDX-License-Identifier: Apache-2.0
#include "diagnostics.hpp"
#include <iostream>
int main(int argc,char**argv) {
    ep::Options o;o.input=argv[2];o.output="out";o.format=argv[3];o.codec=argv[4];o.speed=argv[5];o.metric=argv[6];o.alpha_mode=argv[7];o.verbose=true;
    ep::Image image;image.width=std::stoi(argv[8]);image.height=std::stoi(argv[9]);image.bits=std::stoi(argv[10]);
    image.rgb.resize(image.width*image.height*3*(image.bits/8));image.alpha.resize(image.width*image.height*(image.bits/8));
    int source=std::stoi(argv[11]),alpha=std::stoi(argv[12]);
    std::string op=argv[1];
    if(op=="encode")ep::print_encode_description(o,image,source,alpha);
    if(op=="saved")ep::print_encode_saved(o,image,"out/sample.pkm");
    if(op=="prepare")ep::print_encode_preparation(o,image,source,alpha);
    if(op=="decode")ep::print_decode_description(o,image);
    if(op=="decode_saved")ep::print_decode_saved(o,image,"out/sample.png",123);
    if(op=="psnr"){o.output="b.ppm";ep::print_psnr_description(o);}
}
