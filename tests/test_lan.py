import os, socket, subprocess, sys, tempfile, time
from pathlib import Path

def probe(timeout=.3, message=b'VOXGIE_DISCOVER_8'):
    with socket.socket(socket.AF_INET,socket.SOCK_DGRAM) as s:
        s.settimeout(timeout);s.sendto(message,('127.0.0.1',27021))
        try: return s.recvfrom(128)[0]
        except (socket.timeout, ConnectionResetError, ConnectionRefusedError): return None

with tempfile.TemporaryDirectory() as directory:
    env={**os.environ,'SDL_VIDEODRIVER':'dummy'}
    path=Path(directory)
    # The embedded server must not expose LAN until the two-click confirmation.
    p=subprocess.Popen([sys.argv[1],'--world',str(path/'world'),'--settings',str(path/'settings'),
                        '--smoke',str(path/'lan.ppm'),'--smoke-seconds','7','--lan-smoke'],stdout=subprocess.PIPE,stderr=subprocess.PIPE,env=env)
    try:
        time.sleep(.3); assert probe(.1) is None
        deadline=time.time()+3
        while time.time()<deadline:
            if probe(.2)==b'VOXGIE_SERVER_8 27023': break
        else: raise AssertionError('LAN discovery did not open')
        assert probe(.1,b'BAD_QUERY') is None
        # Separate TCP clients can edit and observe the same persisted world.
        a=socket.create_connection(('127.0.0.1',27023),timeout=2);b=socket.create_connection(('127.0.0.1',27023),timeout=2)
        a.settimeout(8);b.settimeout(8)
        af=a.makefile('rb');bf=b.makefile('rb')
        for sock,file,nick in ((a,af,b'Alice'),(b,bf,b'Bob')):
            sock.sendall(b'HELLO 12\nJOIN\nSOCIAL_NICK '+nick.hex().encode()+b'\n')
            assert file.readline().startswith(b'OK VOXGIE ')
            assert file.readline().startswith(b'OK ')
            assert file.readline().startswith(b'OK ')
        a.sendall(b'SET 0 1000000 0 4\n'); assert af.readline()==b'OK\n'
        b.sendall(b'GET 0 1000000 0\n'); assert bf.readline()==b'OK 4\n'
        # Closing LAN disconnects already connected peers and stops advertising.
        assert af.readline()==b''; assert bf.readline()==b''
        af.close();bf.close();a.close();b.close()
        assert probe(.2) is None
        out,err=p.communicate(timeout=10); assert p.returncode==0,err.decode(errors='replace')
        assert b'LAN OPEN' in out
    finally:
        if p.poll() is None: p.kill();p.wait()
    print('Opt-in LAN, discovery, edits and peer disconnection passed')

# Standalone LAN server is discovered and selected in the actual server menu.
with tempfile.TemporaryDirectory() as directory:
    env={**os.environ,'SDL_VIDEODRIVER':'dummy'}; path=Path(directory)
    s=socket.socket();s.bind(('127.0.0.1',0)); port=s.getsockname()[1];s.close()
    server=subprocess.Popen([sys.argv[2],str(port),str(path/'server-world'),'--lan'],stdout=subprocess.PIPE,stderr=subprocess.PIPE)
    try:
        deadline=time.time()+5
        while time.time()<deadline:
            if probe(.2)==b'VOXGIE_SERVER_8 27022': break
        else: raise AssertionError('standalone LAN not discoverable')
        game=subprocess.run([sys.argv[1],'--settings',str(path/'settings'),'--smoke',str(path/'shot.ppm'),
                             '--smoke-seconds','3','--discover-smoke'],env=env,capture_output=True,timeout=20)
        assert game.returncode==0,game.stderr.decode(errors='replace')
        assert b'CONNECTING TO ' in game.stdout and b':27022' in game.stdout,game.stdout
        print('Server selection through automatic discovery passed')
    finally:
        server.terminate()
        try: server.wait(timeout=3)
        except subprocess.TimeoutExpired: server.kill();server.wait()
