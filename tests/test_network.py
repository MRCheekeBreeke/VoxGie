import os, socket, subprocess, sys, tempfile, time
from pathlib import Path

def port():
    with socket.socket() as s:
        s.bind(('127.0.0.1', 0))
        return s.getsockname()[1]

def start(world, port_number):
    p = subprocess.Popen([sys.argv[1], str(port_number), world], stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    for _ in range(100):
        try:
            c = socket.create_connection(('127.0.0.1', port_number), timeout=.2)
            c.settimeout(3)
            return p, c
        except OSError:
            if p.poll() is not None:
                raise RuntimeError('server exited: ' + p.stderr.read().decode())
            time.sleep(.02)
    p.kill(); p.wait()
    raise RuntimeError('server did not start')

def stop(p):
    if p.poll() is None: p.terminate()
    try: p.wait(timeout=3)
    except subprocess.TimeoutExpired: p.kill(); p.wait()

with tempfile.TemporaryDirectory() as directory:
    pn = port(); p, a = start(directory, pn)
    try:
        locked = subprocess.run([sys.argv[1], str(port()), directory], capture_output=True, timeout=3)
        assert locked.returncode != 0 and b'lock' in locked.stderr.lower()
        with a, socket.create_connection(('127.0.0.1', pn), timeout=2) as b:
            b.settimeout(3); af = a.makefile('rb'); bf = b.makefile('rb')
            a.sendall(b'HELLO\nSET -17 100 32 3\n')
            assert af.readline() == b'OK VOXGIE 8\n'
            assert af.readline() == b'OK\n'
            b.sendall(b'GET -17 100 32\nCHUNK -2 6 2\n')
            assert bf.readline() == b'OK 3\n'
            chunk = bf.readline()
            assert len(chunk) == 8196 and chunk.startswith(b'OK ')
            i = 15 + 16 * (0 + 16 * 4)
            assert chunk[3 + i*2:5 + i*2] == b'03'
            b.sendall(b'CHUNK_IF -2 6 2 1\n'); assert bf.readline()==b'SAME\n'
            a.sendall(b'SET -17 100 32 0\n'); assert af.readline()==b'OK\n'
            b.sendall(b'CHUNK_IF -2 6 2 1\nCHANGES 1\n'); assert bf.readline().startswith(b'OK 2 '); assert bf.readline()==b'OK 2 1 -2 6 2\n'
            a.sendall(b'SET -17 100 32 3\n'); assert af.readline()==b'OK\n'
            a.sendall(b'SET 4398046511088 100 -4398046511104 3\n'); assert af.readline()==b'OK\n'
            b.sendall(b'GET 4398046511088 100 -4398046511104\n'); assert bf.readline()==b'OK 3\n'
            b.sendall(b'GET 4398046511104 0 0\nGET -4398046511105 0 0\nCHUNK 549755813888 0 0\nSET 0 0 0 300\n')
            assert bf.readline() == b'ERR range\n'
            assert bf.readline() == b'ERR range\n'
            assert bf.readline() == b'ERR range\n'
            assert bf.readline() == b'ERR material\n'
        with socket.create_connection(('127.0.0.1', pn), timeout=2) as bundle:
            bundle.settimeout(10); f=bundle.makefile('rb')
            def request(command):
                bundle.sendall((command+'\n').encode())
                return f.readline().decode().rstrip('\n')
            assert request('CHUNK_SKY_ENTITY 0 6 0 -1')=='ERR protocol'
            assert request('HELLO 11')=='OK VOXGIE 11'
            assert request('CHUNK_SKY_ENTITY 0 6 0')=='ERR arguments'
            assert request('CHUNK_SKY_ENTITY 0 6 0 -1 extra')=='ERR arguments'
            assert request('CHUNK_SKY_ENTITY bad 6 0 -1')=='ERR arguments'
            assert request('CHUNK_SKY_ENTITY 549755813888 6 0 -1')=='ERR range'
            packed=request('CHUNK_PACK 0 6 0 -1'); sky=request('SKY2 0 0'); entities=request('ENTITY_LIST')
            result=request('CHUNK_SKY_ENTITY 0 6 0 -1')
            assert result=='B '+packed+' | '+sky+' | '+entities
            assert len(result.encode())+1<=65536
            revision=packed.split()[1]
            assert request('CHUNK_SKY_ENTITY 0 6 0 '+revision)=='B SAME | '+sky+' | '+entities
            assert request('STATE_ENTITY 1 2 3')=='ERR join'
        with socket.create_connection(('127.0.0.1', pn), timeout=2) as lamp:
            lamp.settimeout(3); f=lamp.makefile('rb')
            lamp.sendall(b'PLACE 15 1000000 16 22\nPLACE 15 1000000 16 23\nPLACE 16 1000000 16 24\nPLACE 17 1000000 16 3\nPLACE 18 1000000 16 0\nPLACE 18 1000000 16 64\nGET 15 1000000 16\nGET 16 1000000 16\nGET 17 1000000 16\n')
            assert [f.readline() for _ in range(9)] == [b'OK\n', b'ERR occupied\n', b'OK\n', b'OK\n', b'ERR material\n', b'ERR material\n', b'OK 22\n', b'OK 24\n', b'OK 3\n']
            lamp.sendall(b'PLACE 40 1000000 40 35 2\nGET 42 1000000 40\nGET 43 1000000 40\nPLACE 40 1000000 40 35 11\n')
            assert [f.readline() for _ in range(4)] == [b'OK\n', b'OK 35\n', b'OK 0\n', b'ERR radius\n']
        with socket.create_connection(('127.0.0.1', pn), timeout=2) as palette:
            palette.settimeout(3); f=palette.makefile('rb')
            for material in list(range(4,25)) + list(range(26,64)):
                palette.sendall(f'SET {material} 1000000 0 {material}\n'.encode()); assert f.readline()==b'OK\n'
            palette.sendall(b'SET 0 -1000000 0 0\n'); assert f.readline()==b'OK\n'
        with socket.create_connection(('127.0.0.1', pn), timeout=2) as editor:
            editor.settimeout(3); f=editor.makefile('rb')
            editor.sendall(b'BREAK 15 -100 15 2\nGET 17 -100 15\nGET 18 -100 15\nBREAK 0 -200 0 10\nBREAK 0 0 0 11\n')
            # The later radius-10 edit can be slow on busy disks. Its work
            # must not hold back replies already produced by the earlier edit
            # and GETs, even though all commands arrived in one packet.
            assert f.readline()==b'OK 33\n'; assert f.readline()==b'OK 0\n'; assert f.readline()==b'OK 3\n'
            editor.settimeout(20)
            assert f.readline().startswith(b'OK '); assert f.readline()==b'ERR radius\n'
        with socket.create_connection(('127.0.0.1', pn), timeout=2) as bad:
            bad.settimeout(2); bad.sendall(b'x' * 257)
            assert bad.recv(1) == b''
        with socket.create_connection(('127.0.0.1', pn), timeout=2) as one, socket.create_connection(('127.0.0.1', pn), timeout=2) as two:
            one.settimeout(3); two.settimeout(3); first=one.makefile('rb'); second=two.makefile('rb')
            one.sendall(b'STATE 0 40 0\nJOIN\n'); assert first.readline()==b'ERR join\n'; assert first.readline().startswith(b'OK 0 ')
            two.sendall(b'JOIN\nSTATE 18 40 20\n'); assert second.readline().startswith(b'OK 1 '); assert second.readline().startswith(b'OK 1 0 ')
            one.sendall(b'STATE 8 40 8\nSTATE nan 0 0\nSTATE 4398046511104 0 0\n'); assert first.readline().startswith(b'OK 1 1 18.'); assert first.readline()==b'ERR arguments\n'; assert first.readline()==b'ERR range\n'
            one.sendall(b'STATE_ENTITY 1 100 3\nHELLO 11\nSTATE_ENTITY nan 2 3\nSTATE_ENTITY 4398046511104 2 3\nSTATE_ENTITY 1 2 3 extra\nSTATE_ENTITY 1 100 3\n')
            assert first.readline()==b'ERR protocol\n'; assert first.readline()==b'OK VOXGIE 11\n'
            assert first.readline()==b'ERR arguments\n'; assert first.readline()==b'ERR range\n'; assert first.readline()==b'ERR arguments\n'
            result=first.readline(); assert result.startswith(b'P OK 1 1 18.'); assert result.endswith(b' | OK 0\n'); assert len(result)<=65536
            two.sendall(b'STATE 18 40 20\n'); assert b' 1.000000 100.000000 3.000000' in second.readline()
            two.close()
            # Closing a file object closes its underlying socket reference too.
            second.close()
            time.sleep(.05)
            one.sendall(b'STATE 8 40 8\n'); assert first.readline()==b'OK 0\n'
        with socket.create_connection(('127.0.0.1', pn), timeout=2) as half:
            half.settimeout(3); half.sendall(b'HELLO\n'); half.shutdown(socket.SHUT_WR)
            assert half.makefile('rb').readline() == b'OK VOXGIE 8\n'
        if len(sys.argv) > 2:
            client = subprocess.run([sys.argv[2], '127.0.0.1', str(pn)], input=b'HELLO\nGET -17 100 32\n', stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=5, check=True)
            assert client.stdout.replace(b'\r\n', b'\n') == b'OK VOXGIE 8\nOK 3\n'
    finally: stop(p)
    assert list(Path(directory).glob('*.vgc'))
    assert (Path(directory)/'generator.txt').read_text().strip()=='biomes-7'
    p, c = start(directory, pn)
    try:
        with c:
            c.sendall(b'GET -17 100 32\nGET 17 -100 15\nGET 15 1000000 16\nGET 16 1000000 16\n'); f=c.makefile('rb')
            assert f.readline() == b'OK 3\n'; assert f.readline()==b'OK 0\n'; assert f.readline()==b'OK 22\n'; assert f.readline()==b'OK 24\n'
            c.sendall(b'GET 4398046511088 100 -4398046511104\n'); assert f.readline()==b'OK 3\n'
            for material in list(range(4,25)) + list(range(26,64)):
                c.sendall(f'GET {material} 1000000 0\n'.encode()); assert f.readline()==f'OK {material}\n'.encode()
            c.sendall(b'GET 0 -1000000 0\n'); assert f.readline()==b'OK 0\n'
    finally: stop(p)
    chunkfile = next(Path(directory).glob('*.vgc'))
    data = bytearray(chunkfile.read_bytes()); data[10] ^= 1; chunkfile.write_bytes(data)
    bad = subprocess.run([sys.argv[1], str(pn), directory], capture_output=True, timeout=3)
    assert bad.returncode != 0 and b'chunk' in bad.stderr.lower()
    print('Network, restart, locking and corruption tests passed')

# Default save location is the executable directory, not the process working directory.
import shutil
with tempfile.TemporaryDirectory() as directory, tempfile.TemporaryDirectory() as working:
    executable = Path(directory) / ('voxgie_server.exe' if os.name == 'nt' else 'voxgie_server')
    shutil.copy2(sys.argv[1], executable)
    pn = port()
    process = subprocess.Popen([str(executable), str(pn)], cwd=working, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    try:
        for _ in range(100):
            try:
                c = socket.create_connection(('127.0.0.1', pn), timeout=.2); break
            except OSError:
                if process.poll() is not None: raise RuntimeError(process.stderr.read().decode())
                time.sleep(.02)
        else: raise RuntimeError('default-path server did not start')
        with c:
            c.settimeout(3); c.sendall(b'SET 1 100 1 3\n'); assert c.makefile('rb').readline() == b'OK\n'
        # Simulate an abrupt stop after the success response.
        process.kill(); process.wait(timeout=3)
        assert list((Path(directory) / 'worlds' / 'default').glob('*.vgc'))
        assert not (Path(working) / 'worlds').exists()
        process, c = start(str(Path(directory) / 'worlds' / 'default'), pn)
        with c:
            c.sendall(b'GET 1 100 1\n'); assert c.makefile('rb').readline() == b'OK 3\n'
    finally: stop(process)
print('Executable-relative save and abrupt restart tests passed')

# A pre-metadata world stays on the old generator after upgrade.
with tempfile.TemporaryDirectory() as directory:
    pn=port(); p,c=start(directory,pn)
    with c:
        c.sendall(b'SET 1 100 1 3\n'); assert c.makefile('rb').readline()==b'OK\n'
    stop(p)
    (Path(directory)/'generator.txt').unlink()
    p,c=start(directory,pn)
    with c:
        c.sendall(b'GET 1 100 1\n'); assert c.makefile('rb').readline()==b'OK 3\n'
    stop(p)
    assert (Path(directory)/'generator.txt').read_text().strip()=='legacy-1'
    (Path(directory)/'generator.txt').write_text('unknown\n')
    bad=subprocess.run([sys.argv[1],str(pn),directory],capture_output=True,timeout=5)
    assert bad.returncode!=0 and b'generator' in bad.stderr.lower()
print('Generator version migration and rejection passed')

# Previously saved worlds keep their natural-2 or leafy-3 generators.
with tempfile.TemporaryDirectory() as directory:
    metadata=Path(directory)/'generator.txt'
    metadata.write_text('natural-2\n')
    pn=port(); p,c=start(directory,pn)
    with c:
        c.sendall(b'GET 96 51 207\n'); assert c.makefile('rb').readline()==b'OK 8\n'
    stop(p)
    assert metadata.read_text().strip()=='natural-2'
with tempfile.TemporaryDirectory() as directory:
    (Path(directory)/'generator.txt').write_text('leafy-3\n')
    pn=port(); p,c=start(directory,pn)
    with c:
        c.sendall(b'GET 96 51 207\n'); assert c.makefile('rb').readline()==b'OK 0\n'
    stop(p)
    assert (Path(directory)/'generator.txt').read_text().strip()=='leafy-3'
print('Existing natural-2 and leafy-3 generators remain distinct')

with tempfile.TemporaryDirectory() as directory:
    metadata=Path(directory)/'generator.txt'; metadata.write_text('organic-4\n')
    pn=port(); p,c=start(directory,pn)
    with c:
        c.sendall(b'GET 1 100 1\n'); assert c.makefile('rb').readline().startswith(b'OK ')
    stop(p); assert metadata.read_text().strip()=='organic-4'
print('Organic-4 world version remains pinned')

with tempfile.TemporaryDirectory() as directory:
    metadata=Path(directory)/'generator.txt'; metadata.write_text('expanded-5\n')
    pn=port(); p,c=start(directory,pn)
    with c:
        c.sendall(b'GET 1 100 1\n'); assert c.makefile('rb').readline().startswith(b'OK ')
    stop(p); assert metadata.read_text().strip()=='expanded-5'
print('Expanded-5 world version remains pinned')

with tempfile.TemporaryDirectory() as directory:
    metadata=Path(directory)/'generator.txt'; metadata.write_text('canopy-6\n')
    pn=port(); p,c=start(directory,pn)
    with c:
        c.sendall(b'GET 1 100 1\n'); assert c.makefile('rb').readline().startswith(b'OK ')
    stop(p); assert metadata.read_text().strip()=='canopy-6'
print('Canopy-6 world version remains pinned')
