# AEGIS-DB — Operator & CLI Manual

## Building & Testing
Requires a C++20 compiler (`g++` 11+ or `clang++` 14+) and GNU `make`. Zero external libraries are required.

```bash
make          # Compiles optimized storage engine CLI to bin/aegis-db
make test     # Executes CRC32, Bloom filter, crash-recovery, and compaction tests
make clean    # Removes compiled binaries and local database directories
```

## CLI Commands

| Command | Arguments | Description |
| :--- | :--- | :--- |
| `./bin/aegis-db` | *(none)* | Runs the built-in 402-op WAL write, compaction, and Bloom filter benchmark. |
| `./bin/aegis-db put` | `<key> <value>` | Appends a CRC32-checksummed record to the WAL and inserts into the MemTable. |
| `./bin/aegis-db get` | `<key>` | Queries MemTable and Bloom-filtered SSTables for `<key>`. |
| `./bin/aegis-db del` | `<key>` | Appends a tombstone deletion marker for `<key>`. |
| `./bin/aegis-db compact` | *(none)* | Flushes the active MemTable and compacts SSTables into Level 1. |
| `./bin/aegis-db stats` | *(none)* | Displays MemTable size, active SSTables, Bloom rejections, and recovery telemetry. |

