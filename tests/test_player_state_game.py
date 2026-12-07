import os,socket,subprocess,sys,tempfile,threading
from pathlib import Path
with tempfile.TemporaryDirectory() as d:
    base=Path(d)
    for scenario in ('bad_join','bad_state'):
        with socket.socket() as listener:
            listener.bind(('127.0.0.1',0));listener.listen(1);port=listener.getsockname()[1]
            def serve():
                try:
                    with listener.accept()[0] as conn,conn.makefile('rwb',buffering=0) as stream:
                        while True:
                            line=stream.readline()
                            if not line:break
                            cmd=line.split(b' ',1)[0].strip()
                            replies={b'HELLO':b'OK VOXGIE 8\n',b'WORLD_INFO':b'OK 7\n',
                                     b'JOIN':b'OK -1 0 40 0\n' if scenario=='bad_join' else b'OK 0 0 40 0\n',
                                     b'REVISION':b'OK 0\n',b'CHANGES':b'OK 0 0\n',
                                     b'STATE':b'OK 1 2 4398046511104 0 0\n',b'CHUNK_PACK':b'OK 0 U 0\n'}
                            stream.write(replies.get(cmd,b'ERR command\n'))
                except (OSError,ConnectionError):pass
            t=threading.Thread(target=serve,daemon=True);t.start()
            env={**os.environ,'SDL_VIDEODRIVER':'dummy','VOXGIE_LOG_DIR':str(base/'logs')}
            p=subprocess.run([sys.argv[1],'--port',str(port),'--settings',str(base/'settings'),
                              '--smoke',str(base/(scenario+'.ppm')),'--smoke-seconds','3'],env=env,capture_output=True,timeout=20)
            assert p.returncode!=0,p.stdout
            expected=b'JOIN FAILED' if scenario=='bad_join' else b'STATE ERROR'
            assert expected in p.stderr,p.stderr
            t.join(timeout=2)
            assert not t.is_alive()
    print('Malformed join and state fail closed without publishing positions')
