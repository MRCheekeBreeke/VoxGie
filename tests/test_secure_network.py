import os, random, socket, subprocess, sys, tempfile, threading, time
from pathlib import Path

server_bin,client_bin,game_bin,probe_bin=sys.argv[1:5]
def free_port():
    with socket.socket() as s:s.bind(('127.0.0.1',0));return s.getsockname()[1]
def run_client(port,key,commands,timeout=15):
    return subprocess.run([client_bin,'127.0.0.1',str(port),'--secure-key',str(key)],input=commands,stdout=subprocess.PIPE,stderr=subprocess.PIPE,timeout=timeout)
class Proxy:
    def __init__(self,target,tamper=False,source=None):
        self.listener=socket.socket();self.listener.bind(('127.0.0.1',0));self.listener.listen(1);self.port=self.listener.getsockname()[1]
        self.target=target;self.tamper=tamper;self.source=source;self.records=[];self.changed=False
        self.thread=threading.Thread(target=self.serve,daemon=True);self.thread.start()
    @staticmethod
    def exact(s,n):
        data=bytearray()
        while len(data)<n:
            chunk=s.recv(n-len(data))
            if not chunk:return None
            data.extend(chunk)
        return data
    def serve(self):
        try:
            down,_=self.listener.accept()
            with down,socket.create_connection(('127.0.0.1',self.target),timeout=5,source_address=self.source) as up:
                down.settimeout(15);up.settimeout(15)
                def pump(source,destination,client_side):
                    try:
                        while True:
                            header=self.exact(source,5)
                            if header is None:break
                            n=int.from_bytes(header[3:5],'big')
                            if n>20000:break
                            payload=self.exact(source,n)
                            if payload is None:break
                            if client_side and self.tamper and header[0]==23 and not self.changed and len(payload)>10:
                                payload[len(payload)//2]^=1;self.changed=True
                            self.records.append(bytes(header)+bytes(payload));destination.sendall(header+payload)
                    except (OSError,ValueError):pass
                    finally:
                        try:destination.shutdown(socket.SHUT_WR)
                        except OSError:pass
                a=threading.Thread(target=pump,args=(down,up,True),daemon=True);a.start()
                pump(up,down,False);a.join(timeout=3)
        except OSError:pass
        finally:self.listener.close()
    def join(self):self.thread.join(timeout=5)

with tempfile.TemporaryDirectory() as d:
    base=Path(d);key=base/'key';wrong=base/'wrong';logs=base/'logs'
    env={**os.environ,'VOXGIE_LOG_DIR':str(logs),'SDL_VIDEODRIVER':'dummy'}
    for binary in (server_bin,client_bin,game_bin):
        for args in (["--secure-key"],["--secure-key", ""],["--secure-key", "--no-session-log"]):
            invalid_arg=subprocess.run([binary,*args],env=env,capture_output=True,timeout=5)
            assert invalid_arg.returncode!=0 and b'--secure-key' in invalid_arg.stderr,(binary,args,invalid_arg.stderr)
    for path in (key,wrong):
        result=subprocess.run([server_bin,'--generate-key',str(path)],env=env,capture_output=True,timeout=10)
        assert result.returncode==0,result.stderr
        assert len(path.read_bytes().strip())==64
        assert subprocess.run([server_bin,'--generate-key',str(path)],env=env,capture_output=True,timeout=10).returncode!=0
    secret=key.read_text().strip().encode()
    invalid=base/'invalid';invalid.write_text('short')
    assert subprocess.run([server_bin,'27020',str(base/'badworld'),'--secure-key',str(invalid)],env=env,capture_output=True,timeout=10).returncode!=0
    # A group key may now advertise LAN, but cannot satisfy individual nickname ownership.
    assert subprocess.run([server_bin,'27020',str(base/'badworld'),'--secure-key',str(key),'--lan','--nickname-policy'],env=env,capture_output=True,timeout=10).returncode!=0
    port=free_port();server=subprocess.Popen([server_bin,str(port),str(base/'world'),'--secure-key',str(key)],env=env,stdout=subprocess.PIPE,stderr=subprocess.PIPE)
    try:
        for _ in range(150):
            try:s=socket.create_connection(('127.0.0.1',port),timeout=.2);s.close();break
            except OSError:
                if server.poll() is not None:raise AssertionError(server.stderr.read())
                time.sleep(.02)
        else:raise AssertionError('server not ready')
        # One source cannot hold all eight pre-authentication slots. Freeing a
        # slot must allow a legitimate TLS handshake; authenticated sessions
        # do not count against the per-address pending limit.
        time.sleep(.15) # let the startup probe's closed socket be reaped
        stalled_peers=[]
        try:
            for _ in range(4):stalled_peers.append(socket.create_connection(('127.0.0.1',port),timeout=3))
            with socket.create_connection(('127.0.0.1',port),timeout=3) as excess:
                excess.settimeout(5)
                try:answer=excess.recv(1)
                except ConnectionResetError:answer=b''
                assert answer==b'', 'fifth same-address handshake not rejected'
            # Where the platform supports a second loopback source address,
            # an authenticated peer there still has access to the reserved slots.
            other_address=('127.0.0.2',0)
            try:
                probe=socket.create_connection(('127.0.0.1',port),timeout=3,source_address=other_address)
                probe.close()
            except OSError:other_address=None
            if other_address:
                proxy=Proxy(port,source=other_address)
                other=run_client(proxy.port,key,b'HELLO\n',timeout=5);proxy.join()
                assert other.returncode==0 and other.stdout.strip()==b'OK VOXGIE 8',(other.stdout,other.stderr)
            stalled_peers.pop().close()
            time.sleep(.2) # allow server to observe closed pending socket
            allowed=run_client(port,key,b'HELLO\n',timeout=5)
            assert allowed.returncode==0 and allowed.stdout.strip()==b'OK VOXGIE 8',(allowed.stdout,allowed.stderr)
        finally:
            for peer in stalled_peers:peer.close()
        time.sleep(.15)
        # Plaintext cannot issue commands, including world edits.
        with socket.create_connection(('127.0.0.1',port),timeout=3) as plain:
            plain.settimeout(4);plain.sendall(b'SET 1 1000000 1 22\n')
            try:answer=plain.recv(64)
            except (ConnectionResetError,OSError):answer=b''
            assert not answer.startswith(b'OK'),answer
        # Deterministic malformed TLS records exercise bounded pre-authentication
        # handling and ensure a legitimate peer can still connect afterwards.
        rng=random.Random(51973)
        for i in range(120):
            with socket.create_connection(('127.0.0.1',port),timeout=3) as s:
                length=rng.randrange(5,257);data=bytes(rng.randrange(256) for _ in range(length))
                if i%2==0:data=b'\x16\x03\x03'+(length-5).to_bytes(2,'big')+data[5:]
                try:s.sendall(data)
                except OSError:pass
            if i%20==0:time.sleep(.01)
        time.sleep(.3)
        after_fuzz=run_client(port,key,b'HELLO\n',timeout=8)
        assert server.poll() is None and after_fuzz.returncode==0 and after_fuzz.stdout.strip()==b'OK VOXGIE 8',(server.poll(),after_fuzz.stdout,after_fuzz.stderr)
        bad=run_client(port,wrong,b'HELLO\n');assert bad.returncode!=0 and b'handshake' in bad.stderr.lower(),bad.stderr
        pipeline=subprocess.run([probe_bin,str(port),str(key)],env=env,capture_output=True,timeout=15);assert pipeline.returncode==0,(pipeline.returncode,pipeline.stdout,pipeline.stderr)
        ordered=subprocess.run([probe_bin,str(port),str(key),'--break-order'],env=env,capture_output=True,timeout=20);assert ordered.returncode==0,(ordered.returncode,ordered.stdout,ordered.stderr)
        burst=subprocess.run([probe_bin,str(port),str(key),'--write-burst'],env=env,capture_output=True,timeout=20);assert burst.returncode==0,(burst.returncode,burst.stdout,burst.stderr)
        # Rate pressure is queued, not dropped, and another peer can make progress.
        flood=subprocess.Popen([probe_bin,str(port),str(key),'--read-burst'],env=env,stdout=subprocess.PIPE,stderr=subprocess.PIPE)
        try:
            time.sleep(.25)
            other=run_client(port,key,b'GET 1 1000000 1\n',timeout=5)
            assert other.returncode==0 and other.stdout.strip()==b'OK 0',(other.stdout,other.stderr)
            out,err=flood.communicate(timeout=15)
            assert flood.returncode==0,(flood.returncode,out,err)
        finally:
            if flood.poll() is None:flood.kill();flood.wait()
        # An incomplete TLS handshake must not block an authenticated client.
        stalled=socket.create_connection(('127.0.0.1',port),timeout=3)
        partial=subprocess.Popen([probe_bin,str(port),str(key),'--partial'],env=env,stdout=subprocess.PIPE,stderr=subprocess.PIPE)
        try:
            p=Proxy(port)
            good=run_client(p.port,key,b'HELLO\nGET 1 1000000 1\nSET 2 1000000 1 22\nGET 2 1000000 1\nCHUNK_PACK 0 62500 0 -1\n')
            p.join();assert good.returncode==0,good.stderr
            lines=good.stdout.replace(b'\r\n',b'\n').splitlines()
            assert lines[:4]==[b'OK VOXGIE 8',b'OK 0',b'OK',b'OK 22'] and lines[4].startswith(b'OK '),lines[:4]
            wire=b''.join(p.records)
            assert b'SET 2 1000000 1 22' not in wire and b'GET 2 1000000 1' not in wire and secret not in wire
            corrupt=Proxy(port,True)
            failed=run_client(corrupt.port,key,b'SET 1 1000000 1 22\n')
            corrupt.join();assert corrupt.changed and failed.returncode!=0,(corrupt.changed,failed.stdout,failed.stderr)
            verify=run_client(port,key,b'GET 1 1000000 1\n');assert verify.returncode==0 and verify.stdout.strip()==b'OK 0',(verify.stdout,verify.stderr)
            stalled.settimeout(16);assert stalled.recv(1)==b'', 'incomplete handshake not expired'
            partial_out,partial_err=partial.communicate(timeout=25)
            assert partial.returncode==0,(partial.returncode,partial_out,partial_err)
        finally:
            stalled.close()
            if partial.poll() is None:partial.kill();partial.wait()
        game=subprocess.run([game_bin,'--host','127.0.0.1','--port',str(port),'--secure-key',str(key),'--settings',str(base/'settings'),'--smoke',str(base/'screen.ppm'),'--smoke-seconds','3'],env=env,capture_output=True,timeout=20)
        assert game.returncode==0,(game.stdout,game.stderr)
        gamebad=subprocess.run([game_bin,'--host','127.0.0.1','--port',str(port),'--secure-key',str(wrong),'--settings',str(base/'settings'),'--smoke',str(base/'bad.ppm'),'--smoke-seconds','2'],env=env,capture_output=True,timeout=15)
        assert gamebad.returncode!=0 and b'SECURE HANDSHAKE FAILED' in gamebad.stderr,gamebad.stderr
    finally:
        server.terminate()
        try:server.wait(timeout=5)
        except subprocess.TimeoutExpired:server.kill();server.wait()
    for path in logs.glob('*.jsonl'):
        assert secret not in path.read_bytes(),path.name
    # A fake plaintext endpoint cannot induce a TLS client to downgrade.
    with socket.socket() as listener:
        listener.bind(('127.0.0.1',0));listener.listen(1);captured=[]
        def plaintext():
            try:
                with listener.accept()[0] as c:
                    c.settimeout(5);captured.append(c.recv(4096));c.sendall(b'OK VOXGIE 8\n')
            except OSError:pass
        thread=threading.Thread(target=plaintext,daemon=True);thread.start()
        result=run_client(listener.getsockname()[1],key,b'HELLO\n');thread.join(timeout=3)
        assert result.returncode!=0 and captured and captured[0][:1]==b'\x16' and b'HELLO\n' not in captured[0]
    print('Authenticated TLS game/client, wrong key, plaintext, corruption, slow handshake and no downgrade passed')
