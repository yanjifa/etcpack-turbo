#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Maintainer only: regenerate synthetic golden data using ETCPACK_ORACLE."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/'tests'))
from fixtures import create
from golden_cases import cases, signature


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, default=ROOT/'tests/golden.json')
    args = parser.parse_args()
    reference = os.environ.get('ETCPACK_ORACLE')
    if not reference: parser.error('ETCPACK_ORACLE must point to the original ETCPACK v4.0.1 binary')
    reference = Path(reference).resolve()
    digest = hashlib.sha256(reference.read_bytes()).hexdigest()
    if digest != '2e60f02a47a4d3f9baa404307bcd979a651766b11a8d3f2e935a5bc9db1a987a':
        parser.error('ETCPACK_ORACLE SHA-256 differs from the verified v4.0.1 reference')
    records = {}
    with tempfile.TemporaryDirectory(prefix='etcpack-golden-') as directory:
        work = Path(directory)
        create(work)
        corpus = cases()
        for i,case in enumerate(corpus,1):
            records[case['name']] = signature(reference,case,work)
            if i%25 == 0: print(f'{i}/{len(corpus)} cases',flush=True)
    args.output.write_text(json.dumps(dict(schema=1,reference_sha256=digest,cases=records),ensure_ascii=False,sort_keys=True,separators=(',',':'))+'\n')
    print(f'Wrote {len(records)} cases to {args.output}')

if __name__ == '__main__': main()
