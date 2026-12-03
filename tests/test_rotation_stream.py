import socket, subprocess, sys, threading

with socket.socket() as listener:
    listener.bind(('127.0.0.1', 0)); listener.listen(1); port=listener.getsockname()[1]
    changed=threading.Event()
    def serve():
        try:
            with listener.accept()[0] as client, client.makefile('rwb',buffering=0) as stream:
                while True:
                    line=stream.readline()
                    if not line: break
                    parts=line.decode().split(); cmd=parts[0]
                    angle='-0.4' if changed.is_set() else '0'
                    entities=f'OK 1 1 1 8 100 12 0 0 2 0 1 0 0 0 {angle}'
                    if cmd=='HELLO': response='OK VOXGIE 10'
                    elif cmd=='WORLD_INFO': response='OK 7'
                    elif cmd=='JOIN': response='OK 1 8 100 8'
                    elif cmd=='STATE': response='OK 0'
                    elif cmd=='REVISION': response='OK 0'
                    elif cmd=='CHANGES': response='OK 0 0'
                    elif cmd=='ENTITY_LIST': response=entities
                    elif cmd=='ENTITY_PAGE': response='OK 1 1 0 2 2 0 0 0 7 0 1 0 7'
                    elif cmd=='CHUNK_ENTITY': response='C OK 0 U 0 | '+entities
                    elif cmd=='CHUNK_PACK': response='OK 0 U 0'
                    else: response='ERR command'
                    stream.write((response+'\n').encode())
        except (OSError, ConnectionError): pass
    threading.Thread(target=serve, daemon=True).start()
    process=subprocess.Popen([sys.argv[1], str(port), '--rotation-stream'],stdin=subprocess.PIPE,stdout=subprocess.PIPE,stderr=subprocess.PIPE,text=True)
    try:
        assert process.stdout.readline().strip()=='READY'
        changed.set();process.stdin.write('go\n');process.stdin.flush()
        out,err=process.communicate(timeout=20)
        assert process.returncode==0,(process.returncode,out,err)
        print(out.strip())
    finally:
        if process.poll() is None: process.kill();process.wait()
