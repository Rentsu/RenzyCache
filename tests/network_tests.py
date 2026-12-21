"""Loopback-only integration tests; starts a disposable server."""
import concurrent.futures
import socket
import struct
import subprocess
import sys
import time


def frame(code, body=b""):
    return struct.pack("<4sB3xI", b"RZC1", code, len(body)) + body


def exact(sock, size):
    result = bytearray()
    while len(result) < size:
        data = sock.recv(size - len(result))
        if not data:
            raise EOFError("short response")
        result.extend(data)
    return bytes(result)


def response(sock):
    magic, code, size = struct.unpack("<4sB3xI", exact(sock, 12))
    assert magic == b"RZC1" and size <= 1024 * 1024
    return code, exact(sock, size)


def request(sock, code, body=b""):
    sock.sendall(frame(code, body))
    return response(sock)


def set_body(key, value, ttl=0):
    return struct.pack("<IQ", len(key), ttl) + key + value


def connect(port):
    return socket.create_connection(("127.0.0.1", port), timeout=8)


def main():
    with subprocess.Popen([sys.argv[1], "0"], stdout=subprocess.PIPE,
                          text=True) as server:
        try:
            ready = server.stdout.readline().strip().split()
            assert ready[0] == "READY", ready
            port = int(ready[1])
            subprocess.run([sys.argv[2], str(port)], check=True, timeout=12)
            with connect(port) as sock:
                packet = frame(1)
                for byte in packet:
                    sock.sendall(bytes([byte]))
                assert response(sock) == (0, b"PONG")
                sock.sendall(frame(1) + frame(1))
                assert response(sock) == (0, b"PONG")
                assert response(sock) == (0, b"PONG")
                assert request(sock, 255) == (3, b"")
                assert request(sock, 3, b"short") == (3, b"")
                assert request(sock, 3, set_body(b"", b"v")) == (2, b"")
                assert request(sock, 2, b"unknown") == (1, b"")
                assert request(sock, 3, set_body(b"big", b"z" * (1024 * 1024 - 15))) == (0, b"")
                code, value = request(sock, 2, b"big")
                assert code == 0 and len(value) == 1024 * 1024 - 15
                assert request(sock, 4, b"big") == (0, b"")

            for payload in [
                struct.pack("<4sB3xI", b"FAIL", 1, 0),
                struct.pack("<4sB3xI", b"RZC1", 1, 1024 * 1024 + 1),
                b"RZC1\x01\x01\x00\x00\x00\x00\x00\x00",
            ]:
                with connect(port) as sock:
                    sock.sendall(payload)
                    assert sock.recv(1) == b""

            def worker(index):
                with connect(port) as sock:
                    for i in range(100):
                        key = f"worker:{index}:{i}".encode()
                        value = bytes([index, 0])
                        assert request(sock, 3, set_body(key, value)) == (0, b"")
                        assert request(sock, 2, key) == (0, value)
                        assert request(sock, 4, key) == (0, b"")

            with concurrent.futures.ThreadPoolExecutor(max_workers=8) as executor:
                list(executor.map(worker, range(8)))

            # An incomplete frame must not reset the per-frame deadline.
            with connect(port) as sock:
                sock.sendall(b"R")
                start = time.monotonic()
                time.sleep(2)
                sock.sendall(b"Z")
                assert sock.recv(1) == b""
                assert time.monotonic() - start < 7

            with connect(port) as sock:
                assert request(sock, 1) == (0, b"PONG")
                code, stats = request(sock, 5)
                assert code == 0 and len(stats) == 48
            print("Network integration tests passed (2,400 concurrent operations).")
        finally:
            server.terminate()
            try:
                server.wait(timeout=3)
            except subprocess.TimeoutExpired:
                server.kill()
                server.wait()


if __name__ == "__main__":
    main()
