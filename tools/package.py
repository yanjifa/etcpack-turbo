#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Package an arm64 build with its Apache notices and Ericsson SLA; no Git required."""
import argparse
import gzip
import hashlib
import io
import json
import os
from pathlib import Path
import re
import subprocess
import tarfile

ROOT = Path(__file__).resolve().parents[1]

def digest(data): return hashlib.sha256(data).hexdigest()

def package(build,destination,version=None):
    members = {}
    for name in ('etcpack','etcpack-core'):
        path = build/'bin'/name
        arch = subprocess.check_output(['lipo','-archs',str(path)],text=True).strip()
        if arch != 'arm64': raise RuntimeError(f'{name}: expected arm64, got {arch}')
        commands = subprocess.check_output(['otool','-l',str(path)],text=True)
        versions = re.findall(r'\bminos\s+(\d+(?:\.\d+)*)',commands)
        if not versions or any(tuple(map(int,(v+'.0.0').split('.')[:3])) > (13,0,0) for v in versions):
            raise RuntimeError(f'{name}: unsupported deployment target {versions}')
        members['bin/'+name] = (path.read_bytes(),0o755)
    for name in ('LICENSE','NOTICE','README.md','README.zh-CN.md'):
        members[name] = ((ROOT/name).read_bytes(),0o644)
    for path in sorted((ROOT/'docs').glob('*.md')):
        members['docs/'+path.name] = (path.read_bytes(),0o644)
    manifest = ROOT/'core/vendor/ericsson/provenance.json'
    members['licenses/ericsson-provenance.json'] = (manifest.read_bytes(),0o644)
    licence = (build/'core/ericsson-source/licence.txt').read_bytes()
    expected = json.loads(manifest.read_text())['files']['licence.txt']['sha256']
    if digest(licence) != expected: raise RuntimeError('Ericsson licence SHA-256 mismatch')
    members['licenses/Ericsson-SLA.txt'] = (licence,0o644)
    members['SHA256SUMS'] = (''.join(f'{digest(data)}  {name}\n' for name,(data,_) in sorted(members.items())).encode(),0o644)
    epoch = int(os.environ.get('SOURCE_DATE_EPOCH','0'))
    prefix = f'etcpack-turbo-{version}-macos-arm64' if version else 'etcpack-turbo-macos-arm64'
    destination.mkdir(parents=True,exist_ok=True)
    archive = destination/(prefix+'.tar.gz')
    with archive.open('wb') as raw, gzip.GzipFile(filename='',mode='wb',fileobj=raw,mtime=0) as zipped, tarfile.open(fileobj=zipped,mode='w') as tar:
        for name,(data,mode) in sorted(members.items()):
            info = tarfile.TarInfo(prefix+'/'+name)
            info.size=len(data); info.mode=mode; info.mtime=epoch
            tar.addfile(info,io.BytesIO(data))
    with tarfile.open(archive,'r:gz') as tar:
        actual = {m.name[len(prefix)+1:]:tar.extractfile(m).read() for m in tar.getmembers()}
        if actual != {name:data for name,(data,_) in members.items()}: raise RuntimeError('archive round-trip mismatch')
    (destination/'SHA256SUMS').write_text(f'{digest(archive.read_bytes())}  {archive.name}\n')
    print(archive)

if __name__ == '__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--build',type=Path,default=ROOT/'build')
    parser.add_argument('--output',type=Path,default=ROOT/'dist')
    parser.add_argument('--version',help='embed a version label (e.g. v0.1.0) in the archive name')
    args=parser.parse_args()
    package(args.build.resolve(),args.output.resolve(),args.version)
