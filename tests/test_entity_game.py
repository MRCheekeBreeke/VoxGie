import os, socket, subprocess, sys, tempfile, time

with tempfile.TemporaryDirectory() as directory:
    with socket.socket() as s:
        s.bind(('127.0.0.1',0)); port=s.getsockname()[1]
    server=subprocess.Popen([sys.argv[1],str(port),directory],stdout=subprocess.PIPE,stderr=subprocess.PIPE)
    try:
        for _ in range(150):
            try:
                client=socket.create_connection(('127.0.0.1',port),timeout=.2);break
            except OSError:
                if server.poll() is not None: raise RuntimeError(server.stderr.read().decode(errors='replace'))
                time.sleep(.02)
        else:raise RuntimeError('server not started')
        with client:
            client.settimeout(5); f=client.makefile('rb')
            def request(command):
                client.sendall((command+'\n').encode()); result=f.readline().decode().strip();assert result,(command,result);return result
            assert request('HELLO 9')=='OK VOXGIE 9'
            assert request('SET 8 44 12 3')=='OK'
            for y in range(45,61): assert request(f'SET 8 {y} 12 7')=='OK'
            assert request('BREAK 8 45 12 0')=='OK 1'
            deadline=time.monotonic()+6
            while time.monotonic()<deadline:
                values=request('ENTITY_LIST').split()
                if int(values[1])==1 and int(values[5])==45 and float(values[7])==0: break
                time.sleep(.05)
            else:raise AssertionError('body did not settle: '+str(values))
            assert request('GET 8 55 12')=='OK 0' # v9 terrain is empty
            before=int(values[3]); count=int(values[9]); assert count==15
            screenshot=os.path.join(directory,'entity.ppm')
            env={**os.environ,'SDL_VIDEODRIVER':'dummy'}
            game=subprocess.run([sys.argv[2],'--port',str(port),'--settings',os.path.join(directory,'settings'),'--smoke',screenshot,'--exercise'],env=env,capture_output=True,timeout=30)
            assert game.returncode==0,(game.stdout.decode(errors='replace'),game.stderr.decode(errors='replace'))
            assert os.path.getsize(screenshot)>960*540*3
            # The real game click hits the object, not terrain, and changes its revision.
            # Wait briefly in case granular wood fragments are still falling past y=55 on slow Windows disk flushes.
            assert request(f'ENTITY_PAGE {values[2]} {before} 0 1')=='ERR stale'
            deadline=time.monotonic()+6
            while time.monotonic()<deadline and request('GET 8 55 12')!='OK 0':
                time.sleep(.05)
            assert request('GET 8 55 12')=='OK 0'
            print('Game loads and clicks independent entity geometry through the v9 stream')
    finally:
        server.terminate()
        try: server.wait(timeout=5)
        except subprocess.TimeoutExpired: server.kill();server.wait()
