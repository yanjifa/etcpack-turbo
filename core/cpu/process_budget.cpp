// SPDX-License-Identifier: Apache-2.0
#include "process_budget.h"
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <thread>
#include <vector>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

namespace etcpack_cpu {
namespace {
long long milliseconds() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}
unsigned capacity() {
    unsigned result = std::max(1u, std::thread::hardware_concurrency());
    if (const char* value = std::getenv("ETCPACK_CPU_BUDGET")) {
        char* end = nullptr;
        const auto parsed = std::strtoul(value, &end, 10);
        if (*value && *value != '-' && !*end && parsed >= 1)
            result = static_cast<unsigned>(std::min<unsigned long>(result, parsed));
    }
    return result;
}
int openLock(const std::string& path) {
    const int fd = open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd < 0) return -1;
    struct stat info{};
    if (fstat(fd, &info) || !S_ISREG(info.st_mode) || info.st_uid != getuid()) {
        close(fd); return -1;
    }
    return fd;
}
}
WorkerLease::~WorkerLease() { if (descriptor_ >= 0) close(descriptor_); }
WorkerLease::WorkerLease(WorkerLease&& other) noexcept
    : allowed_(other.allowed_), descriptor_(other.descriptor_) {
    other.allowed_ = false; other.descriptor_ = -1;
}
WorkerLease& WorkerLease::operator=(WorkerLease&& other) noexcept {
    if (this != &other) {
        if (descriptor_ >= 0) close(descriptor_);
        allowed_ = other.allowed_; descriptor_ = other.descriptor_;
        other.allowed_ = false; other.descriptor_ = -1;
    }
    return *this;
}
ProcessBudget::ProcessBudget(unsigned requested)
    : requested_(std::max(1u, requested)), capacity_(capacity()) {
    if (const char* value = std::getenv("ETCPACK_COORDINATE"))
        enabled_ = std::strcmp(value, "0") != 0;
    if (const char* value = std::getenv("ETCPACK_FAIR_REMAINDER"))
        fairRemainder_ = std::strcmp(value, "0") != 0;
    if (!enabled_) return;
    if (const char* value = std::getenv("ETCPACK_COORDINATION_DIR"); value && *value)
        directory_ = value;
    else directory_ = "/tmp/etcpack-" + std::to_string(getuid()) + "-coord-v1";
    try {
        std::filesystem::create_directories(directory_);
        struct stat info{};
        if (lstat(directory_.c_str(), &info) || !S_ISDIR(info.st_mode) || info.st_uid != getuid()) return;
        // Publish registration only after taking its lock, so a scanner cannot
        // mistake a process that is still joining for a dead participant.
        std::string pattern = directory_ + "/.joining-XXXXXX";
        std::vector<char> name(pattern.begin(), pattern.end()); name.push_back(0);
        const int fd = mkstemp(name.data());
        if (fd < 0) return;
        fcntl(fd, F_SETFD, FD_CLOEXEC);
        const std::string unpublished(name.data());
        const std::string published = directory_ + "/participant-" +
            std::to_string(getpid()) + "-" + unpublished.substr(unpublished.size() - 6);
        if (flock(fd, LOCK_EX | LOCK_NB) || rename(unpublished.c_str(), published.c_str())) {
            close(fd); unlink(unpublished.c_str()); return;
        }
        registration_ = fd; registrationPath_ = published;
        participants(true);
    } catch (...) {
        // Coordination is an optimization. Failure leaves the primary CPU
        // worker available and never changes encoded results.
    }
}
ProcessBudget::~ProcessBudget() {
    if (registration_ >= 0) {
        // Unpublish while still locked; scans never count a half-closed entry.
        unlink(registrationPath_.c_str()); close(registration_);
    }
}
unsigned ProcessBudget::participants(bool force) {
    const auto now = milliseconds();
    if (!force && now < nextScan_.load(std::memory_order_relaxed))
        return active_.load(std::memory_order_relaxed);
    std::lock_guard<std::mutex> guard(scanMutex_);
    if (!force && now < nextScan_.load(std::memory_order_relaxed))
        return active_.load(std::memory_order_relaxed);
    unsigned count = 0;
    try {
        for (const auto& entry : std::filesystem::directory_iterator(directory_)) {
            const auto name = entry.path().filename().string();
            if (name.compare(0, 12, "participant-")) continue;
            const int fd = open(entry.path().c_str(), O_RDWR | O_CLOEXEC | O_NOFOLLOW);
            if (fd < 0) continue;
            if (flock(fd, LOCK_EX | LOCK_NB) == 0) {
                // Unique registration names are never reused by a live process.
                unlink(entry.path().c_str());
            } else ++count;
            close(fd);
        }
    } catch (...) { count = capacity_; }
    count = std::max(1u, count);
    active_.store(count, std::memory_order_relaxed);
    nextScan_.store(now + 50, std::memory_order_relaxed);
    return count;
}
unsigned ProcessBudget::share(unsigned processes) const {
    // Extra-slot kernel locks, rather than rounding every process down,
    // enforce the global limit. For six processes on ten CPUs, four can use
    // one extra worker instead of leaving four CPUs unclaimed.
    return std::max(1u,capacity_/processes+unsigned(fairRemainder_ && capacity_%processes));
}
unsigned ProcessBudget::workerCount() {
    if (!enabled_) return requested_;
    if (registration_ < 0) return 1;
    return std::min(requested_, share(participants(true)));
}
WorkerLease ProcessBudget::lock(const std::string& name) {
    const int fd = openLock(directory_ + '/' + name);
    if (fd < 0) return WorkerLease(false);
    if (flock(fd, LOCK_EX | LOCK_NB) == 0) return WorkerLease(true, fd);
    close(fd); return WorkerLease(false);
}
WorkerLease ProcessBudget::tryWorker(unsigned index) {
    if (index >= requested_) return WorkerLease(false);
    if (!index || !enabled_) return WorkerLease(true);
    if (registration_ < 0) return WorkerLease(false);
    const unsigned count = participants(false);
    if (index >= share(count)) return WorkerLease(false);
    const unsigned extraSlots = capacity_ > count ? capacity_ - count : 0;
    for (unsigned offset = 0; offset < extraSlots; ++offset) {
        auto lease = lock("worker-" + std::to_string((index - 1 + offset) % extraSlots));
        if (lease) return lease;
    }
    return WorkerLease(false);
}
WorkerLease ProcessBudget::tryGpu() {
    if (!enabled_) return WorkerLease(true);
    if (registration_ < 0) return WorkerLease(false);
    return lock("gpu");
}
}
