import os, socket, subprocess, sys, tempfile, time
from pathlib import Path

with tempfile.TemporaryDirectory() as directory:
    with socket.socket() as reserve:
        reserve.bind(('127.0.0.1',0));port=reserve.getsockname()[1]
    server=subprocess.Popen([sys.argv[1],str(port),str(Path(directory)/'world'),'--no-session-log'],stdout=subprocess.PIPE,stderr=subprocess.PIPE)
    def connect():
        s=socket.create_connection(('127.0.0.1',port),timeout=5);s.settimeout(15);return s
    try:
        for _ in range(200):
            try:
                s=connect();s.close();break
            except OSError:
                if server.poll() is not None:raise AssertionError(server.stderr.read())
                time.sleep(.02)
        else:raise AssertionError('server did not start')
        # A pipeline larger than the server's response budget must be serviced
        # in order under backpressure, rather than disconnected at 64 KiB.
        with connect() as a,connect() as b:
            af=a.makefile('rb');bf=b.makefile('rb')
            a.sendall(b'HELLO 11\n'+b'CHUNK 0 6 0\n'*100+b'GET 1 1000000 1\n'*500)
            b.sendall(b'HELLO\n')
            assert bf.readline()==b'OK VOXGIE 8\n'
            assert af.readline()==b'OK VOXGIE 11\n'
            for i in range(100):
                line=af.readline();assert line.startswith(b'OK ') and len(line)==8196,(i,len(line))
                if i==10:
                    b.sendall(b'GET 1 1000000 1\n');assert bf.readline()==b'OK 0\n'
            assert all(af.readline()==b'OK 0\n' for _ in range(500))
            # Incomplete requests carry across reads and one-byte fragments.
            for byte in b'GET 1 1000000 1\r\n':a.sendall(bytes([byte]))
            assert af.readline()==b'OK 0\n'
        # Plain TCP half-close must still drain every pipelined response.
        with connect() as s:
            s.sendall(b'HELLO\n'+b'GET 1 1000000 1\n'*1000);s.shutdown(socket.SHUT_WR)
            f=s.makefile('rb');assert f.readline()==b'OK VOXGIE 8\n'
            assert all(f.readline()==b'OK 0\n' for _ in range(1000))
            assert f.readline()==b''
        # Long requests remain bounded even when delivered in fragments.
        with connect() as s:
            s.sendall(b'x'*128);s.sendall(b'x'*129);assert s.recv(1)==b''
    finally:
        server.terminate()
        try:server.wait(timeout=5)
        except subprocess.TimeoutExpired:server.kill();server.wait()
print('Fair pipelining, backpressure, fragmentation and half-close passed')
