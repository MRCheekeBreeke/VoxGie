import socket, subprocess, sys, threading, time

with socket.socket() as listener:
    listener.bind(('127.0.0.1',0)); listener.listen(1); port=listener.getsockname()[1]
    changed=threading.Event()
    v10=len(sys.argv)>2 and sys.argv[2] in ('v10','sky_bundle')
    sky_bundle=len(sys.argv)>2 and sys.argv[2]=='sky_bundle'
    seen=[]
    def serve():
        try:
            with listener.accept()[0] as client, client.makefile('rwb',buffering=0) as stream:
                while True:
                    line=stream.readline()
                    if not line:break
                    parts=line.decode().split(); cmd=parts[0]; seen.append(cmd); active=changed.is_set()
                    if cmd=='HELLO': response='OK VOXGIE 10' if v10 else 'OK VOXGIE 9'
                    elif cmd=='WORLD_INFO':response='OK 7'
                    elif cmd=='JOIN':response='OK 1 8 100 8'
                    elif cmd=='STATE':response='OK 0'
                    elif cmd=='REVISION':response='OK '+str(int(active))
                    elif cmd=='CHANGES':response='OK 1 1 0 6 0' if active and parts[1]=='0' else 'OK '+str(int(active))+' 0'
                    elif cmd=='ENTITY_LIST':response=('OK 1 1 1 8 100 8 0 0 1'+(' -1 0 0 0 0 0' if v10 else '')) if active else 'OK 0'
                    elif cmd=='ENTITY_PAGE':
                        time.sleep(.65);response='OK 1 1 0 1 1 0 0 0 7'
                    elif cmd=='CHUNK_ENTITY' and len(sys.argv)<3:response='ERR command'
                    elif cmd in ('CHUNK_PACK','CHUNK_ENTITY','CHUNK_SKY_ENTITY') and (cmd!='CHUNK_SKY_ENTITY' or sky_bundle):
                        coord=tuple(map(int,parts[1:4]));rev=int(active and coord==(0,6,0))
                        if int(parts[4])==rev:response='SAME'
                        elif coord==(0,6,0) and not active:
                            blocks=bytearray(4096);blocks[8+16*(8+16*4)]=7
                            response='OK 0 '+blocks.hex()
                        else:response='OK '+str(rev)+' U 0'
                        entities=(('OK 1 1 1 8 100 8 0 0 1'+(' -1 0 0 0 0 0' if v10 else '')) if active else 'OK 0')
                        if cmd=='CHUNK_ENTITY': response='C '+response+' | '+entities
                        if cmd=='CHUNK_SKY_ENTITY': response='B '+response+' | OK'+' 0'*512+' | '+entities
                    else:response='ERR command'
                    stream.write((response+'\n').encode())
        except (OSError,ConnectionError):pass
    threading.Thread(target=serve,daemon=True).start()
    process=subprocess.Popen([sys.argv[1],str(port),'--entity-handoff'],stdin=subprocess.PIPE,stdout=subprocess.PIPE,stderr=subprocess.PIPE,text=True)
    try:
        assert process.stdout.readline().strip()=='READY'
        changed.set();process.stdin.write('go\n');process.stdin.flush()
        out,err=process.communicate(timeout=20)
        assert process.returncode==0,(out,err)
        if sky_bundle: assert 'CHUNK_SKY_ENTITY' in seen, seen
        print(out.strip())
    finally:
        if process.poll() is None:process.kill();process.wait()
