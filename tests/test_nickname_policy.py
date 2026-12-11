import os, socket, subprocess, sys, tempfile, time
from pathlib import Path
server_bin, client_bin, game_bin = sys.argv[1:4]
with tempfile.TemporaryDirectory() as directory:
    root = Path(directory)
    env = {**os.environ, 'VOXGIE_LOG_DIR': str(root/'logs'), 'SDL_VIDEODRIVER': 'dummy'}
    keys = {}
    for name in ('AliceID','BobID'):
        keys[name] = root/(name+'.key')
        assert subprocess.run([server_bin,'--generate-key',str(keys[name])],env=env,capture_output=True).returncode == 0
    registry = root/'users.txt'
    registry.write_text('AliceID editor AliceID.key\nBobID viewer BobID.key\n')
    world = root/'world'
    def available_port():
        with socket.socket() as s:
            s.bind(('127.0.0.1',0)); return s.getsockname()[1]
    def start(*extra):
        port = available_port()
        p = subprocess.Popen([server_bin,str(port),str(world),'--secure-users',str(registry),'--nickname-policy',*extra],env=env,stdout=subprocess.PIPE,stderr=subprocess.PIPE)
        for _ in range(150):
            try:
                with socket.create_connection(('127.0.0.1',port),timeout=.2): break
            except OSError:
                if p.poll() is not None: raise AssertionError(p.stderr.read())
                time.sleep(.02)
        else: raise AssertionError('server not ready')
        return port,p
    def stop(p):
        p.terminate()
        try: p.wait(timeout=5)
        except subprocess.TimeoutExpired: p.kill(); p.wait()
    def client(port,identity,commands):
        p=subprocess.run([client_bin,'127.0.0.1',str(port),'--secure-key',str(keys[identity]),'--identity',identity],input=commands.encode(),env=env,capture_output=True,timeout=15)
        assert p.returncode==0,(p.stdout,p.stderr)
        lines=p.stdout.decode().splitlines();time.sleep(.1);return lines
    def nick(name): return 'SOCIAL_NICK '+name.encode().hex()+'\n'
    def position(line):
        parts=line.split(); assert parts[0]=='OK' and len(parts)==5,line
        return tuple(map(float,parts[2:]))
    # Refuse policy with unauthenticated or group-key listeners.
    for args in (['--nickname-policy'], ['--secure-key',str(keys['AliceID']),'--nickname-policy']):
        p=subprocess.run([server_bin,str(available_port()),str(root/'bad'),*args],env=env,capture_output=True,timeout=5)
        assert p.returncode!=0,(args,p.stdout,p.stderr)
    port,p=start()
    try:
        a=client(port,'AliceID','HELLO 11\nJOIN\nSET 1 200 1 22\nSTATE 50 60 70\n'+nick('Alice')+'STATE 101 202 303\n'+nick('Other'))
        assert a[2:4]==['ERR nickname_required']*2,a
        assert a[-1]=='ERR nickname_session',a
        time.sleep(.2)
        b=client(port,'BobID','HELLO 11\nJOIN\n'+nick('aLiCe')+nick('Bob')+'STATE 404 505 606\n')
        assert b[2]=='ERR nickname_owned' and position(b[3]) != (101,202,303),b
    finally: stop(p)
    port,p=start()
    try:
        a=client(port,'AliceID','HELLO 11\nJOIN\n'+nick('Other')+nick('ALICE'))
        assert a[2]=='ERR nickname_locked' and position(a[3])==(101,202,303),a
        b=client(port,'BobID','HELLO 11\nJOIN\n'+nick('Bob'))
        assert position(b[2])==(404,505,606),b
        game=subprocess.run([game_bin,'--host','127.0.0.1','--port',str(port),'--secure-key',str(keys['BobID']),'--identity','BobID','--nickname','Bob','--settings',str(root/'settings'),'--smoke',str(root/'screen.ppm'),'--smoke-seconds','3'],env=env,capture_output=True,timeout=20)
        assert game.returncode==0,(game.stdout,game.stderr)
    finally: stop(p)
    # Older servers stored the identity profile; migrate it only to its matching nickname.
    players=world/'players';players.mkdir(exist_ok=True)
    (players/('authenticated:ALICEID'.encode().hex()+'.pos')).write_text('VOXGIE_PLAYER_POS_V1 700 800 900\n')
    port,p=start('--allow-nickname-changes','--allow-other-nicknames')
    try:
        b=client(port,'BobID','HELLO 11\nJOIN\n'+nick('Alice'))
        assert position(b[2])==(101,202,303),b # explicit shared-name policy shares that profile
        a=client(port,'AliceID','HELLO 11\nJOIN\n'+nick('AliceID'))
        assert position(a[2])==(700,800,900),a
        # A display name equal to another client's credential must not block
        # that client's JOIN before it chooses its own distinct nickname.
        hold=subprocess.Popen([client_bin,'127.0.0.1',str(port),'--secure-key',str(keys['AliceID']),'--identity','AliceID'],env=env,stdin=subprocess.PIPE,stdout=subprocess.PIPE,stderr=subprocess.PIPE)
        try:
            for command in ('HELLO 11','JOIN',nick('BobID').strip()):
                hold.stdin.write((command+'\n').encode());hold.stdin.flush()
                assert hold.stdout.readline().startswith(b'OK ')
            other=client(port,'BobID','HELLO 11\nJOIN\n'+nick('Bob'))
            assert other[1].startswith('OK ') and other[2].startswith('OK '),other
        finally:
            hold.stdin.close();hold.wait(timeout=5)
    finally: stop(p)
    # Corruption cannot silently erase ownership or grant a fresh claim.
    (world/'nicknames.v1').write_text('damaged')
    p=subprocess.run([server_bin,str(available_port()),str(world),'--secure-users',str(registry),'--nickname-policy'],env=env,capture_output=True,timeout=5)
    assert p.returncode!=0 and b'nickname registry' in p.stderr,p.stderr
print('Nickname policy: authorization, persistence, isolation and explicit sharing verified')
