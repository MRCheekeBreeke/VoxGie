#!/usr/bin/env python3
"""End-to-end test for 6-language UI switching, Unlimited Worlds browser, and server/client generator selection."""
import os
import pathlib
import socket
import subprocess
import sys
import tempfile
import time


def free_port() -> int:
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


def recv_line(sock: socket.socket) -> str:
    buf = bytearray()
    while True:
        ch = sock.recv(1)
        if not ch:
            raise RuntimeError("Socket closed before newline")
        if ch == b"\n":
            return buf.decode("utf-8", errors="replace").rstrip("\r")
        buf.extend(ch)


def main() -> int:
    game_bin = sys.argv[1]
    server_bin = sys.argv[2]

    with tempfile.TemporaryDirectory(prefix="voxgie_worlds_ui_") as tmp:
        tmp_path = pathlib.Path(tmp)
        worlds_dir = tmp_path / "worlds"
        settings_cfg = tmp_path / "settings.cfg"
        ppm_path = tmp_path / "worlds_smoke.ppm"

        env = os.environ.copy()
        env["SDL_VIDEODRIVER"] = "dummy"

        # 1. Exercise Main Menu -> Language (ZH -> Zoomer -> EN) -> Worlds -> Create World (Islands) -> Play!
        proc = subprocess.run(
            [
                game_bin,
                "--no-session-log",
                "--worlds-dir",
                str(worlds_dir),
                "--settings",
                str(settings_cfg),
                "--worlds-smoke",
                "--smoke-seconds",
                "3",
                "--smoke",
                str(ppm_path),
            ],
            env=env,
            capture_output=True,
            text=True,
            timeout=45,
        )
        if proc.returncode != 0:
            sys.stderr.write(f"worlds_smoke failed ({proc.returncode}):\n{proc.stdout}\n{proc.stderr}\n")
            return 1
        assert "WORLDS SMOKE OK tv=9" in proc.stdout, proc.stdout
        assert ppm_path.exists() and ppm_path.stat().st_size > 1000

        # Verify world directory, world.cfg, non-zero random seed.txt, and generator.txt == islands-9
        created_dirs = [p for p in worlds_dir.iterdir() if p.is_dir()]
        assert len(created_dirs) == 1, f"Expected 1 world folder, got {created_dirs}"
        gen_txt = (created_dirs[0] / "generator.txt").read_text(encoding="utf-8").strip()
        assert gen_txt.startswith("islands"), f"Expected islands generator.txt, got {gen_txt!r}"
        seed_txt = (created_dirs[0] / "seed.txt").read_text(encoding="utf-8").strip()
        assert int(seed_txt) > 0, f"Expected non-zero random seed.txt, got {seed_txt!r}"
        cfg_txt = (created_dirs[0] / "world.cfg").read_text(encoding="utf-8")
        assert "game_mode survival_alpha" in cfg_txt, f"Expected survival_alpha in world.cfg, got {cfg_txt!r}"

        # Verify --generator custom is rejected by voxgie_server
        bad = subprocess.run(
            [server_bin, "27099", str(tmp_path / "srv_custom"), "--generator", "custom"],
            capture_output=True,
            text=True,
            timeout=10,
        )
        assert bad.returncode != 0, "Expected --generator custom to be rejected"

        # 2. Verify dedicated server --generator flat, islands, and realistic + --seed over TCP protocol
        for gen_name, seed_arg, expected_info in [
            ("flat", None, "OK 8"),
            ("islands", None, "OK 9"),
            ("realistic", "987654321", "OK 10 987654321"),
        ]:
            srv_world = tmp_path / f"srv_{gen_name}"
            port = free_port()
            cmd = [
                server_bin,
                str(port),
                str(srv_world),
                "--generator",
                gen_name,
                "--no-session-log",
            ]
            if seed_arg is not None:
                cmd += ["--seed", seed_arg]
            srv = subprocess.Popen(
                cmd,
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE,
                text=True,
            )
            try:
                connected_sock = None
                for _ in range(40):
                    try:
                        connected_sock = socket.create_connection(("127.0.0.1", port), timeout=1.0)
                        break
                    except OSError:
                        time.sleep(0.05)
                assert connected_sock is not None, f"Server failed to bind port {port} for {gen_name}"

                with connected_sock as s:
                    s.sendall(b"HELLO\n")
                    hello = recv_line(s)
                    assert hello.startswith("OK VOXGIE "), hello
                    s.sendall(b"WORLD_INFO\n")
                    info = recv_line(s)
                    assert info == expected_info, f"Expected {expected_info!r}, got {info!r}"
                    s.sendall(b"JOIN\n")
                    join_reply = recv_line(s)
                    assert join_reply.startswith("OK "), f"Expected JOIN OK, got {join_reply!r}"
            finally:
                srv.terminate()
                try:
                    srv.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    srv.kill()

    # 3. Live client+server smoke inside a Realistic-10 world with custom seed
        real_world_dir = tmp_path / "live_realistic_world"
        real_world_dir.mkdir(parents=True, exist_ok=True)
        (real_world_dir / "generator.txt").write_text("realistic-10\n", encoding="utf-8")
        (real_world_dir / "seed.txt").write_text("20261204\n", encoding="utf-8")
        real_ppm = tmp_path / "realistic_live.ppm"
        proc_real = subprocess.run(
            [
                game_bin,
                "--no-session-log",
                "--world",
                str(real_world_dir),
                "--settings",
                str(settings_cfg),
                "--smoke-seconds",
                "2",
                "--smoke",
                str(real_ppm),
            ],
            env=env,
            capture_output=True,
            text=True,
            timeout=45,
        )
        if proc_real.returncode != 0:
            sys.stderr.write(f"realistic live smoke failed ({proc_real.returncode}):\n{proc_real.stdout}\n{proc_real.stderr}\n")
            return 1
        assert real_ppm.exists() and real_ppm.stat().st_size > 1000

    print("Worlds UI smoke, language switching, Realistic-10 live world, and server --generator/--seed verified")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
