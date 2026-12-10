# SPDX-License-Identifier: Apache-2.0
"""Optional user-supplied images: serial/parallel and optional reference equality."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/'tools'))
from bench import IMAGE_SUFFIXES, artifact_manifest, production_flags

class SampleImages(unittest.TestCase):
    def test_user_images(self):
        directory = os.environ.get('ETCPACK_SAMPLE_DIR')
        if not directory: self.skipTest('set ETCPACK_SAMPLE_DIR to test your images')
        sources = sorted(p.resolve() for p in Path(directory).rglob('*') if p.is_file() and p.suffix.lower() in IMAGE_SUFFIXES)
        self.assertTrue(sources,'ETCPACK_SAMPLE_DIR has no supported images')
        binary = Path(os.environ.get('ETCPACK_CANDIDATE',ROOT/'build/bin/etcpack')).resolve()
        reference = os.environ.get('ETCPACK_ORACLE')
        with tempfile.TemporaryDirectory(prefix='etcpack-samples-') as name:
            work = Path(name)
            for index,source in enumerate(sources):
                for codec in ('etc1','etc2'):
                    expected = None
                    roles = [('serial',binary,'1'),('parallel',binary,str(min(4,os.cpu_count() or 1)))]
                    if reference: roles.append(('reference',Path(reference).resolve(),'1'))
                    for role,executable,threads in roles:
                        output = work/f'{index}-{codec}-{role}'
                        output.mkdir()
                        p = subprocess.run([str(executable),str(source),str(output),*production_flags(source,codec)],cwd=output,
                                           env=dict(os.environ,ETCPACK_BACKEND='cpu',ETCPACK_THREADS=threads),capture_output=True,timeout=900)
                        with self.subTest(image=source.name,codec=codec,role=role):
                            self.assertEqual(p.returncode,0,p.stdout+p.stderr)
                            actual = artifact_manifest(output)
                            self.assertTrue(actual)
                            if expected is not None: self.assertEqual(actual,expected)
                            expected = actual

if __name__ == '__main__': unittest.main()
