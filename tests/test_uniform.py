import socket, subprocess, sys, threading
with socket.socket() as listener:
    listener.bind(('127.0.0.1',0));listener.listen(1);port=listener.getsockname()[1]
    def serve():
        try:
            with listener.accept()[0] as c, c.makefile('rwb',buffering=0) as stream:
                while True:
                    line=stream.readline()
                    if not line:break
                    command=line.split(b' ',1)[0].strip()
                    responses={b'HELLO':b'OK VOXGIE 8\n',b'JOIN':b'OK 0 8 160 8\n',b'REVISION':b'OK 0\n',b'CHANGES':b'OK 0 0\n',b'STATE':b'OK 0\n',b'CHUNK_PACK':b'OK 0 U 21\n'}
                    stream.write(responses.get(command,b'ERR command\n'))
        except (OSError, ConnectionError):pass
    thread=threading.Thread(target=serve,daemon=True);thread.start()
    result=subprocess.run([sys.argv[1],str(port),'--uniform-material'],capture_output=True,timeout=20)
    assert result.returncode==0,result.stderr.decode(errors='replace')
    print(result.stdout.decode(errors='replace').strip())
