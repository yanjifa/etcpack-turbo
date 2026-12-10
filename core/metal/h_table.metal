// SPDX-License-Identifier: Apache-2.0
#include <metal_stdlib>
using namespace metal;
// Input blocks contain 16 x-major RGB triples. Output preserves scalar layout.
kernel void h_table(device const uchar* blocks [[buffer(0)]],
                    device uint* output [[buffer(1)]],
                    constant uint& perceptual [[buffer(2)]],
                    uint index [[thread_position_in_grid]]) {
    const uint entries = 4096u * 8u * 16u;
    const uint block = index / entries;
    const uint entry = index % entries;
    const uint q = entry % 16u;
    const uint distance_index = (entry / 16u) % 8u;
    const uint packed = entry / 128u;
    constexpr int distances[8] = {3,6,11,16,23,32,41,64};
    const int distance = distances[distance_index];
    const int3 color = int3((packed >> 8u) & 15u, (packed >> 4u) & 15u, packed & 15u) * 17;
    const uint offset = block * 48u + q * 3u;
    const int3 pixel = int3(blocks[offset], blocks[offset+1u], blocks[offset+2u]);
    const int3 lower = clamp(color - distance, int3(0), int3(255)) - pixel;
    const int3 upper = clamp(color + distance, int3(0), int3(255)) - pixel;
    const uint3 weights = perceptual ? uint3(299,587,114) : uint3(1);
    const uint3 a = uint3(lower*lower) * weights;
    const uint3 b = uint3(upper*upper) * weights;
    output[index] = min(a.x+a.y+a.z, b.x+b.y+b.z);
}
