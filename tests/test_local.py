import os, re, socket, subprocess, sys, tempfile, time, threading, queue
from pathlib import Path

def wait_port(process):
    lines=queue.Queue()
    def read():
        for _ in range(2): lines.put(process.stdout.readline().decode(errors='replace'))
    threading.Thread(target=read,daemon=True).start()
    for _ in range(2):
        line=lines.get(timeout=10)
        match=re.search(r'LOCAL SERVER PORT (\d+)',line)
        if match: return int(match.group(1))
    raise AssertionError('No embedded server port in startup output')

with tempfile.TemporaryDirectory() as directory:
    world = str(Path(directory)/'world')
    settings = str(Path(directory)/'settings.cfg')
    screenshot = str(Path(directory)/'screen.ppm')
    env = {**os.environ, 'SDL_VIDEODRIVER':'dummy'}
    args = [sys.argv[1], '--world',world, '--settings',settings, '--smoke',screenshot]
    p = subprocess.Popen(args, stdout=subprocess.PIPE, stderr=subprocess.PIPE, env=env)
    try:
        # The embedded server prints its ephemeral port after it has bound and locked the world.
        port=wait_port(p)
        with socket.create_connection(('127.0.0.1',port),timeout=3) as client:
            client.settimeout(3); f=client.makefile('rb')
            client.sendall(b'SET 1 100 1 3\n'); assert f.readline()==b'OK\n'
            other=subprocess.run(args,env=env,capture_output=True,timeout=10)
            assert other.returncode!=0 and b'lock' in other.stderr.lower(), other.stderr
        out,err=p.communicate(timeout=20)
        assert p.returncode==0,err.decode(errors='replace')
        assert Path(screenshot).exists()
        # Port must be closed after the game exits; a subsequent process can lock the same world.
        try: sock=socket.create_connection(('127.0.0.1',port),timeout=.3)
        except OSError: pass
        else: sock.close(); raise AssertionError('local server survived game')
        saved=list(Path(world).glob('*.vgc')); assert saved
        again=subprocess.Popen(args,stdout=subprocess.PIPE,stderr=subprocess.PIPE,env=env)
        try:
            port2=wait_port(again)
            with socket.create_connection(('127.0.0.1',port2),timeout=3) as c:
                c.sendall(b'GET 1 100 1\n'); assert c.makefile('rb').readline()==b'OK 3\n'
            _,err=again.communicate(timeout=20); assert again.returncode==0,err.decode(errors='replace')
        finally:
            if again.poll() is None: again.kill(); again.wait()
        print('Single-process world start, lock, shutdown and restart passed')
    finally:
        if p.poll() is None: p.kill(); p.wait()
