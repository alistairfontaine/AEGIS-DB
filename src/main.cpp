#include "lsm_engine.hpp"
#include <iostream>
#include <string>
#include <vector>
#include <chrono>
#include <iomanip>
#include <filesystem>

using namespace aegis;

namespace {

void run_benchmark_demo() {
    std::cout << "================================================================================\n";
    std::cout << "  AEGIS-DB // CRASH-SAFE LSM-TREE, BLOOM FILTER & WAL STORAGE ENGINE (C++20)\n";
    std::cout << "================================================================================\n\n";

    std::error_code ec;
    std::filesystem::remove_all("db_data/demo", ec);

    EngineConfig cfg{};
    cfg.data_dir = "db_data/demo";
    cfg.memtable_flush_bytes = 2048; // 2 KB MemTable flush threshold to trigger multi-SSTable compaction
    cfg.l0_compaction_trigger = 4;

    LsmEngine db(cfg);

    auto t0 = std::chrono::high_resolution_clock::now();
    for (int i = 0; i < 400; ++i) {
        std::string key = "node_" + std::to_string(i);
        std::string val = "telemetry_payload_block_" + std::to_string(i * 17);
        db.put(key, val);
    }
    // Overwrite and delete a subset to demonstrate SSTable tombstone compaction
    db.put("node_42", "UPDATED_CRITICAL_STATE_V2");
    db.remove("node_99");
    db.flush_memtable();
    auto t1 = std::chrono::high_resolution_clock::now();

    double write_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();

    // Benchmark point reads (200 existing keys + 200 non-existent keys filtered by Bloom filters)
    auto r0 = std::chrono::high_resolution_clock::now();
    std::size_t hits = 0;
    for (int i = 0; i < 200; ++i) {
        if (db.get("node_" + std::to_string(i)).has_value()) ++hits;
    }
    for (int i = 1000; i < 1200; ++i) {
        if (db.get("missing_" + std::to_string(i)).has_value()) ++hits;
    }
    auto r1 = std::chrono::high_resolution_clock::now();
    double read_ms = std::chrono::duration<double, std::milli>(r1 - r0).count();

    const auto& st = db.stats();
    std::cout << std::fixed << std::setprecision(2);
    std::cout << "  [1] Write & Leveled Compaction Telemetry\n";
    std::cout << "      Operations     : 402 WAL-synced writes + deletes in " << write_ms << " ms\n";
    std::cout << "      Compactions    : " << st.compactions_run << " leveled merge passes\n";
    std::cout << "      Active Tables  : " << st.sstable_count << " SSTable(s) on disk\n\n";

    std::cout << "  [2] Bloom Filter & Point Lookup Telemetry\n";
    std::cout << "      400 Lookups    : " << hits << " hits in " << read_ms << " ms\n";
    std::cout << "      Bloom Skips    : " << st.bloom_rejections << " negative disk reads prevented\n";
    std::cout << "      node_42        : " << db.get("node_42").value_or("NOT_FOUND") << "\n";
    std::cout << "      node_99        : " << db.get("node_99").value_or("DELETED (TOMBSTONE PURGED)") << "\n\n";

    std::cout << "[AEGIS-DB COMPLETE] Storage directory: db_data/demo/\n";
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        run_benchmark_demo();
        return 0;
    }

    std::string cmd = argv[1];
    if (cmd == "--help" || cmd == "-h") {
        std::cout << "AEGIS-DB — Zero-Dependency C++20 Crash-Safe LSM-Tree Key-Value Storage Engine\n"
                  << "Usage:\n"
                  << "  ./bin/aegis-db                     Run WAL, Bloom filter & compaction benchmark\n"
                  << "  ./bin/aegis-db put <key> <value>   Crash-safe write (CRC32 WAL + MemTable)\n"
                  << "  ./bin/aegis-db get <key>           Point lookup across MemTable & SSTables\n"
                  << "  ./bin/aegis-db del <key>           Write tombstone deletion marker\n"
                  << "  ./bin/aegis-db compact             Flush MemTable & merge SSTables\n"
                  << "  ./bin/aegis-db stats               Print storage engine & recovery telemetry\n";
        return 0;
    }

    EngineConfig cfg{};
    cfg.data_dir = "db_data/cli";
    LsmEngine db(cfg);

    if (cmd == "put" && argc >= 4) {
        if (!db.put(argv[2], argv[3])) {
            std::cerr << "[ERROR] Failed to append record to WAL.\n";
            return 1;
        }
        std::cout << "[OK] PUT " << argv[2] << " = " << argv[3] << "\n";
        return 0;
    }

    if (cmd == "get" && argc >= 3) {
        auto val = db.get(argv[2]);
        if (!val.has_value()) {
            std::cout << "[NOT_FOUND] " << argv[2] << "\n";
            return 1;
        }
        std::cout << *val << "\n";
        return 0;
    }

    if (cmd == "del" && argc >= 3) {
        if (!db.remove(argv[2])) {
            std::cerr << "[ERROR] Failed to write tombstone.\n";
            return 1;
        }
        std::cout << "[DELETED] " << argv[2] << "\n";
        return 0;
    }

    if (cmd == "compact") {
        db.flush_memtable();
        db.compact();
        std::cout << "[COMPACTED] Active SSTables: " << db.stats().sstable_count << "\n";
        return 0;
    }

    if (cmd == "stats") {
        const auto& s = db.stats();
        std::cout << "MemTable Entries : " << s.memtable_entries << " (" << s.memtable_bytes << " bytes)\n"
                  << "Active SSTables  : " << s.sstable_count << "\n"
                  << "Bloom Rejections : " << s.bloom_rejections << "\n"
                  << "Compactions Run  : " << s.compactions_run << "\n"
                  << "WAL Recovered    : " << s.recovered_wal_records << " records\n"
                  << "Corrupt Truncated: " << s.truncated_corrupt_bytes << " bytes\n";
        return 0;
    }

    std::cerr << "[ERROR] Unknown command. Run ./bin/aegis-db --help\n";
    return 1;
}

