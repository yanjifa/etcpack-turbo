// SPDX-License-Identifier: Apache-2.0
#ifndef ETCPACK_SEARCH_COMMON
#define ETCPACK_SEARCH_COMMON
#include <metal_stdlib>
using namespace metal;
struct Request {uint pixels[16];uint kind,weighted,threshold,args[21];};
struct Result {uint v[24];};
constant uint weights[3]={299,587,114};
constant int distances[8]={3,6,11,16,23,32,41,64};
constant int modifiers[32]={-8,-2,2,8,-17,-5,5,17,-29,-9,9,29,-42,-13,13,42,-60,-18,18,60,-80,-24,24,80,-106,-33,33,106,-183,-47,47,183};
inline uint square(int a) {return uint(a*a);}
inline int channel(uint p,uint c) {return int((p>>(8*c))&255);}
inline uint maximum(uint weighted) {return weighted?1040400000u:3121200u;}
inline bool less_pair(uint error,uint index,uint best,uint bestIndex) {
    return error<best || (error==best && index<bestIndex);
}
#endif
