// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <cstdlib>

// Darwin rand_r uses the same Park-Miller sequence and seed-zero handling as
// rand. Each LBG search resets the seed to 10000; never share this state across
// blocks. Verified against libc by the CPU unit test.
namespace etcpack_rng {
inline unsigned& state() { static thread_local unsigned value = 1; return value; }
inline void seed(unsigned value) { state() = value; }
inline int next() { return rand_r(&state()); }
}
