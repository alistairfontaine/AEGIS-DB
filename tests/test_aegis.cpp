#include "wal.hpp"
#include "sstable.hpp"
#include "lsm_engine.hpp"
#include <iostream>
#include <fstream>
#include <filesystem>
#include <cassert>
#include <string>

using namespace aegis;

int main() {
    std::cout << "Running AEGIS-DB Crash-Recovery, Bloom Filter & LSM Compaction Test Suite...\n";

    // Test 1: IEEE 802.3 CRC32 Standard Vector ("123456789" -> 0xCBF43926)
    {
        assert(Crc32::compute("123456789") == 0xCBF43926u);
        std::cout << "  [PASS] IEEE 802.3 CRC32 standard test vector\n";
    }

    // Test 2: Probabilistic Bloom Filter Zero False-Negatives & Low False-Positives
    {
        BloomFilter bf(500, 7);
        for (int i = 0; i < 500; ++i) {
            bf.insert("key_" + std::to_string(i));
        }
        for (int i = 0; i < 500; ++i) {
            assert(bf.may_contain("key_" + std::to_string(i)));
        }
        int false_positives = 0;
        for (int i = 500; i < 1500; ++i) {
            if (bf.may_contain("key_" + std::to_string(i))) ++false_positives;
        }
        assert(false_positives < 25); // < 2.5% false-positive rate
        std::cout << "  [PASS] Bloom filter zero false-negatives & " << false_positives << "/1000 false positives\n";
    }

    // Test 3: Simulated Power-Loss Crash Recovery & Torn-Write Tail Truncation
    {
        std::error_code ec;
        std::filesystem::remove_all("db_data/test_crash", ec);

        EngineConfig cfg{};
        cfg.data_dir = "db_data/test_crash";
        cfg.memtable_flush_bytes = 1024 * 1024; // Keep records in WAL + MemTable

        {
            LsmEngine db(cfg);
            assert(db.put("alpha", "100"));
            assert(db.put("beta", "200"));
            assert(db.put("gamma", "300"));
        }

        // Simulate power failure mid-write by appending 14 garbage/truncated bytes to active.wal
        {
            std::ofstream corrupt(cfg.data_dir + "/active.wal", std::ios::binary | std::ios::app);
            const char junk[14] = {'B', 'A', 'D', '_', 'T', 'A', 'I', 'L', 0x01, 0x05, 0x00, 0x00, 0x7F, 0x11};
            corrupt.write(junk, sizeof(junk));
        }

        // Reboot engine -> must recover all 3 intact records and truncate the 14 corrupt tail bytes
        LsmEngine recovered_db(cfg);
        assert(recovered_db.stats().recovered_wal_records == 3);
        assert(recovered_db.stats().truncated_corrupt_bytes == 14);
        assert(recovered_db.get("alpha").value_or("") == "100");
        assert(recovered_db.get("beta").value_or("") == "200");
        assert(recovered_db.get("gamma").value_or("") == "300");
        std::cout << "  [PASS] Crash-fault WAL replay & torn-write tail truncation (14B purged)\n";
    }

    // Test 4: Multi-SSTable Flush, Tombstone Deletion & Leveled Compaction
    {
        std::error_code ec;
        std::filesystem::remove_all("db_data/test_compact", ec);

        EngineConfig cfg{};
        cfg.data_dir = "db_data/test_compact";
        cfg.memtable_flush_bytes = 512;
        cfg.l0_compaction_trigger = 3;

        LsmEngine db(cfg);
        for (int i = 0; i < 60; ++i) {
            assert(db.put("item_" + std::to_string(i), "value_payload_" + std::to_string(i)));
        }
        assert(db.remove("item_10"));
        assert(db.put("item_20", "overwritten_v2"));
        assert(db.flush_memtable());
        assert(db.compact());

        assert(!db.get("item_10").has_value());
        assert(db.get("item_20").value_or("") == "overwritten_v2");
        assert(db.get("item_55").value_or("") == "value_payload_55");
        assert(db.stats().sstable_count == 1);
        std::cout << "  [PASS] Multi-SSTable flush, tombstone purge & leveled compaction\n";
    }

    std::cout << "[ALL AEGIS-DB TESTS PASSED]\n";
    return 0;
}

