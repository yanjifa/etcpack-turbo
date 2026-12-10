// SPDX-License-Identifier: Apache-2.0
#include "search_backend.h"
#include "metal_backend.h"
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <vector>
#include <thread>
#include <atomic>
#include <algorithm>
#include <exception>
#include <future>
#include <mutex>
#include <stdexcept>
#include <utility>
#define DECLARE(name) unsigned name(unsigned char*,int,int,int,int,unsigned&,unsigned&,unsigned);unsigned name##_scalar_reference(unsigned char*,int,int,int,int,unsigned&,unsigned&,unsigned)
DECLARE(compressBlockTHUMB58HExhaustive);
DECLARE(compressBlockTHUMB58HExhaustivePerceptual);
DECLARE(compressBlockTHUMB59TExhaustive);
DECLARE(compressBlockTHUMB59TExhaustivePerceptual);
DECLARE(compressBlockDifferentialExhaustive);
DECLARE(compressBlockDifferentialExhaustivePerceptual);
DECLARE(compressBlockIndividualExhaustive);
DECLARE(compressBlockIndividualExhaustivePerceptual);
#define PLANAR(name) void name(unsigned char*,int,int,int,int,unsigned&,unsigned&,unsigned,unsigned,unsigned,unsigned);void name##_scalar_reference(unsigned char*,int,int,int,int,unsigned&,unsigned&,unsigned,unsigned,unsigned,unsigned)
PLANAR(compressBlockPlanar57Exhaustive);
PLANAR(compressBlockPlanar57ExhaustivePerceptual);
extern bool readCompressParams();
extern void setupAlphaTable();
void compressBlockPlanar57(unsigned char*,int,int,int,int,unsigned&,unsigned&);
void decompressBlockPlanar57errorPerComponent(unsigned,unsigned,unsigned char*,int,int,int,int,unsigned char*,unsigned&,unsigned&,unsigned&);
int etcpack_report_progress=0;
using Root=unsigned(*)(unsigned char*,int,int,int,int,unsigned&,unsigned&,unsigned);
struct Pair {Root gpu,scalar;const char* name;bool weighted;};
#define PAIR(name,w) {name,name##_scalar_reference,#name,w}
const Pair pairs[]={PAIR(compressBlockTHUMB58HExhaustive,false),PAIR(compressBlockTHUMB58HExhaustivePerceptual,true),PAIR(compressBlockTHUMB59TExhaustive,false),PAIR(compressBlockTHUMB59TExhaustivePerceptual,true),PAIR(compressBlockDifferentialExhaustive,false),PAIR(compressBlockDifferentialExhaustivePerceptual,true),PAIR(compressBlockIndividualExhaustive,false),PAIR(compressBlockIndividualExhaustivePerceptual,true)};
using Image=std::array<unsigned char,8*8*3>;
Image fixture(unsigned index,std::mt19937& rng) {
    Image pixels;
    for(unsigned i=0;i<pixels.size();++i)
        pixels[i]=index==0?0:index==1?255:index==2?127+(i&1):index==3?(i&1?255:0):index==4?17:index==5?((i/3)%4)*85:index==6?(i%3==0?255:0):index==7?rng()%17:rng()%256;
    return pixels;
}
// Scalar roots have independent stack state and the phase-1 TLS rand shim.
// Parallel references keep the million-comparison qualification practical.
template<class F> void parallel(unsigned n,F run) {
    std::atomic<unsigned> next{0};
    std::vector<std::thread> workers;
    std::exception_ptr error;std::mutex mutex;
    const unsigned threads=std::min(8u,std::max(1u,std::thread::hardware_concurrency()));
    for(unsigned t=0;t<threads;++t) workers.emplace_back([&] {
        try {for(;;) {unsigned i=next++;if(i>=n)break;run(i);}}
        catch(...) {std::lock_guard<std::mutex> lock(mutex);if(!error)error=std::current_exception();}
    });
    for(auto& worker:workers)worker.join();
    if(error)std::rethrow_exception(error);
}
struct PreparedBatch {
    unsigned begin;
    std::vector<etcpack_gpu::Context> contexts;
    std::vector<etcpack_gpu::Request> requests;
    std::vector<std::array<unsigned,4>> bounds;
    std::vector<unsigned> expectedError,hi,lo;
    PreparedBatch(unsigned first,unsigned count):begin(first),contexts(count),requests(count),
        bounds(count),expectedError(count),hi(count),lo(count) {}
};
// At most two chunks are alive: CPU scalar reference/preparation for the next
// chunk overlaps Metal execution and CPU replay for the current one. RNG is
// consumed beforehand on the main thread, so scheduling cannot change fixtures.
template<class Prepare,class Consume> bool pipelined(unsigned count,Prepare prepare,Consume consume) {
    constexpr unsigned chunk=1024;
    auto current=prepare(0,std::min(chunk,count));
    for(unsigned begin=0;begin<count;begin+=chunk) {
        const unsigned nextBegin=begin+chunk;
        std::future<PreparedBatch> next;
        if(nextBegin<count)
            next=std::async(std::launch::async,prepare,nextBegin,std::min(chunk,count-nextBegin));
        bool matches=false;
        std::exception_ptr error;
        try {matches=consume(current);}
        catch(...) {error=std::current_exception();}
        // Observe every preparation exception, including when GPU execution or
        // comparison failed. No worker or TLS scope outlives its owned batch.
        if(next.valid()) {
            auto prepared=next.get();
            if(error)std::rethrow_exception(error);
            if(!matches)return false;
            current=std::move(prepared);
        } else {
            if(error)std::rethrow_exception(error);
            if(!matches)return false;
        }
    }
    return true;
}
std::vector<Image> fixtures(unsigned count) {
    std::mt19937 rng(401);
    std::vector<Image> images;
    images.reserve(count);
    for(unsigned i=0;i<count;++i)images.push_back(fixture(i,rng));
    return images;
}
int main(int argc,char** argv) {
    setenv("ETCPACK_BACKEND","metal",1);etcpack_metal_begin();
    try {if(!etcpack_gpu::available(true)) {etcpack_metal_report();return 77;}}
    catch(const std::exception& error) {std::fprintf(stderr,"Metal device initialization failed: %s\n",error.what());return 1;}
    if(argc>1 && !std::strcmp(argv[1],"--probe")) return 0;
    unsigned count=argc>1?std::strtoul(argv[1],nullptr,10):32;
    const unsigned randomCount=count;
    count+=8;
    readCompressParams();setupAlphaTable();
    const auto started=std::chrono::steady_clock::now();
    unsigned long comparisons=0;
    for(const auto& pair:pairs) {
        auto images=fixtures(count);
        auto prepare=[&](unsigned begin,unsigned n) {
            PreparedBatch batch(begin,n);
            parallel(n,[&](unsigned j) {
                unsigned index=begin+j;
                unsigned maximum=pair.weighted?1040400000u:3121200u;
                unsigned bound=index%3==0?0:index%3==1?maximum/24:maximum;
                batch.bounds[j][0]=bound;
                unsigned a=0xfeedface,b=0x12345678;
                batch.expectedError[j]=pair.scalar(images[index].data(),8,8,2,3,a,b,bound);batch.hi[j]=a;batch.lo[j]=b;
                auto& context=batch.contexts[j];etcpack_gpu::Scope scope(context);
                try {pair.gpu(images[index].data(),8,8,2,3,a,b,bound);throw std::runtime_error("missing GPU suspension");}
                catch(const etcpack_gpu::Pending&) {batch.requests[j]=context.requests[context.waiting];}
            });
            return batch;
        };
        auto consume=[&](PreparedBatch& batch) {
            const unsigned n=batch.requests.size();
            std::vector<etcpack_gpu::Result> results;
            etcpack_gpu::execute(batch.requests,results);
            for(unsigned j=0;j<n;++j) {
                auto& context=batch.contexts[j];context.results[context.waiting]=results[j];context.ready[context.waiting]=true;
                unsigned a=0xfeedface,b=0x12345678;etcpack_gpu::Scope scope(context);
                unsigned error=pair.gpu(images[batch.begin+j].data(),8,8,2,3,a,b,batch.bounds[j][0]);
                if(error!=batch.expectedError[j]||a!=batch.hi[j]||b!=batch.lo[j]) {
                    std::fprintf(stderr,"%s index=%u bound=%u expected=%u %08x %08x actual=%u %08x %08x\n",pair.name,batch.begin+j,batch.bounds[j][0],batch.expectedError[j],batch.hi[j],batch.lo[j],error,a,b);return false;
                }
                ++comparisons;
            }
            std::fprintf(stderr,"GPU QA %s %u/%u\n",pair.name,batch.begin+n,count);std::fflush(stderr);
            return true;
        };
        if(!pipelined(count,prepare,consume))return 1;
    }
    for(bool weighted:{false,true}) {
        auto images=fixtures(count);
        auto gpu=weighted?compressBlockPlanar57ExhaustivePerceptual:compressBlockPlanar57Exhaustive;
        auto scalar=weighted?compressBlockPlanar57ExhaustivePerceptual_scalar_reference:compressBlockPlanar57Exhaustive_scalar_reference;
        auto prepare=[&](unsigned begin,unsigned n) {
            PreparedBatch batch(begin,n);
            parallel(n,[&](unsigned j) {
                const unsigned index=begin+j;
                unsigned a=0,b=0;Image decoded{};unsigned er,eg,eb;
                compressBlockPlanar57(images[index].data(),8,8,2,3,a,b);
                decompressBlockPlanar57errorPerComponent(a,b,decoded.data(),8,8,2,3,images[index].data(),er,eg,eb);
                if(weighted) {er*=299;eg*=587;eb*=114;}
                unsigned bound=er+eg+eb;batch.bounds[j]={bound,er,eg,eb};
                scalar(images[index].data(),8,8,2,3,a,b,bound,er,eg,eb);batch.hi[j]=a;batch.lo[j]=b;
                auto& context=batch.contexts[j];etcpack_gpu::Scope scope(context);
                try {gpu(images[index].data(),8,8,2,3,a,b,bound,er,eg,eb);throw std::runtime_error("missing planar suspension");}
                catch(const etcpack_gpu::Pending&) {batch.requests[j]=context.requests[context.waiting];}
            });
            return batch;
        };
        auto consume=[&](PreparedBatch& batch) {
            const unsigned n=batch.requests.size();
            std::vector<etcpack_gpu::Result> results;
            etcpack_gpu::execute(batch.requests,results);
            for(unsigned j=0;j<n;++j) {
                auto& c=batch.contexts[j];c.results[c.waiting]=results[j];c.ready[c.waiting]=true;
                unsigned a=0,b=0;etcpack_gpu::Scope scope(c);
                const auto& bs=batch.bounds[j];
                gpu(images[batch.begin+j].data(),8,8,2,3,a,b,bs[0],bs[1],bs[2],bs[3]);
                if(a!=batch.hi[j]||b!=batch.lo[j]) {std::fprintf(stderr,"planar weighted=%d index=%u expected=%08x %08x actual=%08x %08x\n",weighted,batch.begin+j,batch.hi[j],batch.lo[j],a,b);return false;}
                ++comparisons;
            }
            std::fprintf(stderr,"GPU QA planar%d %u/%u\n",weighted,batch.begin+n,count);std::fflush(stderr);
            return true;
        };
        if(!pipelined(count,prepare,consume))return 1;
    }
    // The vendor deliberately returns partial planar leaf errors when the
    // threshold is too tight. This counterexample must keep that behavior.
    {
        std::array<unsigned char,48> pixels{};
        for(unsigned p=4;p<16;++p)pixels[p*3]=255;
        auto r=etcpack_gpu::request(etcpack_gpu::planar,pixels.data(),4,0,0,false,100);
        r.args[0]=r.args[1]=r.args[2]=100;
        std::vector<etcpack_gpu::Result> results;
        etcpack_gpu::execute({r},results);
        if(results[0].v[0]!=109940 || results[0].v[1]!=(1*64+1)*64+63) {
            std::fprintf(stderr,"planar partial-score regression: %u index %u\n",results[0].v[0],results[0].v[1]);return 1;
        }
        ++comparisons;
    }
    etcpack_metal_report();
    std::printf("{\"random_blocks_per_routine\":%u,\"adversarial_blocks_per_routine\":8,\"routine_metric_comparisons\":%lu,\"seconds\":%.6f}\n",randomCount,comparisons,std::chrono::duration<double>(std::chrono::steady_clock::now()-started).count());
}
