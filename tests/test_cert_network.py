import os,socket,subprocess,sys,tempfile,time,threading
from pathlib import Path
server_bin,client_bin,game_bin=sys.argv[1:4]
class Proxy:
    def __init__(self,target,tamper=False):
        self.listener=socket.socket();self.listener.bind(('127.0.0.1',0));self.listener.listen(1);self.port=self.listener.getsockname()[1]
        self.target=target;self.tamper=tamper;self.records=[];self.changed=False
        self.thread=threading.Thread(target=self.serve,daemon=True);self.thread.start()
    @staticmethod
    def exact(sock,n):
        data=bytearray()
        while len(data)<n:
            part=sock.recv(n-len(data))
            if not part:return None
            data.extend(part)
        return data
    def serve(self):
        try:
            down,_=self.listener.accept()
            with down,socket.create_connection(('127.0.0.1',self.target),timeout=5) as up:
                down.settimeout(15);up.settimeout(15)
                def pump(source,dest,client_side):
                    try:
                        while True:
                            header=self.exact(source,5)
                            if header is None:break
                            size=int.from_bytes(header[3:5],'big')
                            if size>20000:break
                            payload=self.exact(source,size)
                            if payload is None:break
                            if client_side and self.tamper and header[0]==23 and not self.changed and len(payload)>10:
                                payload[len(payload)//2]^=1;self.changed=True
                            self.records.append(bytes(header)+bytes(payload));dest.sendall(header+payload)
                    except OSError:pass
                    finally:
                        try:dest.shutdown(socket.SHUT_WR)
                        except OSError:pass
                worker=threading.Thread(target=pump,args=(down,up,True),daemon=True);worker.start();pump(up,down,False);worker.join(timeout=3)
        except OSError:pass
        finally:self.listener.close()
    def join(self):self.thread.join(timeout=5)
with tempfile.TemporaryDirectory() as directory:
    root=Path(directory);env={**os.environ,'VOXGIE_LOG_DIR':str(root/'logs'),'SDL_VIDEODRIVER':'dummy'}
    def generate(name):
        crt=root/(name+'.crt');key=root/(name+'.key')
        result=subprocess.run([server_bin,'--generate-certificate',str(crt),str(key)],env=env,capture_output=True,timeout=10)
        assert result.returncode==0,(result.stdout,result.stderr)
        assert crt.exists() and key.exists()
        if os.name!='nt':assert key.stat().st_mode&0o077==0
        duplicate=subprocess.run([server_bin,'--generate-certificate',str(crt),str(key)],env=env,capture_output=True,timeout=10)
        assert duplicate.returncode!=0
        return crt,key
    server_cert,server_key=generate('server'); editor_cert,editor_key=generate('editor');viewer_cert,viewer_key=generate('viewer');intruder_cert,intruder_key=generate('intruder')
    registry=root/'cert-users';registry.write_text('Editor editor editor.crt\nViewer viewer viewer.crt\n',encoding='ascii')
    def port():
        with socket.socket() as s:s.bind(('127.0.0.1',0));return s.getsockname()[1]
    def start():
        n=port();p=subprocess.Popen([server_bin,str(n),str(root/'world'),'--certificate',str(server_cert),'--private-key',str(server_key),'--cert-users',str(registry)],env=env,stdout=subprocess.PIPE,stderr=subprocess.PIPE)
        for _ in range(150):
            try:
                with socket.create_connection(('127.0.0.1',n),timeout=.2):break
            except OSError:
                if p.poll() is not None:raise AssertionError(p.stderr.read())
                time.sleep(.02)
        else:raise AssertionError('server not ready')
        return n,p
    def stop(p):
        p.terminate()
        try:p.wait(timeout=5)
        except subprocess.TimeoutExpired:p.kill();p.wait()
    def client(n,crt,key,pin,commands):
        return subprocess.run([client_bin,'127.0.0.1',str(n),'--certificate',str(crt),'--private-key',str(key),'--server-cert',str(pin)],input=commands,env=env,capture_output=True,timeout=15)
    for args in ([server_bin,'--certificate',str(server_cert)],[client_bin,'--certificate',str(editor_cert)],[game_bin,'--certificate',str(editor_cert)]):
        assert subprocess.run(args,env=env,capture_output=True,timeout=5).returncode!=0,args
    # A user cannot be pinned to the same public key as the server or another user.
    for text in ('Editor editor server.crt\n','Editor editor editor.crt\nViewer viewer editor.crt\n','Editor admin editor.crt\n','Alice editor absent.crt\n'):
        registry.write_text(text,encoding='ascii')
        result=subprocess.run([server_bin,str(port()),str(root/'badworld'),'--certificate',str(server_cert),'--private-key',str(server_key),'--cert-users',str(registry)],env=env,capture_output=True,timeout=5)
        assert result.returncode!=0,(text,result.stderr)
    registry.write_text('Editor editor editor.crt\nViewer viewer viewer.crt\n',encoding='ascii')
    n,p=start()
    try:
        e=client(n,editor_cert,editor_key,server_cert,b'HELLO\nSET 1 1000000 1 22\nGET 1 1000000 1\n')
        assert e.returncode==0 and e.stdout.replace(b'\r\n',b'\n').splitlines()==[b'OK VOXGIE 8',b'OK',b'OK 22'],(e.stdout,e.stderr)
        v=client(n,viewer_cert,viewer_key,server_cert,b'HELLO 11\nJOIN\nSET 1 1000000 1 23\nBREAK 1 1000000 1 0\nGET 1 1000000 1\nSOCIAL_POLL 0 0\n')
        lines=v.stdout.replace(b'\r\n',b'\n').splitlines();assert v.returncode==0,(v.stdout,v.stderr)
        assert lines[0]==b'OK VOXGIE 11' and lines[1].startswith(b'OK ') and lines[2:5]==[b'ERR forbidden',b'ERR forbidden',b'OK 22'] and b'566965776572' in lines[5],lines
        for crt,key,pin in [(intruder_cert,intruder_key,server_cert),(viewer_cert,editor_key,server_cert),(viewer_cert,viewer_key,intruder_cert),(server_cert,server_key,server_cert)]:
            result=client(n,crt,key,pin,b'GET 1 1000000 1\n');assert result.returncode!=0,(crt,key,pin,result.stdout,result.stderr)
        with socket.create_connection(('127.0.0.1',n),timeout=3) as plain:
            plain.settimeout(4);plain.sendall(b'SET 1 1000000 1 23\n')
            try:result=plain.recv(64)
            except OSError:result=b''
            assert not result.startswith(b'OK')
        # A proxy sees ciphertext only; a modified TLS record cannot mutate the world.
        proxy=Proxy(n)
        good=client(proxy.port,editor_cert,editor_key,server_cert,b'GET 1 1000000 1\n');proxy.join()
        assert good.returncode==0 and b'GET 1 1000000 1' not in b''.join(proxy.records),(good.stdout,good.stderr)
        proxy=Proxy(n,True)
        broken=client(proxy.port,editor_cert,editor_key,server_cert,b'SET 2 1000000 1 22\n');proxy.join()
        assert proxy.changed and broken.returncode!=0,(broken.stdout,broken.stderr)
        assert client(n,editor_cert,editor_key,server_cert,b'GET 2 1000000 1\n').stdout.strip()==b'OK 0'
        game=subprocess.run([game_bin,'--host','127.0.0.1','--port',str(n),'--certificate',str(viewer_cert),'--private-key',str(viewer_key),'--server-cert',str(server_cert),'--settings',str(root/'settings'),'--smoke',str(root/'screen.ppm'),'--smoke-seconds','3'],env=env,capture_output=True,timeout=20)
        assert game.returncode==0,(game.stdout,game.stderr)
    finally:stop(p)
    registry.write_text('Editor editor editor.crt\n',encoding='ascii');n,p=start()
    try:
        assert client(n,viewer_cert,viewer_key,server_cert,b'HELLO\n').returncode!=0
        assert client(n,editor_cert,editor_key,server_cert,b'HELLO\n').returncode==0
    finally:stop(p)
    private_keys=[p.read_bytes().strip() for p in (server_key,editor_key,viewer_key,intruder_key)]
    for path in (root/'logs').glob('*.jsonl'):
        contents=path.read_bytes();assert all(secret not in contents for secret in private_keys),path
print('Mutual TLS pinned certificates, roles, wrong peers and revocation passed')
