#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Apply checked H/T lazy-table substitutions to the generated vendor TU.

Run after the portability and Metal adapters. INPUT OUTPUT may be identical.
Only allocation/precompute scheduling changes; original scoring and traversal
remain intact. Exact integer NEON rows have a scalar fallback and ablation flag. Untouched roots remain as *_scalar_reference for differential QA.
"""
import argparse
from pathlib import Path
import re


def once(text, old, new):
    if text.count(old) != 1:
        raise ValueError(f"expected one search anchor, got {text.count(old)}: {old[:130]!r}")
    return text.replace(old, new, 1)


def root_span(source, name):
    pattern = rf"(?:unsigned int|void) {name}\([^\n]*\) *\n\{{\n.*?\n\}}"
    matches = list(re.finditer(pattern, source, re.S))
    if len(matches) != 1:
        raise ValueError(f"expected one root {name}, got {len(matches)}")
    return matches[0]


def strip_metal(body):
    # The hook wraps exactly the original H precompute loop, no nested braces
    # except the loop body. Scalar references always use that original loop.
    return re.sub(r'\tif \(!etcpack_metal_h_table\([^\n]+\)\) \{\n(\tfor\( colorRGB444_packed = 0;.*?\n\t\})\n\t\}',r'\1',body,flags=re.S)


def adapt(source):
    if '#include "search.h"' in source:
        raise ValueError('search adapter already applied')
    source = once(source, '#include "image.h"', '#include "image.h"\n#include "search.h"\n#include "precalc.h"')
    for mode in ('59T','58H'):
        for metric in ('Perceptual',''):
            name=f'compressBlockTHUMB{mode}Exhaustive{metric}'
            match=root_span(source,name)
            original=match.group()
            scalar=strip_metal(original).replace(name+'(',name+'_scalar_reference(',1)
            body=original
            is_h=mode=='58H'
            counter=0 if is_h else 1
            body=once(body,body[:body.index('{\n')+2],body[:body.index('{\n')+2]+'\tauto& search_scratch = etcpack_search::scratch();\n'
                f'\tetcpack_search::Scope search_scope(search_scratch,{counter});\n'
                '\tbool lazy_tables = search_scratch.lazy;\n')
            slots={'precalc_err':'table0','precalc_err_RG':'rg0','precalc_err_R':'r0'} if is_h else {
                'precalc_err_col0_RGB':'table0','precalc_err_col1_RGB':'table1',
                'precalc_err_col0_RG':'rg0','precalc_err_col1_RG':'rg1',
                'precalc_err_col0_R':'r0','precalc_err_col1_R':'r1'}
            for variable,slot in slots.items():
                allocation=rf'{variable} = \(unsigned int\*\) malloc\([^;]+;'
                body,n=re.subn(allocation,f'{variable} = search_scratch.{slot};',body)
                if n!=1: raise ValueError(f'{name}: allocation {variable}: {n}')
                body=once(body,f'\tfree({variable});','')
            if is_h:
                suffix='perceptual1000' if metric else ''
                precalc=f'precalcError58H{suffix}'
                loop=re.search(r'\tfor\( colorRGB444_packed = 0; colorRGB444_packed<16\*16\*16; colorRGB444_packed\+\+\)\n\t\{.*?\n\t\}',body,re.S)
                if not loop or precalc+'(' not in loop.group():raise ValueError('H loop anchor')
                if 'etcpack_metal_h_table(' in body:
                    # A successful Metal dispatch owns a complete table. A CPU
                    # lazy call must not overwrite or ignore that full table.
                    metal=re.search(r'\tif \(!etcpack_metal_h_table\(([^\n]+)\)\) \{\n'+re.escape(loop.group())+r'\n\t\}',body)
                    if not metal:raise ValueError('Metal H hook anchor')
                    replacement='\tif (etcpack_metal_h_table('+metal.group(1)+')) {lazy_tables = false;}\n\telse if (!lazy_tables) {\n'+loop.group()+'\n\t}'
                    body=once(body,metal.group(),replacement)
                else:
                    body=once(body,loop.group(),'\tif (!lazy_tables) {\n'+loop.group()+'\n\t}')
                call=f'error = calculateErrorFromPrecalc58H{suffix}(colorsRGB444_packed, precalc_err, best_error_so_far);'
                ensure='if (lazy_tables) {\n'
                for index in range(2):
                    ensure+=f'''\t\t\t\t\t\t\t\t\t\t\t\tsearch_scratch.ensure0(colorsRGB444_packed[{index}], [&]() {{
                            const int key = colorsRGB444_packed[{index}];
                            uint8 lazy_colors[2][3] = {{{{uint8((key >> 8)&15),uint8((key >> 4)&15),uint8(key&15)}},{{0,0,0}}}};
                            {precalc}(block, lazy_colors, key, precalc_err);
                        }}, search_scope.counters);
'''
                ensure+='                        }\n                        '+call
                body=once(body,call,ensure)
            else:
                suffix='percep1000' if metric else ''
                for index in range(2):
                    precalc=f'precalcError59T_col{index}_RGB{suffix}'
                    loop='\tfor( colorRGB444_packed = 0; colorRGB444_packed<16*16*16; colorRGB444_packed++)\n\t{\n'+f'\t\t{precalc}(block, colorRGB444_packed, precalc_err_col{index}_RGB);\n\t}}'
                    body=once(body,loop,'\tif (!lazy_tables) {\n'+loop+'\n\t}')
                score_suffix='perceptual1000' if metric else ''
                call=f'error = calculateError59TusingPrecalcRGB{score_suffix}(block, colorsRGB444_packed, precalc_err_col0_RGB, precalc_err_col1_RGB, best_error_so_far);'
                ensure='if (lazy_tables) {\n'
                for index in range(2):
                    ensure+=f'''                        search_scratch.ensure{index}(colorsRGB444_packed[{index}], [&]() {{
                            precalcError59T_col{index}_RGB{suffix}(block, colorsRGB444_packed[{index}], precalc_err_col{index}_RGB);
                        }}, search_scope.counters);
'''
                ensure+='                    }\n                    '+call
                body=once(body,call,ensure)
            # All lower-bound R/RG tables are still eagerly generated with the
            # exact original loops before the candidate search starts.
            marker='\tint trycols = 0;' if is_h else '\tunsigned int error;'
            body=once(body,marker,'\tsearch_scope.prepared();\n'
                '\tif (search_scratch.profile && !lazy_tables) {search_scope.counters.rows0 += 4096;'+
                ('' if is_h else 'search_scope.counters.rows1 += 4096;')+'}\n'+marker)
            # Route full rows only through the exact integer SIMD helper. The
            # original scalar functions and preserved root references remain
            # unchanged, and each helper can decline via the ablation flag.
            weighted='true' if metric else 'false'
            if is_h:
                for colors,key in (('colorsRGB444','colorRGB444_packed'),('lazy_colors','key')):
                    call=f'{precalc}(block, {colors}, {key}, precalc_err);'
                    replacement=f'if (!etcpack_search::precalc_h(block, {key}, {weighted}, table58H, precalc_err)) '+call
                    expected=2 if colors=='lazy_colors' else 1
                    if body.count(call)!=expected:raise ValueError('H SIMD call anchor')
                    body=body.replace(call,replacement)
            else:
                for index in range(2):
                    for key in ('colorRGB444_packed',f'colorsRGB444_packed[{index}]'):
                        call=f'precalcError59T_col{index}_RGB{suffix}(block, {key}, precalc_err_col{index}_RGB);'
                        args=f'block, {key}, {weighted}, '+('table59T, ' if index==0 else '')+f'precalc_err_col{index}_RGB'
                        body=once(body,call,f'if (!etcpack_search::precalc_t{index}({args})) '+call)
            # Only these optimized roots consume rejection-equivalent scores.
            # Preserved scalar roots and all original leaf bodies stay intact.
            score_suffix='perceptual1000' if metric else ''
            for stage,shift in (('R',8),('RG',4),('RGB',0)):
                if is_h:
                    variable='precalc_err' if stage=='RGB' else f'precalc_err_{stage}'
                    leaf=f'calculateErrorFromPrecalc{("" if stage=="RGB" else stage)}58H{score_suffix}(colorsRGB444_packed, {variable}, best_error_so_far)'
                    vector=f'etcpack_search::score_h(colorsRGB444_packed, {variable}, {shift}, best_error_so_far)'
                else:
                    variable0=f'precalc_err_col0_{stage}'
                    variable1=f'precalc_err_col1_{stage}'
                    leaf=f'calculateError59TusingPrecalc{stage}{score_suffix}(block, colorsRGB444_packed, {variable0}, {variable1}, best_error_so_far)'
                    vector=f'etcpack_search::score_t(colorsRGB444_packed, {variable0}, {variable1}, {shift}, best_error_so_far)'
                body=once(body,'error = '+leaf+';','error = search_scratch.neon_search ? '+vector+' : '+leaf+';')
            source=source[:match.start()]+scalar+'\n\n'+body+source[match.end():]
    for mode, stem in enumerate(('IndividualExhaustive','DifferentialExhaustive','Planar57Exhaustive')):
        for suffix in ('Perceptual',''):
            match=root_span(source,'compressBlock'+stem+suffix)
            body=match.group()
            opening=body[:body.index('{\n')+2]
            body=once(body,opening,opening+f'\tetcpack_search::RoutineScope routine_scope({mode});\n')
            source=source[:match.start()]+body+source[match.end():]
    return source


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('input',type=Path)
    parser.add_argument('output',type=Path)
    args=parser.parse_args()
    result=adapt(args.input.read_text())
    args.output.write_text(result)

if __name__=='__main__':main()
