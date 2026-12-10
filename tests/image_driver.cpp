// SPDX-License-Identifier: Apache-2.0
#include "etcpack.hpp"
#include <iostream>
int main(int argc,char**argv) {
 try {
  auto image=ep::load_image(argv[1],argv[2],std::string(argv[3])=="16",argc>5&&std::string(argv[5])=="gray");
  ep::fs::path out=argv[4];ep::fs::create_directories(out);
  ep::write_ppm(out/"loaded.ppm",image);ep::write_pgm(out/"loaded.pgm",image);
  ep::write_ppm(out/"atlas.ppm",ep::alpha_atlas(image));
  ep::write_ppm(out/"alpha.ppm",ep::alpha_as_rgb(image));
  ep::write_bytes(out/"padded.bin",ep::pad_plane(image.rgb,image.width,image.height,3,image.bits));
  ep::save_image(out/"saved.png",image,argv[2]);
  ep::save_image(out/"saved.pgm",image,argv[2]);
  std::cout<<image.width<<" "<<image.height<<" "<<image.bits<<"\n";
 } catch(const std::exception&e){std::cerr<<e.what()<<"\n";return 1;}
}
