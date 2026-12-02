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

# A build that cannot simulate bodies must refuse to serve a saved object world.
import struct
with tempfile.TemporaryDirectory() as directory:
    Path(directory,'generator.txt').write_text('biomes-7+objects-1\n')
    data=bytearray(b'VGO01')+struct.pack('>I',1)
    data+=struct.pack('>QqqqddI',7,0,1000,0,0.,0.,1)
    data+=struct.pack('>qqqB',0,0,0,3)
    h=2166136261
    for byte in data:h=((h^byte)*16777619)&0xffffffff
    data+=struct.pack('>I',h)
    Path(directory,'bodies.vgo').write_bytes(data)
    process,client=start(directory,port)
    try:
        with client:
            client.sendall(b'HELLO\n'); assert client.makefile('rb').readline()==b'OK VOXGIE 7\n'
    finally: stop(process)
    # Missing marker must not let a body snapshot be mistaken for a legacy world.
    Path(directory,'generator.txt').write_text('biomes-7\n')
    process=subprocess.run([sys.argv[1],str(port),directory],capture_output=True,timeout=5)
    assert process.returncode!=0 and b'marker' in process.stderr.lower(),process.stderr
print('Body worlds reopen, and missing format markers fail closed')
