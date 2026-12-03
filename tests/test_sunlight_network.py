import socket, subprocess, sys, tempfile, time
with tempfile.TemporaryDirectory() as directory:
    with socket.socket() as s:
        s.bind(('127.0.0.1', 0)); port=s.getsockname()[1]
    server=subprocess.Popen([sys.argv[1],str(port),directory],stdout=subprocess.PIPE,stderr=subprocess.PIPE)
    probe=None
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
            assert req('SKY 999999 0')=='ERR range'
            assert req('SKY 0')=='ERR arguments'
            heights=req('SKY 0 0').split();assert heights[0]=='OK' and len(heights)==257
            probe=subprocess.Popen([sys.argv[2],str(port),'--sky-network'],stdin=subprocess.PIPE,stdout=subprocess.PIPE,stderr=subprocess.PIPE,text=True)
            assert probe.stdout.readline().strip()=='READY'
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
    finally:
        if probe and probe.poll() is None:probe.kill();probe.wait()
        server.terminate()
        try:server.wait(timeout=5)
        except subprocess.TimeoutExpired:server.kill();server.wait()
