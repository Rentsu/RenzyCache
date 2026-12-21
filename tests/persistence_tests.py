"""Recovery, local authentication, configuration and shutdown tests."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time

from network_tests import connect, request, set_body


def start(server, config):
    proc = subprocess.Popen([server, "--config", str(config)],
                            stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    line = proc.stdout.readline().strip().split()
    if len(line) != 2 or line[0] != "READY":
        raise RuntimeError(proc.communicate(timeout=5))
    return proc, int(line[1])


def stop(proc, hard=False):
    if hard:
        proc.kill()
    else:
        proc.terminate()
    try:
        proc.wait(timeout=12)
    finally:
        if proc.poll() is None:
            proc.kill()
            proc.wait()
        proc.stdout.close()
        proc.stderr.close()
    if not hard:
        assert proc.returncode == 0


def reject(server, config):
    result = subprocess.run([server, "--config", str(config)],
                            capture_output=True, timeout=5)
    assert result.returncode != 0, result


def main():
    server, client = sys.argv[1:]
    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory)
        snapshot = root / "cache.rzc"
        conf = root / "server.conf"
        token = root / "token"
        secret = b"test-only-secret-123"
        token.write_bytes(secret + b"\n")
        token.chmod(0o600)
        configuration = (f"port=0\nworkers=4\nmax_entries=100\nmax_payload_mb=1\n"
                         f"policy=lfu\nsnapshot_interval=1\nsnapshot={snapshot}\n"
                         f"token_file={token}\n")
        conf.write_text(configuration)
        proc, port = start(server, conf)
        try:
            reject(server, conf)  # Exclusive snapshot lock.
            with connect(port) as sock:
                assert request(sock, 1) == (4, b"")
                assert sock.recv(1) == b""
            with connect(port) as sock:
                assert request(sock, 6, b"wrong") == (4, b"")
                assert sock.recv(1) == b""
            subprocess.run([client, str(port), secret.decode()], check=True, timeout=12)
            with connect(port) as sock:
                assert request(sock, 6, secret) == (0, b"")
                assert request(sock, 3, set_body(b"persist", b"\0binary")) == (0, b"")
            # Wait for a periodic snapshot, then kill without graceful cleanup.
            deadline = time.monotonic() + 5
            while not snapshot.exists() and time.monotonic() < deadline:
                time.sleep(0.05)
            # Ensure a snapshot after the write, even if one had already existed.
            time.sleep(1.2)
            assert snapshot.exists() and snapshot.stat().st_mode & 0o777 == 0o600
        finally:
            stop(proc, hard=True)

        proc, port = start(server, conf)
        try:
            with connect(port) as sock:
                assert request(sock, 6, secret) == (0, b"")
                assert request(sock, 2, b"persist") == (0, b"\0binary")
                assert request(sock, 3, set_body(b"final", b"saved")) == (0, b"")
        finally:
            stop(proc)

        proc, port = start(server, conf)
        try:
            with connect(port) as sock:
                assert request(sock, 6, secret) == (0, b"")
                assert request(sock, 2, b"final") == (0, b"saved")
        finally:
            stop(proc)

        original = snapshot.read_bytes()
        corrupt = original[:-1]
        snapshot.write_bytes(corrupt)
        reject(server, conf)
        assert snapshot.read_bytes() == corrupt
        snapshot.write_bytes(original)
        token.chmod(0o644)
        reject(server, conf)
        token.chmod(0o600)
        conf.write_text(configuration + "workers=5\n")
        reject(server, conf)
        conf.write_text(configuration + "unknown=value\n")
        reject(server, conf)
        assert not list(root.glob("cache.rzc.tmp.*"))
        print("Persistence, crash restart, authentication and configuration tests passed.")


if __name__ == "__main__":
    main()
