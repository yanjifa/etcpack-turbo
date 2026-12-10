// SPDX-License-Identifier: Apache-2.0
#include "scheduler.h"
#include "alpha.h"
#include "search.h"
#include "search_backend.h"
#include "process_budget.h"
#include "result_cache.h"
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <functional>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <unordered_map>

extern int codec, format, formatSigned, speed, metric, etcpack_report_progress;
void setupAlphaTable();
void setupAlphaTableAndValtab();
extern int* valtab;
#define DECLARE_BLOCK(name) void name(unsigned char*, unsigned char*, int, int, int, int, unsigned&, unsigned&)
double compressBlockDiffFlipFast(unsigned char*, unsigned char*, int, int, int, int, unsigned&, unsigned&);
DECLARE_BLOCK(compressBlockDiffFlipFastPerceptual);
DECLARE_BLOCK(compressBlockETC1Exhaustive);
DECLARE_BLOCK(compressBlockETC1ExhaustivePerceptual);
DECLARE_BLOCK(compressBlockETC2FastPerceptual);
DECLARE_BLOCK(compressBlockETC2Exhaustive);
DECLARE_BLOCK(compressBlockETC2ExhaustivePerceptual);
#undef DECLARE_BLOCK
void compressBlockETC2Fast(unsigned char*, unsigned char*, unsigned char*, int, int, int, int, unsigned&, unsigned&);
void compressBlockAlphaSlow(unsigned char*, int, int, int, int, unsigned char*);
void compressBlockAlphaFast(unsigned char*, int, int, int, int, unsigned char*);
void compressBlockAlpha16(unsigned char*, int, int, int, int, unsigned char*);

namespace {
using namespace etcpack_cpu;
using Clock = std::chrono::steady_clock;
bool enabled(const char* name, bool defaultValue) {
    const char* value = std::getenv(name);
    return value ? std::strcmp(value, "0") != 0 : defaultValue;
}
unsigned threadCount(std::size_t jobs) {
    unsigned count = std::max(1u, std::thread::hardware_concurrency());
    if (const char* value = std::getenv("ETCPACK_THREADS")) {
        char* end = nullptr;
        const auto parsed = std::strtoul(value, &end, 10);
        if (!*value || *end || *value == '-' || parsed < 1 || parsed > count)
            throw std::runtime_error("ETCPACK_THREADS must be in [1,logical CPU count]");
        count = static_cast<unsigned>(parsed);
    }
    return static_cast<unsigned>(std::min<std::size_t>(count, jobs));
}
struct KeyHash {
    std::size_t operator()(const BlockJob& key) const noexcept {
        std::size_t hash = 14695981039346656037ull ^ static_cast<unsigned>(key.kind);
        for (auto byte : key.pixels) { hash ^= byte; hash *= 1099511628211ull; }
        return hash;
    }
};
void encode(const BlockJob& source, BlockResult& result, const EncoderConfiguration& c) {
    // Vendor signatures aren't const. Local copies also isolate decoded scratch
    // and any future block-local mutation from the immutable shared queue.
    auto pixels = source.pixels;
    auto* data = pixels.data();
    if (source.kind == BlockKind::alpha16 || source.kind == BlockKind::alpha8) {
        etcpack_search::RoutineScope profile(3);
        if (source.kind == BlockKind::alpha16) compressBlockAlpha16(data, 0, 0, 4, 4, result.data());
        else if (c.speed == 0 && c.neonAlpha) etcpack_cpu::encodeAlphaSlow(data, result.data());
        else if (c.speed == 0) compressBlockAlphaSlow(data, 0, 0, 4, 4, result.data());
        else compressBlockAlphaFast(data, 0, 0, 4, 4, result.data());
        return;
    }
    unsigned char decoded[48]{};
    unsigned hi = 0, lo = 0;
    if (c.codec == 0) {
        if (c.speed == 1) {
            if (c.metric == 1) compressBlockDiffFlipFast(data, decoded, 4, 4, 0, 0, hi, lo);
            else compressBlockDiffFlipFastPerceptual(data, decoded, 4, 4, 0, 0, hi, lo);
        } else {
            if (c.metric == 1) compressBlockETC1Exhaustive(data, decoded, 4, 4, 0, 0, hi, lo);
            else compressBlockETC1ExhaustivePerceptual(data, decoded, 4, 4, 0, 0, hi, lo);
        }
    } else if (source.kind == BlockKind::punchthrough || (c.speed == 1 && c.metric == 1)) {
        compressBlockETC2Fast(data, source.kind == BlockKind::punchthrough ? data + 48 : nullptr,
                             decoded, 4, 4, 0, 0, hi, lo);
    } else if (c.speed == 1) {
        compressBlockETC2FastPerceptual(data, decoded, 4, 4, 0, 0, hi, lo);
    } else {
        if (c.metric == 1) compressBlockETC2Exhaustive(data, decoded, 4, 4, 0, 0, hi, lo);
        else compressBlockETC2ExhaustivePerceptual(data, decoded, 4, 4, 0, 0, hi, lo);
    }
    for (int i = 0; i < 4; ++i) {
        result[i] = static_cast<Byte>(hi >> (24 - i * 8));
        result[i + 4] = static_cast<Byte>(lo >> (24 - i * 8));
    }
}
}

void etcpack_encode_blocks(unsigned char* rgb, unsigned char* alpha,
                           int width, int height, FILE* output) {
    using namespace etcpack_cpu;
    const auto start = Clock::now();
    const EncoderConfiguration configuration{codec, format, speed, metric, formatSigned != 0, enabled("ETCPACK_NEON_ALPHA", true)};
    const bool r = format == 5, rg = format == 6;
    const bool rgba = format == 3 || format == 10;
    const bool punch = format == 4 || format == 11;
    const bool dedup = enabled("ETCPACK_DEDUP", true);
    const bool leaseBatch = enabled("ETCPACK_LEASE_BATCH", true);
    const std::size_t blocks = std::size_t(width / 4) * (height / 4);
    // Lookup initialization is coordinator-only. The decoder's lazy alpha
    // initializer must never first run on a worker.
    setupAlphaTable();
    if ((r || rg) && !valtab) setupAlphaTableAndValtab();
    std::vector<BlockJob> jobs;
    std::vector<std::array<std::size_t, 2>> order;
    jobs.reserve(blocks * (rgba || rg ? 2 : 1));
    order.reserve(blocks);
    std::unordered_map<BlockJob, std::size_t, KeyHash> unique;
    if (dedup) unique.reserve(blocks);
    auto add = [&](const BlockJob& job) {
        auto index = jobs.size();
        if (dedup) {
            auto entry = unique.emplace(job, index);
            if (!entry.second) return entry.first->second;
        }
        jobs.push_back(job);
        return index;
    };
    // Copy the actual expanded input, never reconstruct padding from active
    // dimensions: alpha's carried right-edge values differ from RGB padding.
    for (int by = 0; by < height; by += 4) for (int bx = 0; bx < width; bx += 4) {
        BlockJob first{r || rg ? BlockKind::alpha16 : punch ? BlockKind::punchthrough : BlockKind::rgb};
        BlockJob second{rg ? BlockKind::alpha16 : BlockKind::alpha8};
        for (int y = 0; y < 4; ++y) for (int x = 0; x < 4; ++x) {
            const auto source = std::size_t(by + y) * width + bx + x;
            const auto pixel = y * 4 + x;
            if (r || rg) {
                std::memcpy(first.pixels.data() + pixel * 2, r ? alpha + source * 2 : rgb + source * 6, 2);
                if (rg) std::memcpy(second.pixels.data() + pixel * 2, rgb + source * 6 + 2, 2);
            } else {
                std::memcpy(first.pixels.data() + pixel * 3, rgb + source * 3, 3);
                if (punch) first.pixels[48 + pixel] = alpha[source];
                if (rgba) second.pixels[pixel] = alpha[source];
            }
        }
        const auto a = add(first);
        const auto b = rgba || rg ? add(second) : a;
        order.push_back(rgba ? std::array<std::size_t,2>{b,a} : std::array<std::size_t,2>{a,b});
    }
    unique.clear(); unique.rehash(0);
    const auto rgbJobs=std::count_if(jobs.begin(),jobs.end(),[](const BlockJob& job){return job.kind==BlockKind::rgb;});
    BlockQueue queue(std::move(jobs), configuration);
    const auto requestedThreads=threadCount(queue.size());
    ProcessBudget budget(requestedThreads);
    ResultCache cache(configuration);
    auto threads = budget.workerCount();
    const bool eligibleGPU = configuration.speed != 1 && !r && !rg && !punch;
    const bool gpuRequested = etcpack_gpu::requested();
    unsigned sampleCount=0,sampleMSE=0,minimumMSE=configuration.codec==0?64:256;
    if(const char* setting=std::getenv("ETCPACK_GPU_MIN_MSE")) {
        char* end=nullptr;auto value=std::strtoul(setting,&end,10);
        if(!*setting || *end || *setting=='-' || value>65025)
            throw std::runtime_error("ETCPACK_GPU_MIN_MSE must be in [0,65025]");
        minimumMSE=unsigned(value);
    }
    // Search difficulty follows the first-guess residual, rather than image
    // dimensions. Sampling only selects a backend; every chosen search stays
    // exact. Smooth assets prune cheaply on CPU and avoid GPU startup entirely.
    bool useGPU=eligibleGPU && gpuRequested &&
        (!etcpack_gpu::automatic() || rgbJobs>=128);
    if(useGPU && etcpack_gpu::automatic() && minimumMSE) {
        std::uint64_t total=0;
        const auto stride=std::max<std::size_t>(1,rgbJobs/32);
        std::size_t rgbIndex=0,nextSample=0;
        for(std::size_t i=0;i<queue.size() && sampleCount<32;++i) {
            if(queue.job(i).kind!=BlockKind::rgb) continue;
            if(rgbIndex++!=nextSample) continue;
            nextSample+=stride;
            etcpack_gpu::Context context;BlockResult ignored;
            etcpack_gpu::Scope scope(context);
            try {encode(queue.job(i),ignored,configuration);}
            catch(const etcpack_gpu::Pending&) {
                const auto& request=context.requests[context.waiting];
                total+=request.threshold/(16*(request.weighted?1000u:3u));
            }
            ++sampleCount;
        }
        sampleMSE=sampleCount?unsigned(total/sampleCount):0;
        useGPU=sampleMSE>=minimumMSE;
    }
    // Coherent images can reject Metal before even creating a device. Device
    // discovery itself has a measurable per-process startup cost on macOS.
    if(useGPU) useGPU=etcpack_gpu::automatic()?etcpack_gpu::devicePresent():etcpack_gpu::available();
    if(eligibleGPU && gpuRequested && !useGPU && !etcpack_gpu::automatic())
        throw std::runtime_error("Metal requested but no usable Metal search backend is available");
    const bool exclusiveGPU=useGPU && !etcpack_gpu::automatic();
    if(exclusiveGPU) threads=1;
    // The GPU coordinator performs CPU first guesses/packing too. Count it in
    // the process CPU budget, including ETCPACK_THREADS=1.
    const bool inlineGPU=useGPU && (exclusiveGPU || threads==1);
    const unsigned cpuWorkers=threads-(useGPU && !inlineGPU?1:0);
    // Measured queue balance differs by codec. ETC2's H/T work benefits from
    // shorter hybrid claims; an explicit batch overrides either default.
    const std::size_t gpuClaimLimit=etcpack_gpu::automatic() && configuration.codec==1 &&
        !std::getenv("ETCPACK_GPU_BATCH") ? 256 : etcpack_gpu::batchSize();
    const auto collected = Clock::now();
    const bool reportProgress = etcpack_report_progress != 0;
    std::vector<Byte> completed(reportProgress ? queue.size() : 0, 0);
    std::mutex progressMutex;
    std::size_t nextProgressBlock = 0, completedJobs = 0, firstProgressJobs = 0;
    int oldProgress = -1;
    auto report = [&](std::size_t job) {
        // Only the progress path pays for completion tracking. Report an
        // ordered prefix whose color/alpha results are both ready; duplicates
        // may advance several blocks, but never report unfinished work.
        std::lock_guard<std::mutex> lock(progressMutex);
        if(completed[job]) return;
        completed[job] = 1;
        ++completedJobs;
        while (nextProgressBlock < blocks) {
            const auto& indices = order[nextProgressBlock];
            if (!completed[indices[0]] || !completed[indices[1]]) break;
            const int progress = static_cast<int>(100 * ++nextProgressBlock / blocks);
            if (progress > oldProgress) {
                if (!firstProgressJobs) firstProgressJobs = completedJobs;
                std::printf("[malitc-12]Compression progress: %d %%\n", progress);
                std::fflush(stdout);
                oldProgress = progress;
            }
        }
    };
    std::exception_ptr failure;
    std::mutex failureMutex;
    std::atomic<bool> stop{false};
    std::atomic<bool> gpuHealthy{true};
    std::atomic<std::size_t> cpuJobs{0},gpuJobs{0};
    std::atomic<unsigned> activeExecutors{1},peakThreads{1};
    std::function<void()> growWorkers;
    auto encodeCPU = [&](std::size_t i) {
        ++cpuJobs;
        if(!cache.lookup(queue.job(i),queue.result(i))) {
            encode(queue.job(i),queue.result(i),queue.configuration());
            cache.store(queue.job(i),queue.result(i));
        }
        if(reportProgress) report(i);
    };
    auto work = [&](unsigned workerIndex) {
        try {
            const bool batchLease=workerIndex && leaseBatch && budget.coordinated();
            while (!stop.load(std::memory_order_relaxed)) {
                if(!workerIndex && growWorkers) growWorkers();
                auto lease=budget.tryWorker(workerIndex);
                if(!lease) break;
                // One filesystem lease can cover a bounded burst of disjoint
                // single-job claims. Coherent blocks otherwise spend seconds
                // reopening/flocking the same slot. Recheck the process share
                // at least every millisecond, after finishing the current job.
                const auto releaseAt=batchLease?Clock::now()+std::chrono::milliseconds(1):Clock::time_point{};
                do {
                    const auto range = queue.claim();
                    if (range.begin == range.end) return;
                    encodeCPU(range.begin);
                } while(batchLease && !stop.load(std::memory_order_relaxed) && Clock::now()<releaseAt);
            }
        } catch (...) {
            stop.store(true, std::memory_order_relaxed);
            std::lock_guard<std::mutex> lock(failureMutex);
            if (!failure) failure = std::current_exception();
        }
    };
    // A batch owns disjoint queue results until every staged search and CPU
    // pack has completed. Suspension unwinds all vendor local allocations.
    auto gpuWork = [&] {
        try {
            while(!stop.load(std::memory_order_relaxed) && gpuHealthy.load(std::memory_order_relaxed)) {
                if(inlineGPU && growWorkers) growWorkers();
                auto hostLease=budget.tryWorker(inlineGPU?0:cpuWorkers);
                if(!hostLease) break;
                auto lease=budget.tryGpu();
                if(!lease) {
                    // Make useful CPU progress and retry later rather than
                    // retiring this process's GPU consumer after contention.
                    auto one=queue.claim();
                    if(one.begin==one.end) break;
                    encodeCPU(one.begin);continue;
                }
                const auto remaining=queue.remaining();
                if(!exclusiveGPU && remaining<128) break;
                // Leave a CPU tail and shrink the final GPU claim. Claimed
                // batches remain exclusive until their CPU packing completes.
                const auto batch=exclusiveGPU?gpuClaimLimit:
                    std::min(gpuClaimLimit,std::max<std::size_t>(1,remaining/2));
                auto range=queue.claim(batch);
                if(range.begin==range.end) break;
                std::vector<std::size_t> indices;
                std::vector<etcpack_gpu::Context> contexts(range.end-range.begin);
                for(auto i=range.begin;i<range.end;++i) {
                    if(queue.job(i).kind!=BlockKind::rgb) {encodeCPU(i);continue;}
                    if(cache.lookup(queue.job(i),queue.result(i))) {if(reportProgress)report(i);continue;}
                    indices.push_back(i);
                }
                try {
                    while(!indices.empty()) {
                        std::array<std::vector<etcpack_gpu::Request>,5> requests;
                        std::array<std::vector<std::size_t>,5> owners;
                        std::vector<std::size_t> pending;
                        for(auto i:indices) {
                            auto& context=contexts[i-range.begin];
                            etcpack_gpu::Scope scope(context);
                            try {
                                encode(queue.job(i),queue.result(i),queue.configuration());
                                cache.store(queue.job(i),queue.result(i));
                                ++gpuJobs;
                                if(reportProgress)report(i);
                            } catch(const etcpack_gpu::Pending&) {
                                auto k=context.waiting;
                                requests[k].push_back(context.requests[k]);owners[k].push_back(i);pending.push_back(i);
                            }
                        }
                        for(unsigned k=0;k<5;++k) if(!requests[k].empty()) {
                            std::vector<etcpack_gpu::Result> results;
                            etcpack_gpu::execute(requests[k],results);
                            for(std::size_t j=0;j<results.size();++j) {
                                auto& context=contexts[owners[k][j]-range.begin];
                                context.results[k]=results[j];context.ready[k]=true;
                            }
                        }
                        indices=std::move(pending);
                    }
                } catch(const std::exception& error) {
                    if(!etcpack_gpu::automatic()) throw;
                    etcpack_gpu::reportFailure(error.what());
                    // Re-encode the claimed range from immutable inputs. No
                    // partial GPU result reaches serialization after a failure.
                    for(auto i:indices) encodeCPU(i);
                    gpuHealthy.store(false,std::memory_order_relaxed);break;
                }
            }
        } catch(...) {
            stop.store(true,std::memory_order_relaxed);
            std::lock_guard<std::mutex> lock(failureMutex);
            if(!failure)failure=std::current_exception();
        }
    };
    // Only the primary executor owns these fixed-rank slots. Denied secondary
    // workers retire, and the primary can join/restart them when peers finish.
    // No pool of sleeping OS threads is created for oversubscribed processes.
    std::vector<std::thread> workers(requestedThreads);
    std::vector<std::atomic<bool>> running(requestedThreads);
    for(auto& value:running) value.store(false,std::memory_order_relaxed);
    auto launch = [&](unsigned index) {
        if(workers[index].joinable()) workers[index].join();
        running[index].store(true,std::memory_order_relaxed);
        try {
            workers[index]=std::thread([&,index] {
                const auto active=activeExecutors.fetch_add(1,std::memory_order_relaxed)+1;
                auto peak=peakThreads.load(std::memory_order_relaxed);
                while(peak<active && !peakThreads.compare_exchange_weak(peak,active,std::memory_order_relaxed)) {}
                if(useGPU && !inlineGPU && index==cpuWorkers) gpuWork();
                work(index);
                activeExecutors.fetch_sub(1,std::memory_order_relaxed);
                running[index].store(false,std::memory_order_release);
            });
        } catch(...) {
            running[index].store(false,std::memory_order_release);
            throw;
        }
    };
    auto nextGrowth=Clock::now()+std::chrono::milliseconds(50);
    growWorkers = [&] {
        if(exclusiveGPU || stop.load(std::memory_order_relaxed) || !queue.remaining()) return;
        const auto now=Clock::now();
        if(now<nextGrowth) return;
        nextGrowth=now+std::chrono::milliseconds(50);
        const auto allowance=budget.workerCount();
        for(unsigned i=1;i<allowance && queue.remaining();++i)
            if(!running[i].load(std::memory_order_acquire)) launch(i);
    };
    try {
        for(unsigned i=1;i<threads;++i) launch(i);
    }
    catch (...) {
        stop.store(true, std::memory_order_relaxed);
        for (auto& worker : workers) if(worker.joinable()) worker.join();
        throw;
    }
    if(inlineGPU) gpuWork();
    work(0);
    for (auto& worker : workers) if(worker.joinable()) worker.join();
    if (failure) std::rethrow_exception(failure);
    const auto encoded = Clock::now();
    if(enabled("ETCPACK_STATS",false)) {
        const auto cs=cache.statistics();
        std::fprintf(stderr,"[etcpack-system] {\"processes\":%u,\"coordinated\":%s,\"sample_count\":%u,\"sample_mse\":%u,\"gpu_min_mse\":%u,\"gpu_batch\":%zu,\"cpu_jobs\":%zu,\"gpu_jobs\":%zu,\"cache_hits\":%llu,\"cache_misses\":%llu,\"cache_writes\":%llu}\n",
            budget.activeProcesses(),budget.coordinated()?"true":"false",sampleCount,sampleMSE,minimumMSE,useGPU?gpuClaimLimit:0,cpuJobs.load(),gpuJobs.load(),cs.hits,cs.misses,cs.writes);
    }
    for (std::size_t i = 0; i < blocks; ++i) {
        const auto& indices = order[i];
        if (std::fwrite(queue.result(indices[0]).data(), 1, 8, output) != 8 ||
            ((rgba || rg) && std::fwrite(queue.result(indices[1]).data(), 1, 8, output) != 8))
            throw std::runtime_error("could not write compressed block");
    }
    if (enabled("ETCPACK_CPU_STATS", false) || enabled("ETCPACK_STATS", false))
        std::fprintf(stderr, "[etcpack-cpu] {\"blocks\":%zu,\"jobs\":%zu,\"threads\":%u,\"peak_threads\":%u,\"dedup\":%s,\"first_progress_jobs\":%zu,\"collect_seconds\":%.9f,\"encode_seconds\":%.9f}\n",
                     blocks, queue.size(), threads, peakThreads.load(), dedup ? "true" : "false", firstProgressJobs,
                     std::chrono::duration<double>(collected - start).count(),
                     std::chrono::duration<double>(encoded - collected).count());
}
