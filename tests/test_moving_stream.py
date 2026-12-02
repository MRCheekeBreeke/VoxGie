import socket, subprocess, sys, tempfile, time
with tempfile.TemporaryDirectory() as directory:
    with socket.socket() as s:
        s.bind(('127.0.0.1',0)); port=s.getsockname()[1]
    server=subprocess.Popen([sys.argv[1],str(port),directory],stdout=subprocess.PIPE,stderr=subprocess.PIPE)
    try:
        for _ in range(100):
            try:
                with socket.create_connection(('127.0.0.1',port),timeout=.2): break
            except OSError:
                if server.poll() is not None: raise RuntimeError('server exited')
                time.sleep(.02)
        else: raise RuntimeError('server did not start')
        result=subprocess.run([sys.argv[2],str(port),'--moving-stream'],capture_output=True,timeout=30)
        assert result.returncode==0, result.stderr.decode(errors='replace')
        print(result.stdout.decode(errors='replace').strip())
    finally:
        server.terminate()
        try: server.wait(timeout=3)
        except subprocess.TimeoutExpired: server.kill();server.wait()
