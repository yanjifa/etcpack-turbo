#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Checked CPU preparation/packing wrappers for batched integer GPU searches.

Operates on generated source only, after CPU adapters. Preserved scalar roots
are the source of preparation/packing code. Query suspension is caught by the
batch coordinator; no vendor frame/allocation lives across a GPU command.
"""
import argparse
from pathlib import Path
import re
from adapt_search import root_span, once


def adapt(source):
    source=once(source,'#include "image.h"','#include "image.h"\n#include "search_backend.h"')
    for stem,kind in [('THUMB58H','h'),('THUMB59T','t'),('Differential','differential'),('Individual','individual'),('Planar57','planar')]:
        for suffix in ('Perceptual',''):
            name='compressBlock'+stem+'Exhaustive'+suffix
            optimized=root_span(source,name)
            # Individual and planar may not have references before CPU
            # adapter; save their pristine (profile-instrumented) body here.
            try:
                original=root_span(source,name+'_scalar_reference').group()
            except ValueError:
                original=optimized.group()
                reference=original.replace(name+'(',name+'_scalar_reference(',1)
                source=source[:optimized.start()]+reference+'\n\n'+source[optimized.start():]
                optimized=root_span(source,name)
            wrapper=original.replace(name+'_scalar_reference(',name+'_gpu(',1)
            if name+'_gpu(' not in wrapper:
                wrapper=wrapper.replace(name+'(',name+'_gpu(',1)
            weighted='true' if suffix else 'false'
            if kind in ('h','t'):
                if kind=='h':
                    # Delete mallocs occurring before the CPU first guess.
                    wrapper=re.sub(r'\tprecalc_err(?:_RG|_R)? = \(unsigned int\*\) malloc\([^\n]+\n\tif\(!precalc_err[^\n]+\n','',wrapper)
                begin=wrapper.index('\tint xx,yy,count = 0;')
                end=wrapper.index('\tbest_colorsRGB444[0][0] =') if kind=='h' else wrapper.index('\t// We have got the two best colors.')
                mode='H' if kind=='h' else 'T'
                query=f'''\tauto gpu_result = etcpack_gpu::query(etcpack_gpu::request(etcpack_gpu::{kind},img,width,startx,starty,{weighted},best_error_so_far));
\tif(gpu_result.v[0] < best_error_so_far) {{
\t\tbest_error_using_{mode}mode=gpu_result.v[0];
\t\tbest_colorsRGB444_packed[0]=gpu_result.v[1];
\t\tbest_colorsRGB444_packed[1]=gpu_result.v[2];
\t}}
'''
                wrapper=wrapper[:begin]+query+wrapper[end:]
                wrapper=re.sub(r'\tfree\([^\n]+\n','',wrapper)
            elif kind=='differential':
                begin=wrapper.index('\t// allocate memory for errors:')
                end=wrapper.index('\tcolor_quant1[0] = best_enc_color1[0]')
                bound='best_error_so_far' if suffix else 'total_best_err'
                modeerr='best_error_using_diff_mode' if suffix else 'best_err'
                query=f'''\tauto gpu_request=etcpack_gpu::request(etcpack_gpu::differential,img,width,startx,starty,{weighted},{bound});
\tgpu_request.args[0]={modeerr};
\tauto gpu_result=etcpack_gpu::query(gpu_request);
\tif(gpu_result.v[0] < {modeerr} && (!{weighted} || gpu_result.v[0] < {bound})) {{
\t\t{modeerr}=gpu_result.v[0];best_flip=gpu_result.v[3];
\t\tfor(int c=0;c<3;++c) {{best_enc_color1[c]=(gpu_result.v[1]>>((2-c)*5))&31;best_enc_color2[c]=(gpu_result.v[2]>>((2-c)*5))&31;}}
\t}}
'''
                wrapper=wrapper[:begin]+query+wrapper[end:]
            elif kind=='individual':
                begin=wrapper.index('\tfor(enc_color1[0]=0;')
                # Last orientation decision is after the enumeration loops.
                end=wrapper.index('\n\tif(best_err_upper+best_err_lower < best_err_left+best_err_right)',begin)
                sides=('upper','lower','left','right')
                query=f'\tauto gpu_request=etcpack_gpu::request(etcpack_gpu::individual,img,width,startx,starty,{weighted},total_best_err);\n'
                for i,side in enumerate(sides):
                    query+=f'\tgpu_request.args[{i}]=best_err_{side};gpu_request.args[{i+4}]=(best_{side}_col[0]<<8)|(best_{side}_col[1]<<4)|best_{side}_col[2];\n'
                query+='\tauto gpu_result=etcpack_gpu::query(gpu_request);\n'
                for i,side in enumerate(sides):
                    query+=f'\tbest_err_{side}=gpu_result.v[{i}];for(int c=0;c<3;++c) best_{side}_col[c]=(gpu_result.v[{i+4}]>>((2-c)*4))&15;\n'
                wrapper=wrapper[:begin]+query+wrapper[end:]
            else:
                # Fixed per-channel thresholds; preserve partial leaf scores
                # and the perceptual routine's two early black returns.
                begin=wrapper.index('\t// Precalc BBB errors')
                end=wrapper.rindex('\tcompressed57_1 = 0;')
                red='best_error_planar_red' if suffix else 'best_error_red'
                green='best_error_planar_green' if suffix else 'best_error_green'
                blue='best_error_planar_blue' if suffix else 'best_error_blue'
                query=f'''\tauto gpu_request=etcpack_gpu::request(etcpack_gpu::planar,img,width,startx,starty,{weighted},best_error_sofar);
\tgpu_request.args[0]={red};gpu_request.args[1]={green};gpu_request.args[2]={blue};
\tauto gpu_result=etcpack_gpu::query(gpu_request);
'''
                if suffix:
                    query+=f'''\tif(std::min({red},gpu_result.v[0])>best_error_sofar ||
\t   std::min({red},gpu_result.v[0])+std::min({green},gpu_result.v[2])>best_error_sofar) {{compressed57_1=compressed57_2=0;return;}}
'''
                query+='''\tfor(int c=0;c<3;++c) {
\t\tunsigned n=c==1?128:64,index=gpu_result.v[c*2+1];
\t\tif(index==0xffffffffu) {
'''
                # If a channel has no eligible OH candidate, vendor colors
                # are uninitialized: retain the CPU implementation, not an
                # invented GPU fallback. Full encoders discard losing planar.
                reference=name+'_scalar_reference'
                query+=f'\t\t\t{reference}(img,width,height,startx,starty,compressed57_1,compressed57_2,best_error_sofar,{red},{green},{blue});return;\n'
                query+='''\t\t}
\t\tbest_colorV_enc[c]=index%n;index/=n;best_colorH_enc[c]=index%n;best_colorO_enc[c]=index/n;
\t}
'''
                wrapper=wrapper[:begin]+query+wrapper[end:]
            # Add wrapper before optimized root, route only active batch jobs.
            original_body=optimized.group()
            opening=original_body[:original_body.index('{\n')+2]
            arguments='img,width,height,startx,starty,compressed1,compressed2,'+('previous_best_err' if kind=='differential' and not suffix else 'total_best_err' if kind=='individual' else 'best_error_so_far')
            if kind=='planar':
                arguments=f'img,width,height,startx,starty,compressed57_1,compressed57_2,best_error_sofar,{red},{green},{blue}'
            call=f'\tif(etcpack_gpu::active()) '+('' if kind=='planar' else 'return ')+name+'_gpu('+arguments+');'+('return;}\n' if False else '\n')
            if kind=='planar':call=f'\tif(etcpack_gpu::active()) {{{name}_gpu({arguments});return;}}\n'
            replacement=once(original_body,opening,opening+call)
            source=source[:optimized.start()]+wrapper+'\n\n'+replacement+source[optimized.end():]
    return source

if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('input',type=Path);parser.add_argument('output',type=Path)
    args=parser.parse_args();args.output.write_text(adapt(args.input.read_text()))
