import os, subprocess, sys, tempfile
from pathlib import Path
with tempfile.TemporaryDirectory() as directory:
    settings=Path(directory)/'settings.cfg'; world=Path(directory)/'world'; image=Path(directory)/'graphics.ppm'
    args=[sys.argv[1],'--world',str(world),'--settings',str(settings),'--smoke',str(image),'--smoke-seconds','6','--graphics-smoke']
    result=subprocess.run(args,env={**os.environ,'SDL_VIDEODRIVER':'dummy'},capture_output=True,timeout=30)
    assert result.returncode==0, result.stderr.decode(errors='replace')
    text=settings.read_text().splitlines()
    assert 'distance 1024' in text and 'total_distance 4' in text and 'resolution 400' in text and 'fullscreen 1' in text and 'opengl_present 0' in text, text
    assert image.stat().st_size>10000
    # Loading valid settings (including extended LOD total_distance, LOD_DISTANT_X2, sensitivity & custom keybinds) should start cleanly.
    settings.write_text('\n'.join(line if not line.startswith('total_distance ') else 'total_distance 2048' for line in text)+'\nlod_distant_x2 1\nmouse_sensitivity 175\nbind_inventory 105\nbind_attack -3\n')
    result=subprocess.run([sys.argv[1],'--world',str(world),'--settings',str(settings),'--smoke',str(image)],env={**os.environ,'SDL_VIDEODRIVER':'dummy'},capture_output=True,timeout=30)
    assert result.returncode==0,result.stderr.decode(errors='replace')
    print('Dummy fullscreen scaled click, slider and persisted settings passed')
