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
    running=server.poll() is None
    if running:server.terminate()
    try:server.wait(timeout=10)
    except subprocess.TimeoutExpired:server.kill();server.wait();raise AssertionError('server did not stop')
    # Popen.terminate is SIGTERM on POSIX (handled by server_main) but
    # TerminateProcess with exit code 1 on Windows, not a graceful signal.
    if not (server.returncode==0 or (sys.platform=='win32' and running and server.returncode==1)):
        raise AssertionError(server.stderr.read().decode(errors='replace'))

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
            deadline=time.monotonic()+20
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
                for y in range(700,718):
                    client.sendall(f'SET 15 {y} 0 7\n'.encode());assert f.readline()==b'OK\n'
                client.sendall(b'BREAK 15 700 0 0\n');assert f.readline()==b'OK 1\n'
                moving=subprocess.run([sys.argv[2],str(port),'--entity-motion'],capture_output=True,timeout=15)
                assert moving.returncode==0,(moving.stdout.decode(errors='replace'),moving.stderr.decode(errors='replace'))
                print(moving.stdout.decode(errors='replace').strip())
                deadline=time.monotonic()+25
                while time.monotonic()<deadline:
                    client.sendall(b'GET 15 191 0\n')
                    if f.readline()==b'OK 7\n':break
                    time.sleep(.05)
                else:raise AssertionError('body did not land')
                result=subprocess.run([sys.argv[2],str(port),'--scene-network'],capture_output=True,timeout=30)
                assert result.returncode==0,(result.returncode,result.stderr.decode(errors='replace'))
                print(result.stdout.decode(errors='replace').strip())
        finally:stop(server)

# Small pieces become persistent chunk grains visible as their original IDs.
with tempfile.TemporaryDirectory() as directory:
    with socket.socket() as sock:sock.bind(('127.0.0.1',0));port=sock.getsockname()[1]
    server,client=start(directory,port)
    try:
        with client:
            f=client.makefile('rb')
            for x in range(28,33):
                for z in range(-2,3):
                    client.sendall(f'SET {x} 190 {z} 3\n'.encode());assert f.readline()==b'OK\n'
            for y,v in [(191,7),(192,7),(193,8),(194,17)]:
                client.sendall(f'SET 30 {y} 0 {v}\n'.encode());assert f.readline()==b'OK\n'
            client.sendall(b'BREAK 30 191 0 0\n');assert f.readline()==b'OK 1\n'
            # Allow gravity to settle; network chunks never expose internal IDs.
            time.sleep(1.5)
            client.sendall(b'CHUNK 1 11 -1\nCHUNK 1 11 0\n');chunks=[f.readline(),f.readline()]
            for line in chunks:
                assert line.startswith(b'OK ')
                assert max(bytes.fromhex(line[3:].decode().strip()))<=24
            def materials():
                positions=[(x,y,z) for x in range(28,33) for z in range(-2,3) for y in range(191,195)]
                client.sendall(''.join(f'GET {x} {y} {z}\n' for x,y,z in positions).encode())
                values=[int(f.readline().split()[1]) for _ in positions]
                return sorted(v for v in values if v in (7,8,17))
            assert materials()==[7,8,17]
        assert (Path(directory)/'generator.txt').read_text().strip().endswith('+objects-1+grains-1')
    finally:stop(server)
    server,client=start(directory,port)
    try:
        with client:
            f=client.makefile('rb')
            positions=[(x,y,z) for x in range(28,33) for z in range(-2,3) for y in range(191,195)]
            client.sendall(''.join(f'GET {x} {y} {z}\n' for x,y,z in positions).encode())
            values=[int(f.readline().split()[1]) for _ in positions]
            assert sorted(v for v in values if v in (7,8,17))==[7,8,17]
    finally:stop(server)
print('Granular pieces fall, retain materials over the network, and survive restart')

# Water has finite volume, flows on the authoritative server, and its
# internal eighths persist; clients see only the public material ID.
with tempfile.TemporaryDirectory() as directory:
    with socket.socket() as sock:sock.bind(('127.0.0.1',0));port=sock.getsockname()[1]
    server,client=start(directory,port)
    try:
        with client:
            f=client.makefile('rb')
            for x,y,z in [(99,220,0),(101,220,0),(100,220,-1),(100,220,1),(100,219,0)]:
                client.sendall(f'SET {x} {y} {z} 3\n'.encode());assert f.readline()==b'OK\n'
            client.sendall(b'PLACE 100 220 0 25\nWATER 100 220 0\nGET 100 220 0\n')
            assert [f.readline(),f.readline(),f.readline()]==[b'OK\n',b'OK 8\n',b'OK 25\n']
            if len(sys.argv)>2:
                result=subprocess.run([sys.argv[2],str(port),'--water-network'],capture_output=True,timeout=30)
                assert result.returncode==0,(result.returncode,result.stderr.decode(errors='replace'))
                print(result.stdout.decode(errors='replace').strip())
            client.sendall(b'BREAK 100 219 0 0\n');assert f.readline()==b'OK 1\n'
            deadline=time.monotonic()+10
            while time.monotonic()<deadline:
                client.sendall(b'WATER 100 220 0\n');amount=int(f.readline().split()[1])
                if amount==0:break
                time.sleep(.05)
            else:raise AssertionError('water did not flow from its original cell')
    finally:stop(server)
    def water_units():
        total=0
        for chunk in Path(directory).glob('*.vgc'):
            data=chunk.read_bytes()[5:5+4096]
            total+=sum(v-0x40+1 for v in data if 0x40<=v<0x48)
        return total
    assert water_units()==8
    assert (Path(directory)/'generator.txt').read_text().strip().endswith('+objects-1+grains-1+water-1')
    server,client=start(directory,port)
    try:
        with client:time.sleep(.3)
    finally:stop(server)
    assert water_units()==8
print('Finite water flows, is network-visible, and survives restart without sources')

# A connected structure supported at one end tips as one body and the
# resulting orientation is visible to clients and survives a restart.
with tempfile.TemporaryDirectory() as directory:
    with socket.socket() as sock:sock.bind(('127.0.0.1',0));port=sock.getsockname()[1]
    server,client=start(directory,port)
    try:
        with client:
            f=client.makefile('rb')
            for x,y,z in [(15,199,0),(16,198,0),(17,188,0)]:
                client.sendall(f'SET {x} {y} {z} 3\n'.encode());assert f.readline()==b'OK\n'
            for x in range(15,27):
                client.sendall(f'SET {x} 200 0 7\n'.encode());assert f.readline()==b'OK\n'
            client.sendall(b'BREAK 15 200 0 0\n');assert f.readline()==b'OK 1\n'
            deadline=time.monotonic()+20
            while time.monotonic()<deadline:
                client.sendall(b'GET 17 189 0\n')
                if f.readline()==b'OK 7\n':break
                time.sleep(.05)
            else:raise AssertionError('body did not tip around its support')
            client.sendall(b'GET 26 199 0\n');assert f.readline()==b'OK 0\n'
            # Windows terminate() is abrupt; allow the periodic body checkpoint.
            time.sleep(1.2)
    finally:stop(server)
    server,client=start(directory,port)
    try:
        with client:
            client.sendall(b'GET 17 189 0\n');assert client.makefile('rb').readline()==b'OK 7\n'
    finally:stop(server)
print('Supported body tips, synchronizes and reloads with its orientation')
