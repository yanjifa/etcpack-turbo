# SPDX-License-Identifier: Apache-2.0
"""CLI, PSNR and decode differential coverage of the supplied 4.0.1 oracle.

Image containers with metadata are compared after decoding to RGBA16; binary
PPM/PGM and compressed artifacts are compared byte-for-byte. An oracle crash
on an option missing its value requires a safe candidate error, not a crash.
ETCPACK_CLI_REPORT optionally retains JSON command/status/hash observations.
"""
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import tempfile
import unittest
import zlib

ROOT=Path(__file__).resolve().parents[1]
ORACLE=Path(os.environ.get('ETCPACK_ORACLE',''))
CANDIDATE=Path(os.environ.get('ETCPACK_CANDIDATE',ROOT/'build/bin/etcpack'))
EXTENSIONS=['PPM','PGM','JPG','JPEG','PNG','GIF','BMP','TIF','TIFF','PSD','TGA','RAW','PCT','SGI','XPM']
FORMATS=['R','R_signed','RG','RG_signed','RGB','RGBA1','RGBA8','RGBA']
RECORDS=[]


def rgba_png(width=5,height=3):
    def chunk(tag,data):return struct.pack('>I',len(data))+tag+data+struct.pack('>I',zlib.crc32(tag+data)&0xffffffff)
    raw=b''.join(b'\0'+bytes(v for x in range(width) for v in ((x*59+y*13)%256,(x*17+y*71)%256,(x*37+y*29)%256,(0,127,128,255,40)[x%5])) for y in range(height))
    return b'\x89PNG\r\n\x1a\n'+chunk(b'IHDR',struct.pack('>IIBBBBB',width,height,8,6,0,0,0))+chunk(b'IDAT',zlib.compress(raw))+chunk(b'IEND',b'')


class CliDecodeTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not ORACLE.is_file():raise unittest.SkipTest('operator oracle unavailable')
        assert hashlib.sha256(ORACLE.read_bytes()).hexdigest()=='2e60f02a47a4d3f9baa404307bcd979a651766b11a8d3f2e935a5bc9db1a987a'
        assert CANDIDATE.is_file(),f'missing candidate: {CANDIDATE}'
        cls.temp=tempfile.TemporaryDirectory(prefix='etcpack-cli-decode-');cls.work=Path(cls.temp.name);cls.serial=0
        cls.png=cls.work/'fixture.png';cls.png.write_bytes(rgba_png())
        cls.textures={}
        for fmt in FORMATS:
            wd=cls.work/('encode-'+fmt);wd.mkdir();out=wd/'out'
            p=subprocess.run([str(ORACLE),str(cls.png),str(out),'-f',fmt],cwd=wd,capture_output=True,timeout=60)
            assert p.returncode==0,(fmt,p.stdout,p.stderr)
            cls.textures[fmt]=out/'fixture.pkm'
    @classmethod
    def tearDownClass(cls):
        report=os.environ.get('ETCPACK_CLI_REPORT')
        if report:Path(report).write_text(json.dumps(RECORDS,indent=2))
        cls.temp.cleanup()
    def directories(self,label):
        type(self).serial+=1;base=self.work/f'{self.serial:04d}-{label}'
        result=[]
        for role in ['oracle','native']:
            wd=base/role;wd.mkdir(parents=True);(wd/'out').mkdir()
            (wd/'sample.png').write_bytes(rgba_png())
            for name,size,value in [('a.ppm',4,0),('b.ppm',4,1),('small.ppm',1,0)]:
                (wd/name).write_bytes(f'P6\n{size} {size}\n255\n'.encode()+bytes([value]*(size*size*3)))
            result.append(wd)
        return result
    def invoke(self,binary,args,wd):
        p=subprocess.run([str(binary),*map(str,args)],cwd=wd,capture_output=True,timeout=90)
        artifacts={str(f.relative_to(wd/'out')):f.read_bytes() for f in (wd/'out').rglob('*') if f.is_file()}
        RECORDS.append({'binary':str(binary),'args':list(map(str,args)),'exit':p.returncode,'stdout':p.stdout.decode(errors='replace'),'stderr':p.stderr.decode(errors='replace'),'artifacts':{n:hashlib.sha256(data).hexdigest() for n,data in artifacts.items()}})
        return p,artifacts
    def test_cli_parse_and_exit_contract(self):
        # Changes to flag consumption, validation precedence, aliases or exit codes
        # must be visible here even when they do not alter an output texture.
        cases=[[],['-version'],['-help'],['-h'],['-unknown'],['sample.png'],
          ['-s','fast','sample.png','out'],['sample.png','-v','out'],
          ['sample.png','out','other'],['sample.png','out','-v','on'],
          ['sample.png','out','-version'],['sample.png','out','-unknown'],
          ['sample.png','out','-unknown','value'],['sample.png','out','-s','FAST'],
          ['sample.png','out','-e','bad'],['sample.png','out','-c','ETC1'],
          ['sample.png','out','-f','rgb'],['sample.png','out','-f','sRGB'],
          ['sample.png','out','-ext','png'],['sample.png','out','-ext','bad'],
          ['sample.png','out','-aa'],['sample.png','out','-as'],['sample.png','out','-ar'],
          ['sample.png','out','-c','etc1','-f','RGBA'],
          ['missing.png','out'],['a','out'],['sample.png','missing/out'],
          ['sample.png','out','-s'],['sample.png','out','-f'],['sample.png','out','-ext'],
          ['sample.png','out','-e'],['sample.png','out','-c']]
        for args in cases:
            with self.subTest(args=args):
                left,right=self.directories('parse');expected,_=self.invoke(ORACLE,args,left);actual,_=self.invoke(CANDIDATE,args,right)
                if expected.returncode<0:
                    self.assertGreater(actual.returncode,0,'candidate must safely reject missing option values')
                else:self.assertEqual(actual.returncode,expected.returncode,(args,expected.stdout,actual.stdout,actual.stderr))
                if args not in [['sample.png','out','-s'],['sample.png','out','-f'],['sample.png','out','-ext'],['sample.png','out','-e'],['sample.png','out','-c']]:
                    if args==['-help']:
                        historical,separator,extension=actual.stdout.partition(b'\nNative backend controls:\n')
                        self.assertTrue(separator)
                        self.assertEqual(historical,expected.stdout)
                        self.assertIn(b'ETCPACK_BACKEND=cpu|auto|metal (default: cpu)',extension)
                    else:self.assertEqual(actual.stdout,expected.stdout)
                    if args!=['sample.png','missing/out']:
                        self.assertEqual(actual.stderr,expected.stderr)
    def test_compressed_source_extension_routing(self):
        for suffix in ['pkm','PKM','pkmfoo','PKMfoo','PkM','ktxfoo']:
            with self.subTest(suffix=suffix):
                left,right=self.directories('routing')
                for wd in [left,right]:shutil.copy2(self.textures['RGB'],wd/('sample.'+suffix))
                expected,art=self.invoke(ORACLE,['sample.'+suffix,'out'],left)
                actual,new=self.invoke(CANDIDATE,['sample.'+suffix,'out'],right)
                self.assertEqual(actual.returncode,expected.returncode,(expected.stdout,actual.stdout,actual.stderr))
                self.assertEqual(new,art)
    def test_valid_cli_aliases_and_last_option_wins(self):
        cases=[['-s','medium'],['-c','etc'],['-f','RGBA8'],['-s','slow','-s','fast'],
          ['-c','etc1','-aa','-as'],['-c','etc1','-as','-aa'],['-c','etc1','-aa','-ar'],
          ['-c','etc2','-c','etc1'],['-f','R_signed','-f','R'],
          ['-f','RG_signed','-f','RG'],['-quiet','-progress'],['-v'],
          ['-ext','PNG'],['-f','RGBA','-f','RGB']]
        for flags in cases:
            with self.subTest(flags=flags):
                left,right=self.directories('valid');expected,art=self.invoke(ORACLE,['sample.png','out',*flags],left);actual,new=self.invoke(CANDIDATE,['sample.png','out',*flags],right)
                self.assertEqual(actual.returncode,expected.returncode,actual.stderr)
                self.assertEqual(new,art)
                if '-quiet' in flags:self.assertEqual(actual.stdout,expected.stdout)
    def test_psnr_file_arguments_and_values(self):
        cases=[['a.ppm','a.ppm','-p'],['a.ppm','b.ppm','-p'],['a.ppm','small.ppm','-p'],
          ['a.ppm','missing.ppm','-p'],['a.ppm','out','-p'],['-p','a.ppm','b.ppm'],
          ['a.ppm','b.ppm','-p','-c','etc1','-f','RGBA'],
          ['a.ppm','b.ppm','-p','-quiet'],['a.ppm','b.ppm','-p','-v'],
          ['a.ppm','b.ppm','-p','-v','-quiet']]
        metrics=re.compile(rb'(RMSE|PSNR):\s*([^\r\n]+)')
        for args in cases:
            with self.subTest(args=args):
                left,right=self.directories('psnr');expected,art=self.invoke(ORACLE,args,left);actual,new=self.invoke(CANDIDATE,args,right)
                self.assertEqual(actual.returncode,expected.returncode,(expected.stdout,actual.stdout,actual.stderr))
                self.assertEqual(new,art)
                self.assertEqual(metrics.findall(actual.stdout),metrics.findall(expected.stdout),(expected.stdout,actual.stdout))
    @staticmethod
    def normalized_diagnostics(output):
        output=re.sub(rb'\[malitc-4\]Compression time: [^\r\n]*',b'[malitc-4]Compression time: <TIME> ms',output)
        return re.sub(rb'It took \d+ milliseconds to uncompress\.',b'It took <TIME> milliseconds to uncompress.',output)
    def test_verbose_alpha_modes_and_containers(self):
        cases=[['-c','etc1'],['-s','medium'],['-s','slow','-e','nonperceptual'],
               ['-c','etc1','-aa'],['-c','etc1','-as'],['-c','etc1','-ar'],
               ['-ktx'],['-mipmaps'],['-mipmaps','-ktx'],
               *[['-c','etc1',mode,'-mipmaps',*container] for mode in ['-aa','-as','-ar'] for container in [[],['-ktx']]]]
        for flags in cases:
            with self.subTest(flags=flags):
                left,right=self.directories('verbose-extra')
                expected,_=self.invoke(ORACLE,['sample.png','out','-v',*flags],left)
                actual,_=self.invoke(CANDIDATE,['sample.png','out','-v',*flags],right)
                self.assertEqual(actual.returncode,expected.returncode,actual.stderr)
                self.assertEqual(self.normalized_diagnostics(actual.stdout),self.normalized_diagnostics(expected.stdout))
    def test_structured_metrics_and_output_flags(self):
        marker=re.compile(rb'\[malitc-(\d+)\]([^\r\n]*)')
        def stable_markers(output):
            result=[]
            for number,text in marker.findall(output):
                if number==b'4':continue  # elapsed wall-clock milliseconds
                if number==b'1':text=text.split(b'Output file:')[0]
                result.append((number,text))
            return result
        for width,height in [(4,4),(5,3)]:
            for fmt in ['RGB','RGBA1','RGBA8','R','RG','R_signed','RG_signed']:
                for flags in [[],['-quiet'],['-progress'],['-v'],['-quiet','-v','-progress']]:
                    with self.subTest(size=(width,height),format=fmt,flags=flags):
                        left,right=self.directories('metrics')
                        for wd in [left,right]:(wd/'sample.png').write_bytes(rgba_png(width,height))
                        expected,_=self.invoke(ORACLE,['sample.png','out','-f',fmt,*flags],left)
                        actual,_=self.invoke(CANDIDATE,['sample.png','out','-f',fmt,*flags],right)
                        self.assertEqual(actual.returncode,expected.returncode,actual.stderr)
                        self.assertEqual(stable_markers(actual.stdout),stable_markers(expected.stdout))
                        if '-v' in flags:
                            self.assertEqual(self.normalized_diagnostics(actual.stdout),self.normalized_diagnostics(expected.stdout))
                        decode_args=[left/'out/sample.pkm','decoded','-ext','PNG',*flags]
                        expected,_=self.invoke(ORACLE,decode_args,left)
                        actual,_=self.invoke(CANDIDATE,decode_args,right)
                        self.assertEqual(actual.returncode,expected.returncode,actual.stderr)
                        self.assertEqual(stable_markers(actual.stdout),stable_markers(expected.stdout))
                        if '-v' in flags:
                            self.assertEqual(self.normalized_diagnostics(actual.stdout),self.normalized_diagnostics(expected.stdout))
    def test_decode_every_format_and_extension(self):
        for fmt in FORMATS:
            for ext in EXTENSIONS:
                with self.subTest(format=fmt,extension=ext):
                    left,right=self.directories('decode');source=self.textures[fmt]
                    expected,art=self.invoke(ORACLE,[source,'out','-ext',ext],left)
                    actual,new=self.invoke(CANDIDATE,[source,'out','-ext',ext],right)
                    self.assertEqual(actual.returncode,expected.returncode,(expected.stdout,expected.stderr,actual.stdout,actual.stderr))
                    self.assertEqual(set(new),set(art))
                    if expected.returncode:continue
                    for name,data in art.items():
                        if ext in ['PPM','PGM','RAW']:
                            self.assertEqual(new[name],data,(fmt,ext,name));continue
                        # PNG/TIFF/etc include writer-specific timestamps and paths.
                        a=left/'out'/name;b=right/'out'/name
                        def pixels(path):
                            p=subprocess.run(['magick',str(path),'-depth','16','rgba:-'],capture_output=True,timeout=30)
                            self.assertEqual(p.returncode,0,p.stderr);return p.stdout
                        self.assertEqual(pixels(a),pixels(b),(fmt,ext,name))

if __name__=='__main__':unittest.main()
