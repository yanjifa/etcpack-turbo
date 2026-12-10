// SPDX-License-Identifier: Apache-2.0
#pragma once
// Storage is private to one worker and shared sequentially by H and T. The
// vendor scoring functions write the original full-table offsets unchanged.
#include "score.h"
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>

namespace etcpack_search {
using Clock = std::chrono::steady_clock;
inline double seconds(Clock::time_point start) {
    return std::chrono::duration<double>(Clock::now()-start).count();
}
inline bool flag(const char* name,bool default_value) {
    const char* value=std::getenv(name);
    return value && *value ? std::strcmp(value,"0")!=0 : default_value;
}
struct Counters {
    unsigned long long calls=0, rows0=0, rows1=0;
    double total=0, preparation=0, lazy_precalc=0;
};
struct Scratch {
    bool lazy=flag("ETCPACK_LAZY_TABLES",true);
    bool neon_search=neon_search_enabled();
    bool profile=flag("ETCPACK_SEARCH_PROFILE",false);
    std::unique_ptr<unsigned[]> storage;
    std::array<std::uint32_t,4096> valid0{},valid1{};
    std::uint32_t generation=0;
    Counters counters[2];
    unsigned* table0=nullptr; unsigned* table1=nullptr;
    unsigned* rg0=nullptr; unsigned* rg1=nullptr;
    unsigned* r0=nullptr; unsigned* r1=nullptr;
    void begin() {
        if(!storage) {
            storage.reset(new unsigned[4096*8*16+4096*16+256*8*16+256*16+16*8*16+16*16]);
            table0=storage.get(); table1=table0+4096*8*16;
            rg0=table1+4096*16; rg1=rg0+256*8*16;
            r0=rg1+256*16; r1=r0+16*8*16;
        }
        // Overflow is rare but cannot allow an old row to become valid again.
        if(++generation==0) {valid0.fill(0);valid1.fill(0);generation=1;}
    }
    template<class Compute> void ensure0(int key,Compute compute,Counters& count) {
        if(valid0[key]==generation) return;
        if(profile) {auto start=Clock::now();compute();count.lazy_precalc+=seconds(start);++count.rows0;}
        else compute();
        valid0[key]=generation;
    }
    template<class Compute> void ensure1(int key,Compute compute,Counters& count) {
        if(valid1[key]==generation) return;
        if(profile) {auto start=Clock::now();compute();count.lazy_precalc+=seconds(start);++count.rows1;}
        else compute();
        valid1[key]=generation;
    }
    ~Scratch() {
        if(profile) for(int mode=0;mode<2;++mode) {
            const auto& c=counters[mode];
            if(c.calls) std::fprintf(stderr,
                "[etcpack-search] {\"mode\":\"%s\",\"calls\":%llu,\"full_rows0\":%llu,\"full_rows1\":%llu,\"total_seconds\":%.9f,\"preparation_seconds\":%.9f,\"lazy_precalc_seconds\":%.9f,\"search_seconds\":%.9f}\n",
                mode?"T":"H",c.calls,c.rows0,c.rows1,c.total,c.preparation,c.lazy_precalc,c.total-c.preparation-c.lazy_precalc);
        }
    }
};
inline Scratch& scratch() {static thread_local Scratch value;return value;}
struct Scope {
    Scratch& scratch; Counters& counters;
    Clock::time_point start;
    explicit Scope(Scratch& s,int mode):scratch(s),counters(s.counters[mode]) {
        if(s.profile) {start=Clock::now();++counters.calls;}
        s.begin();
    }
    void prepared() {if(scratch.profile)counters.preparation+=seconds(start);}
    ~Scope() {if(scratch.profile)counters.total+=seconds(start);}
};
struct RoutineCounters {
    unsigned long long calls[4]{};
    double seconds[4]{};
    ~RoutineCounters() {
        const char* labels[]={"individual","differential","planar","alpha"};
        for(int i=0;i<4;++i) if(calls[i]) std::fprintf(stderr,
            "[etcpack-search] {\"mode\":\"%s\",\"calls\":%llu,\"total_seconds\":%.9f}\n",
            labels[i],calls[i],seconds[i]);
    }
};
inline RoutineCounters& routine_counters() {static thread_local RoutineCounters value;return value;}
struct RoutineScope {
    bool profile;
    int mode;
    Clock::time_point start;
    explicit RoutineScope(int value):profile(flag("ETCPACK_SEARCH_PROFILE",false)),mode(value) {
        if(profile) {start=Clock::now();++routine_counters().calls[mode];}
    }
    ~RoutineScope() {if(profile)routine_counters().seconds[mode]+=seconds(start);}
};

}
