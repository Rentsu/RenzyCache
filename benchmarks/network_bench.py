"""Measure sequential loopback cache round-trip throughput."""
import socket
import struct
import sys
import time

def exact(sock, size):
    data = bytearray()
    while len(data) < size:
        chunk = sock.recv(size - len(data))
        if not chunk:
            raise EOFError("connection closed")
        data.extend(chunk)
    return bytes(data)

def call(sock, op, body):
    sock.sendall(struct.pack("<4sB3xI", b"RZC1", op, len(body)) + body)
    magic, status, size = struct.unpack("<4sB3xI", exact(sock, 12))
    if magic != b"RZC1" or status or size > 1024 * 1024:
        raise RuntimeError("invalid reply")
    return exact(sock, size)

def main():
    port = int(sys.argv[1]) if len(sys.argv) > 1 else 6380
    count = int(sys.argv[2]) if len(sys.argv) > 2 else 10000
    if count <= 0:
        raise ValueError("count must be positive")
    with socket.create_connection(("127.0.0.1", port), timeout=8) as sock:
        keys = [f"bench-{i % 128}".encode() for i in range(count)]
        start = time.monotonic()
        for key in keys:
            call(sock, 3, struct.pack("<IQ", len(key), 0) + key + b"benchmark")
        middle = time.monotonic()
        for key in keys:
            if call(sock, 2, key) != b"benchmark":
                raise RuntimeError("unexpected value")
        end = time.monotonic()
    print(f"Loopback SET/s: {count / (middle - start):.0f}")
    print(f"Loopback GET/s: {count / (end - middle):.0f}")

if __name__ == "__main__":
    main()
