import socket, subprocess, sys, tempfile, time
from pathlib import Path

def start(directory,port):
    server=subprocess.Popen([sys.argv[1],str(port),directory],stdout=subprocess.PIPE,stderr=subprocess.PIPE)
    for _ in range(150):
        try:
            s=socket.create_connection(('127.0.0.1',port),timeout=.2);s.settimeout(3);return server,s
        except OSError:
            if server.poll() is not None: raise RuntimeError(server.stderr.read().decode())
            time.sleep(.02)
    server.kill();server.wait();raise RuntimeError('server did not start')

def stop(p):
    if p.poll() is None:p.terminate()
    try:p.wait(timeout=3)
    except subprocess.TimeoutExpired:p.kill();p.wait()

with tempfile.TemporaryDirectory() as directory:
    with socket.socket() as s:s.bind(('127.0.0.1',0));port=s.getsockname()[1]
    server,client=start(directory,port)
    try:
        blocker=Path(directory)/'1_-7_0.vgc';blocker.mkdir()
        client.sendall(b'BREAK 15 -100 8 1\n')
        assert client.recv(100)==b'' # no success response for an incomplete transaction
        assert server.wait(timeout=5)!=0
        assert (Path(directory)/'.transaction.vgj').is_file()
    finally:
        client.close();stop(server)
    blocker.rmdir()
    server,client=start(directory,port)
    try:
        with client:
            client.sendall(b'GET 15 -100 8\nGET 16 -100 8\nGET 14 -100 8\nGET 17 -100 8\n')
            f=client.makefile('rb')
            assert [f.readline() for _ in range(4)]==[b'OK 0\n',b'OK 0\n',b'OK 0\n',b'OK 3\n']
        assert not (Path(directory)/'.transaction.vgj').exists()
    finally: stop(server)
print('Server stops on incomplete transaction and recovers it before serving')
