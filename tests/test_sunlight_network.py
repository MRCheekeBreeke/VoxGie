import socket, subprocess, sys, tempfile, time, threading
with tempfile.TemporaryDirectory() as directory:
    with socket.socket() as s:
        s.bind(('127.0.0.1', 0)); port=s.getsockname()[1]
    server=subprocess.Popen([sys.argv[1],str(port),directory],stdout=subprocess.PIPE,stderr=subprocess.PIPE)
    probe=None
    proxy_listener=None
    proxy_thread=None
    seen=[]
    try:
        for _ in range(150):
            try:
                sock=socket.create_connection(('127.0.0.1',port),timeout=.2); break
            except OSError:
                if server.poll() is not None: raise RuntimeError(server.stderr.read().decode(errors='replace'))
                time.sleep(.02)
        else: raise RuntimeError('server not started')
        with sock, sock.makefile('rb') as f:
            sock.settimeout(10)
            def req(cmd):
                sock.sendall((cmd+'\n').encode()); result=f.readline().decode().strip(); assert result; return result
            assert req('SKY 549755813888 0')=='ERR range'
            assert req('SKY 0')=='ERR arguments'
            heights=req('SKY 0 0').split();assert heights[0]=='OK' and len(heights)==257
            layers=req('SKY2 0 0').split();assert layers[0]=='OK' and len(layers)==513
            assert req('SET 8 1000001 8 8')=='OK'
            layers=req('SKY2 0 0').split();i=8+16*8
            assert int(layers[1+i])==1000001 and int(layers[257+i])<200
            assert req('SET 8 1000001 8 0')=='OK'
            # A one-connection compatibility proxy simulates 0.0.4, which has
            # SKY but rejects SKY2. The actual client must negotiate fallback.
            def legacy_proxy(listener):
                try:
                    downstream,_=listener.accept()
                    with downstream, socket.create_connection(('127.0.0.1',port),timeout=10) as upstream, downstream.makefile('rb') as r, upstream.makefile('rb') as source:
                        downstream.settimeout(30);upstream.settimeout(30)
                        while True:
                            line=r.readline()
                            if not line: break
                            command=line.split(b' ',1)[0].strip();seen.append(command)
                            if command==b'SKY2': downstream.sendall(b'ERR command\n');continue
                            upstream.sendall(line);answer=source.readline()
                            if not answer: break
                            downstream.sendall(answer)
                except (OSError, ValueError):
                    pass
            for legacy in (False, True):
                target=port
                if legacy:
                    proxy_listener=socket.socket();proxy_listener.bind(('127.0.0.1',0));proxy_listener.listen(1)
                    target=proxy_listener.getsockname()[1]
                    proxy_thread=threading.Thread(target=legacy_proxy,args=(proxy_listener,),daemon=True);proxy_thread.start()
                probe=subprocess.Popen([sys.argv[2],str(target),'--sky-network-legacy' if legacy else '--sky-network'],stdin=subprocess.PIPE,stdout=subprocess.PIPE,stderr=subprocess.PIPE,text=True)
                assert probe.stdout.readline().strip()=='READY'
                assert req('SET 8 1000000 8 8')=='OK'
                probe.stdin.write('next\n');probe.stdin.flush()
                assert probe.stdout.readline().strip()=='FOLIAGE'
                assert req('SET 8 1000000 8 3')=='OK'
                heights=req('SKY 0 0').split();assert int(heights[1+8+16*8])==1000000
                probe.stdin.write('next\n');probe.stdin.flush()
                assert probe.stdout.readline().strip()=='DARK'
                assert req('SET 8 1000000 8 0')=='OK'
                heights=req('SKY 0 0').split();assert int(heights[1+8+16*8])<200
                probe.stdin.write('next\n');probe.stdin.flush()
                out,err=probe.communicate(timeout=25)
                assert probe.returncode==0,(probe.returncode,out,err)
                print(out.strip())
                if legacy:
                    proxy_thread.join(timeout=5)
                    assert seen.count(b'SKY2')==1 and b'SKY' in seen, seen
    finally:
        if probe and probe.poll() is None:probe.kill();probe.wait()
        if proxy_listener:proxy_listener.close()
        if proxy_thread:proxy_thread.join(timeout=2)
        server.terminate()
        try:server.wait(timeout=5)
        except subprocess.TimeoutExpired:server.kill();server.wait()
