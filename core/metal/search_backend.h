// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace etcpack_gpu {
enum Kind : std::uint32_t { h, t, differential, individual, planar };
// Shared ABI; pixels are row-major R | G<<8 | B<<16. No implicit padding.
struct Request {
    std::uint32_t pixels[16]{};
    std::uint32_t kind=0, weighted=0, threshold=0, args[21]{};
};
struct Result { std::uint32_t v[24]{}; };
static_assert(sizeof(Request)==160 && sizeof(Result)==96, "Metal search ABI");
struct Pending {};
struct Context {
    std::array<Request,5> requests{};
    std::array<Result,5> results{};
    std::array<bool,5> ready{};
    std::uint32_t waiting=0;
};
class Scope {
public:
    explicit Scope(Context& context);
    ~Scope();
private:
    Context* previous_;
};
bool active();
Request request(Kind kind, const unsigned char* image, int width, int x, int y,
                bool weighted, unsigned threshold);
Result query(const Request& request);
// Device absence is a normal false result. Explicit metal errors are reported
// by the scheduler; automatic mode restarts claimed jobs on the CPU.
bool available(bool strict=false);
bool devicePresent();
void reportFailure(const char* reason);
void execute(const std::vector<Request>& requests, std::vector<Result>& results);
bool automatic();
bool requested();
std::size_t batchSize();
}
