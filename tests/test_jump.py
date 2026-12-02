import os, subprocess, sys, tempfile
from pathlib import Path
with tempfile.TemporaryDirectory() as directory:
    result=subprocess.run([sys.argv[1],'--world',str(Path(directory)/'world'),
                           '--settings',str(Path(directory)/'settings'),
                           '--smoke',str(Path(directory)/'jump.ppm'),
                           '--smoke-seconds','6','--jump-smoke'],
                          env={**os.environ,'SDL_VIDEODRIVER':'dummy'},capture_output=True,timeout=30)
    assert result.returncode==0, result.stderr.decode(errors='replace')
    print('Space key jumps and lands:',result.stdout.decode(errors='replace').strip())
