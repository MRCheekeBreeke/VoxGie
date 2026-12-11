import os,socket,subprocess,sys,tempfile,time
from pathlib import Path
server_bin,client_bin,game_bin=sys.argv[1:4]
with tempfile.TemporaryDirectory() as tmp:
    root=Path(tmp);world=root/'world';world.mkdir()
    (world/'world.cfg').write_text('game_mode survival_alpha\n')
    env={**os.environ,'SDL_VIDEODRIVER':'dummy','VOXGIE_LOG_DIR':str(root/'logs')}
    for name in ('AliceID','BobID'):
        assert subprocess.run([server_bin,'--generate-key',str(root/(name+'.key'))],env=env,capture_output=True).returncode==0
    users=root/'users.txt';users.write_text('AliceID editor AliceID.key\nBobID editor BobID.key\n')
    def start(*flags):
        with socket.socket() as s:s.bind(('127.0.0.1',0));port=s.getsockname()[1]
        p=subprocess.Popen([server_bin,str(port),str(world),'--secure-users',str(users),'--nickname-policy',*flags],env=env,stdout=subprocess.PIPE,stderr=subprocess.PIPE)
        for _ in range(100):
            try:
                with socket.create_connection(('127.0.0.1',port),timeout=.2):break
            except OSError:
                if p.poll() is not None:raise AssertionError(p.stderr.read())
                time.sleep(.03)
        else:raise AssertionError('server did not start')
        return p,port
    def stop(p):
        p.terminate()
        try:p.wait(timeout=5)
        except subprocess.TimeoutExpired:p.kill();p.wait()
    def req(port,identity,nick,extra=''):
        commands='HELLO 12\nWORLD_INFO\nGAME_MODE\nJOIN\nSOCIAL_NICK '+nick.encode().hex()+'\nVITALS_GET\n'+extra
        p=subprocess.run([client_bin,'127.0.0.1',str(port),'--secure-key',str(root/(identity+'.key')),'--identity',identity],env=env,input=commands.encode(),capture_output=True,timeout=15)
        assert p.returncode==0,(p.stdout,p.stderr)
        return p.stdout.decode().splitlines()
    p,port=start()
    try:
        a=req(port,'AliceID','Alice','SET 1 200 1 22\nPLACE 1 200 1 22\nBREAK 1 200 1 0\nENTITY_BREAK 1 1 0 0 0 0\nVITALS_SET 73 42 67 0\n')
        assert a[2]=='OK 1' and a[5]=='OK 100 100 100 0',a
        assert a[6:10]==['ERR survival']*4 and a[10]=='OK',a
        b=req(port,'BobID','Bob','VITALS_SET 19 33 55 0\n')
        assert b[5]=='OK 100 100 100 0' and b[6]=='OK',b
        # Values and framing are strictly checked; invalid input must not overwrite data.
        a=req(port,'AliceID','Alice','VITALS_SET nan 1 1 0\nVITALS_SET 1 2 3 8\nVITALS_SET 101 2 3 0\nVITALS_GET\n')
        assert a[5]=='OK 73 42 67 0' and a[6:9]==['ERR vitals']*3 and a[9]==a[5],a
    finally:stop(p)
    p,port=start('--allow-nickname-changes','--allow-other-nicknames')
    try:
        assert req(port,'AliceID','Alice')[5]=='OK 73 42 67 0'
        assert req(port,'BobID','Bob')[5]=='OK 19 33 55 0'
        assert req(port,'BobID','Alice')[5]=='OK 73 42 67 0' # opt-in sharing
        game=subprocess.run([game_bin,'--host','127.0.0.1','--port',str(port),'--secure-key',str(root/'AliceID.key'),'--identity','AliceID','--nickname','Alice','--settings',str(root/'settings'),'--smoke',str(root/'screen.ppm'),'--smoke-seconds','3'],env=env,capture_output=True,timeout=20)
        assert game.returncode==0,(game.stdout,game.stderr)
        assert not req(port,'AliceID','Alice')[5].startswith('OK 100 ')
    finally:stop(p)
    # Old local survival saves migrate their pose and vitals to the host's profile.
    local=root/'local';local.mkdir()
    (local/'world.cfg').write_text('game_mode survival_alpha\n')
    (local/'survival.cfg').write_text('VOXGIE_SURVIVAL_V2\nSTATS 61 42 83 100 0\nPOSE 12 40 15 0 0\n')
    game=subprocess.run([game_bin,'--world',str(local),'--settings',str(root/'local-settings'),'--smoke',str(root/'local.ppm'),'--smoke-seconds','3'],env=env,capture_output=True,timeout=20)
    assert game.returncode==0,(game.stdout,game.stderr)
    profile=local/'players'/('local-host'.encode().hex()+'.vitals')
    assert profile.exists(),game.stderr
    stats=profile.read_text().splitlines()[1].split()
    assert stats[0]=='STATS' and 61 <= float(stats[1]) < 90,stats
print('Survival mode, edit restrictions, per-profile vitals and legacy migration verified')
