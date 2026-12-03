import json, os, socket, subprocess, sys, tempfile, time
from pathlib import Path

def hx(s): return s.encode('utf-8').hex()
def poll(line):
    a=line.split(); assert a[0]=='OK'; head,reset,n=map(int,a[1:4]); p=4; players=[]
    for _ in range(n): players.append((int(a[p]),bytes.fromhex(a[p+1]).decode(),int(a[p+2])));p+=3
    n=int(a[p]);p+=1; msgs=[]
    for _ in range(n): msgs.append((int(a[p]),int(a[p+1]),bytes.fromhex(a[p+2]).decode(),bytes.fromhex(a[p+3]).decode()));p+=4
    assert p==len(a);return head,reset,players,msgs
class Peer:
    def __init__(self,port):
        self.s=socket.create_connection(('127.0.0.1',port),timeout=5);self.s.settimeout(15);self.f=self.s.makefile('rb')
    def req(self,s):
        self.s.sendall((s+'\n').encode());return self.f.readline().decode().strip()
    def close(self): self.f.close();self.s.close()
with tempfile.TemporaryDirectory() as d:
    root=Path(d);logs=root/'logs'
    with socket.socket() as s:s.bind(('127.0.0.1',0));port=s.getsockname()[1]
    proc=subprocess.Popen([sys.argv[1],str(port),str(root/'world')],env={**os.environ,'VOXGIE_LOG_DIR':str(logs)},stdout=subprocess.PIPE,stderr=subprocess.PIPE)
    peers=[]
    try:
        for _ in range(150):
            try: peers.append(Peer(port));break
            except OSError:
                if proc.poll() is not None:raise AssertionError(proc.stderr.read())
                time.sleep(.02)
        else:raise AssertionError('server not started')
        a=peers[0];assert a.req('SOCIAL_POLL 0 -1')=='ERR join'
        assert a.req('JOIN').startswith('OK 0 ')
        b=Peer(port);peers.append(b);assert b.req('JOIN').startswith('OK 1 ')
        assert a.req('SOCIAL_NICK '+hx('Игрок'))=='OK'
        assert b.req('SOCIAL_NICK '+hx('игрок'))=='ERR nickname_taken'
        assert b.req('SOCIAL_NICK '+hx('Bob'))=='OK'
        assert b.req('SOCIAL_NICK 00')=='ERR nickname'
        assert a.req('SOCIAL_CHAT 00')=='ERR chat'
        assert a.req('SOCIAL_CHAT '+hx('Привет, мир!'))=='OK 1'
        assert a.req('SOCIAL_CHAT '+hx('too soon'))=='ERR rate'
        head,reset,players,msgs=poll(b.req('SOCIAL_POLL 0 42'))
        assert head==1 and reset==0 and (0,'Игрок',-1) in players and (1,'Bob',42) in players
        assert msgs==[(1,0,'Игрок','Привет, мир!')]
        assert b.req('SOCIAL_POLL 2 0')=='ERR range'
        assert b.req('SOCIAL_POLL 0 60001')=='ERR arguments'
        assert b.req('SOCIAL_CHAT '+hx('x'*97))=='ERR chat'
        for n in range(2):
            c=Peer(port);peers.append(c);assert c.req('JOIN').startswith('OK ')
        # Four independent rate-limited senders fill and wrap the bounded history.
        seq=1
        for round_no in range(17):
            time.sleep(.55)
            for p in peers:
                seq+=1;assert p.req('SOCIAL_CHAT '+hx(f'm{seq}'))==f'OK {seq}'
        head,reset,players,msgs=poll(b.req('SOCIAL_POLL 0 -1'))
        assert head==seq and reset==1 and len(msgs)==64 and msgs[-1][0]==seq
        head,reset,players,msgs=poll(a.req(f'SOCIAL_POLL {seq} 7'))
        assert reset==0 and msgs==[] and len(players)==4
        peers[-1].close();peers.pop()
        deadline=time.monotonic()+3
        while len(poll(a.req(f'SOCIAL_POLL {seq} 7'))[2])!=3:
            assert time.monotonic()<deadline, 'disconnected player remained in list'
            time.sleep(.05)
        for p in peers:p.close()
        peers=[]
    finally:
        for p in peers:p.close()
        proc.terminate()
        try:proc.wait(timeout=4)
        except subprocess.TimeoutExpired:proc.kill();proc.wait()
    files=list(logs.glob('server-*.jsonl'));assert len(files)==1
    records=[json.loads(line) for line in files[0].read_text(encoding='utf-8').splitlines()]
    assert any(e.get('command')=='SOCIAL_CHAT Привет, мир!' for e in records)
    assert any(e.get('command')=='SOCIAL_NICK Игрок' for e in records)
    print('Names, Russian chat, RTT reports, rate limits, history reset and disconnect passed')
