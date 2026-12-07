import os, socket, subprocess, sys, tempfile, time
from pathlib import Path
with tempfile.TemporaryDirectory() as directory:
    with socket.socket() as s: s.bind(('127.0.0.1',0)); port=s.getsockname()[1]
    server=subprocess.Popen([sys.argv[1],str(port),directory],stdout=subprocess.PIPE,stderr=subprocess.PIPE)
    try:
        for _ in range(100):
            try: client=socket.create_connection(('127.0.0.1',port),timeout=.2);break
            except OSError:
                if server.poll() is not None: raise RuntimeError('server failed')
                time.sleep(.02)
        else: raise RuntimeError('server not started')
        with client:
            client.settimeout(3); f=client.makefile('rb')
            points=[(8,55,12),(9,55,12),(8,56,12),(8,55,14),(8,55,15)]
            for x,y,z in points: client.sendall(f'SET {x} {y} {z} 3\n'.encode()); assert f.readline()==b'OK\n'
            p=subprocess.run([sys.argv[2],'--port',str(port),'--settings',str(Path(directory)/'settings'),
                              '--smoke',str(Path(directory)/'brush.ppm'),'--brush-smoke'],
                              env={**os.environ,'SDL_VIDEODRIVER':'dummy'},capture_output=True,timeout=30)
            assert p.returncode==0,p.stderr.decode(errors='replace')
            # The four voxels in the brush disappear; the connected fifth single
            # stone chip crumbles as a CA grain (never spawning an entity).
            client.sendall(b'HELLO 11\n');assert f.readline()==b'OK VOXGIE 11\n'
            for index,(x,y,z) in enumerate(points[:4]):
                client.sendall(f'GET {x} {y} {z}\n'.encode())
                assert f.readline()==b'OK 0\n'
            found_settled_grain=False
            for y in range(55,-32,-1):
                client.sendall(f'GET 8 {y} 15\n'.encode())
                if f.readline()==b'OK 3\n':
                    found_settled_grain=True;break
            assert found_settled_grain
            client.sendall(b'ENTITY_LIST\n');assert f.readline()==b'OK 0\n'
            print('Shift wheel radius, surviving material and spherical server brush passed')
    finally:
        server.terminate()
        try: server.wait(timeout=3)
        except subprocess.TimeoutExpired: server.kill();server.wait()
