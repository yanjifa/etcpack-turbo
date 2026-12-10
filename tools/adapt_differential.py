#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Reuse differential scratch in the generated TU, retaining scalar references.

Run after adapt_cpu and before adapt_search. INPUT OUTPUT may be identical.
Only allocation lifetimes change; all error calculations and traversal remain
verbatim, and ETCPACK_REUSE_DIFF=0 restores per-call allocations.
"""
import argparse
from pathlib import Path
import re


def once(text, old, new):
    if text.count(old) != 1:
        raise ValueError(f'expected one differential anchor, got {text.count(old)}: {old[:100]!r}')
    return text.replace(old, new, 1)


def root_span(source, name):
    pattern = rf'unsigned int {name}\([^\n]*\) *\n\{{\n.*?\n\}}'
    matches = list(re.finditer(pattern, source, re.S))
    if len(matches) != 1:
        raise ValueError(f'expected one differential root {name}, got {len(matches)}')
    return matches[0]



def adapt_scores(body, suffix):
    leaf = 'tryalltables_3bittable_all_subblocks_using_precalc' + ('_perceptual1000' if suffix else '')
    calls = list(re.finditer(r'(?<![A-Za-z0-9_])'+leaf+r'\(([^;]+)\);',body))
    if len(calls) != 1:
        raise ValueError(f'subblock leaf anchor: {len(calls)}')
    call = calls[0]
    body = (body[:call.start()] + 'if (!etcpack_differential::score_subblocks(' + call.group(1) +
            ',' + str(bool(suffix)).lower() + ',compressParamsFast)) ' + call.group() + body[call.end():])
    for stage, leaf in (('r','precompute_3bittable_all_subblocksR_with_test'+('_perceptual1000' if suffix else '')),
                        ('rg','precompute_3bittable_all_subblocksRG_withtest'+('_perceptual1000' if suffix else ''))):
        calls=list(re.finditer(r'(?<![A-Za-z0-9_])'+leaf+r'\(([^;]+?)\)',body))
        if len(calls)!=1: raise ValueError(f'{stage} bound anchor: {len(calls)}')
        call=calls[0]
        replacement=('(etcpack_differential::simd_available() ? etcpack_differential::precompute_'+stage+'('+
                     call.group(1)+','+str(bool(suffix)).lower()+',compressParamsFast) : '+call.group()+')')
        body=body[:call.start()]+replacement+body[call.end():]
    return body


def adapt(source):
    if '#include "differential.h"' in source:
        raise ValueError('differential adapter already applied')
    source = once(source, '#include "image.h"', '#include "image.h"\n#include "differential.h"')
    for suffix in ('Perceptual', ''):
        name = 'compressBlockDifferentialExhaustive' + suffix
        match = root_span(source, name)
        original = match.group()
        body = original
        for variable in ('upper', 'lower', 'left', 'right'):
            allocation = f'err_{variable} = (unsigned int*) malloc(32*32*32*sizeof(unsigned int));'
            if allocation not in body:
                raise ValueError(f'{name}: allocation anchor for {variable}')
            replacement = f'err_{variable} = differential_buffers.{variable};'
            if variable == 'upper':
                replacement = 'etcpack_differential::Buffers differential_buffers;\n\t' + replacement
            body = once(body, allocation, replacement)
            body, count = re.subn(r'[ \t]*free\(err_' + variable + r'\);', '', body)
            if count != 1:
                raise ValueError(f'{name}: free anchor for {variable}: {count}')
        body = adapt_scores(body,suffix)
        threshold = 'best_error_so_far' if suffix else 'total_best_err'
        body = once(body, '\tint q;',
            '\tunsigned* differential_admitted = etcpack_differential::window_enabled() ? '
            'etcpack_differential::detail::admitted_scratch() : nullptr;\n'
            '\tunsigned differential_admitted_count = 0;\n\tint q;')
        # Record only scored colors: R/RG-rejected regions contain the maximum
        # sentinel and cannot pass admission. The precompute loop's RGB order
        # is also the original pair loop's first-color enumeration order.
        leaf = 'tryalltables_3bittable_all_subblocks_using_precalc' + ('_perceptual1000' if suffix else '')
        calls = list(re.finditer(r'(?<![A-Za-z0-9_])'+leaf+r'\(([^;]+)\);', body))
        if len(calls) != 1:
            raise ValueError(f'{name}: admitted-color leaf anchor: {len(calls)}')
        call = calls[0]
        collection = ('\n\t\t\t\t\t\tconst unsigned differential_index = '
            '32*32*enc_color1[0]+32*enc_color1[1]+enc_color1[2];\n'
            f'\t\t\t\t\t\tif(differential_admitted && (err_upper[differential_index] < {threshold} || '
            f'err_left[differential_index] < {threshold}))\n'
            '\t\t\t\t\t\t\tdifferential_admitted[differential_admitted_count++] = differential_index;')
        body = body[:call.end()] + collection + body[call.end():]
        # Preserve the original precomputation and final packing; substitute
        # only the fixed-threshold nested color-pair search.
        loops = list(re.finditer(r'\tfor\(enc_color1\[0\]=0; enc_color1\[0\]<32; enc_color1\[0\]\+\+\)\n\t\{', body))
        if len(loops) != 2:
            raise ValueError(f'{name}: pair loop anchor: {len(loops)}')
        start = loops[1].start()
        end = body.index('\n\n\tcolor_quant1[0] = best_enc_color1[0]',start)
        pairing = body[start:end]
        returned = 'best_error_using_diff_mode' if suffix else 'best_err'
        replacement = ('\tif (!etcpack_differential::window_enabled()) {\n' + pairing + '\n\t} else {\n'
            '\t\tetcpack_differential::pair_search(err_upper,err_lower,err_left,err_right,\n'
            f'\t\t    {threshold},{returned},best_flip,best_enc_color1,best_enc_color2,{str(bool(suffix)).lower()},'
            'differential_admitted,differential_admitted_count);\n\t}')
        body = body[:start] + replacement + body[end:]
        reference = original.replace(name + '(', name + '_scalar_reference(', 1)
        source = source[:match.start()] + reference + '\n\n' + body + source[match.end():]
    for suffix in ('Perceptual', ''):
        name = 'compressBlockIndividualExhaustive' + suffix
        match = root_span(source,name)
        original = match.group()
        body = adapt_scores(original,suffix)
        reference = original.replace(name+'(',name+'_scalar_reference(',1)
        source = source[:match.start()] + reference + '\n\n' + body + source[match.end():]
    return source


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('input', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    args.output.write_text(adapt(args.input.read_text()))


if __name__ == '__main__':
    main()
