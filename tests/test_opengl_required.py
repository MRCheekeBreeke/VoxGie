import os, subprocess, sys, tempfile
from pathlib import Path
with tempfile.TemporaryDirectory() as directory:
    root=Path(directory); (root/'settings').write_text('renderer 2\n')
    env={**os.environ,'SDL_VIDEODRIVER':'dummy','VK_ICD_FILENAMES':str(root/'absent.json'),'VK_DRIVER_FILES':str(root/'absent.json')}
    p=subprocess.run([sys.argv[1],'--world',str(root/'world'),'--settings',str(root/'settings'),'--smoke',str(root/'frame.ppm')],env=env,capture_output=True,timeout=30)
    assert p.returncode!=0,(p.stdout,p.stderr)
    assert b'No usable GPU renderer' in p.stderr and b'Vulkan:' not in p.stderr,(p.stdout,p.stderr)
    assert not (root/'frame.ppm').exists()
    p=subprocess.run([sys.argv[1],'--vk-smoke'],env=env,capture_output=True,timeout=10)
    assert p.returncode!=0 and b'Usage:' in p.stderr,(p.stdout,p.stderr)
    print('Legacy Vulkan setting requires OpenGL and does not attempt Vulkan')
