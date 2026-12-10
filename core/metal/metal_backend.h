// SPDX-License-Identifier: Apache-2.0
#pragma once
// GPU initialization requires explicit ETCPACK_BACKEND=auto or metal.
void etcpack_metal_begin();
void etcpack_metal_report();
bool etcpack_metal_h_table(const unsigned char* image, int width, int height,
                          int startx, int starty, bool perceptual, unsigned int* table);
