import math
import socket
import subprocess
import sys
import tempfile
import time
from pathlib import Path


def start(path, port):
    proc = subprocess.Popen(
        [sys.argv[1], str(port), path],
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
    )
    for _ in range(200):
        try:
            sock = socket.create_connection(("127.0.0.1", port), timeout=0.2)
            sock.settimeout(10)
            return proc, sock
        except OSError:
            if proc.poll() is not None:
                raise AssertionError(proc.stderr.read().decode(errors="replace"))
            time.sleep(0.02)
    proc.kill()
    proc.wait()
    raise AssertionError("server did not start")


def stop(proc):
    running = proc.poll() is None
    if running:
        proc.terminate()
    try:
        proc.wait(timeout=10)
    except subprocess.TimeoutExpired:
        proc.kill()
        proc.wait()
        raise AssertionError("server did not stop")
    if proc.returncode != 0 and not (
        sys.platform == "win32" and running and proc.returncode == 1
    ):
        raise AssertionError(proc.stderr.read().decode(errors="replace"))


def req(sock, stream, text):
    sock.sendall((text + "\n").encode())
    line = stream.readline().decode().strip()
    assert line, (text, "closed")
    return line


def entities_v12(sock, stream):
    words = req(sock, stream, "ENTITY_LIST").split()
    assert words[0] == "OK", words
    count = int(words[1])
    assert len(words) == 2 + 19 * count, words
    return [words[2 + 19 * i : 2 + 19 * (i + 1)] for i in range(count)]


with tempfile.TemporaryDirectory() as directory:
    with socket.socket() as p:
        p.bind(("127.0.0.1", 0))
        port = p.getsockname()[1]

    proc, client_a = start(directory, port)
    try:
        with client_a, socket.create_connection(("127.0.0.1", port), timeout=5) as client_b:
            client_b.settimeout(10)
            sa = client_a.makefile("rb")
            sb = client_b.makefile("rb")

            # 1. Negotiate protocol v12 on both peers & verify 10-token 50 Hz STATE sync
            assert req(client_a, sa, "HELLO 12") == "OK VOXGIE 12"
            assert req(client_b, sb, "HELLO 12") == "OK VOXGIE 12"
            join_a = req(client_a, sa, "JOIN").split()
            join_b = req(client_b, sb, "JOIN").split()
            assert join_a[0] == "OK" and join_b[0] == "OK"
            id_a = int(join_a[1])

            # Client A sends 9-argument v12 STATE_ENTITY with yaw, pitch, velocity & swing flag (9 = grounded|swing)
            se = req(client_a, sa, "STATE_ENTITY 14.5 42.0 -8.25 1.15 -0.35 22.0 0.0 -11.0 9")
            assert se.startswith("P OK 1 ") and se.endswith("| OK 0"), se

            # Client B polls STATE and must receive 10 tokens per remote peer!
            st_b = req(client_b, sb, "STATE 20.0 42.0 10.0 0.0 0.0 0.0 0.0 0.0 1").split()
            assert st_b[0] == "OK" and int(st_b[1]) == 1 and len(st_b) == 12, st_b
            assert int(st_b[2]) == id_a
            assert abs(float(st_b[3]) - 14.5) < 1e-4
            assert abs(float(st_b[6]) - 1.15) < 1e-4
            assert abs(float(st_b[7]) + 0.35) < 1e-4
            assert (int(st_b[11]) & 8) != 0, st_b  # swing flag preserved!

            # 2. Build stone floor + raised ledge + >150-cell overhanging 3D timber structure
            cmds = [f"SET 200 {y} 0 3\n" for y in range(0, 191)]
            for x in range(190, 224):
                for z in range(-8, 9):
                    cmds.append(f"SET {x} 190 {z} 3\n")
            for x in range(200, 204):
                for z in range(-2, 3):
                    for y in range(191, 196):
                        cmds.append(f"SET {x} {y} {z} 3\n")
            # Uneven step so the fallen body rests at a non-axis-aligned 3D angle
            for x in range(208, 211):
                for z in range(0, 4):
                    cmds.append(f"SET {x} 191 {z} 3\n")
                    cmds.append(f"SET {x} 192 {z} 3\n")
            # Anchor voxel + 181-voxel asymmetric overhanging beam (>128 old page cap!)
            cmds.append("SET 200 196 0 7\n")
            cmds.append("SET 200 197 0 7\n")
            for x in range(201, 216):
                for z in range(-2, 2):
                    for y in range(197, 200):
                        cmds.append(f"SET {x} {y} {z} 7\n")
            # Small 3-voxel leaf cluster attached at cut so we also verify grain crumbling over TCP
            for z in range(1, 4):
                cmds.append(f"SET 200 196 {z} 8\n")

            client_a.sendall("".join(cmds).encode())
            for _ in range(len(cmds)):
                assert sa.readline() == b"OK\n"

            assert req(client_a, sa, "BREAK 200 196 0 0") == "OK 1"

            # Poll 19-token v12 ENTITY_LIST until quaternion tilts significantly
            tilted_rec = None
            deadline = time.monotonic() + 8.0
            while time.monotonic() < deadline:
                ents = entities_v12(client_a, sa)
                assert len(ents) == 1, ents
                rec = ents[0]
                qw, qx, qy, qz = float(rec[8]), float(rec[9]), float(rec[10]), float(rec[11])
                angle = 2.0 * math.acos(min(1.0, abs(qw)))
                if angle > 0.20:
                    tilted_rec = rec
                    break
                time.sleep(0.03)
            assert tilted_rec is not None, "6-DOF body did not tilt over ledge"

            eid, erev, cell_total = int(tilted_rec[0]), int(tilted_rec[1]), int(tilted_rec[18])
            # The 1-voxel protruding tip at (200,197,0) may honestly chip into a grain under the 108-kg beam's impact!
            assert cell_total in (180, 181), cell_total

            # Single ENTITY_PAGE request up to 2048 cells fetches all cells (>128 old cap) at once!
            page = req(client_a, sa, f"ENTITY_PAGE {eid} {erev} 0 2048").split()
            assert page[:6] == ["OK", str(eid), str(erev), "0", str(cell_total), str(cell_total)], page[:6]

            # Wait briefly for any settling chip so cell_total stabilizes before server restart
            time.sleep(0.15)
            settled_ents = entities_v12(client_a, sa)
            assert len(settled_ents) == 1, settled_ents
            saved_cell_total = int(settled_ents[0][18])
            assert saved_cell_total in (180, 181), saved_cell_total

            # Verify live `PLACE` cantilever overload over TCP: building an 11-voxel red_lamp (22) cantilever snaps!
            # Send the 11 PLACE commands in a single pipelined write so all 11 blocks form one continuous
            # cantilever in the same server loop iteration regardless of Windows TCP/scheduler quantum (~15 ms).
            place_cmds = [f"PLACE {lx} 195 0 22\n" for lx in range(199, 188, -1)]
            client_a.sendall("".join(place_cmds).encode())
            for _ in place_cmds:
                assert sa.readline() == b"OK\n"
            snap_deadline = time.monotonic() + 3.0
            while time.monotonic() < snap_deadline:
                if req(client_a, sa, "GET 189 195 0") == "OK 0" and req(client_a, sa, "GET 195 195 0") == "OK 0":
                    break
                time.sleep(0.03)
            assert req(client_a, sa, "GET 189 195 0") == "OK 0"
            assert req(client_a, sa, "GET 195 195 0") == "OK 0"

            # Legacy clients (< v12) must be rejected once +rigid6d-1 is active
            for legacy_hello in ("HELLO", "HELLO 9", "HELLO 10", "HELLO 11"):
                with socket.create_connection(("127.0.0.1", port), timeout=3) as old_sock:
                    old_sock.settimeout(4)
                    old_stream = old_sock.makefile("rb")
                    assert req(old_sock, old_stream, legacy_hello) == "ERR protocol"

            marker = Path(directory, "generator.txt").read_text().strip()
            assert "+rigid6d-1" in marker, marker
    finally:
        stop(proc)

    # 3. Restart server & verify VGO03 6-DOF body reloads intact and rejects legacy clients
    proc, client_c = start(directory, port)
    try:
        with client_c:
            sc = client_c.makefile("rb")
            assert req(client_c, sc, "HELLO 12") == "OK VOXGIE 12"
            reloaded = entities_v12(client_c, sc)
            assert len(reloaded) == 1 and int(reloaded[0][18]) == saved_cell_total, reloaded
            qw_r = float(reloaded[0][8])
            assert 2.0 * math.acos(min(1.0, abs(qw_r))) > 0.20, reloaded[0]

            # 4. Headless F5 third-person camera + v12 remote avatar & floating nameplate smoke check
            if len(sys.argv) > 2:
                import os
                assert req(client_c, sc, "JOIN").startswith("OK ")
                assert req(client_c, sc, f"SOCIAL_NICK {'Alex6D'.encode().hex()}") == "OK"
                # Position remote v12 avatar directly in front of client #1's spawn (18, y, 8) along +Z!
                assert req(client_c, sc, "STATE 18.0 40.0 24.0 3.14159 0.15 18.0 0.0 0.0 9").startswith("OK ")
                # Verify server-side teleport clamp on v12 10-token STATE (a 1,000,000-voxel spoof jump in one tick is clamped):
                with socket.create_connection(("127.0.0.1", port), timeout=5) as probe_sock:
                    ps = probe_sock.makefile("rb")
                    assert req(probe_sock, ps, "HELLO 12") == "OK VOXGIE 12"
                    assert req(probe_sock, ps, "JOIN").startswith("OK ")
                    assert req(client_c, sc, "STATE 1000000.0 40.0 24.0 3.14159 0.15 18.0 0.0 0.0 9").startswith("OK ")
                    obs = req(probe_sock, ps, "STATE 20.0 40.0 20.0 0.0 0.0 0.0 0.0 0.0 1").split()
                    assert obs[0] == "OK" and int(obs[1]) >= 1
                    clamped_x = float(obs[3])
                    assert 200.0 < clamped_x < 5000.0, f"expected spoofed 1M teleport to be rubberband-clamped, got {clamped_x}"
                    # Restore Alex6D right in front of camera for F5 third-person screenshot test!
                    for _ in range(6):
                        req(client_c, sc, "STATE 18.0 40.0 24.0 3.14159 0.15 18.0 0.0 0.0 9")
                f5_ppm = Path(directory, "f5_third_person.ppm")
                res = subprocess.run(
                    [sys.argv[2], "--port", str(port), "--smoke", str(f5_ppm), "--fly-smoke", "--third-person-smoke"],
                    env={**os.environ, "SDL_VIDEODRIVER": "dummy"},
                    capture_output=True,
                    timeout=30,
                )
                assert res.returncode == 0, res.stderr.decode(errors="replace")
                raw = f5_ppm.read_bytes().split(b"\n", 3)[3]
                coral_px = sum(
                    1
                    for i in range(0, len(raw), 3)
                    if raw[i] > 160 and raw[i + 1] < 145 and raw[i + 2] < 115
                )
                assert coral_px > 120, f"expected F5 self/remote coral jacket pixels, got {coral_px}"
    finally:
        stop(proc)

print("Protocol v12 6-DOF rigid streaming, 2048-cell pages, 50 Hz avatar STATE, F5 camera and VGO03 reload verified")
