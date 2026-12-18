#ifndef AEGIS_DB_LSM_ENGINE_HPP
#define AEGIS_DB_LSM_ENGINE_HPP

#include "wal.hpp"
#include "sstable.hpp"
#include <map>
#include <string>
#include <string_view>
#include <vector>
#include <optional>
#include <cstdint>
#include <cstddef>

namespace aegis {

struct EngineConfig {
    std::string data_dir{"db_data"};
    std::size_t memtable_flush_bytes{4096}; // Flush MemTable to Level-0 SSTable at 4 KB
    std::size_t l0_compaction_trigger{4};   // Merge Level-0 SSTables into Level-1 when >= 4 tables exist
};

struct EngineStats {
    uint64_t next_seq_num{1};
    std::size_t memtable_entries{0};
    std::size_t memtable_bytes{0};
    std::size_t sstable_count{0};
    std::size_t bloom_rejections{0};
    std::size_t disk_reads{0};
    std::size_t compactions_run{0};
    std::size_t recovered_wal_records{0};
    std::size_t truncated_corrupt_bytes{0};
};

class LsmEngine {
public:
    explicit LsmEngine(EngineConfig cfg = {});

    // Crash-safe PUT: writes CRC32 record to WAL first, then updates sorted MemTable
    bool put(std::string_view key, std::string_view value);

    // Crash-safe DELETE: appends TOMBSTONE record to WAL and MemTable
    bool remove(std::string_view key);

    // Point lookup: MemTable -> Level-0 SSTables (newest first) -> Level-1+ SSTables
    std::optional<std::string> get(std::string_view key);

    // Forces MemTable flush to a new Level-0 SSTable and resets the WAL
    bool flush_memtable();

    // Merges all active SSTables into a single deduplicated Level-1 SSTable (purging tombstones)
    bool compact();

    const EngineStats& stats() const noexcept { return stats_; }
    const std::vector<SstableMeta>& tables() const noexcept { return tables_; }

private:
    EngineConfig cfg_;
    WriteAheadLog wal_;
    std::map<std::string, SstableEntry> memtable_;
    std::vector<SstableMeta> tables_;
    EngineStats stats_{};
    uint64_t next_table_id_{1};

    void load_existing_tables();
    std::string table_path(uint64_t id, uint32_t level) const;
};

} // namespace aegis

#endif // AEGIS_DB_LSM_ENGINE_HPP

