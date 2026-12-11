import os,socket,subprocess,sys,tempfile,time
from pathlib import Path
game_bin,server_bin,client_bin=sys.argv[1:4]
with tempfile.TemporaryDirectory() as tmp:
    root=Path(tmp);env={**os.environ,'SDL_VIDEODRIVER':'dummy','VOXGIE_LOG_DIR':str(root/'logs')}
    key=root/'key';assert subprocess.run([server_bin,'--generate-key',str(key)],env=env,capture_output=True).returncode==0
    users=root/'users.txt';users.write_text('Guest editor key\n')
    game=subprocess.Popen([game_bin,'--world',str(root/'world'),'--settings',str(root/'settings'),'--lan-secure-users',str(users),'--lan-approval-smoke','--smoke',str(root/'screen.ppm'),'--smoke-seconds','7'],env=env,stdout=subprocess.PIPE,stderr=subprocess.PIPE)
    client=None
    try:
        with socket.socket(socket.AF_INET,socket.SOCK_DGRAM) as s:
            s.settimeout(.2)
            deadline=time.monotonic()+5
            while time.monotonic()<deadline:
                s.sendto(b'VOXGIE_DISCOVER_9',('127.0.0.1',27021))
                try:
                    reply=s.recvfrom(256)[0].split()
                    if reply[0]==b'VOXGIE_SERVER_9':break
                except (socket.timeout,ConnectionRefusedError,ConnectionResetError):pass
            else:raise AssertionError('embedded LAN did not open')
        assert int(reply[1])==27023 and reply[3]==b'1',reply
        client=subprocess.Popen([client_bin,'127.0.0.1','27023','--secure-key',str(key),'--identity','Guest'],env=env,stdin=subprocess.PIPE,stdout=subprocess.PIPE,stderr=subprocess.PIPE,bufsize=0)
        def req(line):
            client.stdin.write((line+'\n').encode());client.stdin.flush();return client.stdout.readline().decode().strip()
        answer=req('HELLO 12');assert answer=='ERR approval_pending',answer
        deadline=time.monotonic()+3
        while time.monotonic()<deadline:
            time.sleep(.15);answer=req('HELLO 12')
            if answer!='ERR approval_pending':break
        assert answer=='OK VOXGIE 12',answer
        assert req('JOIN').startswith('OK ')
        assert req('SOCIAL_NICK '+b'Guest'.hex()).startswith('OK ')
        assert req('STATE 101 202 303').startswith('OK ')
        client.stdin.close();client.wait(timeout=3);client=None
        out,err=game.communicate(timeout=12)
        assert game.returncode==0,(out,err)
        assert b'LAN OPEN TCP 27023 UDP 27021 (TLS)' in out,out
    finally:
        if client and client.poll() is None:client.kill();client.wait()
        if game.poll() is None:game.kill();game.wait()
print('Embedded secure LAN menu and approval verified')
