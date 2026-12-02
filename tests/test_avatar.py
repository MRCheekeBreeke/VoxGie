import os, socket, subprocess, sys, tempfile, time

with tempfile.TemporaryDirectory() as directory:
    with socket.socket() as s: s.bind(('127.0.0.1',0)); port=s.getsockname()[1]
    server=subprocess.Popen([sys.argv[1], str(port), directory], stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    try:
        for _ in range(100):
            try: client=socket.create_connection(('127.0.0.1',port),timeout=.2); break
            except OSError:
                if server.poll() is not None: raise RuntimeError('server failed')
                time.sleep(.02)
        else: raise RuntimeError('server did not start')
        with client:
            client.settimeout(5); f=client.makefile('rb')
            client.sendall(b'JOIN\nSTATE 18 40 25\n')
            assert f.readline().startswith(b'OK 0 '); assert f.readline()==b'OK 0\n'
            screenshot=os.path.join(directory,'avatar.ppm')
            result=subprocess.run([sys.argv[2], '--port',str(port),'--smoke',screenshot,'--fly-smoke'],env={**os.environ,'SDL_VIDEODRIVER':'dummy'},capture_output=True,timeout=30)
            assert result.returncode==0,result.stderr.decode()
            data=open(screenshot,'rb').read(); pixels=data.split(b'\n',3)[3]
            # Coral avatar tint cannot occur in the blue sky or green/brown terrain.
            count=sum(1 for i in range(0,len(pixels),3) if pixels[i]>160 and pixels[i+1]<145 and pixels[i+2]<115)
            assert count>100, f'avatar pixels: {count}'
            client.sendall(b'STATE 18 40 25\n'); assert f.readline()==b'OK 0\n'
            print('Visible remote player pixels:',count)
    finally:
        server.terminate()
        try: server.wait(timeout=3)
        except subprocess.TimeoutExpired: server.kill(); server.wait()
