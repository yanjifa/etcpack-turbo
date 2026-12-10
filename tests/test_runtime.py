# SPDX-License-Identifier: Apache-2.0
"""Verify native-only deployment and encoding with oracle lookup unavailable."""
import os
from pathlib import Path
import platform
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
CORE = Path(os.environ.get('ETCPACK_CORE', ROOT / 'build/bin/etcpack-core'))
CANDIDATE = Path(os.environ.get('ETCPACK_CANDIDATE', ROOT / 'build/bin/etcpack'))


class NativeRuntime(unittest.TestCase):
    @unittest.skipUnless(platform.system() == 'Darwin', 'Mach-O deployment check')
    def test_runtime_executables_are_arm64_only_and_have_no_oracle_dependency(self):
        for binary in (CANDIDATE, CORE):
            with self.subTest(binary=binary):
                info = subprocess.check_output(['file', str(binary)], text=True)
                self.assertIn('arm64', info)
                self.assertNotIn('x86', info)
                self.assertNotIn('universal', info)
                libraries = subprocess.check_output(['otool', '-L', str(binary)], text=True)
                self.assertNotIn('x86', libraries)
                self.assertNotIn('Rosetta', libraries)
                for row in libraries.splitlines()[1:]:
                    dependency = row.strip().split(' (',1)[0]
                    self.assertTrue(dependency.startswith(('/System/Library/','/usr/lib/')),
                                    'unexpected non-system runtime dependency: '+dependency)

    def test_cli_encodes_and_decodes_without_a_colocated_helper(self):
        with tempfile.TemporaryDirectory() as name:
            work = Path(name)
            binary = work/'etcpack'
            shutil.copy2(CANDIDATE,binary)
            source = work/'black.ppm'
            source.write_bytes(b'P6\n4 4\n255\n'+bytes(48))
            environment = dict(os.environ,ETCPACK_BACKEND='cpu')
            for key in ('ETCPACK_CORE','ETCPACK_ORACLE'):
                environment.pop(key,None)
            for argv in (['black.ppm','out','-s','slow'],['out/black.pkm','decoded','-ext','PPM']):
                p = subprocess.run([str(binary),*argv],cwd=work,env=environment,capture_output=True)
                self.assertEqual(p.returncode,0,p.stdout+p.stderr)
            self.assertEqual((work/'decoded/black.ppm').read_bytes(),source.read_bytes())

    def test_raw_encoding_runs_without_oracle_or_external_commands(self):
        with tempfile.TemporaryDirectory() as name:
            root = Path(name)
            rgb = root / 'rgb'
            rgb.write_bytes(bytes([0, 0, 0]) * 16)
            target = root / 'out.pkm'
            env = {**os.environ, 'PATH': '/nonexistent', 'ETCPACK_BACKEND': 'cpu'}
            env.pop('ETCPACK_ORACLE', None)
            result = subprocess.run([str(CORE), '--encode-planes', '4', '4',
                                     str(rgb), '-', str(target), 'etc2', 'RGB', 'slow', 'perceptual'],
                                    env=env, capture_output=True, timeout=30)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertEqual(target.read_bytes()[:16], b'PKM 20\x00\x01\x00\x04\x00\x04\x00\x04\x00\x04')


if __name__ == '__main__':
    unittest.main()
