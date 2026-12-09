import os, subprocess, sys, tempfile
from pathlib import Path
with tempfile.TemporaryDirectory() as d:
    env={**os.environ,'SDL_VIDEODRIVER':'dummy'}; p=Path(d)
    def run(*args):
        r=subprocess.run([sys.argv[1],'--world',str(p/'world'),'--settings',str(p/'settings'),'--smoke',str(p/'shot.ppm'),'--smoke-seconds','4',*args],env=env,capture_output=True,timeout=20)
        assert r.returncode==0, r.stderr.decode(errors='replace')
        return r.stdout
    run('--menu-smoke')
    cfg_lines = set((p/'settings').read_text().splitlines())
    assert 'clouds 0' in cfg_lines, cfg_lines
    assert 'fov 110' in cfg_lines, cfg_lines
    assert 'lighting_quality 0' in cfg_lines, cfg_lines
    assert 'view_bobbing 0' in cfg_lines, cfg_lines
    assert 'entity_shadows 0' in cfg_lines, cfg_lines
    assert any(line.startswith('audio_players ') and int(line.split()[1]) < 40 for line in cfg_lines), cfg_lines
    assert 'language zh' in cfg_lines, cfg_lines
    assert 'mouse_invert_y 1' in cfg_lines, cfg_lines
    assert 'log_categories 29' in cfg_lines, cfg_lines
    assert any(line.startswith('bind_alt_forward ') and int(line.split()[1]) > (1 << 25) for line in cfg_lines), cfg_lines
    run('--experimental-smoke')
    exp_cfg = set((p/'settings').read_text().splitlines())
    assert 'lod_distant_x2 1' in exp_cfg and 'no_sharp_cubes 1' in exp_cfg, exp_cfg
    assert b'LOADING READY 36/36' in run('--loading-smoke')
    print('Main menu settings/video/sounds/language/controls/logging/experimental/solo and loading stages passed')
