// SPDX-License-Identifier: Apache-2.0
#include "result_cache.h"
#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <vector>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace etcpack_cpu {
namespace {
constexpr std::size_t keySize = 16 + 6 * 4 + 1 + 64;
constexpr std::size_t recordSize = keySize + 8 + 32;
using Key = std::array<Byte, keySize>;
using Digest = std::array<Byte, 32>;
std::uint32_t rotate(std::uint32_t v, unsigned n) { return (v >> n) | (v << (32 - n)); }
Digest sha256(const Byte* data, std::size_t length) {
    constexpr std::uint32_t k[] = {
        0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
        0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
        0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
        0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
        0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
        0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
        0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
        0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2};
    std::uint32_t h[] = {0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19};
    const std::size_t padded = (length + 9 + 63) / 64 * 64;
    std::vector<Byte> bytes(padded, 0);
    std::copy_n(data, length, bytes.begin()); bytes[length] = 0x80;
    for (unsigned i = 0; i < 8; ++i) bytes[padded - 1 - i] = Byte(std::uint64_t(length) * 8 >> (i * 8));
    for (std::size_t offset = 0; offset < padded; offset += 64) {
        std::uint32_t w[64];
        for (unsigned i = 0; i < 16; ++i) {
            const auto* p = bytes.data() + offset + 4 * i;
            w[i] = (std::uint32_t(p[0]) << 24) | (std::uint32_t(p[1]) << 16) | (std::uint32_t(p[2]) << 8) | p[3];
        }
        for (unsigned i = 16; i < 64; ++i) {
            const auto s0 = rotate(w[i-15],7) ^ rotate(w[i-15],18) ^ (w[i-15] >> 3);
            const auto s1 = rotate(w[i-2],17) ^ rotate(w[i-2],19) ^ (w[i-2] >> 10);
            w[i] = w[i-16] + s0 + w[i-7] + s1;
        }
        auto a=h[0], b=h[1], c=h[2], d=h[3], e=h[4], f=h[5], g=h[6], v=h[7];
        for (unsigned i = 0; i < 64; ++i) {
            const auto s1 = rotate(e,6) ^ rotate(e,11) ^ rotate(e,25);
            const auto choice = (e & f) ^ (~e & g);
            const auto t1 = v + s1 + choice + k[i] + w[i];
            const auto s0 = rotate(a,2) ^ rotate(a,13) ^ rotate(a,22);
            const auto majority = (a & b) ^ (a & c) ^ (b & c);
            const auto t2 = s0 + majority;
            v=g;g=f;f=e;e=d+t1;d=c;c=b;b=a;a=t1+t2;
        }
        h[0]+=a;h[1]+=b;h[2]+=c;h[3]+=d;h[4]+=e;h[5]+=f;h[6]+=g;h[7]+=v;
    }
    Digest digest{};
    for (unsigned i = 0; i < 8; ++i) for (unsigned j = 0; j < 4; ++j)
        digest[i*4+j] = Byte(h[i] >> (24-j*8));
    return digest;
}
Key key(const BlockJob& job, const EncoderConfiguration& c) {
    Key bytes{};
    // Bump this namespace only when the canonical key/record format changes.
    // Encoded values must always remain ETCPACK 4.0.1 byte compatible.
    constexpr Byte tag[16] = {'E','T','C','P','A','C','K','4','0','1','C','A','C','H','E',1};
    std::copy_n(tag, 16, bytes.begin());
    const int fields[] = {c.codec,c.format,c.speed,c.metric,c.signedChannels,c.neonAlpha};
    std::size_t offset = 16;
    for (int field : fields) {
        const auto value = static_cast<std::uint32_t>(field);
        for (unsigned j = 0; j < 4; ++j) bytes[offset++] = Byte(value >> (24-j*8));
    }
    bytes[offset++] = static_cast<Byte>(job.kind);
    std::copy(job.pixels.begin(), job.pixels.end(), bytes.begin() + offset);
    return bytes;
}
std::filesystem::path location(const std::string& directory, const Key& bytes) {
    const auto hash = sha256(bytes.data(), bytes.size());
    constexpr char hex[] = "0123456789abcdef";
    std::string name; name.reserve(64);
    for (auto v : hash) {name += hex[v >> 4]; name += hex[v & 15];}
    return std::filesystem::path(directory) / name.substr(0,2) / (name + ".block");
}
bool transfer(int fd, Byte* data, std::size_t length, bool writing) {
    while (length) {
        const auto count = writing ? write(fd, data, length) : read(fd, data, length);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) return false;
        data += count; length -= static_cast<std::size_t>(count);
    }
    return true;
}
}
ResultCache::ResultCache(const EncoderConfiguration& c) : configuration_(c) {
    const char* value = std::getenv("ETCPACK_CACHE_DIR");
    if (!value || !*value) return;
    directory_ = value;
    try {
        std::filesystem::create_directories(directory_);
        enabled_ = std::filesystem::is_directory(directory_);
    } catch (...) {}
}
bool ResultCache::lookup(const BlockJob& job, BlockResult& result) noexcept {
    if (!enabled_) return false;
    bool found = false;
    try {
        const auto bytes = key(job, configuration_);
        const auto path = location(directory_, bytes);
        const int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
        if (fd >= 0) {
            std::array<Byte, recordSize> record{};
            struct stat info{};
            const bool complete = !fstat(fd, &info) && S_ISREG(info.st_mode) &&
                info.st_size == static_cast<off_t>(record.size()) && transfer(fd, record.data(), record.size(), false);
            close(fd);
            if (complete && std::equal(bytes.begin(), bytes.end(), record.begin())) {
                const auto digest = sha256(record.data(), keySize + result.size());
                found = std::equal(digest.begin(), digest.end(), record.begin() + keySize + result.size());
                if (found) std::copy_n(record.data() + keySize, result.size(), result.begin());
            }
        }
    } catch (...) {}
    (found ? hits_ : misses_).fetch_add(1, std::memory_order_relaxed);
    return found;
}
void ResultCache::store(const BlockJob& job, const BlockResult& result) noexcept {
    if (!enabled_) return;
    int fd = -1;
    std::string temporary;
    try {
        const auto bytes = key(job, configuration_);
        const auto path = location(directory_, bytes);
        std::filesystem::create_directories(path.parent_path());
        std::array<Byte, recordSize> record{};
        std::copy(bytes.begin(), bytes.end(), record.begin());
        std::copy(result.begin(), result.end(), record.begin() + keySize);
        const auto digest = sha256(record.data(), keySize + result.size());
        std::copy(digest.begin(), digest.end(), record.begin() + keySize + result.size());
        const auto pattern = (path.parent_path() / ".write-XXXXXX").string();
        std::vector<char> name(pattern.begin(), pattern.end()); name.push_back(0);
        fd = mkstemp(name.data());
        if (fd < 0) return;
        temporary = name.data(); fcntl(fd, F_SETFD, FD_CLOEXEC);
        const bool complete = transfer(fd, record.data(), record.size(), true);
        const int closed = close(fd); fd = -1;
        if (complete && !closed && !rename(temporary.c_str(), path.c_str())) {
            writes_.fetch_add(1, std::memory_order_relaxed); return;
        }
    } catch (...) {}
    if (fd >= 0) close(fd);
    if (!temporary.empty()) unlink(temporary.c_str());
}
CacheStatistics ResultCache::statistics() const {
    return {hits_.load(std::memory_order_relaxed), misses_.load(std::memory_order_relaxed), writes_.load(std::memory_order_relaxed)};
}
}
