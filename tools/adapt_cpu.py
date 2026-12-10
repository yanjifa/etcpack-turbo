#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Checked adaptations of the generated vendor copy; pinned sources stay intact."""
import sys
from pathlib import Path


def adapt(source):
    if '#include "scheduler.h"' in source:
        raise ValueError('CPU adapter already applied')
    if source.count('srand(10000);') != 5:
        raise ValueError('LBG seed anchors changed')
    if source.count('double(rand())') != 5:
        raise ValueError('LBG RNG anchors changed')
    source = source.replace('srand(10000);', 'etcpack_rng::seed(10000);')
    source = source.replace('double(rand())', 'double(etcpack_rng::next())')
    source = '#include "random.h"\n#include "scheduler.h"\n' + source
    begin = source.index('void compressImageFile(')
    end = source.index('\n// Compress an file.', begin)
    original = source[begin:end]
    # Preserve all PKM/KTX header expressions, only move the destination FILE
    # ownership out of this routine and replace the sequential block dispatch.
    header_begin = original.index('\tmagic[0]')
    header_end = original.index('\t\tint totblocks')
    header = original[header_begin:header_end]
    anchor = '\tif(f=fopen(dstfile,"wb"))\n\t{'
    if header.count(anchor) != 1:
        raise ValueError('image output ownership anchor changed')
    header = header.replace(anchor, '')
    replacement = '''void compressImageToStream(uint8 *img, uint8 *alphaimg, int width, int height,
                           FILE *f, int expandedwidth, int expandedheight)
{
    int w,h;
    unsigned short wi,hi;
    unsigned char magic[4],version[2];
    unsigned short texture_type=format;
''' + header + '''
    etcpack_encode_blocks(img, alphaimg, expandedwidth, expandedheight, f);
}

void compressImageFile(uint8 *img, uint8 *alphaimg, int width, int height,
                       char *dstfile, int expandedwidth, int expandedheight)
{
    FILE* f = fopen(dstfile, "wb");
    if (!f) return;
    try { compressImageToStream(img, alphaimg, width, height, f, expandedwidth, expandedheight); }
    catch (...) { fclose(f); throw; }
    fclose(f);
}
'''
    return source[:begin] + replacement + source[end:]


if __name__ == '__main__':
    src, dst = map(Path, sys.argv[1:])
    dst.write_text(adapt(src.read_text()))
