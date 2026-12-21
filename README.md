# RenzyCache

A small, dependency-free C++17 in-process cache. Build 007 (v0.7.0).

## Features

- String keys and binary-safe string values.
- Thread-safe operations.
- Key-count and logical payload byte limits.
- Configurable LRU or LFU eviction, with lazy TTL expiration and explicit purge.
- Binary snapshots with integrity checksum and transactional in-memory restore.
- Reproducible, single-threaded cache benchmark.
- Linux loopback TCP server and blocking C++ client SDK.
- Optional local token authentication, configuration, automatic snapshots and orderly shutdown.
- Optional incremental redo journal, bounded compaction, timestamped TTLs and JSON metrics.
- Hit, miss, eviction and expiration counters.

## Build

```sh
cmake -S . -B build
cmake --build build
ctest --test-dir build --output-on-failure
```

Without CMake:

```sh
g++ -std=c++17 -pthread -Iinclude src/cache.cpp src/snapshot.cpp tests/cache_tests.cpp -o /tmp/renzycache-tests
/tmp/renzycache-tests
```

## Example

```cpp
#include "renzy/cache.hpp"
#include <chrono>

renzy::Cache cache({1000, 1024 * 1024});
cache.put("key", "value", std::chrono::seconds(60));
auto result = cache.get("key");
```

## Design and limitations

One mutex serializes operations. LRU hits and ordinary writes have expected constant time, excluding string copying and hash-table growth. Expiry sweeps scan entries only when a conservative earliest-deadline hint indicates an expiry may be due. A stale earlier hint is safe and may cause one extra sweep. LRU churn avoids scans when no expiry is due; LFU still scans candidates when evicting. Expired entries are invisible to reads but may occupy memory until accessed or swept. The byte limit counts key/value sizes only, not allocator, map, duplicated key or list overhead. Empty keys and nonpositive TTLs are rejected. A rejected write preserves the existing value. Counters are lifetime totals; clear removes all entries without resetting them.

LFU increments a saturating access counter on successful reads and updates. Eviction scans entries when necessary and uses LRU to break ties. New writes are protected during eviction. There is no frequency aging.

The core library remains portable C++17. The optional Linux network layer binds only to IPv4 loopback; it supports optional token authentication but no encryption. Gateway integration remains future work. No production readiness claim is made.

## Persistence

```cpp
#include "renzy/cache.hpp"
#include <fstream>

renzy::Cache cache({1000, 1024 * 1024, renzy::Cache::Policy::LFU});
cache.put("key", "value");

{
    std::ofstream file("cache.rzc", std::ios::binary);
    if (!cache.save(file) || !file.flush()) {
        // Handle write failure.
    }
}

std::ifstream file("cache.rzc", std::ios::binary);
if (!cache.load(file)) {
    // Original cache contents are unchanged on an invalid snapshot.
}
```

Snapshot v3 uses little-endian lengths, a Unix millisecond timestamp, remaining TTLs, frequencies, MRU order and an FNV-1a checksum for accidental corruption detection, not cryptographic authentication. Elapsed wall-clock time is subtracted on restore; expired entries are removed. A backward wall-clock change is clamped to zero elapsed time. Legacy v2 snapshots are readable but have no capture timestamp, so their original remaining-TTL behavior is retained. A snapshot is bounded by the destination's configured limits. Restore replaces entries without resetting lifetime counters; callers must coordinate restore with application writers. Input/output errors can throw if stream exceptions are enabled. Save holds the cache mutex during serialization. File-level atomic replacement and durability (fsync) are the caller's responsibility; write to a temporary file and replace only after successful storage. Cache files are not encrypted.

## Benchmark

```sh
./build/renzycache_bench
```

100,000 distinct precomputed keys, sequential SET followed by GET, no TTL, no eviction, one thread. Results depend on hardware and allocator. This is not a distributed or server benchmark.

## Local cache server (Linux)

```sh
./build/renzycache_server 6380
```

Port 0 chooses an ephemeral port; the server prints `READY <port>`.
Without CMake:

```sh
g++ -std=c++17 -O2 -pthread -Iinclude src/*.cpp net/protocol.cpp net/server.cpp net/config.cpp net/persistence.cpp net/delta.cpp -o renzycache_server
g++ -std=c++17 -O2 -pthread -Iinclude net/protocol.cpp net/client.cpp tests/client_tests.cpp -o renzycache_client_tests
python3 tests/network_tests.py ./renzycache_server ./renzycache_client_tests
```

C++ client:

```cpp
#include "renzy/client.hpp"

renzy::Client client(6380);
client.ping();
client.put("example", "value");
auto value = client.get("example");
```

The client is synchronous and intended for one thread per instance. On transport failure, discard the client and create a new connection. The server defaults to 1,024 entries, 16 MiB logical payload, LRU, and 16 workers. These limits are configurable. The frame body limit is 1 MiB, with 5-second absolute read/write deadlines per frame. The backlog is OS-managed, not a precise bound on pending connections. Idle clients are disconnected; active local clients can occupy all workers.

### Configuration and persistence

Copy `server.conf.example` to a personal configuration file, then set a snapshot path and optionally a token file. Run:

```sh
./build/renzycache_server --config server.conf
```

Paths are interpreted relative to the working directory. Use a private, trusted directory and a local filesystem for snapshots/config/token. If configured, the server acquires an exclusive advisory lock, restores the last valid snapshot at startup, and saves periodically and on SIGINT/SIGTERM. Invalid snapshots fail startup and are preserved. Snapshot writes use a private temporary file, file fsync, atomic rename, and parent directory fsync. A directory fsync failure after rename cannot roll back the replacement and is reported as an error. Without the optional journal, updates since the last completed snapshot may be lost on a crash. Process termination recovery is tested, not power-loss durability. Snapshot v3 subtracts downtime from TTLs. Stop or coordinate writers during shutdown; in-flight or unacknowledged writes may not complete.

For optional authentication, create a private file containing a high-entropy random token (16–256 characters, permissions 0600 or stricter), set `token_file`, and call `client.authenticate(token)` before the first command. An unauthenticated or failed-auth connection is closed. Tokens are plaintext on loopback; there is no TLS, per-user authorization, or authentication rate limiting. Never forward the port externally. Without a token file, all local processes can access the service.

### Optional durable journal

Set `wal=true` and a nonempty `snapshot` path. The journal is stored at `<snapshot>.wal`; it is authoritative while present. Build 006 records incremental redo deltas for each successful SET or DEL and fsyncs prior to acknowledgement. Each record contains the changed key, value, expiry, frequency and exact removed keys. RAM is modified first under a transaction mutex. If journaling fails, the server stops without acknowledging the mutation or writing a final checkpoint. A crash may recover a write whose acknowledgement was not delivered.

The file contains RZW1 full-image checkpoints (compatible with Build 005) and RZD1 incremental records. Both use a 20-byte header: magic, u64 little-endian body size and its bitwise complement. Delta payloads contain u64 absolute expiry in Unix milliseconds (0 = permanent), u64 frequency (0 = deletion), u64 removed-key count, length-prefixed key and value, length-prefixed removed keys, and u64 FNV-1a checksum. All lengths are u64 little-endian. Startup validates complete records and ignores an incomplete final record. It must start from a valid full checkpoint; complete corruption prevents startup. Recovery applies the recorded victims rather than choosing new eviction victims. Reads can affect LRU/LFU metadata without a journal record; their most recent effects can be lost on crash, but recorded values and deletions are recovered.

Checkpoints and size-triggered compaction atomically replace the journal with a full image. `wal_max_mb` defaults to 64 MiB; a single image larger than the threshold is allowed. Keep the configured limits unchanged until a clean checkpoint is performed; smaller limits may prevent replay. Do not delete the authoritative journal. WAL-disabled startup with an existing journal is rejected.

Every durable write still performs fsync, and the transaction mutex serializes WAL-enabled requests. No group commit, replication or verified power-loss durability yet. The journal is not encrypted and assumes a private trusted directory.

### Monitoring

The binary protocol's METRICS command (opcode 7) returns a JSON object with version, entries, payload bytes, hits, misses, evictions, expirations, uptime_seconds, wal_enabled and wal_bytes. C++ callers use `client.metrics()`. It obeys the same authentication and localhost restrictions as other commands. This is not an HTTP endpoint; RenzyMonitor can use the existing TCP protocol.

### Batch reads

Opcode 8, MGET, accepts up to 64 keys and returns their values in request order. Missing values are distinct from empty values. The C++ SDK exposes `client.mget(keys)`. It is not an atomic multi-key snapshot; rejected responses may still have updated cache read statistics and recency.

### Network benchmark

Start a disposable server without persistence/authentication, then:

```sh
python3 benchmarks/network_bench.py 6380 10000
```

This measures sequential localhost round-trips using a Python client and 128 repeated keys; results are not comparable to in-process benchmark numbers. Avoid running it against production data.

See [PROTOCOL.md](PROTOCOL.md) for the wire format.

Concurrent workload and optional process RSS (Linux):

```sh
python3 benchmarks/concurrent_bench.py 6380 4 1000
```

## Churn benchmark

```sh
./build/renzycache_churn_bench
```

Measures 50,000 writes to new keys after pre-filling a 4,096-entry LRU cache, with and without five-minute TTLs. See [RELEASE_READINESS.md](RELEASE_READINESS.md) for results and scope.

## Development history

See [CHANGELOG.md](CHANGELOG.md) for cumulative Build 001–007 release history.
