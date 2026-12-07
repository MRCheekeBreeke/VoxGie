import socket, subprocess, sys, tempfile, time


def start(path, port):
    server = subprocess.Popen([sys.argv[1], str(port), path, '--no-physics'], stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    for _ in range(200):
        try:
            sock = socket.create_connection(('127.0.0.1', port), timeout=.2)
            sock.settimeout(5)
            return server, sock
        except OSError:
            if server.poll() is not None:
                raise AssertionError(server.stderr.read().decode(errors='replace'))
            time.sleep(.02)
    server.kill(); server.wait()
    raise AssertionError('server did not start')


def stop(server):
    running = server.poll() is None
    if running:
        server.terminate()
    try:
        server.wait(timeout=10)
    except subprocess.TimeoutExpired:
        server.kill(); server.wait(); raise AssertionError('server did not stop')
    assert server.returncode == 0 or (sys.platform == 'win32' and running and server.returncode == 1)


def request(sock, stream, command):
    sock.sendall((command+'\n').encode())
    result = stream.readline().decode().strip()
    assert result, command
    return result


with tempfile.TemporaryDirectory() as path:
    with socket.socket() as probe:
        probe.bind(('127.0.0.1', 0)); port = probe.getsockname()[1]
    server, client = start(path, port)
    try:
        with client, client.makefile('rb') as f:
            assert request(client, f, 'HELLO 11') == 'OK VOXGIE 11'
            for command in ('SET 100 201 0 7', 'SET 100 202 0 7', 'SET 101 201 0 4',
                            'SET 102 201 0 5', 'PLACE 103 201 0 25'):
                assert request(client, f, command) == 'OK'
            assert request(client, f, 'SET 100 200 0 3') == 'OK'
            assert request(client, f, 'BREAK 100 200 0 0') == 'OK 1'
            time.sleep(1.2)
            assert request(client, f, 'ENTITY_LIST') == 'OK 0'
            for x, y, material in ((100,201,7), (100,202,7), (101,201,4), (102,201,5), (103,201,25)):
                assert request(client, f, f'GET {x} {y} 0') == f'OK {material}'
            assert request(client, f, 'WATER 103 201 0') == 'OK 8'
            assert request(client, f, 'GET 103 200 0') == 'OK 0'
    finally:
        stop(server)
    server, client = start(path, port)
    try:
        with client, client.makefile('rb') as f:
            time.sleep(.3)
            assert request(client, f, 'GET 100 202 0') == 'OK 7'
            assert request(client, f, 'WATER 103 201 0') == 'OK 8'
            assert request(client, f, 'GET 103 200 0') == 'OK 0'
    finally:
        stop(server)
print('Release server leaves unsupported structures, sand, gravel and water static across restart')
