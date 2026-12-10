// SPDX-License-Identifier: Apache-2.0
#include "search_backend.h"
#include <cstdlib>
#include <cstring>
#include <stdexcept>
namespace etcpack_gpu {
namespace { thread_local Context* current=nullptr; }
Scope::Scope(Context& context):previous_(current) {current=&context;}
Scope::~Scope() {current=previous_;}
bool active() {return current!=nullptr;}
Request request(Kind kind,const unsigned char* image,int width,int x,int y,bool weighted,unsigned threshold) {
    Request r;
    r.kind=kind;r.weighted=weighted;r.threshold=threshold;
    for(int yy=0;yy<4;++yy) for(int xx=0;xx<4;++xx) {
        const auto* p=image+((y+yy)*width+x+xx)*3;
        r.pixels[yy*4+xx]=unsigned(p[0])|(unsigned(p[1])<<8)|(unsigned(p[2])<<16);
    }
    return r;
}
Result query(const Request& r) {
    if(!current || r.kind>planar) throw std::logic_error("GPU search outside a block context");
    const unsigned k=r.kind;
    if(current->ready[k]) {
        if(std::memcmp(&current->requests[k],&r,sizeof r))
            throw std::logic_error("GPU replay changed a CPU first guess or threshold");
        return current->results[k];
    }
    current->requests[k]=r;current->waiting=k;
    throw Pending{};
}
bool automatic() {
    const char* b=std::getenv("ETCPACK_BACKEND");
    return b && std::strcmp(b,"auto")==0;
}
bool requested() {
    const char* b=std::getenv("ETCPACK_BACKEND");
    if(b && *b && std::strcmp(b,"auto") && std::strcmp(b,"cpu") && std::strcmp(b,"metal"))
        throw std::runtime_error("ETCPACK_BACKEND must be auto, cpu or metal");
    return b && (std::strcmp(b,"auto")==0 || std::strcmp(b,"metal")==0);
}
std::size_t batchSize() {
    const char* v=std::getenv("ETCPACK_GPU_BATCH");
    if(!v) return 1024;
    char* end=nullptr;const auto n=std::strtoul(v,&end,10);
    if(!*v || *end || *v=='-' || n<1 || n>16384)
        throw std::runtime_error("ETCPACK_GPU_BATCH must be in [1,16384]");
    return n;
}
}
