"""Randomized crash/restart tests comparing complete key/value state."""
from pathlib import Path
import random
import sys
import tempfile

from network_tests import connect, request, set_body
from persistence_tests import start, stop


def state(sock, keys):
    result = {}
    for key in keys:
        code, value = request(sock, 2, key)
        assert code in (0, 1)
        if code == 0:
            result[key] = value
    return result


def main():
    server = sys.argv[1]
    operations = 0
    for policy in ("lru", "lfu"):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            conf = root / "server.conf"
            conf.write_text(f"port=0\nworkers=4\nmax_entries=12\nmax_payload_mb=1\n"
                            f"policy={policy}\nsnapshot_interval=0\n"
                            f"snapshot={root / 'cache.rzc'}\nwal=true\nwal_max_mb=1\n")
            rng = random.Random(123)
            keys = [f"key-{i}".encode() for i in range(40)]
            expected = {}
            for cycle in range(6):
                proc, port = start(server, conf)
                try:
                    with connect(port) as sock:
                        assert state(sock, keys) == expected
                        for _ in range(150):
                            key = rng.choice(keys)
                            op = rng.randrange(4)
                            if op <= 1:
                                value = bytes(rng.randrange(256) for _ in range(rng.randrange(0, 256)))
                                assert request(sock, 3, set_body(key, value)) == (0, b"")
                            elif op == 2:
                                assert request(sock, 4, key)[0] in (0, 1)
                            else:
                                assert request(sock, 2, key)[0] in (0, 1)
                            operations += 1
                        expected = state(sock, keys)
                        assert len(expected) <= 12
                finally:
                    stop(proc, hard=True)
            proc, port = start(server, conf)
            try:
                with connect(port) as sock:
                    assert state(sock, keys) == expected
            finally:
                stop(proc)
    print(f"Recovery stress passed: {operations} randomized operations, 12 crash/restart cycles.")


if __name__ == "__main__":
    main()
