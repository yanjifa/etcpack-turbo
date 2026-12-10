# SPDX-License-Identifier: Apache-2.0
"""Independent area-filter arithmetic and mipmap count contracts."""
import pathlib,subprocess,tempfile,unittest,struct
ROOT=pathlib.Path(__file__).resolve().parents[1]
class ContainerMipmap(unittest.TestCase):
 @classmethod
 def setUpClass(cls):
  cls.tmp=tempfile.TemporaryDirectory();cls.work=pathlib.Path(cls.tmp.name);cls.exe=cls.work/'driver'
  sources=[ROOT/'src/container.cpp',ROOT/'src/mipmap.cpp']
  cls.missing=[str(x) for x in sources if not x.exists()]
  if not cls.missing:
   subprocess.run(['c++','-std=c++17','-O2','-ffp-contract=off','-I'+str(ROOT/'include'),str(ROOT/'tests/container_mipmap_driver.cpp'),*[str(x) for x in sources],'-o',str(cls.exe)],check=True)
 @classmethod
 def tearDownClass(cls):cls.tmp.cleanup()
 def run_driver(self,*args,success=True):
  self.assertFalse(self.missing,'Container and mipmap implementation is missing: '+', '.join(self.missing))
  p=subprocess.run([str(self.exe),*[str(x) for x in args]],capture_output=True,text=True)
  self.assertEqual(p.returncode==0,success,p.stderr)
  return p.stdout
 def test_mipmap_count_preserves_small_image_quirk(self):
  for w,h,n in [(1,1,1),(2,3,1),(3,3,1),(4,4,3),(5,3,3),(9,5,4),(1,16,5)]:
   with self.subTest(size=(w,h)):self.assertEqual(self.run_driver('count',w,h),str(n))
 def imagefile(self,w,h,bits,rgb,alpha):
  p=self.work/'image.bin';p.write_bytes(struct.pack('<5I',w,h,bits,len(rgb),len(alpha))+rgb+alpha);return p
 def test_rgba_filters_channels_independently_and_rounds_half_up(self):
  # Transparent red contributes equally to RGB, the four alphas average to127.5.
  p=self.imagefile(2,2,8,bytes([255,0,0,0,255,0,0,0,255,0,0,0]),bytes([0,255,255,0]));out=self.work/'rgba.bin';self.run_driver('sample',p,1,1,out);self.assertEqual(out.read_bytes(),bytes([64,64,64,128]))
 def test_16bit_big_endian_values_are_averaged_before_quantization(self):
  rgb=b''.join(struct.pack('>H',v) for v in [0,65535,123,1,65534,124,2,65533,125,3,65532,126]);alpha=b''.join(struct.pack('>H',v) for v in [0,1,2,3]);p=self.imagefile(2,2,16,rgb,alpha);out=self.work/'16.bin';self.run_driver('sample',p,1,1,out);self.assertEqual(out.read_bytes(),struct.pack('>4H',2,65534,125,2))

if __name__=='__main__':unittest.main()
