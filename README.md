# AEGIS-DB — Zero-Dependency C++20 Crash-Safe LSM-Tree Key-Value Storage Engine

<img src="assets/logo.png" alt="AEGIS-DB"></p>

**AEGIS-DB** is a bare-metal, zero-dependency C++20 Log-Structured Merge-Tree (`LSM-Tree`) storage engine built from scratch. Engineered to survive abrupt power loss without data corruption while sustaining high-throughput sequential writes and logarithmic lookups, it integrates an IEEE 802.3 CRC32 Write-Ahead Log (`WAL`), sorted `MemTable` buffering, immutable binary `SSTables`, Kirsch-Mitzenmacher **Bloom filters**, and leveled tombstone compaction.

## Core Architecture & Features
- **Crash-Safe CRC32 Write-Ahead Log (`WAL`):** Frames every mutation with an IEEE 802.3 checksum and automatically replays valid records while truncating torn/corrupt tail writes upon recovery.
- **Probabilistic Bloom Filters & Range Fences:** Embeds 10-bit/key double-hashed Bloom filters inside every SSTable to reject non-existent key lookups in RAM without touching disk.
- **Immutable `SSTables` & Leveled Compaction:** Atomically flushes sorted `MemTables` to disk and merges overlapping SSTables by sequence number while purging deleted tombstones.
- **Fault-Injection Verification Suite:** Includes automated tests simulating mid-write power loss and binary tail corruption.

## Quick Start
```bash
make
make test
./bin/aegis-db
```

## Documentation
- [System Architecture Specification](docs/ARCHITECTURE.md)
- [Operator & CLI Manual](docs/MANUAL.md)
- [Development Roadmap](docs/ROADMAP.md)

## License
MIT License — Copyright (c) 2026 Alistair Fontaine

