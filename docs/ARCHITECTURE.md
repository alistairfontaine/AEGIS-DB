# AEGIS-DB — System Architecture Specification

## 1. Crash-Safe Write-Ahead Log (`WAL`)
To guarantee durability across abrupt power failures without external transactional libraries, every `put()` and `remove()` operation writes a framed binary record to `active.wal` and flushes to the OS before mutating in-memory structures:
```text
[4B CRC32] [8B seq_num] [1B type] [4B key_len] [4B val_len] [key_bytes] [val_bytes]
```
On startup, `WriteAheadLog::recover()` sequentially verifies every frame's CRC32 checksum. If a crash truncated or corrupted the final record on disk, recovery stops at the last valid boundary and truncates the corrupt tail bytes automatically.

## 2. Log-Structured Merge-Tree (`LSM-Tree`) Read & Write Path
- **Write Path:** Sequential append to `active.wal` $\rightarrow$ $O(\log N)$ insert into sorted `MemTable` $\rightarrow$ atomic flush to immutable Level-0 `SSTable` (`L0_xxxxxx.sst`) once `memtable_flush_bytes` is reached.
- **Read Path:** Checks active `MemTable` first, then scans SSTables from newest (`L0`) to oldest (`L1+`), skipping any table whose `[min_key, max_key]` fence or embedded **Bloom filter** rejects the key.

## 3. Kirsch-Mitzenmacher Bloom Filters & Leveled Compaction
Each SSTable embeds a 10-bits-per-key bit array indexed via $g_i(x) = (h_1(x) + i \cdot h_2(x)) \bmod m$ ($k = 7$ hash probes), eliminating ~99% of disk reads for non-existent keys. When Level-0 tables reach `l0_compaction_trigger`, `LsmEngine::compact()` merges all SSTables by sequence number, purges `TOMBSTONE` deletions, and writes a deduplicated Level-1 SSTable.

