import socket, subprocess, sys, tempfile, time
with tempfile.TemporaryDirectory() as directory:
    with socket.socket() as s: s.bind(('127.0.0.1',0)); port=s.getsockname()[1]
    server=subprocess.Popen([sys.argv[1],str(port),directory],stdout=subprocess.PIPE,stderr=subprocess.PIPE)
    check=None
    try:
        for _ in range(100):
            try: c=socket.create_connection(('127.0.0.1',port),timeout=.2);break
            except OSError:
                if server.poll() is not None: raise RuntimeError('server failed')
                time.sleep(.02)
        else: raise RuntimeError('server not started')
        with c:
            c.settimeout(4); f=c.makefile('rb')
            c.sendall(b'SET 8 55 168 21\n'); assert f.readline()==b'OK\n'
            check=subprocess.Popen([sys.argv[2],str(port)],stdout=subprocess.PIPE,stderr=subprocess.PIPE)
            assert check.stdout.readline().strip()==b'READY',check.stderr.read().decode(errors='replace')
            c.sendall(b'SET 8 55 168 0\n'); assert f.readline()==b'OK\n'
            out,err=check.communicate(timeout=30)
            assert check.returncode==0,err.decode(errors='replace')
            print(out.decode(errors='replace').strip())
    finally:
        if check and check.poll() is None: check.kill();check.wait()
        server.terminate()
        try: server.wait(timeout=3)
        except subprocess.TimeoutExpired: server.kill();server.wait()
