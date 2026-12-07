import json, os, socket, subprocess, sys, tempfile, time
from pathlib import Path

with tempfile.TemporaryDirectory() as directory:
    with socket.socket() as s: s.bind(('127.0.0.1',0)); port=s.getsockname()[1]
    server=subprocess.Popen([sys.argv[1],str(port),directory],stdout=subprocess.PIPE,stderr=subprocess.PIPE)
    game=None
    try:
        for _ in range(150):
            try: client=socket.create_connection(('127.0.0.1',port),timeout=.2);break
            except OSError:
                if server.poll() is not None: raise RuntimeError('server failed')
                time.sleep(.02)
        else: raise RuntimeError('server not started')
        with client:
            client.settimeout(5); f=client.makefile('rb')
            def edit(value):
                for x in range(7,11):
                    for y in range(54,58):
                        client.sendall(f'SET {x} {y} 12 {value}\n'.encode()); assert f.readline()==b'OK\n'
            def pixel(path):
                data=path.read_bytes(); magic, dimensions, maxval, pixels=data.split(b'\n',3)
                assert (magic,dimensions,maxval)==(b'P6',b'1024 768',b'255'),(magic,dimensions,maxval)
                # 960x540 logical viewport scaled into 1024x768 with vertical bars.
                x=round(520*1024/960); y=96+round(300*576/540)
                i=(y*1024+x)*3
                return tuple(pixels[i:i+3])
            edit(3)
            image=Path(directory)/'gl.ppm'; early=Path(directory)/'early.ppm'; settings=Path(directory)/'settings'
            env={**os.environ,'SDL_VIDEODRIVER':'x11','LIBGL_ALWAYS_SOFTWARE':'1','VOXGIE_LOG_DIR':str(Path(directory)/'logs'),'VOXGIE_GL_TIMING':'1'}
            args=[sys.argv[2],'--port',str(port),'--settings',str(settings),'--smoke',str(image),
                  '--smoke-seconds','9','--gl-smoke','--early-smoke',str(early)]
            game=subprocess.Popen(args,env=env,stdout=subprocess.PIPE,stderr=subprocess.PIPE)
            for _ in range(120):
                if early.exists() and early.stat().st_size>=960*540*3: break
                if game.poll() is not None: raise RuntimeError(game.stderr.read().decode(errors='replace'))
                time.sleep(.1)
            else: raise RuntimeError('early frame was not produced')
            edit(0)
            out,err=game.communicate(timeout=30)
            assert game.returncode==0,(out.decode(errors='replace'),err.decode(errors='replace'))
            assert b'backend: OPENGL' in out,out
            events=[json.loads(line) for path in (Path(directory)/'logs').glob('client-*.jsonl') for line in path.read_text(encoding='utf-8').splitlines()]
            timings=[e for e in events if e['event']=='frame_timing' and int(e['gl_frames'])>0]
            assert timings and any(int(e['gl_mesh_entries_max'])>0 for e in timings)
            for e in timings:
                assert e['gl_timing_enabled']=='yes'
                assert 0<int(e['gl_frames'])<=int(e['frames'])
                assert 0<=int(e['gl_terrain_draws_max'])<=int(e['gl_mesh_entries_max'])
                for phase in ('gl_prepare','gl_prune','gl_terrain_draw'):
                    assert 0<=float(e[phase+'_cpu_ms_mean'])<=float(e[phase+'_cpu_ms_max'])
            assert 'renderer 1' in settings.read_text().splitlines() and 'fullscreen 1' in settings.read_text().splitlines()
            before,after=pixel(early),pixel(image)
            assert sum(abs(a-b) for a,b in zip(before,after))>30,(before,after)
            assert after[2]>after[0]+15,(before,after) # sky is bluer than the grey stone
            # A new launch must restore OpenGL rather than silently reverting to raycast.
            p=subprocess.run([sys.argv[2],'--port',str(port),'--settings',str(settings),'--smoke',str(image),'--fly-smoke'],env=env,capture_output=True,timeout=30)
            assert p.returncode==0 and b'backend: OPENGL' in p.stdout,(p.stdout,p.stderr)
            # Old RayCast settings migrate to OpenGL in the actual release binary.
            settings.write_text('renderer 0\n')
            p=subprocess.run([sys.argv[2],'--port',str(port),'--settings',str(settings),'--smoke',str(image),'--fly-smoke'],env=env,capture_output=True,timeout=30)
            assert p.returncode==0 and b'backend: OPENGL' in p.stdout,(p.stdout,p.stderr)
            # A legacy Vulkan setting must use OpenGL without attempting Vulkan.
            settings.write_text('renderer 2\n')
            broken={**env,'VK_ICD_FILENAMES':str(Path(directory)/'missing.json'),'VK_DRIVER_FILES':str(Path(directory)/'missing.json')}
            p=subprocess.run([sys.argv[2],'--port',str(port),'--settings',str(settings),'--smoke',str(image),'--fly-smoke'],env=broken,capture_output=True,timeout=30)
            assert p.returncode==0 and b'backend: OPENGL' in p.stdout and b'Vulkan:' not in p.stderr,(p.stdout,p.stderr)
            # In the startup settings menu, the former selector and V key do nothing.
            settings.write_text('renderer 2\n')
            p=subprocess.run([sys.argv[2],'--port',str(port),'--settings',str(settings),'--smoke',str(image),'--menu-smoke'],env=env,capture_output=True,timeout=30)
            assert p.returncode==0 and b'backend: OPENGL' in p.stdout and b'Vulkan:' not in p.stderr,(p.stdout,p.stderr)
            print('OpenGL only, GPU geometry, live block update and persistence:',before,after)
    finally:
        if game and game.poll() is None: game.kill();game.wait()
        server.terminate()
        try: server.wait(timeout=3)
        except subprocess.TimeoutExpired: server.kill();server.wait()
