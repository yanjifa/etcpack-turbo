#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Benchmark any image directory; optionally compare complete reference outputs."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
import os
from pathlib import Path
import shutil
import statistics
import subprocess
import tempfile
import time

ROOT = Path(__file__).resolve().parents[1]
IMAGE_SUFFIXES = {'.png','.jpg','.jpeg','.ppm','.pgm','.tga','.bmp','.tif','.tiff'}


def artifact_manifest(directory):
    return {str(p.relative_to(directory)): {'sha256':hashlib.sha256(p.read_bytes()).hexdigest(),'size':p.stat().st_size}
            for p in sorted(directory.rglob('*')) if p.is_file()}


def production_flags(source, codec):
    flags = ['-s','slow','-c',codec]
    alpha = source.suffix.lower() not in ('.jpg','.jpeg')
    return flags + (['-aa'] if alpha and codec == 'etc1' else ['-f','RGBA' if alpha else 'RGB'] if codec == 'etc2' else [])


def equal_artifacts(left, right):
    a,b = artifact_manifest(left),artifact_manifest(right)
    return bool(a) and a == b


def run_batch(binary, sources, work, concurrency=1, repeats=1, codecs=('etc1','etc2'), flags=None, backend='cpu'):
    """One texture occupies one worker; its codec commands run sequentially."""
    work = work.resolve()
    work.mkdir(parents=True,exist_ok=False)
    def texture(item):
        index,source = item
        rows = []
        for codec in codecs:
            for repeat in range(repeats):
                cwd = work/f'{index:04d}-{codec}-{repeat}'
                cwd.mkdir()
                output = cwd/'out'
                output.mkdir()
                temporary = cwd/'tmp'
                temporary.mkdir()
                environment = dict(os.environ, ETCPACK_BACKEND=backend,
                                   TMPDIR=str(temporary),MAGICK_TEMPORARY_PATH=str(temporary))
                environment.pop('ETCPACK_CACHE_DIR',None)
                argv = [str(binary),str(source),str(output),*(flags if flags is not None else production_flags(source,codec))]
                start = time.perf_counter()
                result = subprocess.run(argv,cwd=cwd,env=environment,capture_output=True,timeout=3600)
                elapsed = time.perf_counter()-start
                (cwd/'stdout.txt').write_bytes(result.stdout)
                (cwd/'stderr.txt').write_bytes(result.stderr)
                artifacts = artifact_manifest(output)
                if result.returncode or not artifacts:
                    raise RuntimeError(f'encoder failed for {source.name} ({codec}); see {cwd}')
                rows.append(dict(image=index,codec=codec,repeat=repeat,seconds=elapsed,artifacts=artifacts))
        return rows
    start = time.perf_counter()
    with ThreadPoolExecutor(max_workers=concurrency) as executor:
        jobs = [row for rows in executor.map(texture,enumerate(sources)) for row in rows]
    return dict(wall_seconds=time.perf_counter()-start,jobs=jobs,
                median_command_seconds=statistics.median(row['seconds'] for row in jobs))


def compare_runs(left,right):
    key = lambda row:(row['image'],row['codec'],row['repeat'])
    a = {key(row):row['artifacts'] for row in left['jobs']}
    b = {key(row):row['artifacts'] for row in right['jobs']}
    return bool(a) and a == b


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('images',type=Path,help='directory scanned recursively')
    parser.add_argument('--candidate',type=Path,default=ROOT/'build/bin/etcpack')
    parser.add_argument('--reference',type=Path,default=os.environ.get('ETCPACK_ORACLE'))
    parser.add_argument('--output',type=Path,default=ROOT/'build/bench')
    parser.add_argument('--concurrency',type=int,default=1)
    parser.add_argument('--repeats',type=int,default=1)
    parser.add_argument('--codec',choices=('etc1','etc2','both'),default='both')
    parser.add_argument('--backend',choices=('cpu','auto','metal'),default='cpu')
    parser.add_argument('--flags',help='override encoding flags, e.g. --flags="-c etc2 -f RGB -s slow"')
    args = parser.parse_args()
    if args.concurrency < 1 or args.repeats < 1: parser.error('concurrency and repeats must be positive')
    sources = sorted(p.resolve() for p in args.images.rglob('*') if p.is_file() and p.suffix.lower() in IMAGE_SUFFIXES)
    if not sources: parser.error('no supported images found')
    import shlex
    flags = shlex.split(args.flags) if args.flags is not None else None
    if flags is not None and args.codec == 'both': parser.error('--flags requires --codec etc1 or etc2')
    codecs = ('etc1','etc2') if args.codec == 'both' else (args.codec,)
    args.output.mkdir(parents=True,exist_ok=True)
    work = Path(tempfile.mkdtemp(prefix='run-',dir=args.output.resolve()))
    report = dict(images=[str(p.relative_to(args.images.resolve())) for p in sources],
                  concurrency=args.concurrency,repeats=args.repeats,backend=args.backend)
    for role,binary in [('candidate',args.candidate),('reference',args.reference)]:
        if binary:
            report[role] = run_batch(binary.resolve(),sources,work/role,args.concurrency,args.repeats,codecs,flags,args.backend)
    if args.reference:
        report['byte_identical'] = compare_runs(report['candidate'],report['reference'])
        report['speedup'] = report['reference']['wall_seconds']/report['candidate']['wall_seconds']
    (work/'report.json').write_text(json.dumps(report,indent=2)+'\n')
    print(json.dumps({k:v for k,v in report.items() if k not in ('candidate','reference','images')},indent=2))
    print(f"Candidate: {report['candidate']['wall_seconds']:.3f} s; report: {work/'report.json'}")
    if args.reference and not report['byte_identical']: raise SystemExit('reference output mismatch')

if __name__ == '__main__': main()
