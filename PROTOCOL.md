# RenzyCache wire protocol v1

Local trusted-process protocol. All integers are unsigned little-endian. Each TCP connection carries sequential request/response pairs; clients may send multiple frames, and responses follow request order.

## Frame

| Offset | Size | Meaning |
|---|---:|---|
| 0 | 4 | ASCII RZC1 |
| 4 | 1 | Command or response status |
| 5 | 3 | Reserved; must be zero |
| 8 | 4 | Body byte length (max 1,048,576) |
| 12 | variable | Body |

Malformed headers, incomplete frames and oversized bodies disconnect the client. Valid frames with unknown commands receive Invalid. Read and write deadlines are five seconds each, including all partial transfers.

## Commands

| Opcode | Command | Request body | Successful response body |
|---:|---|---|---|
| 1 | PING | Empty | ASCII PONG |
| 2 | GET | Nonempty key bytes | Value bytes (may be empty) |
| 3 | SET | u32 key size, u64 TTL ms (0=permanent), key, value | Empty |
| 4 | DEL | Nonempty key bytes | Empty |
| 5 | STATS | Empty | Six u64: entries, payload bytes, hits, misses, evictions, expirations |
| 6 | AUTH | Token bytes | Empty |
| 7 | METRICS | Empty | UTF-8 JSON metrics object |
| 8 | MGET | u32 count, then repeated u32 key size + key | u32 count, then repeated u8 status + u32 value size + value |

Keys and values can contain NUL bytes. SET has a 12-byte internal header, so key + value must fit within 1,048,564 bytes.

## Response codes

- 0: OK
- 1: Missing key
- 2: Rejected SET
- 3: Invalid command or malformed command body
- 4: Unauthorized (connection closed)

Non-success responses use empty bodies. Build 004 adds optional AUTH before any other command. Without a configured token, all local connections are allowed. AUTH does not provide confidentiality or remote security; only local IPv4 loopback is supported. It is not Redis RESP-compatible.

MGET accepts 1–64 nonempty keys, preserves order, and uses per-key status OK or Missing. Missing values have zero size. Request and response remain limited to 1 MiB. A malformed request returns Invalid; invalid count or oversized output returns Rejected. MGET is not an atomic snapshot.
