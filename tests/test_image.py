# SPDX-License-Identifier: Apache-2.0
import pathlib,subprocess,tempfile,unittest,sys,shutil
ROOT=pathlib.Path(__file__).resolve().parents[1]
from fixtures import png as fixture_png
def png(path,w,h): fixture_png(path,w,h,pattern='formula')
class ImageTests(unittest.TestCase):
 @classmethod
 def setUpClass(cls):
  cls.temp=tempfile.TemporaryDirectory();cls.base=pathlib.Path(cls.temp.name);cls.exe=cls.base/'image-driver'
  result=subprocess.run(['clang++','-std=c++17','-I',str(ROOT/'include'),str(ROOT/'tests/image_driver.cpp'),str(ROOT/'src/image.cpp'),str(ROOT/'src/process.cpp'),'-o',str(cls.exe)],capture_output=True,text=True)
  assert result.returncode==0,result.stderr
 @classmethod
 def tearDownClass(cls):cls.temp.cleanup()
 def check_image(self,w,h,bits):
  wd=self.base/f'{w}x{h}_{bits}';wd.mkdir();(wd/'scratch').mkdir();png(wd/'input.png',w,h)
  subprocess.run([str(self.exe),str(wd/'input.png'),str(wd/'scratch'),str(bits),str(wd/'out')],check=True,capture_output=True)
  rgb=bytes(v for y in range(h) for x in range(w) for v in ((x*59+y*13)%256,(x*17+y*71)%256,(x*37+y*29)%256))
  alpha=bytes((x*63+y*41)%256 for y in range(h) for x in range(w))
  if bits==16:rgb=bytes(v for b in rgb for v in (b,b));alpha=bytes(v for b in alpha for v in (b,b))
  head=lambda magic,hh:f'{magic}\n{w} {hh}\n{(1<<bits)-1}\n'.encode()
  self.assertEqual((wd/'out/loaded.ppm').read_bytes(),head('P6',h)+rgb)
  self.assertEqual((wd/'out/loaded.pgm').read_bytes(),head('P5',h)+alpha)
  self.assertEqual((wd/'out/saved.pgm').read_bytes(),head('P5',h)+alpha)
  gray=b''.join(alpha[i:i+bits//8]*3 for i in range(0,len(alpha),bits//8))
  self.assertEqual((wd/'out/alpha.ppm').read_bytes(),head('P6',h)+gray)
  self.assertEqual((wd/'out/atlas.ppm').read_bytes(),head('P6',h*2)+rgb+gray)
  ew=(w+3)//4*4;eh=(h+3)//4*4;s=3*bits//8
  padded=b''.join(rgb[(min(y,h-1)*w+min(x,w-1))*s:(min(y,h-1)*w+min(x,w-1)+1)*s] for y in range(eh) for x in range(ew))
  self.assertEqual((wd/'out/padded.bin').read_bytes(),padded)
  raw=subprocess.run([('magick' if shutil.which('magick') else 'convert'),str(wd/'out/saved.png'),'-depth','8','rgba:-'],check=True,capture_output=True).stdout
  self.assertEqual(raw,bytes(v for y in range(h) for x in range(w) for v in ((x*59+y*13)%256,(x*17+y*71)%256,(x*37+y*29)%256,(x*63+y*41)%256)))
 def test_direct_sixteen_bit_ppm_preserves_samples(self):
  wd=self.base/'direct16';wd.mkdir();(wd/'scratch').mkdir()
  rgb=bytes.fromhex('000000017fffffff1234abcd')
  (wd/'input.PPM').write_bytes(b'P6\n# source metadata\n2 1\n65535\n'+rgb)
  subprocess.run([str(self.exe),str(wd/'input.PPM'),str(wd/'scratch'),'16',str(wd/'out')],check=True,capture_output=True)
  self.assertEqual((wd/'out/loaded.ppm').read_bytes(),b'P6\n2 1\n65535\n'+rgb)
  subprocess.run([str(self.exe),str(wd/'input.PPM'),str(wd/'scratch'),'8',str(wd/'out8')],check=True,capture_output=True)
  self.assertEqual((wd/'out8/loaded.ppm').read_bytes(),b'P6\n2 1\n255\n'+rgb[::2])
 def test_r_uses_imagemagick_luminance(self):
  wd=self.base/'luminance';wd.mkdir();(wd/'scratch').mkdir();png(wd/'input.png',3,5)
  subprocess.run([str(self.exe),str(wd/'input.png'),str(wd/'scratch'),'16',str(wd/'out'),'gray'],check=True,capture_output=True)
  reference=subprocess.check_output([('magick' if shutil.which('magick') else 'convert'),str(wd/'input.png'),'pgm:-'])
  alpha=reference.split(b'\n',3)[3]
  self.assertEqual((wd/'out/loaded.pgm').read_bytes(),b'P5\n3 5\n65535\n'+bytes(v for a in alpha for v in (a,a)))
 def test_odd_transparent_image(self):self.check_image(3,5,8)
 def test_sixteen_bit_promotion(self):self.check_image(5,3,16)
if __name__=='__main__':unittest.main()
