import os,socket,subprocess,sys,tempfile,time
from pathlib import Path
server_bin=sys.argv[1]
with tempfile.TemporaryDirectory() as tmp:
    root=Path(tmp);world=root/'world';env={**os.environ,'VOXGIE_LOG_DIR':str(root/'logs')}
    def free_port():
        with socket.socket() as s:s.bind(('127.0.0.1',0));return s.getsockname()[1]
    def start():
        p=subprocess.Popen([server_bin,str(free_port()),str(world),'--lan','--lan-port','0','--untrusted-nickname-profiles'],env=env,stdout=subprocess.PIPE,stderr=subprocess.PIPE)
        try:
            with socket.socket(socket.AF_INET,socket.SOCK_DGRAM) as s:
                s.settimeout(.2)
                deadline=time.monotonic()+10
                while time.monotonic()<deadline:
                    try:
                        s.sendto(b'VOXGIE_DISCOVER_9',('127.0.0.1',27021))
                        parts=s.recvfrom(256)[0].split()
                        if parts[0]==b'VOXGIE_SERVER_9' and parts[3]==b'0':return p,int(parts[1])
                    except (socket.timeout,ConnectionRefusedError,ConnectionResetError):pass
                    # Windows may report an immediate ICMP reset instead of
                    # waiting for the socket timeout while the server starts.
                    time.sleep(.05)
            raise AssertionError('LAN failed to open')
        except BaseException:
            if p.poll() is None: p.kill()
            p.wait()
            raise
    def stop(p):
        p.terminate()
        try:p.wait(timeout=5)
        except subprocess.TimeoutExpired:p.kill();p.wait()
    def session(port,name,coords=None):
        with socket.create_connection(('127.0.0.1',port),timeout=3) as sock:
            sock.settimeout(3)
            f=sock.makefile('rb')
            def req(line):sock.sendall((line+'\n').encode());return f.readline().decode().strip()
            assert req('HELLO 12')=='OK VOXGIE 12'
            assert req('JOIN').startswith('OK ')
            assert req('STATE 1 2 3')=='ERR nickname_required'
            assert req('SOCIAL_NICK_AUTO')=='ERR nickname_required'
            result=req('SOCIAL_NICK '+name.encode().hex()).split()
            assert result[0]=='OK' and len(result)==5,result
            if coords:assert req('STATE %d %d %d'%coords).startswith('OK ')
            f.close()
        time.sleep(.2) # let the server process disconnect before a possible restart
        return tuple(map(float,result[2:]))
    p,port=start()
    try:
        session(port,'Alice',(101,202,303));session(port,'Bob',(404,505,606))
    finally:stop(p)
    p,port=start()
    try:
        assert session(port,'Alice')==(101,202,303)
        assert session(port,'Bob')==(404,505,606)
        # This mode has no identity authentication: any client can claim Alice.
        assert session(port,'ALICE')==(101,202,303)
    finally:stop(p)
print('Explicitly untrusted LAN profiles persist by nickname and remain impersonable')
