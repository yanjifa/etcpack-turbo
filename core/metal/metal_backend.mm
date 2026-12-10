// SPDX-License-Identifier: Apache-2.0
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include <CommonCrypto/CommonDigest.h>
#include "metal_backend.h"
#include "search_backend.h"
#include "metal_kernel_source.h"
#include "process_budget.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

namespace {
using Clock=std::chrono::steady_clock;
struct Backend {
    std::mutex initialization;
    id<MTLDevice> device=nil;
    id<MTLCommandQueue> queue=nil;
    id<MTLLibrary> library=nil;
    id<MTLComputePipelineState> ht=nil,htTiles=nil,htReduce=nil,individual=nil,planar=nil;
    id<MTLComputePipelineState> scores=nil,prunedScores=nil,blue=nil,axis=nil,reduce=nil;
    bool attempted=false;
    std::string error;
    std::atomic<unsigned long> dispatches{0},searches{0},counts[5]{};
    std::atomic<unsigned long long> gpu_ns{0},command_ns{0},routine_ns[5]{};
    double initialization_seconds=0;
};
Backend state;
NSString* defaultArchiveName() {
    return [NSString stringWithFormat:@"etcpack-metal-%u-%s-v2.archive",unsigned(getuid()),ETCPACK_METAL_SOURCE_HASH];
}
NSString* persistentArchivePath() {
    NSString* home=nil;
    if(const char* value=std::getenv("HOME");value && *value) home=[NSString stringWithUTF8String:value];
    else home=NSHomeDirectory();
    if(!home.length) return nil;
    NSString* directory=[home stringByAppendingPathComponent:@"Library/Caches/etcpack-turbo"];
    struct stat info{};
    if(lstat(directory.fileSystemRepresentation,&info)) {
        if(errno!=ENOENT || ![[NSFileManager defaultManager] createDirectoryAtPath:directory
            withIntermediateDirectories:YES attributes:@{NSFilePosixPermissions:@0700} error:nil] ||
            lstat(directory.fileSystemRepresentation,&info)) return nil;
    }
    if(!S_ISDIR(info.st_mode) || info.st_uid!=getuid()) return nil;
    if((info.st_mode&0777)!=0700 && chmod(directory.fileSystemRepresentation,0700)) return nil;
    if(access(directory.fileSystemRepresentation,W_OK|X_OK)) return nil;
    return [directory stringByAppendingPathComponent:defaultArchiveName()];
}
NSString* temporaryArchivePath() {
    const char* value=std::getenv("TMPDIR");
    if(!value || !*value) return nil;
    NSString* directory=[NSString stringWithUTF8String:value];
    return directory.length ? [directory stringByAppendingPathComponent:defaultArchiveName()] : nil;
}
// A loaded Metal archive can retain references to its backing file. Atomic
// replacement alone does not protect those references during serialization.
// Keep one stable lock inode across the ENTIRE load/populate/save lifetime.
// A busy/broken cache is optional: compile without any binary archive instead.
class ArchiveCache {
    int descriptor=-1;
    NSString* path=nil;
    NSString* temporary=nil;
    NSString* signature(NSString* file) {
        struct stat info{};
        if(lstat(file.fileSystemRepresentation,&info) || !S_ISREG(info.st_mode) ||
           info.st_size<=0 || info.st_size>64*1024*1024) return nil;
        NSData* data=[NSData dataWithContentsOfFile:file];
        if(!data || data.length!=static_cast<NSUInteger>(info.st_size)) return nil;
        unsigned char digest[CC_SHA256_DIGEST_LENGTH];
        CC_SHA256(data.bytes,static_cast<CC_LONG>(data.length),digest);
        char hex[2*CC_SHA256_DIGEST_LENGTH+1];
        for(unsigned i=0;i<CC_SHA256_DIGEST_LENGTH;++i) std::snprintf(hex+2*i,3,"%02x",digest[i]);
        return [NSString stringWithFormat:@"ETCPACK-METAL-ARCHIVE-2\n%s\n%@\n%llu\n%s\n",
            ETCPACK_METAL_SOURCE_HASH,NSProcessInfo.processInfo.operatingSystemVersionString,
            static_cast<unsigned long long>(state.device.registryID),hex];
    }
    // False means an unusable location may fall back elsewhere. A busy lock
    // returns true: do not bypass that lock through a second archive location.
    bool acquire(NSString* selected) {
        if(!selected.length) return false;
        // Canonicalize the parent so relative/symlinked directory aliases use
        // the same lock. Never unlink or rename the lock file itself.
        NSString* absolute=selected.stringByStandardizingPath;
        path=[absolute.stringByDeletingLastPathComponent.stringByResolvingSymlinksInPath
            stringByAppendingPathComponent:absolute.lastPathComponent];
        NSString* lockPath=[path stringByAppendingString:@".lock"];
        descriptor=open(lockPath.fileSystemRepresentation,O_CREAT|O_RDWR|O_CLOEXEC|O_NOFOLLOW,0600);
        if(descriptor<0) return false;
        struct stat info{};
        if(fstat(descriptor,&info) || !S_ISREG(info.st_mode) || info.st_uid!=getuid()) {
            close(descriptor);descriptor=-1;return false;
        }
        const auto deadline=Clock::now()+std::chrono::milliseconds(250);
        for(;;) {
            if(!flock(descriptor,LOCK_EX|LOCK_NB)) return true;
            if(errno!=EWOULDBLOCK && errno!=EAGAIN && errno!=EINTR) {
                close(descriptor);descriptor=-1;return false;
            }
            if(Clock::now()>=deadline) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        close(descriptor);descriptor=-1;
        return true;
    }
public:
    explicit ArchiveCache(NSString* selected,NSString* fallback=nil) {
        if(!acquire(selected)) acquire(fallback);
    }
    ~ArchiveCache() {
        if(temporary) unlink(temporary.fileSystemRepresentation);
        if(descriptor>=0) close(descriptor);
    }
    bool locked() const {return descriptor>=0;}
    NSURL* loadURL() {
        if(!locked()) return nil;
        NSString* expected=signature(path);
        NSString* recorded=[NSString stringWithContentsOfFile:[path stringByAppendingString:@".identity"]
            encoding:NSUTF8StringEncoding error:nil];
        // Legacy, truncated, corrupt and foreign OS/device/source archives
        // never reach the driver's binary parser. They are disposable caches.
        return expected && [expected isEqualToString:recorded] ? [NSURL fileURLWithPath:path] : nil;
    }
    void save(id<MTLBinaryArchive> archive) {
        if(!locked() || !archive) return;
        std::string pattern=std::string(path.fileSystemRepresentation)+".XXXXXX";
        const int fd=mkstemp(pattern.data());
        if(fd<0) return;
        close(fd);temporary=[NSString stringWithUTF8String:pattern.c_str()];
        if([archive serializeToURL:[NSURL fileURLWithPath:temporary] error:nil]) {
            NSString* record=signature(temporary);
            if(record && !rename(temporary.fileSystemRepresentation,path.fileSystemRepresentation)) {
                // Both files are read under our lock. A crash between these
                // publications leaves a mismatched signature and a cache miss.
                [record writeToFile:[path stringByAppendingString:@".identity"]
                    atomically:YES encoding:NSUTF8StringEncoding error:nil];
            }
        }
    }
};
std::runtime_error failure(const char* what,NSError* error=nil) {
    return std::runtime_error(std::string(what)+(error?": "+std::string(error.localizedDescription.UTF8String):""));
}
id<MTLComputePipelineState> pipeline(NSString* name,id<MTLBinaryArchive> __strong& archive,bool& dirty) {
    NSError* error=nil;
    id<MTLFunction> f=[state.library newFunctionWithName:name];
    if(!f) throw failure("Metal search function unavailable");
    MTLComputePipelineDescriptor* desc=[MTLComputePipelineDescriptor new];
    desc.computeFunction=f;
    // A validated warm archive is read-only. Ask Metal to report a miss rather
    // than silently compile; only a miss permits population and publication.
    if(archive && !dirty) {
        desc.binaryArchives=@[archive];
        @try {
            id<MTLComputePipelineState> hit=[state.device newComputePipelineStateWithDescriptor:desc
                options:MTLPipelineOptionFailOnBinaryArchiveMiss reflection:nil error:&error];
            if(hit) return hit;
        } @catch(NSException*) {/* Retry through ordinary compilation below. */}
        desc.binaryArchives=@[];
    }
    // Do not add an archive to a descriptor that is being added to that same
    // archive. Any cache error disables it, while normal compilation remains.
    if(archive) {
        @try {
            if([archive addComputePipelineFunctionsWithDescriptor:desc error:nil]) {dirty=true;desc.binaryArchives=@[archive];}
            else archive=nil;
        } @catch(NSException*) {archive=nil;}
    }
    id<MTLComputePipelineState> p=nil;
    @try {
        p=[state.device newComputePipelineStateWithDescriptor:desc options:MTLPipelineOptionNone reflection:nil error:&error];
    } @catch(NSException*) {
        if(!archive) throw failure("could not create Metal search pipeline");
    }
    if(!p && archive) {
        archive=nil;desc.binaryArchives=@[];
        p=[state.device newComputePipelineStateWithDescriptor:desc options:MTLPipelineOptionNone reflection:nil error:&error];
    }
    if(!p) throw failure("could not create Metal search pipeline",error);
    return p;
}
void initialize() {
    std::lock_guard<std::mutex> lock(state.initialization);
    if(state.attempted) {
        if(!state.error.empty()) throw std::runtime_error(state.error);
        return;
    }
    state.attempted=true;
    const auto start=Clock::now();
    @autoreleasepool {
        try {
            state.device=MTLCreateSystemDefaultDevice();
            if(!state.device) throw failure("no usable Metal device is available");
            state.queue=[state.device newCommandQueue];
            if(!state.queue) throw failure("could not create Metal command queue");
            NSError* error=nil;
#ifdef ETCPACK_EMBEDDED_METALLIB
            dispatch_data_t bytes=dispatch_data_create(etcpack_metallib,sizeof(etcpack_metallib),nil,DISPATCH_DATA_DESTRUCTOR_DEFAULT);
            state.library=[state.device newLibraryWithData:bytes error:&error];
#else
            MTLCompileOptions* options=[MTLCompileOptions new];
            options.fastMathEnabled=NO;
            options.languageVersion=MTLLanguageVersion2_4;
            state.library=[state.device newLibraryWithSource:[NSString stringWithUTF8String:etcpack_metal_kernel_source] options:options error:&error];
#endif
            if(!state.library) throw failure("could not load integer Metal search library",error);
            // Binary archives avoid repeated hardware pipeline compilation when
            // the SDK's optional offline Metal toolchain is not installed.
            // Isolate the new locking protocol from older binaries that do
            // not honor it, even when their shader source hash is identical.
            NSString* path=nil;
            NSString* fallback=nil;
            if(const char* p=std::getenv("ETCPACK_METAL_ARCHIVE")) path=[NSString stringWithUTF8String:p];
            else {path=persistentArchivePath();fallback=temporaryArchivePath();}
            ArchiveCache cache(path,fallback);
            // Drain autoreleased descriptors/NSArray archive holders before
            // releasing the process lock, including on the warm path.
            @autoreleasepool {
                id<MTLBinaryArchive> archive=nil;
                bool dirty=false;
                @try {
                    if(cache.locked()) {
                        MTLBinaryArchiveDescriptor* ad=[MTLBinaryArchiveDescriptor new];
                        ad.url=cache.loadURL();
                        archive=[state.device newBinaryArchiveWithDescriptor:ad error:nil];
                        if(!archive && ad.url) {ad.url=nil;archive=[state.device newBinaryArchiveWithDescriptor:ad error:nil];}
                        dirty=archive && !ad.url;
                    }
                } @catch(NSException*) {archive=nil;}
                state.ht=pipeline(@"ht_search",archive,dirty);
                state.htTiles=pipeline(@"ht_tiles_search",archive,dirty);
                state.htReduce=pipeline(@"ht_tiles_reduce",archive,dirty);
                state.individual=pipeline(@"individual_search",archive,dirty);
                state.planar=pipeline(@"planar_search",archive,dirty);
                state.scores=pipeline(@"differential_scores",archive,dirty);
                state.prunedScores=pipeline(@"differential_scores_pruned",archive,dirty);
                state.blue=pipeline(@"differential_window_blue",archive,dirty);
                state.axis=pipeline(@"differential_window_axis",archive,dirty);
                state.reduce=pipeline(@"differential_reduce",archive,dirty);
                @try {if(dirty)cache.save(archive);} @catch(NSException*) {/* Saving is never required for encoding. */}
            }
        } catch(const std::exception& e) {state.error=e.what();throw;}
    }
    state.initialization_seconds=std::chrono::duration<double>(Clock::now()-start).count();
}
std::string jsonString(const char* p) {
    std::string out="\"";
    for(unsigned char c:std::string(p?p:"")) {if(c=='"'||c=='\\')out+='\\';if(c>=32)out+=char(c);}
    return out+'"';
}
struct Flight {
    id<MTLBuffer> input,output,scores,a,b;
    id<MTLCommandBuffer> command;
    std::size_t begin,count;
    unsigned kind;
    Clock::time_point start;
};
void finish(Flight& f,std::vector<etcpack_gpu::Result>& output) {
    [f.command waitUntilCompleted];
    if(f.command.status!=MTLCommandBufferStatusCompleted) throw failure("Metal exhaustive command failed",f.command.error);
    std::memcpy(output.data()+f.begin,f.output.contents,f.count*sizeof(etcpack_gpu::Result));
    state.command_ns.fetch_add(std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now()-f.start).count());
    if(f.command.GPUEndTime>=f.command.GPUStartTime) {
        const auto ns=(f.command.GPUEndTime-f.command.GPUStartTime)*1e9;
        state.gpu_ns.fetch_add(ns);state.routine_ns[f.kind].fetch_add(ns);
    }
}
}
void etcpack_metal_begin() {
    etcpack_gpu::requested();etcpack_gpu::batchSize();
    state.dispatches=0;state.searches=0;state.gpu_ns=0;state.command_ns=0;
    for(auto& count:state.counts) count=0;
    for(auto& time:state.routine_ns) time=0;
}
void etcpack_metal_report() {
    const char* stats=std::getenv("ETCPACK_STATS");
    const bool statsEnabled=stats && std::strcmp(stats,"0");
    if(!statsEnabled && etcpack_gpu::automatic()) return;
    const char* selected=std::getenv("ETCPACK_BACKEND");
    const bool explicitMetal=selected && !std::strcmp(selected,"metal");
    if(!explicitMetal && !statsEnabled) return;
    const auto device=jsonString(state.device?state.device.name.UTF8String:"");
    const auto error=jsonString(state.error.c_str());
    std::fprintf(stderr,"[etcpack-metal] {\"backend\":\"%s\",\"device\":%s,\"dispatches\":%lu,\"searches\":%lu,\"blocks\":%lu,\"cache_hits\":0,\"routines\":[%lu,%lu,%lu,%lu,%lu],\"gpu_seconds\":%.9f,\"routine_gpu_seconds\":[%.9f,%.9f,%.9f,%.9f,%.9f],\"command_wall_seconds\":%.9f,\"initialization_seconds\":%.9f,\"fallback_reason\":%s}\n",
        etcpack_gpu::automatic()?"auto":explicitMetal?"metal":"cpu",device.c_str(),state.dispatches.load(),state.searches.load(),state.searches.load(),
        state.counts[0].load(),state.counts[1].load(),state.counts[2].load(),state.counts[3].load(),state.counts[4].load(),
        state.gpu_ns.load()/1e9,state.routine_ns[0].load()/1e9,state.routine_ns[1].load()/1e9,state.routine_ns[2].load()/1e9,state.routine_ns[3].load()/1e9,state.routine_ns[4].load()/1e9,state.command_ns.load()/1e9,state.initialization_seconds,error.c_str());
}
// Kept only as an ABI for historical table QA; production never calls it.
bool etcpack_metal_h_table(const unsigned char*,int,int,int,int,bool,unsigned int*) {return false;}
namespace etcpack_gpu {
void reportFailure(const char* reason) {
    std::lock_guard<std::mutex> lock(state.initialization);
    state.error=reason;
}
bool devicePresent() {
    if(const char* disable=std::getenv("ETCPACK_DISABLE_GPU")) if(std::strcmp(disable,"0"))return false;
    @autoreleasepool {return MTLCreateSystemDefaultDevice()!=nil;}
}
bool available(bool strict) {
    if(const char* disable=std::getenv("ETCPACK_DISABLE_GPU")) if(std::strcmp(disable,"0")){reportFailure("disabled by ETCPACK_DISABLE_GPU");return false;}
    try {initialize();return true;} catch(...) {if(strict && state.device)throw;return false;}
}
void execute(const std::vector<Request>& requests,std::vector<Result>& output) {
    initialize();
    // Qualification-only fault injection exercises recovery after completed
    // GPU work; the default path has no injected failures.
    if(const char* inject=std::getenv("ETCPACK_TEST_GPU_FAIL_AFTER")) {
        char* end=nullptr;auto after=std::strtoul(inject,&end,10);
        if(*inject && !*end && state.dispatches.load()>=after)
            throw failure("injected Metal search failure");
    }
    output.resize(requests.size());
    if(requests.empty()) return;
    const unsigned kind=requests[0].kind;
    for(const auto& r:requests) if(r.kind!=kind)throw std::logic_error("mixed Metal search batch");
    @autoreleasepool {
        std::deque<Flight> flights;
        // Differential's 1.5 MiB/block workspace remains bounded to 48 MiB
        // per command. Other routines keep all tables in threadgroup memory.
        const std::size_t limit=kind==differential?32:batchSize();
        try {
            for(std::size_t begin=0;begin<requests.size();begin+=limit) {
                const auto count=std::min(limit,requests.size()-begin);
                Flight f;f.begin=begin;f.count=count;f.kind=kind;
                f.input=[state.device newBufferWithLength:count*sizeof(Request) options:MTLResourceStorageModeShared];
                f.output=[state.device newBufferWithLength:count*sizeof(Result) options:MTLResourceStorageModeShared];
                if(!f.input||!f.output)throw failure("could not allocate shared search buffers");
                std::memcpy(f.input.contents,requests.data()+begin,count*sizeof(Request));
                f.command=[state.queue commandBuffer];
                id<MTLComputeCommandEncoder> e=[f.command computeCommandEncoder];
                if(!f.command||!e)throw failure("could not create search command");
                if(kind==differential) {
                    const auto bytes=count*32768*16;
                    f.scores=[state.device newBufferWithLength:bytes options:MTLResourceStorageModePrivate];
                    f.a=[state.device newBufferWithLength:bytes options:MTLResourceStorageModePrivate];
                    f.b=[state.device newBufferWithLength:bytes options:MTLResourceStorageModePrivate];
                    if(!f.scores||!f.a||!f.b)throw failure("could not allocate differential workspace");
                    const char* pruning=std::getenv("ETCPACK_GPU_DIFF_PRUNE");
                    [e setComputePipelineState:(!pruning || std::strcmp(pruning,"0"))?state.prunedScores:state.scores];[e setBuffer:f.input offset:0 atIndex:0];[e setBuffer:f.scores offset:0 atIndex:1];
                    [e dispatchThreads:MTLSizeMake(32768,count,1) threadsPerThreadgroup:MTLSizeMake(256,1,1)];
                    [e memoryBarrierWithScope:MTLBarrierScopeBuffers];
                    [e setComputePipelineState:state.blue];[e setBuffer:f.scores offset:0 atIndex:0];[e setBuffer:f.a offset:0 atIndex:1];
                    [e dispatchThreads:MTLSizeMake(32768,count,1) threadsPerThreadgroup:MTLSizeMake(256,1,1)];
                    [e memoryBarrierWithScope:MTLBarrierScopeBuffers];
                    [e setComputePipelineState:state.axis];[e setBuffer:f.a offset:0 atIndex:0];[e setBuffer:f.b offset:0 atIndex:1];
                    unsigned shift=5;[e setBytes:&shift length:4 atIndex:2];
                    [e dispatchThreads:MTLSizeMake(32768,count,1) threadsPerThreadgroup:MTLSizeMake(256,1,1)];
                    [e memoryBarrierWithScope:MTLBarrierScopeBuffers];
                    [e setBuffer:f.b offset:0 atIndex:0];[e setBuffer:f.a offset:0 atIndex:1];shift=10;[e setBytes:&shift length:4 atIndex:2];
                    [e dispatchThreads:MTLSizeMake(32768,count,1) threadsPerThreadgroup:MTLSizeMake(256,1,1)];
                    [e memoryBarrierWithScope:MTLBarrierScopeBuffers];
                    [e setComputePipelineState:state.reduce];[e setBuffer:f.input offset:0 atIndex:0];[e setBuffer:f.scores offset:0 atIndex:1];[e setBuffer:f.a offset:0 atIndex:2];[e setBuffer:f.output offset:0 atIndex:3];
                    [e dispatchThreadgroups:MTLSizeMake(count,1,1) threadsPerThreadgroup:MTLSizeMake(256,1,1)];
                } else if((kind==h || kind==t) && (!std::getenv("ETCPACK_GPU_TILES") || std::strcmp(std::getenv("ETCPACK_GPU_TILES"),"0"))) {
                    f.a=[state.device newBufferWithLength:count*4 options:MTLResourceStorageModeShared];
                    f.b=[state.device newBufferWithLength:count*256*8 options:MTLResourceStorageModePrivate];
                    if(!f.a || !f.b) throw failure("could not allocate H/T reduction workspace");
                    auto* bounds=static_cast<unsigned*>(f.a.contents);
                    for(std::size_t i=0;i<count;++i) bounds[i]=requests[begin+i].threshold;
                    [e setComputePipelineState:state.htTiles];[e setBuffer:f.input offset:0 atIndex:0];
                    [e setBuffer:f.a offset:0 atIndex:1];[e setBuffer:f.b offset:0 atIndex:2];
                    [e dispatchThreadgroups:MTLSizeMake(256,count,1) threadsPerThreadgroup:MTLSizeMake(256,1,1)];
                    [e memoryBarrierWithScope:MTLBarrierScopeBuffers];
                    [e setComputePipelineState:state.htReduce];[e setBuffer:f.b offset:0 atIndex:1];[e setBuffer:f.output offset:0 atIndex:2];
                    [e dispatchThreadgroups:MTLSizeMake(count,1,1) threadsPerThreadgroup:MTLSizeMake(256,1,1)];
                } else {
                    id<MTLComputePipelineState> p=kind==individual?state.individual:kind==planar?state.planar:state.ht;
                    [e setComputePipelineState:p];[e setBuffer:f.input offset:0 atIndex:0];[e setBuffer:f.output offset:0 atIndex:1];
                    [e dispatchThreadgroups:MTLSizeMake(count,1,1) threadsPerThreadgroup:MTLSizeMake(kind==individual?128:256,1,1)];
                }
                [e endEncoding];f.start=Clock::now();[f.command commit];
                ++state.dispatches;state.searches+=count;state.counts[kind]+=count;
                flights.push_back(std::move(f));
                if(flights.size()==3) {finish(flights.front(),output);flights.pop_front();}
            }
            while(!flights.empty()) {finish(flights.front(),output);flights.pop_front();}
        } catch(...) {
            // No buffer referenced by submitted work is released before GPU
            // completion, including allocation/submission failures mid-batch.
            for(auto& f:flights) [f.command waitUntilCompleted];
            throw;
        }
    }
}
}
