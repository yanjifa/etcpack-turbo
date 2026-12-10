// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <atomic>
#include <mutex>
#include <string>

namespace etcpack_cpu {
// A kernel-owned flock lease. Closing the descriptor releases it even after
// SIGKILL; file contents and PIDs never decide whether a slot is occupied.
class WorkerLease {
public:
    WorkerLease() = default;
    ~WorkerLease();
    WorkerLease(WorkerLease&& other) noexcept;
    WorkerLease& operator=(WorkerLease&& other) noexcept;
    WorkerLease(const WorkerLease&) = delete;
    WorkerLease& operator=(const WorkerLease&) = delete;
    operator bool() const { return allowed_; }
private:
    friend class ProcessBudget;
    explicit WorkerLease(bool allowed, int descriptor = -1) : allowed_(allowed), descriptor_(descriptor) {}
    bool allowed_ = false;
    int descriptor_ = -1;
};

class ProcessBudget {
public:
    explicit ProcessBudget(unsigned requested);
    ~ProcessBudget();
    ProcessBudget(const ProcessBudget&) = delete;
    ProcessBudget& operator=(const ProcessBudget&) = delete;
    // Call before creating workers. Later calls force a fresh participant scan.
    unsigned workerCount();
    // Hold an extra worker's lease for one claimed job, then reacquire. Worker
    // zero always makes progress. Denied extra workers may leave the pool.
    WorkerLease tryWorker(unsigned index);
    // Hold around one GPU command batch; a denied consumer can do CPU work.
    WorkerLease tryGpu();
    unsigned activeProcesses() const { return active_.load(std::memory_order_relaxed); }
    bool coordinated() const { return enabled_ && registration_ >= 0; }
private:
    unsigned participants(bool force);
    unsigned share(unsigned processes) const;
    WorkerLease lock(const std::string& name);
    unsigned requested_, capacity_;
    bool enabled_ = true;
    bool fairRemainder_ = true;
    int registration_ = -1;
    std::string directory_, registrationPath_;
    std::atomic<unsigned> active_{1};
    std::atomic<long long> nextScan_{0};
    std::mutex scanMutex_;
};
}
