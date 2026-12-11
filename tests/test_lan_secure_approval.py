import os,queue,socket,subprocess,sys,tempfile,threading,time
from pathlib import Path
server_bin,client_bin,game_bin=sys.argv[1:4]
with tempfile.TemporaryDirectory() as tmp:
    root=Path(tmp);world=root/'world'
    env={**os.environ,'SDL_VIDEODRIVER':'dummy','VOXGIE_LOG_DIR':str(root/'logs')}
    key=root/'guest.key'
    assert subprocess.run([server_bin,'--generate-key',str(key)],env=env,capture_output=True).returncode==0
    registry=root/'users.txt';registry.write_text('Guest editor guest.key\n')
    with socket.socket() as s:s.bind(('127.0.0.1',0));mainport=s.getsockname()[1]
    server=subprocess.Popen([server_bin,str(mainport),str(world),'--secure-users',str(registry),'--lan','--lan-port','0','--lan-name','Test World','--nickname-policy','--require-approval'],env=env,stdout=subprocess.PIPE,stderr=subprocess.PIPE)
    lines=queue.Queue()
    def read_lines():
        for line in iter(server.stdout.readline,b''): lines.put(line.decode().strip())
    threading.Thread(target=read_lines,daemon=True).start()
    def next_approval():
        deadline=time.monotonic()+15
        while time.monotonic()<deadline:
            line=lines.get(timeout=max(.1,deadline-time.monotonic()))
            if line.startswith('APPROVAL '):return line.split()[1]
        raise AssertionError('approval not announced')
    def discover():
        with socket.socket(socket.AF_INET,socket.SOCK_DGRAM) as s:
            s.settimeout(.2)
            deadline=time.monotonic()+10
            while time.monotonic()<deadline:
                try:
                    s.sendto(b'VOXGIE_DISCOVER_9',('127.0.0.1',27021))
                    return s.recvfrom(256)[0].decode()
                except (socket.timeout,ConnectionRefusedError,ConnectionResetError):pass
                # A Windows UDP reset can be immediate, not a timeout.
                time.sleep(.05)
        raise AssertionError('LAN discovery unavailable')
    def run_client(port):
        return subprocess.Popen([client_bin,'127.0.0.1',str(port),'--secure-key',str(key),'--identity','Guest'],env=env,stdin=subprocess.PIPE,stdout=subprocess.PIPE,stderr=subprocess.PIPE,bufsize=0)
    def req(p,line):
        p.stdin.write((line+'\n').encode());p.stdin.flush();return p.stdout.readline().decode().strip()
    try:
        response=discover().split()
        assert response[0]=='VOXGIE_SERVER_9' and bytes.fromhex(response[2])==b'Test World' and response[3]=='1',response
        port=int(response[1]);assert port and port!=mainport
        # No plaintext handshake and no permission without the host's decision.
        with socket.create_connection(('127.0.0.1',port),timeout=2) as plain:
            plain.settimeout(3);plain.sendall(b'HELLO 12\n')
            try: assert not plain.recv(128).startswith(b'OK')
            except (ConnectionResetError,TimeoutError):pass
        p=run_client(port)
        try:
            p.stdin.write(b'HELLO 12\n');p.stdin.flush()
            request_id=next_approval()
            assert p.stdout.readline().strip()==b'ERR approval_pending'
            assert req(p,'SET 1 200 1 22')=='ERR approval_pending'
            (world/'approvals'/(request_id+'.deny')).touch()
            for _ in range(30):
                answer=req(p,'HELLO 12')
                if answer!='ERR approval_pending':break
                time.sleep(.05)
            assert answer=='ERR approval_denied',answer
        finally:
            p.stdin.close();p.wait(timeout=5)
        time.sleep(.2)
        # Real game retries while pending, then connects after the host approves.
        game=subprocess.Popen([game_bin,'--host','127.0.0.1','--port',str(port),'--secure-key',str(key),'--identity','Guest','--nickname','Player','--settings',str(root/'settings'),'--smoke',str(root/'screen.ppm'),'--smoke-seconds','6'],env=env,stdout=subprocess.PIPE,stderr=subprocess.PIPE)
        request_id=next_approval();time.sleep(.8)
        assert game.poll() is None
        (world/'approvals'/(request_id+'.allow')).touch()
        out,err=game.communicate(timeout=20)
        assert game.returncode==0,(out,err)
    finally:
        server.terminate()
        try: server.wait(timeout=5)
        except subprocess.TimeoutExpired: server.kill();server.wait()
print('Random-port TLS LAN discovery and explicit admission verified')
