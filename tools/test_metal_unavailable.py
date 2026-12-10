# SPDX-License-Identifier: Apache-2.0
"""A disabled backend must reject covered H work but preserve unsupported CPU work."""
import json, os, pathlib, subprocess, tempfile, unittest
ROOT=pathlib.Path(__file__).resolve().parents[1]
CORE=pathlib.Path(os.environ.get('ETCPACK_CORE',ROOT/'build/bin/etcpack-core'))
class UnavailableTest(unittest.TestCase):
    def test_supported_h_search_requires_backend(self):
        self.check_cases(supported=True)
    def test_unsupported_encodes_and_decode_do_not_require_device(self):
        self.check_cases(supported=False)
    def check_cases(self,supported):
        with tempfile.TemporaryDirectory(prefix='etcpack-no-metal-') as name:
            root=pathlib.Path(name);rgb=root/'rgb';rgb.write_bytes(bytes((i*73)%256 for i in range(48)))
            alpha=root/'alpha';alpha.write_bytes(bytes((i*17)%256 for i in range(32)))
            cases=[('etc2','RGB','slow'),('etc1','RGB','slow')] if supported else [('etc2','RGB','fast'),('etc1','RGB','fast'),('etc2','R','slow')]
            for codec,fmt,speed in cases:
                target=root/(codec+fmt+speed+'.pkm')
                args=['--encode-planes','4','4',str(rgb) if fmt!='R' else '-',str(alpha) if fmt=='R' else '-',str(target),codec,fmt,speed,'perceptual']
                p=subprocess.run([str(CORE),*args],env={**os.environ,'ETCPACK_BACKEND':'metal'},capture_output=True)
                with self.subTest(codec=codec,format=fmt,speed=speed):
                    self.assertEqual(p.returncode,1 if supported else 0,p.stderr.decode())
                    stats=[json.loads(line.split(b'] ',1)[1]) for line in p.stderr.splitlines() if line.startswith(b'[etcpack-metal] ')]
                    self.assertEqual(len(stats),1);self.assertEqual(stats[0]['dispatches'],0)
                    if supported:self.assertIn(b'no Metal backend',p.stderr)
            if not supported:
                target=root/'etc2RGBfast.pkm'
                p=subprocess.run([str(CORE),'--decode-planes',str(target),str(root/'decoded'),'-',str(root/'meta')],env={**os.environ,'ETCPACK_BACKEND':'metal'},capture_output=True)
                self.assertEqual(p.returncode,0,p.stderr.decode());self.assertEqual(len((root/'decoded').read_bytes()),48)
                p=subprocess.run([str(CORE),'--encode-planes','4','4',str(rgb),'-',str(root/'bad.pkm'),'etc2','RGB','fast','perceptual'],env={**os.environ,'ETCPACK_BACKEND':'bogus'},capture_output=True)
                self.assertEqual(p.returncode,1);self.assertIn(b'ETCPACK_BACKEND must be',p.stderr)
if __name__=='__main__':unittest.main()
