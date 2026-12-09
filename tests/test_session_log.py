import json, os, socket, subprocess, sys, tempfile, time
from pathlib import Path

with tempfile.TemporaryDirectory() as d:
    base=Path(d); logs=base/'logs'; env={**os.environ,'VOXGIE_LOG_DIR':str(logs),'SDL_VIDEODRIVER':'dummy','VOXGIE_GL_TIMING':'0'}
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
            for cmd in [b'HELLO SECRET_NEVER_LOG_THIS',b'AUTH SECRET_NEVER_LOG_THIS',b'SET 1 100 1 SECRET_NEVER_LOG_THIS',b'SET 1 100 1 3',b'GET 1 100 1']:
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
    timings=[e for e in events if e['event']=='frame_timing'];assert timings, 'missing frame timing summary'
    for e in timings:
        n=int(e['frames']);assert n>0 and e['backend'] in ('OPENGL','VULKAN','TEST','MIXED')
        assert 0<=int(e['over_100ms'])<=int(e['over_33_3ms'])<=int(e['over_16_7ms'])<=n
        assert 0<=int(e['loading_frames'])<=n and 0<=int(e['paused_frames'])<=n
        assert e['gl_timing_enabled']=='no' and int(e['gl_frames'])==0
        assert 0<=int(e['gl_terrain_draws_max'])<=int(e['gl_mesh_entries_max'])
        for kind in ('frame','scene_cpu','present_cpu','gl_prepare_cpu','gl_prune_cpu','gl_terrain_draw_cpu'):
            assert 0<=float(e[kind+'_ms_mean'])<=float(e[kind+'_ms_max'])
        if not int(e['gl_frames']):
            assert all(float(e[k+'_cpu_ms_max'])==0 for k in ('gl_prepare','gl_prune','gl_terrain_draw'))
    assert any(e['event']=='request' and e['peer']=='local' for e in events)
    assert any(e['event']=='local_chunk_snapshot_batch' and e['role']=='client' and any(row[6]=='ok' for row in e['entries']) for e in events)
    servers=list(logs.glob('server-*.jsonl'));assert len(servers)==2
    server_events=[json.loads(line) for path in servers for line in path.read_text(encoding='utf-8').splitlines()]
    assert any(e['event']=='local_chunk_snapshot_batch' and e['role']=='server' and any(row[6]=='ok' for row in e['entries']) for e in server_events)
    before=set(logs.iterdir())
    game=subprocess.run([sys.argv[2],'--world',str(base/'game-world2'),'--settings',str(base/'settings'),
                         '--smoke',str(base/'shot2.ppm'),'--smoke-seconds','3','--no-session-log'],env=env,capture_output=True,timeout=20)
    assert game.returncode==0,game.stderr.decode(errors='replace')
    assert set(logs.iterdir())==before
    capdir=base/'cap'; fixture=subprocess.run([sys.argv[3]],env={**env,'VOXGIE_LOG_DIR':str(capdir),'VOXGIE_LOG_MAX_SEGMENTS':'2'},capture_output=True,check=True,timeout=30)
    path=Path(fixture.stdout.decode().strip()); second=path.with_name(path.stem+'-part-1.jsonl')
    assert path.exists() and second.exists(),list(capdir.iterdir())
    raw=path.read_bytes(); raw2=second.read_bytes()
    assert len(raw)<=8*1024*1024 and len(raw2)<=8*1024*1024
    first=[json.loads(line) for line in raw.decode('utf-8').splitlines()]
    records=first+[json.loads(line) for line in raw2.decode('utf-8').splitlines()]
    assert first[-1]['event']=='log_rotated' and first[-1]['next']==second.name
    assert json.loads(raw2.splitlines()[0])['event']=='log_continued'
    assert records[-1]['event']=='log_limit_reached'
    assert sum(e['event']=='log_limit_reached' for e in records)==1
    assert any(e.get('command')=='CHAT Привет' for e in records)
    assert next(e['text'] for e in records if e['event']=='malformed')=='\ufffd\n"'
    requests=[row for e in records if e['event']=='request_batch' for row in e['entries']]
    assert len(requests)==521 and all(len(row)==4 and row[2]=='ok' and isinstance(row[0],int) for row in requests)
    assert [row[1] for row in requests[:520]]==[f'CHUNK_ENTITY {i} 2 3 -1' for i in range(520)]
    assert requests[-1][1]=='CHUNK_ENTITY [arguments redacted]'
    assert any(e.get('command')=='CHUNK_ENTITY [arguments redacted]' and e.get('result')=='ERR range' for e in records)
    assert any(e.get('command')=='STATE [arguments redacted]' and e.get('result')=='ERR arguments' for e in records)
    assert any(e.get('command')=='GET [arguments redacted]' and e.get('result')=='ERR [redacted]' for e in records)
    assert any(e.get('command')=='GET [arguments redacted]' and e.get('result')=='transport error' for e in records)
    assert b'SECRET_NEVER_LOG_THIS' not in raw+raw2
    snapshots=[row for e in records if e['event']=='local_chunk_snapshot_batch' for row in e['entries']]
    assert len(snapshots)==520 and [row[1] for row in snapshots]==list(range(520)) and all(row[6:] == ['ok',True] for row in snapshots)
    if os.name!='nt': assert second.stat().st_mode & 0o077 == 0
    volume=base/'volume'; run=subprocess.run([sys.argv[3],'--chunk-volume'],env={**env,'VOXGIE_LOG_DIR':str(volume)},capture_output=True,check=True,timeout=30)
    volume_file=Path(run.stdout.decode().strip()); assert volume_file.stat().st_size<8*1024*1024
    volume_events=[json.loads(line) for line in volume_file.read_text(encoding='utf-8').splitlines()]
    volume_rows=[r for e in volume_events if e['event']=='local_chunk_snapshot_batch' for r in e['entries']]
    assert len(volume_rows)==52000 and volume_rows[0][1:6]==[0,0,0,-1,0] and volume_rows[-1][1:6]==[99,519,0,-1,0]
    assert volume_events[-1]['event']=='session_end'
    filt=base/'filter'; frun=subprocess.run([sys.argv[3],'--category-filter'],env={**env,'VOXGIE_LOG_DIR':str(filt)},capture_output=True,check=True,timeout=30)
    filt_events=[json.loads(line) for line in Path(frun.stdout.decode().strip()).read_text(encoding='utf-8').splitlines()]
    assert not any(e['event'] in ('frame_timing','request','request_batch','local_chunk_snapshot','local_chunk_snapshot_batch') for e in filt_events)
    assert any(e['event']=='error' and e.get('msg')=='kept_error' for e in filt_events)
    assert not any(e.get('msg')=='dropped_when_disabled' for e in filt_events)
    assert any(e['event']=='hardware' and e.get('cpu_cores')=='4' for e in filt_events)
    nolog_cfg=base/'nolog.cfg'; nolog_cfg.write_text('log_enabled 0\n', encoding='utf-8')
    nolog_dir=base/'nolog_dir'; nolog_dir.mkdir()
    game_nl=subprocess.run([sys.argv[2],'--world',str(base/'game-world3'),'--settings',str(nolog_cfg),
                            '--smoke',str(base/'shot3.ppm'),'--smoke-seconds','3'],
                           env={**env,'VOXGIE_LOG_DIR':str(nolog_dir)},capture_output=True,timeout=20)
    assert game_nl.returncode==0,game_nl.stderr.decode(errors='replace')
    assert list(nolog_dir.glob('client-*.jsonl'))==[] and list(nolog_dir.glob('server-*.jsonl'))==[]
    print('Separate logs, redaction, UTF-8, concurrent writes, cap, category filter, and opt-out passed')
