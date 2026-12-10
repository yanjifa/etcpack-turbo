// SPDX-License-Identifier: Apache-2.0
#include "process_budget.h"
#include "result_cache.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>
#include <sys/wait.h>
#include <signal.h>
#include <unistd.h>

namespace fs = std::filesystem;
using namespace etcpack_cpu;
void require(bool value,const char* message) { if(!value) throw std::runtime_error(message); }
std::vector<fs::path> records(const fs::path& root) {
    std::vector<fs::path> found;
    for(const auto& e:fs::recursive_directory_iterator(root))
        if(e.is_regular_file() && e.path().extension()==".block")found.push_back(e.path());
    return found;
}
void cacheTests(const fs::path& scratch) {
    unsetenv("ETCPACK_CACHE_DIR");
    const EncoderConfiguration config{1,3,0,0,false,true};
    BlockJob a{BlockKind::rgb},b{BlockKind::rgb};
    for(unsigned i=0;i<48;++i) {a.pixels[i]=i*3;b.pixels[i]=255-i;}
    const BlockResult expected{0,1,127,255,12,99,201,0};
    BlockResult result{8,8,8,8,8,8,8,8};
    ResultCache off(config);
    require(!off.enabled(),"cache must default to disabled");
    off.store(a,expected);require(!off.lookup(a,result),"disabled cache returned a hit");
    const auto directory=(scratch/"cache").string();setenv("ETCPACK_CACHE_DIR",directory.c_str(),1);
    ResultCache cache(config);require(cache.enabled(),"explicit cache not enabled");
    require(!cache.lookup(a,result),"cold cache returned a hit");
    cache.store(a,expected);require(cache.lookup(a,result)&&result==expected,"cache roundtrip lost encoded bytes");
    const auto aPath=records(directory).front();
    {
        ResultCache reopened(config);require(reopened.lookup(a,result)&&result==expected,"cache not persistent across instances");
    }
    for(unsigned field=0;field<6;++field) {
        auto c=config;
        if(field==0)++c.codec;if(field==1)++c.format;if(field==2)++c.speed;
        if(field==3)++c.metric;if(field==4)c.signedChannels=true;if(field==5)c.neonAlpha=false;
        ResultCache other(c);require(!other.lookup(a,result),"cache key omitted configuration field");
    }
    require(!cache.lookup(b,result),"different block returned a cache hit");
    auto kind=a;kind.kind=BlockKind::alpha8;require(!cache.lookup(kind,result),"cache key omitted block kind");
    auto padding=a;padding.pixels[63]=1;require(!cache.lookup(padding,result),"cache key omitted full pixel bytes");
    cache.store(b,BlockResult{9,9,9,9,9,9,9,9});
    auto paths=records(directory);require(paths.size()==2,"cache store produced unexpected record count");
    const auto bPath=paths[0]==aPath?paths[1]:paths[0];
    fs::copy_file(bPath,aPath,fs::copy_options::overwrite_existing);
    require(!cache.lookup(a,result),"full-key verification failed under a forced filename collision");
    cache.store(a,expected);
    {
        std::fstream f(aPath,std::ios::binary|std::ios::in|std::ios::out);
        f.seekg(-33,std::ios::end);char byte;f.get(byte);byte^=1;f.seekp(-33,std::ios::end);f.put(byte);
    }
    require(!cache.lookup(a,result),"corrupt encoded value passed integrity validation");
    cache.store(a,expected);fs::resize_file(aPath,17);
    require(!cache.lookup(a,result),"truncated cache record returned a hit");
    cache.store(a,expected);
    int pipes[2];require(pipe(pipes)==0,"pipe failed");
    const auto child=fork();require(child>=0,"fork failed");
    if(!child) {
        close(pipes[0]);
        ResultCache process(config);BlockResult got{};const char ok=process.lookup(a,got)&&got==expected;
        write(pipes[1],&ok,1);_exit(ok?0:1);
    }
    close(pipes[1]);char ok=0;require(read(pipes[0],&ok,1)==1&&ok,"cache not persistent across processes");
    close(pipes[0]);int status=0;waitpid(child,&status,0);require(WIFEXITED(status)&&WEXITSTATUS(status)==0,"cache child failed");
    std::vector<std::thread> threads;
    for(unsigned t=0;t<8;++t)threads.emplace_back([&] {for(unsigned i=0;i<200;++i){cache.store(a,expected);BlockResult got{};require(cache.lookup(a,got)&&got==expected,"concurrent publication was incomplete");}});
    for(auto& t:threads)t.join();
    const auto stats=cache.statistics();require(stats.hits>=1601&&stats.misses>=7&&stats.writes>=1605,"cache statistics omitted work");
    std::printf("cache: disabled, full key, cold/warm, restart, process, collision, corruption, truncation and 1600 concurrent publications passed\n");
}
void smallBudgetTests(const fs::path& scratch) {
    // Public macOS runners can expose three CPUs. Exercise budgets 1..3 on
    // every host, without assuming that four worker slots are available.
    const unsigned maximum=std::min(3u,std::max(1u,std::thread::hardware_concurrency()));
    for(unsigned budget=1;budget<=maximum;++budget) {
        const auto directory=(scratch/("small-budget-"+std::to_string(budget))).string();
        setenv("ETCPACK_COORDINATION_DIR",directory.c_str(),1);
        const auto limit=std::to_string(budget);setenv("ETCPACK_CPU_BUDGET",limit.c_str(),1);
        unsetenv("ETCPACK_COORDINATE");
        ProcessBudget first(4);
        require(first.workerCount()==budget,"small isolated budget incorrect");
        require(first.tryWorker(0),"small budget denied primary");
        {
            ProcessBudget second(4);
            const unsigned share=(budget+1)/2;
            require(first.workerCount()==share && second.workerCount()==share,"small process share incorrect");
            auto extra=first.tryWorker(1);
            require(bool(extra)==(budget==3),"small global extra budget incorrect");
            require(!second.tryWorker(1),"small global extra budget exceeded");
            auto gpu=first.tryGpu();require(gpu && !second.tryGpu(),"small budget GPU exclusion failed");
        }
        std::ofstream(fs::path(directory)/"participant-stale")<<"stale";
        require(first.workerCount()==budget,"small budget leaked a participant");
    }
    std::printf("coordination: one/two/three-CPU budgets and GPU exclusion passed\n");
}
void budgetTests(const fs::path& scratch) {
    smallBudgetTests(scratch);
    if(std::thread::hardware_concurrency()<4) {
        std::printf("coordination: four-CPU stress cases skipped (fewer than four CPUs)\n");
        return;
    }
    const auto directory=(scratch/"coordinate").string();
    setenv("ETCPACK_COORDINATION_DIR",directory.c_str(),1);setenv("ETCPACK_CPU_BUDGET","4",1);
    unsetenv("ETCPACK_COORDINATE");
    ProcessBudget first(4);require(first.workerCount()==4,"isolated process did not receive requested workers");
    require(first.tryWorker(0),"primary worker was denied");
    auto extra=first.tryWorker(1);require(extra,"uncontended extra worker denied");
    {
        ProcessBudget second(4);require(second.workerCount()==2,"process share did not shrink with a second participant");
        require(first.workerCount()==2,"existing participant did not observe new process");
        require(!first.tryWorker(2),"old process did not yield extras after a new participant arrived");
        auto secondExtra=second.tryWorker(1);require(secondExtra,"second process could not acquire its fair extra");
        require(!second.tryWorker(1),"global extra-worker slot budget was exceeded");
        auto gpu=first.tryGpu();require(gpu,"uncontended GPU submission lease denied");
        require(!second.tryGpu(),"GPU command submissions were not serialized");
    }
    std::ofstream(fs::path(directory)/"participant-stale")<<"stale";
    require(first.workerCount()==4,"stale participant reduced worker budget");
    extra=WorkerLease{};
    {
        ProcessBudget second(4),third(4);
        require(first.workerCount()==2 && second.workerCount()==2 && third.workerCount()==2,
                "nondivisible process shares left a CPU idle");
        auto remainder=first.tryWorker(1);
        require(remainder,"spare CPU slot could not be used");
        require(!second.tryWorker(1) && !third.tryWorker(1),
                "rounded shares exceeded the global extra-slot budget");
        require(first.tryWorker(0) && second.tryWorker(0) && third.tryWorker(0),
                "rounded shares prevented primary progress");
        remainder=WorkerLease{};
        require(second.tryWorker(1),"released remainder slot could not change owner");
    }
    int pipes[2];require(pipe(pipes)==0,"pipe failed");
    auto child=fork();require(child>=0,"fork failed");
    if(!child) {
        close(pipes[0]);ProcessBudget crashed(4);auto lease=crashed.tryGpu();char ready=bool(lease);
        write(pipes[1],&ready,1);for(;;)pause();
    }
    close(pipes[1]);char ready=0;require(read(pipes[0],&ready,1)==1&&ready,"crash child failed to take GPU lease");close(pipes[0]);
    kill(child,SIGKILL);int status=0;waitpid(child,&status,0);
    auto recovered=first.tryGpu();require(recovered,"crashed process leaked its kernel GPU lock");
    require(first.workerCount()==4,"crashed process leaked its participant registration");
    recovered=WorkerLease{};
    int joined[2];require(pipe(joined)==0,"barrier pipe failed");
    std::vector<pid_t> children;std::vector<int> releases;
    for(unsigned i=0;i<20;++i) {
        int release[2];require(pipe(release)==0,"release pipe failed");
        const auto pid=fork();require(pid>=0,"multi-process fork failed");
        if(!pid) {
            close(joined[0]);close(release[1]);
            ProcessBudget contender(4);const char joinedByte=1;write(joined[1],&joinedByte,1);
            char releaseByte=0;if(read(release[0],&releaseByte,1)!=1)_exit(2);
            const char bounded=contender.workerCount()==1&&contender.tryWorker(0)&&!contender.tryWorker(1);
            write(joined[1],&bounded,1);
            if(read(release[0],&releaseByte,1)!=1)_exit(4);
            _exit(bounded?0:3);
        }
        close(release[0]);children.push_back(pid);releases.push_back(release[1]);
    }
    close(joined[1]);
    for(unsigned i=0;i<20;++i){char byte=0;require(read(joined[0],&byte,1)==1,"participant did not register");}
    const char signal=1;for(auto fd:releases)require(write(fd,&signal,1)==1,"barrier release failed");
    for(unsigned i=0;i<20;++i){char byte=0;require(read(joined[0],&byte,1)==1&&byte,"20-process workload exceeded its fair worker share");}
    for(auto fd:releases){require(write(fd,&signal,1)==1,"exit barrier failed");close(fd);}
    for(auto pid:children){int status=0;waitpid(pid,&status,0);require(WIFEXITED(status)&&WEXITSTATUS(status)==0,"contention child failed");}
    close(joined[0]);
    {
        std::ofstream(scratch/"not-directory")<<"x";
        setenv("ETCPACK_COORDINATION_DIR",(scratch/"not-directory").c_str(),1);
        ProcessBudget missing(4);require(missing.workerCount()==1,"unavailable coordination should fall back to one worker");
        require(missing.tryWorker(0)&&!missing.tryWorker(1),"coordination failure prevented progress or oversubscribed extras");
    }
    setenv("ETCPACK_COORDINATE","0",1);ProcessBudget disabled(4);
    require(disabled.workerCount()==4&&disabled.tryWorker(3),"coordination ablation changed explicit worker count");
    std::printf("coordination: dynamic shares, global slots, stale files, crash recovery, GPU exclusion, 20-process contention, failure fallback and ablation passed\n");
}
int main(int argc,char** argv) {
    try {
        fs::path scratch=argc>1?argv[1]:(fs::temp_directory_path()/"etcpack-system-tests").string();
        scratch/=std::to_string(getpid());fs::create_directories(scratch);
        cacheTests(scratch);budgetTests(scratch);fs::remove_all(scratch);
        return 0;
    }catch(const std::exception& e){std::fprintf(stderr,"system test: %s\n",e.what());return 1;}
}
