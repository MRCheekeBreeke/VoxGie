import socket,subprocess,sys,tempfile,time
from pathlib import Path

def start(directory,port):
    server=subprocess.Popen([sys.argv[1],str(port),directory],stdout=subprocess.PIPE,stderr=subprocess.PIPE)
    for _ in range(150):
        try:
            s=socket.create_connection(('127.0.0.1',port),timeout=.2);s.settimeout(5);return server,s
        except OSError:
            if server.poll() is not None:raise RuntimeError(server.stderr.read().decode())
            time.sleep(.02)
    server.kill();server.wait();raise RuntimeError('server did not start')

def stop(server):
    if server.poll() is None:server.terminate()
    try:server.wait(timeout=10)
    except subprocess.TimeoutExpired:server.kill();server.wait()
    assert server.returncode==0,server.stderr.read().decode(errors='replace')

with tempfile.TemporaryDirectory() as directory:
    with socket.socket() as sock:sock.bind(('127.0.0.1',0));port=sock.getsockname()[1]
    server,a=start(directory,port)
    try:
        with a,socket.create_connection(('127.0.0.1',port),timeout=2) as b:
            b.settimeout(5);af=a.makefile('rb');bf=b.makefile('rb')
            a.sendall(b'SET 15 190 0 3\n');assert af.readline()==b'OK\n'
            for y in range(191,209):
                a.sendall(f'SET 15 {y} 0 7\n'.encode());assert af.readline()==b'OK\n'
            a.sendall(b'BREAK 15 191 0 0\n');assert af.readline()==b'OK 1\n'
            assert (Path(directory)/'bodies.vgo').exists()
            # Wait for server-side motion to reach the support.
            deadline=time.monotonic()+6
            while time.monotonic()<deadline:
                b.sendall(b'GET 15 191 0\n');answer=bf.readline()
                if answer==b'OK 7\n':break
                time.sleep(.05)
            else:raise AssertionError('separate body did not reach its support')
            b.sendall(b'CHUNK_PACK 0 11 0 -1\n');chunk=bf.readline();assert chunk.startswith(b'OK ')
            a.sendall(b'  BREAK\t15 199 0 0\n');assert af.readline()==b'OK 1\n'
            b.sendall(b'GET 15 199 0\n');assert bf.readline()==b'OK 0\n'
        time.sleep(.5)
    finally:stop(server)
    server,a=start(directory,port)
    try:
        with a:
            a.sendall(b'GET 15 191 0\n');assert a.makefile('rb').readline()==b'OK 7\n'
    finally:stop(server)
print('Server extracts, falls, synchronizes, splits and reloads voxel bodies')

if len(sys.argv)>2:
    with tempfile.TemporaryDirectory() as directory:
        with socket.socket() as sock:sock.bind(('127.0.0.1',0));port=sock.getsockname()[1]
        server,client=start(directory,port)
        try:
            with client:
                f=client.makefile('rb');client.sendall(b'SET 15 190 0 3\n');assert f.readline()==b'OK\n'
                for y in range(191,209):
                    client.sendall(f'SET 15 {y} 0 7\n'.encode());assert f.readline()==b'OK\n'
                client.sendall(b'BREAK 15 191 0 0\n');assert f.readline()==b'OK 1\n'
                deadline=time.monotonic()+6
                while time.monotonic()<deadline:
                    client.sendall(b'GET 15 191 0\n')
                    if f.readline()==b'OK 7\n':break
                    time.sleep(.05)
                else:raise AssertionError('body did not land')
                result=subprocess.run([sys.argv[2],str(port),'--scene-network'],capture_output=True,timeout=30)
                assert result.returncode==0,(result.returncode,result.stderr.decode(errors='replace'))
                print(result.stdout.decode(errors='replace').strip())
        finally:stop(server)
