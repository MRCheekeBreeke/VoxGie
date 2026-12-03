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
            # The fifth voxel lies outside the brush but was connected to the
            # removed edge. It is now a falling stone entity, not lost or kept
            # as a floating terrain cell. Negotiate the separate entity view.
            client.sendall(b'HELLO 11\n');assert f.readline()==b'OK VOXGIE 11\n'
            for x,y,z in points:
                client.sendall(f'GET {x} {y} {z}\n'.encode());assert f.readline()==b'OK 0\n'
            client.sendall(b'ENTITY_LIST\n');items=f.readline().decode().split()
            assert items[:2]==['OK','1'] and items[9]=='1',items
            client.sendall(f'ENTITY_PAGE {items[2]} {items[3]} 0 128\n'.encode());page=f.readline().decode().split()
            assert page[:6]==['OK',items[2],items[3],'0','1','1'] and page[9]=='3',page
            print('Shift wheel radius, surviving material and spherical server brush passed')
    finally:
        server.terminate()
        try: server.wait(timeout=3)
        except subprocess.TimeoutExpired: server.kill();server.wait()
