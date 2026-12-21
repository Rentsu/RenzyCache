"""Journal recovery, expiry across downtime, compaction and metrics tests."""
import concurrent.futures
import json
from pathlib import Path
import struct
import sys
import tempfile
import time

from network_tests import connect, request, set_body
from persistence_tests import start, stop, reject


def main():
    server = sys.argv[1]
    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory)
        snapshot = root / "cache.rzc"
        journal = root / "cache.rzc.wal"
        conf = root / "server.conf"
        settings = (f"port=0\nworkers=8\nmax_entries=100\nmax_payload_mb=2\n"
                    f"snapshot_interval=0\nsnapshot={snapshot}\nwal=true\nwal_max_mb=1\n")
        conf.write_text(settings)
        proc, port = start(server, conf)
        try:
            with connect(port) as sock:
                assert request(sock, 3, set_body(b"live", b"\0bytes")) == (0, b"")
                assert request(sock, 3, set_body(b"deleted", b"x")) == (0, b"")
                assert request(sock, 4, b"deleted") == (0, b"")
                assert request(sock, 3, set_body(b"short", b"x", 200)) == (0, b"")
                assert request(sock, 3, set_body(b"long", b"x", 60000)) == (0, b"")
                code, body = request(sock, 7)
                metrics = json.loads(body)
                assert code == 0 and metrics["wal_enabled"]
                assert metrics["wal_bytes"] == journal.stat().st_size
                assert metrics["version"] == "0.7.0"
            assert not snapshot.exists()
        finally:
            stop(proc, hard=True)
        time.sleep(0.3)
        original = journal.read_bytes()
        with journal.open("ab") as file:
            file.write(struct.pack("<4sQQ", b"RZW1", 100, (~100) & ((1 << 64) - 1)) + b"partial")
        proc, port = start(server, conf)
        try:
            with connect(port) as sock:
                assert request(sock, 2, b"live") == (0, b"\0bytes")
                assert request(sock, 2, b"deleted") == (1, b"")
                assert request(sock, 2, b"short") == (1, b"")
                assert request(sock, 2, b"long") == (0, b"x")
                assert journal.stat().st_size < len(original)
            def write(index):
                with connect(port) as sock:
                    for i in range(10):
                        key = f"worker:{index}:{i}".encode()
                        assert request(sock, 3, set_body(key, b"x")) == (0, b"")
            with concurrent.futures.ThreadPoolExecutor(max_workers=4) as pool:
                list(pool.map(write, range(4)))
            # Trigger size-based compaction: one record may exceed the threshold,
            # but each new record then replaces it instead of growing the file.
            with connect(port) as sock:
                for i in range(5):
                    assert request(sock, 3, set_body(b"big", bytes([i]) * 400000)) == (0, b"")
                assert journal.stat().st_size <= 1024 * 1024
        finally:
            stop(proc, hard=True)

        proc, port = start(server, conf)
        try:
            with connect(port) as sock:
                for worker in range(4):
                    for i in range(10):
                        assert request(sock, 2, f"worker:{worker}:{i}".encode()) == (0, b"x")
                assert request(sock, 2, b"big") == (0, bytes([4]) * 400000)
        finally:
            stop(proc)

        # Complete corrupt record must fail startup, not fall back to old checkpoint.
        data = journal.read_bytes()
        corrupted = data[:-1] + bytes([data[-1] ^ 1])
        journal.write_bytes(corrupted)
        reject(server, conf)
        assert journal.read_bytes() == corrupted
        journal.write_bytes(data)
        conf.write_text(settings.replace("wal=true", "wal=false"))
        reject(server, conf)
        conf.write_text(settings)

        # Simulate unavailable journal: failed commit must not be acknowledged.
        proc, port = start(server, conf)
        try:
            journal.rename(root / "saved.wal")
            with connect(port) as sock:
                try:
                    request(sock, 3, set_body(b"no-ack", b"x"))
                except (EOFError, ConnectionError):
                    pass
                else:
                    raise AssertionError("failed journal write acknowledged")
            assert proc.wait(timeout=10) != 0
        finally:
            if proc.poll() is None:
                stop(proc, hard=True)
            else:
                proc.stdout.close()
                proc.stderr.close()

        print("WAL tests passed: durable writes, torn tail, TTL downtime, compaction, metrics and fail-stop.")


if __name__ == "__main__":
    main()
