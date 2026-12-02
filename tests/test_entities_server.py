import socket, subprocess, sys, tempfile, time


def start(directory, port):
    server = subprocess.Popen([sys.argv[1], str(port), directory], stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    for _ in range(150):
        try:
            client = socket.create_connection(('127.0.0.1', port), timeout=.2)
            client.settimeout(5)
            return server, client
        except OSError:
            if server.poll() is not None:
                raise RuntimeError(server.stderr.read().decode(errors='replace'))
            time.sleep(.02)
    server.kill(); server.wait(); raise RuntimeError('server did not start')


def stop(server):
    running = server.poll() is None
    if running: server.terminate()
    try: server.wait(timeout=10)
    except subprocess.TimeoutExpired:
        server.kill(); server.wait(); raise AssertionError('server did not stop')
    if not (server.returncode == 0 or (sys.platform == 'win32' and running and server.returncode == 1)):
        raise AssertionError(server.stderr.read().decode(errors='replace'))


def request(client, stream, cmd):
    client.sendall((cmd+'\n').encode())
    line=stream.readline().decode().strip()
    assert line, ('connection closed',cmd)
    return line


def entity_list(client, stream):
    values=request(client,stream,'ENTITY_LIST').split()
    assert values[0]=='OK'
    count=int(values[1]); assert len(values)==2+count*8,values
    result=[]
    for i in range(count):
        t=values[2+i*8:10+i*8]
        result.append(dict(id=int(t[0]),rev=int(t[1]),origin=tuple(map(int,t[2:5])),offset=float(t[5]),velocity=float(t[6]),count=int(t[7])))
    return result


def geometry(client,stream,item):
    out=[]
    for start_at in range(0,item['count'],5):
        tokens=request(client,stream,f"ENTITY_PAGE {item['id']} {item['rev']} {start_at} 5").split()
        assert tokens[:4]==['OK',str(item['id']),str(item['rev']),str(start_at)],tokens
        n,total=int(tokens[4]),int(tokens[5]);assert total==item['count'] and len(tokens)==6+n*4
        out.extend(tuple(map(int,tokens[j:j+4])) for j in range(6,len(tokens),4))
    return out


with tempfile.TemporaryDirectory() as directory:
    with socket.socket() as sock: sock.bind(('127.0.0.1',0)); port=sock.getsockname()[1]
    server,client=start(directory,port)
    try:
        with client,socket.create_connection(('127.0.0.1',port),timeout=2) as legacy:
            legacy.settimeout(5);f=client.makefile('rb');lf=legacy.makefile('rb')
            assert request(legacy,lf,'ENTITY_LIST')=='ERR protocol'
            assert request(client,f,'HELLO 9')=='OK VOXGIE 9'
            assert request(client,f,'HELLO')=='OK VOXGIE 9'
            assert request(legacy,lf,'HELLO')=='OK VOXGIE 8'
            assert request(client,f,'ENTITY_LIST')=='OK 0'
            assert request(legacy,lf,'CHUNK_ENTITY 0 12 0 -1')=='ERR protocol'
            chunk,list_response=request(client,f,'CHUNK_ENTITY 0 12 0 -1').split(' | ')
            assert chunk.startswith('C OK ') and list_response=='OK 0'
            assert request(client,f,'CHUNK_ENTITY 0 12 0 invalid').startswith('C ERR arguments | OK 0')
            assert request(client,f,'SET 15 120 0 3')=='OK'
            for y in range(200,217):assert request(client,f,f'SET 15 {y} 0 7')=='OK'
            assert request(client,f,'BREAK 15 200 0 0')=='OK 1'
            items=entity_list(client,f);assert len(items)==1,items
            # A v10 observer gets the additional angular fields while the v9
            # and legacy streams keep their original wire format.
            with socket.create_connection(('127.0.0.1',port),timeout=2) as modern:
                modern.settimeout(5);mf=modern.makefile('rb')
                assert request(modern,mf,'HELLO 10')=='OK VOXGIE 10'
                assert request(modern,mf,'HELLO')=='OK VOXGIE 10'
                modern_list=request(modern,mf,'ENTITY_LIST').split()
                assert modern_list[:2]==['OK','1'] and len(modern_list)==16,modern_list
                assert modern_list[-6:]==['-1','0','0','0','0','0'],modern_list
                chunk,bundle=request(modern,mf,'CHUNK_ENTITY 0 12 0 -1').split(' | ')
                assert chunk.startswith('C OK ') and bundle.split()[-6:]==['-1','0','0','0','0','0']
            obj=items[0];assert obj['count']==16
            cells=geometry(client,f,obj)
            assert len(cells)==16 and {c[3] for c in cells}=={7}
            assert len({c[:3] for c in cells})==16
            assert request(client,f,'GET 15 205 0')=='OK 0'  # terrain has no entity
            assert request(client,f,'BREAK 15 205 0 0')=='OK 0' # no implicit entity edit
            assert entity_list(client,f)[0]['rev']==obj['rev']
            snapshot=request(client,f,'CHUNK_PACK 0 12 0 -1').split();assert snapshot[:1]==['OK'];chunk_rev=int(snapshot[1])
            world_rev=int(request(client,f,'REVISION').split()[1])
            # Movement changes the independent transform, not terrain revisions.
            deadline=time.monotonic()+6; positions=[]
            while time.monotonic()<deadline:
                now=entity_list(client,f)[0]
                positions.append(now['origin'][1]+now['offset'])
                assert now['id']==obj['id'] and now['rev']==obj['rev']
                if now['origin'][1]==121 and now['offset']==0:break
                time.sleep(.05)
            else:raise AssertionError('entity did not reach support')
            assert max(positions)>min(positions),positions
            assert request(client,f,'REVISION')==f'OK {world_rev}'
            assert request(client,f,f'CHANGES {world_rev}')==f'OK {world_rev} 0'
            assert request(client,f,f'CHUNK_PACK 0 12 0 {chunk_rev}')=='SAME'
            assert request(client,f,'GET 15 121 0')=='OK 0'
            assert request(legacy,lf,'GET 15 121 0')=='OK 7'
            assert request(client,f,'SET 15 121 0 3')=='ERR occupied'
            assert request(client,f,f"ENTITY_PAGE {obj['id']} {obj['rev']} 0 129")=='ERR range'
            assert request(client,f,f"ENTITY_BREAK {obj['id']} {obj['rev']} -9223372036854775808 0 0 0")=='ERR range'
            assert request(client,f,f"ENTITY_BREAK {obj['id']} {obj['rev']} 0 7 0 0")=='OK 1'
            assert request(client,f,f"ENTITY_PAGE {obj['id']} {obj['rev']} 0 5")=='ERR stale'
            assert request(client,f,f"ENTITY_BREAK {obj['id']} {obj['rev']} 0 0 0 0")=='ERR stale'
            parts=entity_list(client,f);assert len(parts)==2 and sum(x['count'] for x in parts)==15,parts
            assert request(client,f,'GET 15 128 0')=='OK 0'
            all_cells=[cell for p in parts for cell in geometry(client,f,p)]
            assert len(all_cells)==15 and all(c[3]==7 for c in all_cells)
            time.sleep(1.2) # periodic body checkpoint, including on Windows
    finally:stop(server)
    server,client=start(directory,port)
    try:
        with client:
            f=client.makefile('rb');assert request(client,f,'HELLO 9')=='OK VOXGIE 9'
            parts=entity_list(client,f);assert len(parts)==2 and sum(x['count'] for x in parts)==15
            assert request(client,f,'GET 15 121 0')=='OK 0'
            assert len([cell for p in parts for cell in geometry(client,f,p)])==15
    finally:stop(server)
print('Separate entity stream, terrain isolation, revision-safe local edits and restart verified')

# A supported, off-centre beam rotates as a single entity. Its geometry revision
# changes but terrain revisions do not, and old page/edit requests are rejected.
with tempfile.TemporaryDirectory() as directory:
    with socket.socket() as sock: sock.bind(('127.0.0.1',0)); port=sock.getsockname()[1]
    server,client=start(directory,port)
    try:
        with client:
            f=client.makefile('rb');assert request(client,f,'HELLO 9')=='OK VOXGIE 9'
            for x,y,z in [(15,199,0),(16,198,0),(17,188,0),(20,197,0)]:
                assert request(client,f,f'SET {x} {y} {z} 3')=='OK'
            for x in range(15,27):assert request(client,f,f'SET {x} 200 0 7')=='OK'
            assert request(client,f,'BREAK 15 200 0 0')=='OK 1'
            time.sleep(.35) # Blocked arc keeps the original geometry stable.
            items=entity_list(client,f);assert len(items)==1,items
            old=items[0]; old_cells=geometry(client,f,old)
            assert len(old_cells)==11 and len({c[0] for c in old_cells})==11
            assert request(client,f,'SET 20 197 0 0')=='OK'
            terrain_rev=int(request(client,f,'REVISION').split()[1])
            deadline=time.monotonic()+6
            while time.monotonic()<deadline:
                items=entity_list(client,f)
                if items and items[0]['rev']!=old['rev']:break
                time.sleep(.05)
            else:raise AssertionError('entity did not topple after removing obstruction')
            new=items[0];assert new['id']==old['id'] and new['count']==old['count']
            new_cells=geometry(client,f,new)
            assert len({c[0] for c in new_cells})==1 and len({c[1] for c in new_cells})==11
            assert int(request(client,f,'REVISION').split()[1])==terrain_rev
            assert request(client,f,f"ENTITY_PAGE {old['id']} {old['rev']} 0 1")=='ERR stale'
            assert request(client,f,f"ENTITY_BREAK {old['id']} {old['rev']} 0 0 0 0")=='ERR stale'
            time.sleep(1.2)
    finally:stop(server)
    server,client=start(directory,port)
    try:
        with client:
            f=client.makefile('rb');assert request(client,f,'HELLO 9')=='OK VOXGIE 9'
            items=entity_list(client,f);assert len(items)==1 and items[0]['id']==old['id']
            assert geometry(client,f,items[0])==new_cells
    finally:stop(server)
print('Toppling changes only entity geometry revision and survives restart')
