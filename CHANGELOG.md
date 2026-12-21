# RenzyCache development history

Each build is a cumulative source release. New entries are added above previous releases.

## Build 007 — v0.7.0

### Fixed / optimized
- Avoided needless whole-cache expiry scans under LRU eviction pressure by tracking a conservative earliest expiry hint.
- Rebuilt the hint on expiry sweeps and restored it on snapshot loading, replay and clear.

### Verified
- Added expiry-hint transition tests, snapshot recovery and delta TTL tests.
- Added 1,800 randomized operations across 12 forced crash/restart cycles for LRU and LFU.
- Added reproducible full-cache churn benchmark and release readiness evaluation.
- Existing network, persistence, delta, WAL and core tests passed; core ASan/UBSan passed with leak detection disabled.

### Release decision
- Feature freeze for the local Renzy Gateway integration scope.
- Group commit, write batching, sharding and tighter WAL quotas deferred until real workloads justify them.
- See RELEASE_READINESS.md for verified benchmarks and remaining deployment limitations.

## Build 006 — v0.6.0

### Added
- Incremental RZD1 redo records: changed key/value, absolute expiry, frequency, and exact eviction victims.
- RZW1 checkpoints remain compatible with Build 005 journals.
- Bounded MGET command and C++ batch-read API.
- Incremental replay and write-amplification regression tests.
- Concurrent workload benchmark and process RSS reporting (Linux).
- Dedicated development history.

### Changed
- Normal durable SET/DEL no longer serializes the entire cache; full images are used for checkpoints and compaction.
- Journal recovery validates both record formats and never chooses new eviction victims.
- Read-only recency and access-frequency updates are checkpointed on snapshots, not individually journaled.

### Known limitations
- The journal is durable-before-ack, not power-loss verified; fsync per mutation remains.
- Recovery preserves data and explicit eviction victims, but recent read-only LRU/LFU metadata may be lost on crashes.
- MGET is bounded and is not an atomic cross-key transaction; no mixed write batches.
- WAL-enabled requests still use a transaction mutex; no group commit or sharding.

## Build 005 — v0.5.0
- Optional full-state redo journal with checksummed records and durable acknowledgements.
- Atomic journal compaction and torn-tail recovery; complete corruption fails startup.
- Snapshot v3 captures wall-clock time and subtracts downtime from TTL.
- Legacy v2 snapshot compatibility.
- JSON METRICS command and C++ client support.
- Fail-stop behavior on journal failure; WAL and TTL tests.

## Build 004 — v0.4.0
- Periodic snapshots and graceful SIGINT/SIGTERM shutdown.
- Atomic file replacement plus file/directory fsync.
- Startup snapshot recovery and exclusive lock.
- Optional local token authentication and configuration file.
- Configurable worker count, cache limits, eviction policy.
- Loopback throughput benchmark and process-crash tests.

## Build 003 — v0.3.0
- Linux localhost TCP server and synchronous C++ client SDK.
- RZC1 binary-safe protocol for PING, GET, SET, DEL, STATS.
- Fixed 16-worker pool, bounded frames and absolute I/O deadlines.
- Concurrent network integration tests and protocol documentation.

## Build 002 — v0.2.0
- Configurable LRU/LFU with LRU tie-breaking and saturating counters.
- Binary snapshot v2, checksum validation, transactional restore.
- Snapshot truncation/corruption regression tests.
- In-process benchmark and additional randomized tests.

## Build 001 — v0.1.0
- Initial C++17 thread-safe in-process key/value cache.
- LRU, TTL, logical payload and entry limits, statistics.
- Core regression tests, CMake, GitHub Actions configuration, MIT license.
