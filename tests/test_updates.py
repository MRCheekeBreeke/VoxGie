import os, queue, re, socket, subprocess, sys, tempfile, threading, time
from pathlib import Path

with tempfile.TemporaryDirectory() as directory:
    image=Path(directory)/'frame.ppm'
    args=[sys.argv[1],'--world',str(Path(directory)/'world'),'--settings',str(Path(directory)/'settings'),
          '--smoke',str(image),'--smoke-seconds','5','--fly-smoke']
    game=subprocess.Popen(args,stdout=subprocess.PIPE,stderr=subprocess.PIPE,env={**os.environ,'SDL_VIDEODRIVER':'dummy'})
    try:
        lines=queue.Queue()
        def read_start():
            for _ in range(2): lines.put(game.stdout.readline().decode(errors='replace'))
        threading.Thread(target=read_start,daemon=True).start()
        port=None
        for _ in range(2):
            m=re.search(r'LOCAL SERVER PORT (\d+)',lines.get(timeout=10))
            if m: port=int(m.group(1)); break
        assert port
        # Let the client load the region, then alter one chunk from a second connection.
        time.sleep(1.5)
        with socket.create_connection(('127.0.0.1',port),timeout=3) as c:
            c.settimeout(3); c.sendall(b'SET 8 55 12 3\n'); assert c.makefile('rb').readline()==b'OK\n'
        out,err=game.communicate(timeout=20)
        assert game.returncode==0,err.decode(errors='replace')
        data=image.read_bytes(); magic, dimensions, maxval, pixels=data.split(b'\n',3)
        assert magic==b'P6' and dimensions==b'960 540' and maxval==b'255'
        i=(300*960+520)*3; r,g,b=pixels[i:i+3]
        # The added stone must be rendered where the sky was previously visible.
        assert 75<=r<150 and abs(r-g)<20 and abs(g-b)<20, (r,g,b)
        print('Remote chunk update reached the rendered frame:',out.decode(errors='replace').strip())
    finally:
        if game.poll() is None: game.kill();game.wait()
