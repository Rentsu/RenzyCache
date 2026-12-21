"""Incremental replay and byte-growth regression checks."""
import json
from pathlib import Path
import sys
import tempfile

from network_tests import connect, request, set_body
from persistence_tests import start, stop, reject


def main():
    server = sys.argv[1]
    for policy in ("lru", "lfu"):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            snapshot = root / "cache.rzc"
            journal = root / "cache.rzc.wal"
            conf = root / "server.conf"
            conf.write_text(f"port=0\nworkers=4\nmax_entries=3\nmax_payload_mb=2\n"
                            f"policy={policy}\nsnapshot_interval=0\nsnapshot={snapshot}\n"
                            "wal=true\nwal_max_mb=64\n")
            proc, port = start(server, conf)
            try:
                with connect(port) as sock:
                    assert request(sock, 3, set_body(b"a", b"A" * 300000)) == (0, b"")
                    assert request(sock, 3, set_body(b"b", b"B")) == (0, b"")
                    assert request(sock, 3, set_body(b"c", b"C")) == (0, b"")
                    # GETs change the current victim without persisting touches.
                    assert request(sock, 2, b"a")[0] == 0
                    assert request(sock, 2, b"c")[0] == 0
                    before = journal.stat().st_size
                    assert request(sock, 3, set_body(b"d", b"D")) == (0, b"")
                    growth = journal.stat().st_size - before
                    assert 0 < growth < 150, growth
                    assert request(sock, 2, b"b") == (1, b"")
                    assert request(sock, 2, b"a")[0] == 0
                    print(f"{policy}: incremental SET journal growth {growth} bytes (300 KB cached value retained)")
            finally:
                stop(proc, hard=True)
            data = journal.read_bytes()
            assert b"RZD1" in data
            corrupt = data[:-1] + bytes([data[-1] ^ 1])
            journal.write_bytes(corrupt)
            reject(server, conf)
            assert journal.read_bytes() == corrupt
            journal.write_bytes(data)
            proc, port = start(server, conf)
            try:
                with connect(port) as sock:
                    assert request(sock, 2, b"a") == (0, b"A" * 300000)
                    assert request(sock, 2, b"b") == (1, b"")
                    assert request(sock, 2, b"c") == (0, b"C")
                    assert request(sock, 2, b"d") == (0, b"D")
                    assert json.loads(request(sock, 7)[1])["version"] == "0.7.0"
            finally:
                stop(proc)
    print("Incremental delta tests passed.")


if __name__ == "__main__":
    main()
