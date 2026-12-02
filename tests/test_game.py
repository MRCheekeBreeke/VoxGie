import os, socket, subprocess, sys, tempfile, time

with tempfile.TemporaryDirectory() as directory:
    with socket.socket() as s:
        s.bind(('127.0.0.1', 0)); port = s.getsockname()[1]
    server = subprocess.Popen([sys.argv[1], str(port), directory], stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    try:
        for _ in range(100):
            try:
                c = socket.create_connection(('127.0.0.1', port), timeout=.2); break
            except OSError:
                if server.poll() is not None: raise RuntimeError('server failed')
                time.sleep(.02)
        else: raise RuntimeError('server did not start')
        with c:
            c.settimeout(3); f=c.makefile('rb')
            # Target directly in front of the initial camera, outside the player body.
            c.sendall(b'SET 8 55 12 3\nSET 8 54 20 3\n'); assert f.readline()==b'OK\n'; assert f.readline()==b'OK\n'
            env={**os.environ, 'SDL_VIDEODRIVER':'dummy'}
            screenshot=os.path.join(directory,'smoke.ppm')
            game=subprocess.run([sys.argv[2], '--port', str(port), '--smoke', screenshot, '--exercise'], env=env, capture_output=True, timeout=30)
            assert game.returncode==0, game.stderr.decode()
            assert os.path.getsize(screenshot)>960*540*3
            c.sendall(b'GET 8 55 12\nGET 8 54 20\n'); assert f.readline()==b'OK 0\n'; assert f.readline()==b'OK 3\n'
            print('Game smoke: fly, remove block, pause and resume without removing block:',game.stdout.decode().strip())
    finally:
        server.terminate()
        try: server.wait(timeout=3)
        except subprocess.TimeoutExpired: server.kill(); server.wait()
