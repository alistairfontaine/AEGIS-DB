# AEGIS-DB — Development Roadmap

## Phase 1: IEEE 802.3 CRC32 & Crash-Safe Write-Ahead Log (`WAL`) [COMPLETED]
- [x] Project directory architecture (`include/`, `src/`, `tests/`, `bin/`, `db_data/`, `docs/`)
- [x] Compile-time CRC32 lookup table & framed binary `WAL` append engine (`include/wal.hpp`, `src/wal.cpp`)
- [x] Automated crash-fault replay and torn-write tail truncation (`std::filesystem::resize_file`)

## Phase 2: Probabilistic Bloom Filter & Immutable Disk `SSTables` [COMPLETED]
- [x] Kirsch-Mitzenmacher double-hashed bit-array `BloomFilter` (`include/sstable.hpp`, `src/sstable.cpp`)
- [x] Binary `SSTable` serialization with embedded Bloom filter block, key-range fence pointers, and magic footer
- [x] Fast negative-lookup rejection and sorted binary search reader

## Phase 3: LSM-Tree Storage Engine & Leveled Compaction [COMPLETED]
- [x] Ordered `MemTable` write buffer with automatic threshold flushing (`include/lsm_engine.hpp`, `src/lsm_engine.cpp`)
- [x] Tombstone deletion markers and multi-table leveled compaction with obsolete SSTable cleanup

## Phase 4: CLI Storage Tool, Fault-Injection Test Suite & Documentation [COMPLETED]
- [x] Interactive CLI (`put`, `get`, `del`, `compact`, `stats`) and throughput benchmark (`src/main.cpp`)
- [x] Automated CRC32, Bloom filter false-positive, simulated power-loss recovery, and compaction tests (`tests/test_aegis.cpp`)
- [x] Architecture specification, operator manual, and MIT license (`README.md`, `docs/`)

