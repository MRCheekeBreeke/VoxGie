import socket, subprocess, sys, threading, time

# One controlled delay per exchange models latency, not actual network packetization.
# The probe exercises the real game client, not a reimplementation of its parser.
for mode in ('bundle', 'legacy', 'capacity', 'bad_sky', 'bad_entity', 'bad_framing', 'bad_same'):
    seen=[]
    with socket.socket() as listener:
        listener.bind(('127.0.0.1',0));listener.listen(1);port=listener.getsockname()[1]
        def serve():
            try:
                with listener.accept()[0] as client, client.makefile('rwb',buffering=0) as stream:
                    while True:
                        line=stream.readline()
                        if not line:break
                        parts=line.decode().split();cmd=parts[0];seen.append(parts)
                        sky='OK'+' 0'*512
                        chunk='OK 0 U 0'
                        if cmd=='HELLO':answer='OK VOXGIE 11'
                        elif cmd=='WORLD_INFO':answer='OK 7'
                        elif cmd=='JOIN':answer='OK 1 8 100 8'
                        elif cmd=='STATE':answer='OK 0'
                        elif cmd=='SOCIAL_NICK' or cmd=='SOCIAL_POLL':answer='ERR command'
                        elif cmd=='REVISION':answer='OK 0'
                        elif cmd=='CHANGES':answer='OK 0 0'
                        elif cmd=='ENTITY_LIST':answer='OK 0'
                        elif cmd=='SKY2':answer=sky
                        elif cmd=='CHUNK_ENTITY':answer='C '+chunk+' | OK 0'
                        elif cmd=='CHUNK_SKY_ENTITY':
                            if mode=='legacy':answer='ERR command'
                            elif mode=='capacity':answer='ERR capacity'
                            elif mode=='bad_sky':answer='B '+chunk+' | OK 0 | OK 0'
                            elif mode=='bad_entity':answer='B '+chunk+' | '+sky+' | OK 1'
                            elif mode=='bad_framing':answer='B '+chunk+' | '+sky+' | OK 0 | extra'
                            elif mode=='bad_same':answer='B SAME | '+sky+' | OK 0'
                            else:answer='B '+chunk+' | '+sky+' | OK 0'
                        else:answer='ERR command'
                        time.sleep(.015);stream.write((answer+'\n').encode())
            except (OSError,ConnectionError):pass
        thread=threading.Thread(target=serve,daemon=True);thread.start()
        error=mode.startswith('bad_')
        start=time.monotonic()
        result=subprocess.run([sys.argv[1],str(port),'--bundle-error' if error else '--bundle-probe'],capture_output=True,text=True,timeout=20)
        elapsed=time.monotonic()-start
        thread.join(timeout=2)
        assert result.returncode==0,(mode,result.stdout,result.stderr,seen)
        bundles=[p for p in seen if p[0]=='CHUNK_SKY_ENTITY']
        assert bundles,(mode,seen)
        if mode in ('legacy','capacity'):
            assert len(bundles)==1,(mode,seen)
            b=bundles[0]
            assert any(p[0]=='SKY2' and p[1:]==[b[1],b[3]] for p in seen),seen
            assert any(p[0]=='CHUNK_ENTITY' and p[1:]==b[1:] for p in seen),seen
        elif mode=='bundle':
            b=bundles[0]
            assert not any(p[0]=='SKY2' and p[1:]==[b[1],b[3]] for p in seen),seen
            assert not any(p[0]=='CHUNK_ENTITY' and p[1:]==b[1:] for p in seen),seen
        print(mode, '%.3fs'%elapsed, 'requests', len(seen))
