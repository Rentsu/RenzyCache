"""Sequential round-trips on multiple localhost connections; disposable data only."""
import concurrent.futures
from pathlib import Path
import socket
import struct
import sys
import time

from network_bench import call


def main():
    port = int(sys.argv[1])
    workers = int(sys.argv[2]) if len(sys.argv) > 2 else 4
    count = int(sys.argv[3]) if len(sys.argv) > 3 else 1000
    if not 1 <= workers <= 16 or count < 1:
        raise ValueError("workers: 1–16; count: positive")
    def worker(index):
        with socket.create_connection(("127.0.0.1", port), timeout=8) as sock:
            for i in range(count):
                key = f"bench-{index}-{i % 32}".encode()
                call(sock, 3, struct.pack("<IQ", len(key), 0) + key + b"data")
                if call(sock, 2, key) != b"data":
                    raise RuntimeError("missing value")
    start = time.monotonic()
    with concurrent.futures.ThreadPoolExecutor(max_workers=workers) as executor:
        list(executor.map(worker, range(workers)))
    elapsed = time.monotonic() - start
    print(f"{workers} clients, {workers * count * 2} ops: {workers * count * 2 / elapsed:.0f} ops/s")
    if len(sys.argv) > 4:
        status = Path(f"/proc/{int(sys.argv[4])}/status").read_text()
        for line in status.splitlines():
            if line.startswith(("VmRSS:", "VmHWM:")):
                print(line)


if __name__ == "__main__":
    main()
