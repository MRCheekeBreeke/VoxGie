import os,socket,subprocess,sys,tempfile,time
from pathlib import Path
server_bin,client_bin,game_bin=sys.argv[1:4]
with tempfile.TemporaryDirectory() as directory:
    root=Path(directory);env={**os.environ,'VOXGIE_LOG_DIR':str(root/'logs'),'SDL_VIDEODRIVER':'dummy'}
    editor=root/'editor.key';viewer=root/'viewer.key';wrong=root/'wrong.key'
    for key in (editor,viewer,wrong):
        assert subprocess.run([server_bin,'--generate-key',str(key)],env=env,capture_output=True,timeout=5).returncode==0
    registry=root/'users.txt';registry.write_text('Editor editor editor.key\nViewer viewer viewer.key\n',encoding='ascii')
    def available_port():
        with socket.socket() as s:s.bind(('127.0.0.1',0));return s.getsockname()[1]
    def start():
        port=available_port()
        p=subprocess.Popen([server_bin,str(port),str(root/'world'),'--secure-users',str(registry)],env=env,stdout=subprocess.PIPE,stderr=subprocess.PIPE)
        for _ in range(150):
            try:
                with socket.create_connection(('127.0.0.1',port),timeout=.2):break
            except OSError:
                if p.poll() is not None:raise AssertionError(p.stderr.read())
                time.sleep(.02)
        else:raise AssertionError('server not ready')
        return port,p
    def stop(p):
        p.terminate()
        try:p.wait(timeout=5)
        except subprocess.TimeoutExpired:p.kill();p.wait()
    def client(port,name,key,commands):
        return subprocess.run([client_bin,'127.0.0.1',str(port),'--secure-key',str(key),'--identity',name],input=commands,env=env,capture_output=True,timeout=12)
    # Registry rejects unknown roles, invalid identities, duplicates and duplicate keys.
    for contents in ('', 'bad$name editor editor.key\n', 'a admin editor.key\n', 'abc editor editor.key\nABC viewer viewer.key\n', 'one editor editor.key\ntwo viewer editor.key\n', 'one editor absent.key\n'):
        registry.write_text(contents,encoding='ascii')
        p=subprocess.run([server_bin,str(available_port()),str(root/'badworld'),'--secure-users',str(registry)],env=env,capture_output=True,timeout=5)
        assert p.returncode!=0,(contents,p.stdout,p.stderr)
    for args in ([server_bin,'--secure-users'],[server_bin,'--secure-users','--lan'],[client_bin,'--identity','Editor'],[game_bin,'--identity','Editor'],[client_bin,'--identity','!','--secure-key',str(editor)]):
        assert subprocess.run(args,env=env,capture_output=True,timeout=5).returncode!=0,args
    registry.write_text('Editor editor editor.key\nViewer viewer viewer.key\n',encoding='ascii')
    port,p=start()
    try:
        # Viewer can read and chat, but cannot issue any world mutation.
        v=client(port,'Viewer',viewer,b'HELLO 11\nJOIN\nGET 1 1000000 1\nSET 1 1000000 1 22\n PLACE 1 1000000 1 22\n\vBREAK 1 1000000 1 0\nENTITY_BREAK 1 1 0 0 0 0\nSOCIAL_NICK 456469746f72\nSOCIAL_POLL 0 0\n')
        assert v.returncode==0,(v.stdout,v.stderr)
        lines=v.stdout.replace(b'\r\n',b'\n').splitlines()
        assert lines[0]==b'OK VOXGIE 11' and lines[1].startswith(b'OK ') and lines[2]==b'OK 0',lines
        assert lines[3:7]==[b'ERR forbidden']*4 and lines[7]==b'ERR nickname_locked' and b'566965776572' in lines[8],lines
        # Positions are per authenticated identity, never shared across identities.
        for name,key,coords in [('Viewer',viewer,(101,222,303)),('Editor',editor,(404,225,606))]:
            cmd=('HELLO 11\nJOIN\nSTATE %s %s %s\n' % coords).encode()
            result=client(port,name,key,cmd)
            assert result.returncode==0,(result.stdout,result.stderr)
        # The server may need one event-loop iteration to process disconnects.
        time.sleep(.25)
        for name,key,coords in [('Viewer',viewer,(101,222,303)),('Editor',editor,(404,225,606))]:
            result=client(port,name,key,b'HELLO 11\nJOIN\n')
            assert result.returncode==0,(result.stdout,result.stderr)
            join=result.stdout.replace(b'\r\n',b'\n').splitlines()[1].split()
            assert tuple(map(float,join[2:5]))==coords,(name,join)
        e=client(port,'Editor',editor,b'HELLO\nSET 1 1000000 1 22\nGET 1 1000000 1\n')
        assert e.returncode==0 and e.stdout.replace(b'\r\n',b'\n').splitlines()==[b'OK VOXGIE 8',b'OK',b'OK 22'],(e.stdout,e.stderr)
        for name,key in [('Editor',viewer),('Viewer',editor),('Viewer',wrong),('Unknown',viewer)]:
            bad=client(port,name,key,b'GET 1 1000000 1\n');assert bad.returncode!=0,(name,bad.stdout,bad.stderr)
        group=subprocess.run([client_bin,'127.0.0.1',str(port),'--secure-key',str(editor)],input=b'GET 1 1000000 1\n',env=env,capture_output=True,timeout=10)
        assert group.returncode!=0
        # Concurrent use of one authenticated identity is denied.
        hold=subprocess.Popen([client_bin,'127.0.0.1',str(port),'--secure-key',str(viewer),'--identity','Viewer'],stdin=subprocess.PIPE,stdout=subprocess.PIPE,stderr=subprocess.PIPE,env=env)
        try:
            hold.stdin.write(b'HELLO\n');hold.stdin.flush();hello=hold.stdout.readline().strip();assert hello==b'OK VOXGIE 8',hello
            duplicate=client(port,'Viewer',viewer,b'HELLO\n');assert duplicate.returncode!=0,(duplicate.stdout,duplicate.stderr)
        finally:
            hold.stdin.close();hold.wait(timeout=5)
        rejected=subprocess.run([game_bin,'--host','127.0.0.1','--port',str(port),'--secure-key',str(viewer),'--identity','Viewer','--nickname','Other','--settings',str(root/'wrong-settings'),'--smoke',str(root/'rejected.ppm'),'--smoke-seconds','3'],env=env,capture_output=True,timeout=20)
        assert rejected.returncode!=0 and b'NICKNAME REJECTED' in rejected.stderr,(rejected.stdout,rejected.stderr)
        game=subprocess.run([game_bin,'--host','127.0.0.1','--port',str(port),'--secure-key',str(viewer),'--identity','Viewer','--settings',str(root/'settings'),'--smoke',str(root/'screen.ppm'),'--smoke-seconds','3'],env=env,capture_output=True,timeout=20)
        assert game.returncode==0,(game.stdout,game.stderr)
    finally:stop(p)
    # Removing an identity and restarting revokes it without rotating others.
    registry.write_text('Editor editor editor.key\n',encoding='ascii')
    port,p=start()
    try:
        assert client(port,'Viewer',viewer,b'HELLO\n').returncode!=0
        saved=client(port,'Editor',editor,b'HELLO\nJOIN\n')
        assert saved.returncode==0,(saved.stdout,saved.stderr)
        join=saved.stdout.replace(b'\r\n',b'\n').splitlines()[1].split()
        assert tuple(map(float,join[2:5]))==(404,225,606),join
    finally:stop(p)
    secrets=[key.read_text().strip().encode() for key in (viewer,editor,wrong)]
    for f in (root/'logs').glob('*.jsonl'):
        content=f.read_bytes();assert all(secret not in content for secret in secrets),f
print('Independent TLS identities, roles, duplicate login and revocation passed')
