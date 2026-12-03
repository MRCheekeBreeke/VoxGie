import json, os, socket, subprocess, sys, tempfile, time
from pathlib import Path

with tempfile.TemporaryDirectory() as d:
    base=Path(d); logs=base/'logs'; env={**os.environ,'VOXGIE_LOG_DIR':str(logs),'SDL_VIDEODRIVER':'dummy'}
    with socket.socket() as s: s.bind(('127.0.0.1',0)); port=s.getsockname()[1]
    server=subprocess.Popen([sys.argv[1],str(port),str(base/'world')],stdout=subprocess.PIPE,stderr=subprocess.PIPE,env=env)
    try:
        for _ in range(100):
            try: sock=socket.create_connection(('127.0.0.1',port),timeout=.2);break
            except OSError:
                if server.poll() is not None: raise AssertionError(server.stderr.read())
                time.sleep(.02)
        else: raise AssertionError('server did not start')
        with sock:
            sock.settimeout(3); f=sock.makefile('rb')
            for cmd in [b'HELLO SECRET_NEVER_LOG_THIS',b'AUTH SECRET_NEVER_LOG_THIS',b'SET 1 100 1 3',b'GET 1 100 1']:
                sock.sendall(cmd+b'\n'); assert f.readline()
            f.close()
    finally:
        server.terminate();server.wait(timeout=5)
    files=list(logs.glob('server-*.jsonl'));assert len(files)==1,files
    data=files[0].read_text(encoding='utf-8');events=[json.loads(line) for line in data.splitlines()]
    assert 'SECRET_NEVER_LOG_THIS' not in data
    assert any(e['event']=='connect' and e['peer']=='127.0.0.1' for e in events)
    assert any(e['event']=='request' and e['command']=='SET 1 100 1 3' and e['result']=='ok' for e in events)
    assert any(e['event']=='request' and e['command']=='[unknown command redacted]' for e in events)
    # Windows Popen.terminate uses TerminateProcess, so no graceful stop event.
    if os.name!='nt': assert any(e['event']=='server_stop' for e in events)
    if os.name!='nt': assert files[0].stat().st_mode & 0o077 == 0
    # The game creates separate client/server logs and records basic machine information.
    game=subprocess.run([sys.argv[2],'--world',str(base/'game-world'),'--settings',str(base/'settings'),
                         '--smoke',str(base/'shot.ppm'),'--smoke-seconds','3'],env=env,capture_output=True,timeout=20)
    assert game.returncode==0,game.stderr.decode(errors='replace')
    client=list(logs.glob('client-*.jsonl')); assert len(client)==1
    events=[json.loads(line) for line in client[0].read_text(encoding='utf-8').splitlines()]
    assert any(e['event']=='hardware' and int(e['cpu_cores'])>0 for e in events)
    assert any(e['event']=='request' and e['peer']=='local' for e in events)
    assert any(e['event']=='local_chunk_snapshot' and e['role']=='client' and e['result']=='ok' for e in events)
    servers=list(logs.glob('server-*.jsonl'));assert len(servers)==2
    server_events=[json.loads(line) for path in servers for line in path.read_text(encoding='utf-8').splitlines()]
    assert any(e['event']=='local_chunk_snapshot' and e['role']=='server' and e['result']=='ok' for e in server_events)
    before=set(logs.iterdir())
    game=subprocess.run([sys.argv[2],'--world',str(base/'game-world2'),'--settings',str(base/'settings'),
                         '--smoke',str(base/'shot2.ppm'),'--smoke-seconds','3','--no-session-log'],env=env,capture_output=True,timeout=20)
    assert game.returncode==0,game.stderr.decode(errors='replace')
    assert set(logs.iterdir())==before
    capdir=base/'cap'; fixture=subprocess.run([sys.argv[3]],env={**env,'VOXGIE_LOG_DIR':str(capdir)},capture_output=True,check=True,timeout=20)
    path=Path(fixture.stdout.decode().strip()); raw=path.read_bytes()
    assert len(raw)<=8*1024*1024
    records=[json.loads(line) for line in raw.decode('utf-8').splitlines()]
    assert records[-1]['event']=='log_limit_reached'
    assert sum(e['event']=='log_limit_reached' for e in records)==1
    assert any(e.get('command')=='CHAT Привет' for e in records)
    assert next(e['text'] for e in records if e['event']=='malformed')=='\ufffd\n"'
    print('Separate logs, redaction, UTF-8, concurrent writes, cap and opt-out passed')
