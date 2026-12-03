import socket, struct, subprocess, sys, tempfile, time
from pathlib import Path


def start(path, port):
    proc=subprocess.Popen([sys.argv[1],str(port),path],stdout=subprocess.PIPE,stderr=subprocess.PIPE)
    for _ in range(200):
        try:
            sock=socket.create_connection(('127.0.0.1',port),timeout=.2);sock.settimeout(10)
            return proc,sock
        except OSError:
            if proc.poll() is not None: raise AssertionError(proc.stderr.read().decode(errors='replace'))
            time.sleep(.02)
    proc.kill();proc.wait();raise AssertionError('server did not start')


def stop(proc):
    running=proc.poll() is None
    if running: proc.terminate()
    try: proc.wait(timeout=10)
    except subprocess.TimeoutExpired: proc.kill();proc.wait();raise AssertionError('server did not stop')
    if proc.returncode!=0 and not (sys.platform=='win32' and running and proc.returncode==1):
        raise AssertionError(proc.stderr.read().decode(errors='replace'))


def req(sock,stream,text):
    sock.sendall((text+'\n').encode());line=stream.readline().decode().strip()
    assert line,(text,'closed');return line


def entities(sock,stream):
    words=req(sock,stream,'ENTITY_LIST').split();assert words[0]=='OK'
    count=int(words[1]);assert len(words)==2+14*count,words
    return [words[2+14*i:16+14*i] for i in range(count)]


with tempfile.TemporaryDirectory() as directory:
    with socket.socket() as p: p.bind(('127.0.0.1',0));port=p.getsockname()[1]
    proc,client=start(directory,port)
    try:
        with client:
            stream=client.makefile('rb');assert req(client,stream,'HELLO 10')=='OK VOXGIE 10'
            assert req(client,stream,'SET 351 198 0 3')=='OK'
            assert req(client,stream,'SET 354 196 0 3')=='OK'
            for x in range(350,363):assert req(client,stream,f'SET {x} 200 0 7')=='OK'
            assert req(client,stream,'BREAK 350 200 0 0')=='OK 1'
            angles=[];record=None;deadline=time.monotonic()+8
            while time.monotonic()<deadline:
                items=entities(client,stream)
                if items and int(items[0][8])!=-1:
                    record=items[0];angles.append(float(record[13]))
                    if len(set(angles))>=3:break
                time.sleep(.02)
            assert record is not None and len(set(angles))>=3,angles
            assert all(a<=0 for a in angles),angles
            entity,revision=int(record[0]),int(record[1]);assert int(record[7])==12
            chunk,bundle=req(client,stream,'CHUNK_ENTITY 21 12 0 -1').split(' | ')
            assert chunk.startswith('C OK ') and len(bundle.split())==16
            if len(sys.argv)>2:
                observed=subprocess.run([sys.argv[2],str(port),'--live-rotation'],capture_output=True,text=True,timeout=20)
                assert observed.returncode==0,(observed.returncode,observed.stdout,observed.stderr)
            # Older versions are not given an incorrect, axis-aligned view.
            for hello in ('HELLO','HELLO 9'):
                with socket.create_connection(('127.0.0.1',port),timeout=2) as old:
                    old.settimeout(4);f=old.makefile('rb');assert req(old,f,hello)=='ERR protocol'
            # Local edits split an inclined body into separate oriented pieces.
            assert req(client,stream,f'ENTITY_BREAK {entity} {revision} 5 0 0 0')=='OK 1'
            pieces=entities(client,stream);assert len(pieces)==2 and sum(int(p[7]) for p in pieces)==11,pieces
            assert all(int(p[8])==0 and float(p[13])<0 for p in pieces),pieces
            assert req(client,stream,f'ENTITY_BREAK {entity} {revision} 0 0 0 0')=='ERR stale'
            marker=Path(directory,'generator.txt').read_text().strip();assert marker.endswith('+rotation-1'),marker
    finally:stop(proc)
    proc,client=start(directory,port)
    try:
        with client:
            stream=client.makefile('rb');assert req(client,stream,'HELLO 10')=='OK VOXGIE 10'
            pieces=entities(client,stream);assert len(pieces)==2 and sum(int(p[7]) for p in pieces)==11,pieces
            assert all(int(p[8])==0 and float(p[13])<0 for p in pieces),pieces
    finally:stop(proc)
# A connected v9 client holds the scene in the old representation; once it
# disconnects, an off-centre body can start a collision-checked v10 lean.
with tempfile.TemporaryDirectory() as directory:
    with socket.socket() as p: p.bind(('127.0.0.1',0));port=p.getsockname()[1]
    proc,client=start(directory,port)
    try:
        with client, client.makefile('rb') as stream:
            assert req(client,stream,'HELLO 10')=='OK VOXGIE 10'
            with socket.create_connection(('127.0.0.1',port),timeout=2) as legacy, legacy.makefile('rb') as old:
                legacy.settimeout(4);assert req(legacy,old,'HELLO 9')=='OK VOXGIE 9'
                assert req(client,stream,'SET 351 198 0 3')=='OK'
                assert req(client,stream,'SET 354 196 0 3')=='OK'
                for x in range(350,363):assert req(client,stream,f'SET {x} 200 0 7')=='OK'
                assert req(client,stream,'BREAK 350 200 0 0')=='OK 1'
                deadline=time.monotonic()+1.0
                while time.monotonic()<deadline:
                    for item in entities(client,stream):assert int(item[8])==-1,item
                    time.sleep(.04)
                assert req(legacy,old,'ENTITY_LIST').startswith('OK 1 ')
            deadline=time.monotonic()+6;angles=[]
            while time.monotonic()<deadline:
                angles=[float(item[13]) for item in entities(client,stream) if int(item[8])!=-1]
                if angles:break
                time.sleep(.04)
            assert angles, 'body did not resume angular simulation after legacy disconnect'
    finally:stop(proc)
# A persisted body above v10's 4096-voxel angular limit must never be sent
# to an old v10 replica. v11 uses the same fields with the raised limit.
with tempfile.TemporaryDirectory() as directory:
    data=bytearray(b'VGO02')+struct.pack('>I',1)
    data+=struct.pack('>QqqqddI',1,0,200,0,0.0,0.0,5000)
    data+=struct.pack('>BBBqqqdB',1,0,1,0,0,0,-.01,1)
    for x in range(5000):data+=struct.pack('>qqqB',x,0,0,7)
    checksum=2166136261
    for byte in data:checksum=((checksum^byte)*16777619)&0xffffffff
    data+=struct.pack('>I',checksum)
    Path(directory,'generator.txt').write_text('biomes-7+objects-1+rotation-1\n')
    Path(directory,'bodies.vgo').write_bytes(data)
    with socket.socket() as p:p.bind(('127.0.0.1',0));port=p.getsockname()[1]
    proc,client=start(directory,port)
    try:
        with client, client.makefile('rb') as stream:
            assert req(client,stream,'HELLO 11')=='OK VOXGIE 11'
            bodies=entities(client,stream);assert len(bodies)==1 and int(bodies[0][7])==5000 and int(bodies[0][8])==0,bodies
            if len(sys.argv)>2:
                observed=subprocess.run([sys.argv[2],str(port),'--live-rotation'],capture_output=True,text=True,timeout=30)
                assert observed.returncode==0,(observed.returncode,observed.stdout,observed.stderr)
            for hello in ('HELLO 10','HELLO 9','HELLO'):
                with socket.create_connection(('127.0.0.1',port),timeout=2) as old,old.makefile('rb') as stream_old:
                    old.settimeout(4);assert req(old,stream_old,hello)=='ERR protocol'
    finally:stop(proc)
# Mixed stone/dirt/lamp structures also detach into streamed bodies; material
# identities and terrain removal must survive a real server restart.
with tempfile.TemporaryDirectory() as directory:
    with socket.socket() as p:p.bind(('127.0.0.1',0));port=p.getsockname()[1]
    proc,client=start(directory,port)
    try:
        with client, client.makefile('rb') as stream:
            assert req(client,stream,'HELLO 11')=='OK VOXGIE 11'
            assert req(client,stream,'SET 500 199 0 3')=='OK'
            for y in range(200,213):assert req(client,stream,f'SET 500 {y} 0 {22 if y%3==0 else 3 if y%3==1 else 2}')=='OK'
            assert req(client,stream,'BREAK 500 200 0 0')=='OK 1'
            items=entities(client,stream);assert len(items)==1 and int(items[0][7])==12,items
            ent,rev=int(items[0][0]),int(items[0][1])
            page=req(client,stream,f'ENTITY_PAGE {ent} {rev} 0 128').split()
            assert page[:6]==['OK',str(ent),str(rev),'0','12','12'],page[:6]
            assert {int(page[9+i*4]) for i in range(12)}=={2,3,22}
            assert req(client,stream,'GET 500 205 0')=='OK 0'
    finally:stop(proc)
    proc,client=start(directory,port)
    try:
        with client,client.makefile('rb') as stream:
            assert req(client,stream,'HELLO 11')=='OK VOXGIE 11'
            items=entities(client,stream);assert len(items)==1 and int(items[0][7])==12,items
    finally:stop(proc)
# Static overload must split non-tree materials on the authoritative server;
# all geometry remains separately streamed and survives restart.
with tempfile.TemporaryDirectory() as directory:
    with socket.socket() as p:p.bind(('127.0.0.1',0));port=p.getsockname()[1]
    proc,client=start(directory,port)
    try:
        with client,client.makefile('rb') as stream:
            assert req(client,stream,'HELLO 11')=='OK VOXGIE 11'
            assert req(client,stream,'SET 700 199 0 3')=='OK'
            assert req(client,stream,'SET 700 200 0 7')=='OK'
            assert req(client,stream,'SET 700 201 0 22')=='OK'
            for y in range(201,231):assert req(client,stream,f'SET 701 {y} 0 3')=='OK'
            assert req(client,stream,'BREAK 700 200 0 0')=='OK 1'
            deadline=time.monotonic()+8;pieces=[]
            while time.monotonic()<deadline:
                pieces=entities(client,stream)
                if len(pieces)==2:break
                time.sleep(.03)
            assert len(pieces)==2 and sum(int(p[7]) for p in pieces)==31,pieces
            mats=[]
            for p in pieces:
                page=req(client,stream,f'ENTITY_PAGE {p[0]} {p[1]} 0 128').split()
                mats.extend(int(page[9+i*4]) for i in range(int(page[4])))
            assert mats.count(3)==30 and mats.count(22)==1,mats
    finally:stop(proc)
    proc,client=start(directory,port)
    try:
        with client,client.makefile('rb') as stream:
            assert req(client,stream,'HELLO 11')=='OK VOXGIE 11'
            pieces=entities(client,stream);assert len(pieces)==2 and sum(int(p[7]) for p in pieces)==31,pieces
    finally:stop(proc)
print('Server rotation, v10 streaming, legacy gating, oriented edits and restart verified')
