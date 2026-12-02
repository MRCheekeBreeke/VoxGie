import os, socket, subprocess, sys, tempfile, time
from pathlib import Path

with tempfile.TemporaryDirectory() as directory:
    with socket.socket() as s: s.bind(('127.0.0.1',0)); port=s.getsockname()[1]
    server=subprocess.Popen([sys.argv[1],str(port),directory],stdout=subprocess.PIPE,stderr=subprocess.PIPE)
    try:
        for _ in range(150):
            try: client=socket.create_connection(('127.0.0.1',port),timeout=.2);break
            except OSError:
                if server.poll() is not None: raise RuntimeError('server failed')
                time.sleep(.02)
        else: raise RuntimeError('server not started')
        with client:
            client.settimeout(5); f=client.makefile('rb')
            def edit(value):
                for x in range(7,11):
                    for y in range(54,58):
                        client.sendall(f'SET {x} {y} 12 {value}\n'.encode()); assert f.readline()==b'OK\n'
            edit(3)
            image=Path(directory)/'gl.ppm'; settings=Path(directory)/'settings'
            env={**os.environ,'SDL_VIDEODRIVER':'x11','LIBGL_ALWAYS_SOFTWARE':'1'}
            def run(switch):
                args=[sys.argv[2],'--port',str(port),'--settings',str(settings),'--smoke',str(image),'--smoke-seconds','5']
                args+=['--gl-smoke'] if switch else ['--fly-smoke']
                p=subprocess.run(args,env=env,capture_output=True,timeout=40)
                assert p.returncode==0,(p.stdout.decode(errors='replace'),p.stderr.decode(errors='replace'))
                assert b'backend: OPENGL' in p.stdout,p.stdout
                data=image.read_bytes(); magic, dimensions, maxval, pixels=data.split(b'\n',3)
                assert (magic,dimensions,maxval)==(b'P6',b'960 540',b'255')
                i=(300*960+520)*3
                return tuple(pixels[i:i+3])
            before=run(True)
            assert 'renderer 1' in settings.read_text().splitlines()
            edit(0)
            after=run(False)
            assert sum(abs(a-b) for a,b in zip(before,after))>30,(before,after)
            print('OpenGL scene switch, depth-buffered geometry, persistence and block edit:',before,after)
    finally:
        server.terminate()
        try: server.wait(timeout=3)
        except subprocess.TimeoutExpired: server.kill();server.wait()
