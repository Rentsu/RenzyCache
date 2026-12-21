# Build 007 release readiness

**Classification: Release Ready — local developer / Gateway integration scope.**
This is not a production security or durability certification.

## Evaluation

| Area | Assessment |
|---|---|
| Maturity | Stable core API, localhost protocol, compatible snapshot and journal formats |
| Usefulness | Suitable for Gateway response caching, local integrations, and cache metrics |
| Performance | LRU churn optimization justified by repeatable synthetic workload; network benchmark is sufficient to begin integration |
| Complexity | The optional journal is useful for durable cache use but unnecessary for ordinary disposable response caching |
| Stability | Core regressions, bounded protocol, recovery, and multi-client tests passed |

## Measured evidence

Direct g++ C++17 builds with -O3 for the single-thread in-process churn benchmark.
50,000 new-key writes after pre-filling 4,096 entries; all 50,000 evictions verified.
Same workload and environment for both builds, one measured run each.

| Workload | Build 006 SET/s | Build 007 SET/s |
|---|---:|---:|
| LRU permanent entries | 31,217 | 4,102,989 |
| LRU five-minute TTL entries | 32,499 | 3,693,893 |

The earlier path scanned the full map on every pressure-driven write even if nothing could expire.
The hint replaces gratuitous sweeps with an inexpensive check, not a new TTL index.
Real mixed-expiry workloads, allocator behavior and LFU may show different gains.

Localhost WAL-enabled benchmark: four clients, 1,600 mixed GET/SET operations, 29,534 ops/s, RSS 2,088 KiB.
This is a small synthetic sample on the available filesystem, not a hardware durability or service-level benchmark.

## Verification

- Core regressions with warning-as-error compilation.
- Core AddressSanitizer and UndefinedBehaviorSanitizer (leak detection disabled).
- 1,800 randomized operations across 12 forced process crash/restart cycles, checking complete key/value state.
- 2,400 concurrent network operations, plus SDK MGET.
- Snapshot, authentication, configuration, WAL, torn-tail, corruption and delta regressions.

## Remaining limitations

- CMake/CTest configuration is included but was not executed: CMake was unavailable in the test environment. Tests were compiled and invoked directly.
- No GitHub Actions execution, ARM64 verification, long-duration endurance run, or actual power-loss testing.
- Localhost only; optional token authentication is plaintext, without TLS.
- Journal writes use fsync per mutation and a transaction mutex. Write acknowledgements are durability-oriented; unacknowledged writes may survive.
- The TTL hint is a lower bound; due expiries can still require an O(n) scan. LFU eviction still scans candidates.

## Recommendation

Freeze features. Use non-WAL caching for disposable Gateway responses by default, and enable the journal only for workloads that require recovery. Begin Gateway integration and measure real traffic before investing in group commit, write batches, or sharding. Maintenance should focus on defects, portability and security.
