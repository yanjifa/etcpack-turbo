// SPDX-License-Identifier: Apache-2.0
#include "metal_backend.h"
#include "search_backend.h"
#include <cstdio>
#include <cstdlib>
#include <stdexcept>
#include <string>
#include <cstring>
void etcpack_metal_begin() {etcpack_gpu::requested();etcpack_gpu::batchSize();}
void etcpack_metal_report() {
    const char* selected=std::getenv("ETCPACK_BACKEND");
    const char* stats=std::getenv("ETCPACK_STATS");
    const char* backend = selected && (!std::strcmp(selected,"auto") || !std::strcmp(selected,"metal")) ? selected : "cpu";
    if((stats && std::strcmp(stats,"0")) || (selected && std::string(selected)=="metal"))
        std::fprintf(stderr,"[etcpack-metal] {\"backend\":\"%s\",\"device\":\"\",\"dispatches\":0,\"searches\":0,\"fallback_reason\":\"build has no Metal backend\"}\n",backend);
}
bool etcpack_metal_h_table(const unsigned char*,int,int,int,int,bool,unsigned int*) {return false;}
namespace etcpack_gpu {
bool available(bool){return false;}
bool devicePresent(){return false;}
void reportFailure(const char*) {}
void execute(const std::vector<Request>&,std::vector<Result>&) {throw std::runtime_error("this build has no Metal backend");}
}
