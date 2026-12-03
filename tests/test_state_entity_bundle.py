import socket, subprocess, sys, threading, time

# Exercise negotiation, validation and the real client's publication behavior.
for mode in ('bundle', 'legacy', 'capacity', 'bad_state', 'bad_entities', 'bad_framing', 'steady', 'steady_legacy'):
    seen=[]
    with socket.socket() as listener:
        listener.bind(('127.0.0.1',0));listener.listen(1);port=listener.getsockname()[1]
        def serve():
            try:
                with listener.accept()[0] as client, client.makefile('rwb',buffering=0) as stream:
                    while True:
                        line=stream.readline()
                        if not line: break
                        cmd=line.decode().split()[0];seen.append(cmd)
                        if cmd=='HELLO':answer='OK VOXGIE 11'
                        elif cmd=='WORLD_INFO':answer='OK 7'
                        elif cmd=='JOIN':answer='OK 1 8 100 8'
                        elif cmd=='STATE_ENTITY':
                            if mode in ('legacy','steady_legacy'):answer='ERR command'
                            elif mode=='capacity':answer='ERR capacity'
                            elif mode=='bad_state':answer='P OK 1 2 nan 100 8 | OK 0'
                            elif mode=='bad_entities':answer='P OK 1 2 10 100 8 | OK 1'
                            elif mode=='bad_framing':answer='P OK 1 2 10 100 8 | OK 0 | extra'
                            else:answer='P OK 1 2 10 100 8 | OK 0'
                        elif cmd=='CHUNK_SKY_ENTITY':answer='B OK 0 U 0 | OK'+' 0'*512+' | OK 0'
                        elif cmd=='CHUNK_ENTITY':answer='C OK 0 U 0 | OK 0'
                        elif cmd=='STATE':answer='OK 1 2 10 100 8'
                        elif cmd=='ENTITY_LIST':answer='OK 0'
                        elif cmd=='REVISION':answer='OK 0'
                        elif cmd=='CHANGES':answer='OK 0 0'
                        else:answer='ERR command'
                        time.sleep(.02);stream.write((answer+'\n').encode())
            except (OSError,ConnectionError):pass
        thread=threading.Thread(target=serve,daemon=True);thread.start()
        error=mode.startswith('bad_');steady=mode.startswith('steady');start=time.monotonic()
        argument='--state-entity-error' if error else '--state-entity-steady' if steady else '--state-entity-probe'
        result=subprocess.run([sys.argv[1],str(port),argument],capture_output=True,text=True,timeout=20)
        elapsed=time.monotonic()-start;thread.join(timeout=2)
        assert result.returncode==0,(mode,result.stdout,result.stderr,seen)
        assert (seen.count('STATE_ENTITY')>=2 if mode=='steady' else seen.count('STATE_ENTITY')==1),(mode,seen)
        if mode=='steady_legacy': assert seen.count('STATE')>=2 and seen.count('ENTITY_LIST')>=2,(mode,seen)
        if mode in ('legacy','capacity'):
            assert 'STATE' in seen and 'ENTITY_LIST' in seen,(mode,seen)
        elif mode=='bundle':
            assert 'STATE' not in seen and 'ENTITY_LIST' not in seen,(mode,seen)
        print(mode, '%.3fs'%elapsed, seen)
