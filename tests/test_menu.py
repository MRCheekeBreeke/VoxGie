import os, subprocess, sys, tempfile
from pathlib import Path
with tempfile.TemporaryDirectory() as d:
    env={**os.environ,'SDL_VIDEODRIVER':'dummy'}; p=Path(d)
    def run(*args):
        r=subprocess.run([sys.argv[1],'--world',str(p/'world'),'--settings',str(p/'settings'),'--smoke',str(p/'shot.ppm'),'--smoke-seconds','4',*args],env=env,capture_output=True,timeout=20)
        assert r.returncode==0, r.stderr.decode(errors='replace')
        return r.stdout
    run('--menu-smoke')
    assert 'clouds 0' in (p/'settings').read_text().splitlines()
    run('--experimental-smoke')
    assert 'lod_distant_x2 1' in (p/'settings').read_text().splitlines()
    assert b'LOADING READY 36/36' in run('--loading-smoke')
    print('Main menu settings/experimental/solo and loading stages passed')
