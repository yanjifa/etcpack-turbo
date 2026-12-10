# SPDX-License-Identifier: Apache-2.0
"""Image I/O must work with the ImageMagick 7 unified command alone on PATH."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest
from fixtures import png

ROOT = Path(__file__).resolve().parents[1]

class ImageMagickCommand(unittest.TestCase):
    def test_magick_only_path_encodes_and_decodes_alpha(self):
        with tempfile.TemporaryDirectory() as directory:
            work = Path(directory)
            commands = work/'commands'
            commands.mkdir()
            magick = shutil.which('magick')
            if not magick: self.skipTest('ImageMagick 6 installation; legacy commands tested by golden suite')
            (commands/'magick').symlink_to(magick)
            source = work/'source.png'
            png(source,5,3)
            binary = Path(os.environ.get('ETCPACK_CANDIDATE',ROOT/'build/bin/etcpack'))
            env = dict(os.environ, PATH=str(commands), ETCPACK_BACKEND='cpu')
            for argv in ([str(source),'encoded','-f','RGBA'],['encoded/source.pkm','decoded','-ext','PNG']):
                p = subprocess.run([str(binary),*argv],cwd=work,env=env,capture_output=True)
                self.assertEqual(p.returncode,0,p.stdout+p.stderr)
            self.assertTrue((work/'decoded/source.png').is_file())

if __name__ == '__main__': unittest.main()
