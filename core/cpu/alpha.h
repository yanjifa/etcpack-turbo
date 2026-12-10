// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <cstdint>

namespace etcpack_cpu {
// Row-major 4x4 alpha samples. setupAlphaTable() must finish on the coordinator
// before calling this function concurrently. Produces the scalar slow encoder's
// exact 8-byte EAC alpha block, including its asymmetric palette search rules.
void encodeAlphaSlow(const std::uint8_t* pixels, std::uint8_t* encoded);
}
