# SPDX-License-Identifier: Apache-2.0
"""Shared corpus and stable output signatures for regeneration and testing."""
import hashlib
import os
from pathlib import Path
import re
import shutil
import subprocess

FORMATS = ['RGB','RGBA1','RGBA8','RGBA','R','R_signed','RG','RG_signed']
EXTENSIONS = ['PPM','PGM','JPG','JPEG','PNG','GIF','BMP','TIF','TIFF','PSD','TGA','RAW','PCT','SGI','XPM']


def cases():
    result = []
    def add(name, argv, text='none', setup=None):
        result.append(dict(name=name, argv=argv, text=text, setup=setup or []))
    for dim in ('1x1','1x5','3x5','5x3','4x4','7x9','9x5'):
        for i,fmt in enumerate(FORMATS):
            for speed in ('fast','medium','slow'):
                flags = ['-f',fmt,'-s',speed,'-e','nonperceptual' if i%2 else 'perceptual']
                if dim in ('1x5','5x3','7x9'): flags += ['-mipmaps']
                if i%2: flags += ['-ktx']
                add(f'matrix-{dim}-{fmt}-{speed}',[f'rgba-{dim}.png','out',*flags])
    for codec in ('etc1','etc2'):
        for speed in ('fast','medium','slow'):
            for metric in ('perceptual','nonperceptual'):
                for container in ([],['-ktx']):
                    add(f'rgb-{codec}-{speed}-{metric}-{bool(container)}',['sample.png','out','-c',codec,'-s',speed,'-e',metric,*container])
    for source in ('sample.png','rgba16.png','rgb16-5x3.ppm'):
        for mode in ('-aa','-as','-ar'):
            for mip in ([],['-mipmaps']):
                for container in ([],['-ktx']):
                    add(f'alpha-{source}-{mode}-{bool(mip)}-{bool(container)}',[source,'out','-c','etc1',mode,*mip,*container], 'full')
    for dim in ('1x1','2x3','3x3','4x4','5x3','8x8','9x5','16x1','1x16'):
        for container in ([],['-ktx']):
            add(f'mipmap-{dim}-{bool(container)}',[f'rgba-{dim}.png','out','-mipmaps',*container])
    for source in ('rgba16.png','rgb16-5x3.ppm','rgb16-9x5.ppm'):
        for fmt in ('R','RG','R_signed','RG_signed'):
            for speed in ('fast','medium','slow'):
                for metric in ('perceptual','nonperceptual'):
                    add(f'16bit-{source}-{fmt}-{speed}-{metric}',[source,'out','-f',fmt,'-s',speed,'-e',metric,'-mipmaps','-ktx'])
    for pattern in ('noise','gradient','dedup'):
        for codec in ('etc1','etc2'):
            for metric in ('perceptual','nonperceptual'):
                add(f'large-{pattern}-{codec}-{metric}',[f'{pattern}.png','out','-c',codec,'-s','slow','-e',metric,*(['-aa'] if codec=='etc1' else ['-f','RGBA'])])
    for fmt in FORMATS:
        for ext in EXTENSIONS:
            add(f'decode-{fmt}-{ext}',['encoded/sample.pkm','out','-ext',ext], 'markers', [['sample.png','encoded','-f',fmt]])
        for flags in (['-v'],['-v','-quiet'],['-v','-ext','PNG']):
            add(f'decode-ktx-{fmt}-'+str(len(result)),['encoded/sample.ktx','out',*flags], 'full', [['sample.png','encoded','-f',fmt,'-ktx','-mipmaps']])
    for mode in ('-aa','-as','-ar'):
        for mip in ([],['-mipmaps']):
            for suffix in ('', '_alpha') if mode != '-aa' else ('',):
                add(f'decode-alpha-{mode}-{bool(mip)}-{suffix}',['encoded/sample'+suffix+'.ktx','out','-v'], 'full', [['sample.png','encoded','-c','etc1',mode,'-ktx',*mip]])
    for dim in ('4x4','5x3'):
        for fmt in FORMATS:
            for flags in ([],['-quiet'],['-progress'],['-v'],['-quiet','-v','-progress']):
                add(f'console-{dim}-{fmt}-{len(result)}',[f'rgba-{dim}.png','out','-f',fmt,*flags], 'full' if '-v' in flags else 'markers')
    parse = [[],['-version'],['-help'],['-h'],['-unknown'],['sample.png'],
             ['-s','fast','sample.png','out'],['sample.png','-v','out']]
    parse += [['sample.png','out',*flags] for flags in [ ['other'],['-v','on'],['-version'],['-unknown'],['-unknown','value'],['-s','FAST'],['-e','bad'],['-c','ETC1'],['-f','rgb'],['-f','sRGB'],['-f','sRGBA'],['-f','sRGBA8'],['-f','sRGBA1'],['-ext','png'],['-ext','bad'],['-aa'],['-as'],['-ar'],['-c','etc1','-f','RGBA'] ]]
    for i,args in enumerate(parse): add(f'cli-{i}',args,'full')
    for i,flags in enumerate([['-s','medium'],['-c','etc'],['-f','RGBA8'],['-s','slow','-s','fast'],['-c','etc1','-aa','-as'],['-c','etc1','-as','-aa'],['-c','etc1','-aa','-ar'],['-c','etc2','-c','etc1'],['-f','R_signed','-f','R'],['-f','RG_signed','-f','RG'],['-quiet','-progress'],['-ext','PNG'],['-f','RGBA','-f','RGB']]):
        add(f'alias-{i}',['sample.png','out',*flags], 'markers')
    for i,args in enumerate([['a.ppm','a.ppm','-p'],['a.ppm','b.ppm','-p'],['a.ppm','small.ppm','-p'],['a.ppm','b.ppm','-p','-quiet'],['a.ppm','b.ppm','-p','-v'],['a.ppm','b.ppm','-p','-v','-quiet'],['-p','a.ppm','b.ppm']]):
        add(f'psnr-{i}',args,'metrics')
    for suffix in ('pkm','PKM','pkmfoo','PKMfoo','PkM','ktxfoo'):
        add('routing-'+suffix,['sample.'+suffix,'out'],'none', [['sample.png','encoded']])
    return result


def stable_text(data, mode):
    text = data.decode(errors='replace')
    text = text.split('\nNative backend controls:\n')[0]
    text = re.sub(r'\[malitc-4\]Compression time: [^\r\n]*','[malitc-4]Compression time: <TIME> ms',text)
    text = re.sub(r'It took \d+ milliseconds to uncompress\.', 'It took <TIME> milliseconds to uncompress.',text)
    if mode == 'full': return text
    if mode == 'metrics': return re.findall(r'(?:RMSE|PSNR):\s*[^\r\n]+',text)
    if mode == 'markers': return re.findall(r'\[malitc-(?!4\])\d+\][^\r\n]*',text)
    return None


def invoke(binary, argv, work):
    env = dict(os.environ, ETCPACK_BACKEND='cpu', ETCPACK_COORDINATE='0', ETCPACK_THREADS='1', TMPDIR=str(work/'tmp'), MAGICK_TEMPORARY_PATH=str(work/'tmp'))
    env.pop('ETCPACK_CACHE_DIR',None)
    (work/'tmp').mkdir(exist_ok=True)
    return subprocess.run([str(binary),*argv], cwd=work, env=env, capture_output=True, timeout=180)


def signature(binary, case, work):
    for directory in ('out','encoded'):
        shutil.rmtree(work/directory, ignore_errors=True)
    for argv in case['setup']:
        p = invoke(binary,argv,work)
        if p.returncode: raise RuntimeError((case['name'],p.stdout,p.stderr))
    if case['name'].startswith('routing-'):
        shutil.copy2(work/'encoded/sample.pkm',work/('sample.'+case['name'][8:]))
    p = invoke(binary,case['argv'],work)
    if p.returncode < 0: raise RuntimeError(f"Original binary crashed in {case['name']}: {p.returncode}")
    files = {}
    for path in sorted((work/'out').rglob('*')):
        if not path.is_file(): continue
        data = path.read_bytes()
        kind = 'bytes'
        if path.suffix.lower() not in ('.pkm','.ktx','.ppm','.pgm','.raw'):
            command = ['magick'] if shutil.which('magick') else ['convert']
            data = subprocess.check_output([*command,str(path),'-depth','16','rgba:-'],stderr=subprocess.DEVNULL)
            kind = 'rgba16'
        files[str(path.relative_to(work/'out'))] = dict(sha256=hashlib.sha256(data).hexdigest(),size=len(data),kind=kind)
    return dict(exit=p.returncode, files=files, stdout=stable_text(p.stdout,case['text']))
