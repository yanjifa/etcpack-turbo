# SPDX-License-Identifier: Apache-2.0
"""Exercise the real CMake fetch verifier using build-local upstream files."""
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
VERIFIED = Path(os.environ.get('ETCPACK_ERICSSON_VERIFIED_DIR',ROOT/'build/core/ericsson-source'))

class FetchVerification(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix='etcpack-fetch-')
        self.addCleanup(self.temp.cleanup)
        self.work = Path(self.temp.name)
        self.checkout = self.work/'checkout'
        (self.checkout/'source').mkdir(parents=True)
        self.manifest = json.loads((ROOT/'core/vendor/ericsson/provenance.json').read_text())['files']
        for name,record in self.manifest.items():
            shutil.copyfile(VERIFIED/name,self.checkout/record['upstream_path'])
        self.script = self.work/'verify.cmake'
        self.script.write_text('include("'+str(ROOT/'cmake/Ericsson.cmake')+'")\n')

    def configure(self,offline=True):
        args = ['cmake']
        if offline: args.append('-DETCPACK_ERICSSON_SOURCE_DIR='+str(self.checkout))
        return subprocess.run([*args,'-P',str(self.script)],cwd=self.work,capture_output=True,text=True)

    def test_offline_copies_verified_bytes_to_build_only(self):
        p = self.configure()
        self.assertEqual(p.returncode,0,p.stdout+p.stderr)
        for name,record in self.manifest.items():
            output = self.work/'ericsson-source'/name
            self.assertEqual(hashlib.sha256(output.read_bytes()).hexdigest(),record['sha256'])
            self.assertEqual(hashlib.sha256((self.checkout/record['upstream_path']).read_bytes()).hexdigest(),record['sha256'])
        # Cached verified files work without any network access or offline path.
        p = self.configure(offline=False)
        self.assertEqual(p.returncode,0,p.stdout+p.stderr)

    def test_modified_offline_file_is_rejected(self):
        (self.checkout/'source/etcpack.cxx').write_bytes(b'modified')
        p = self.configure()
        self.assertNotEqual(p.returncode,0)
        self.assertIn('SHA-256 mismatch',p.stderr)
        self.assertFalse((self.work/'ericsson-source/etcpack.cxx').exists())

    def test_missing_offline_file_is_actionable(self):
        (self.checkout/'source/etcpack.cxx').unlink()
        p = self.configure()
        self.assertNotEqual(p.returncode,0)
        self.assertIn('offline file missing',p.stderr)

    def test_modified_download_cache_is_rejected(self):
        self.assertEqual(self.configure().returncode,0)
        (self.work/'ericsson-source/etcpack.cxx').write_bytes(b'modified')
        p = self.configure(offline=False)
        self.assertNotEqual(p.returncode,0)
        self.assertIn('SHA-256 mismatch',p.stderr)

if __name__ == '__main__': unittest.main()
