#include "lsm_engine.hpp"
#include <filesystem>
#include <algorithm>
#include <sstream>
#include <iomanip>

namespace aegis {

LsmEngine::LsmEngine(EngineConfig cfg)
    : cfg_(std::move(cfg)),
      wal_(cfg_.data_dir + "/active.wal") {
    std::error_code ec;
    std::filesystem::create_directories(cfg_.data_dir, ec);

    // 1. Load existing immutable SSTables from disk
    load_existing_tables();

    // 2. Replay WAL to recover un-flushed writes and truncate any half-written crash tail
    std::vector<WalRecord> recovered;
    std::size_t truncated = 0;
    wal_.recover(recovered, truncated);
    stats_.recovered_wal_records = recovered.size();
    stats_.truncated_corrupt_bytes = truncated;

    for (const auto& rec : recovered) {
        SstableEntry entry{rec.seq_num, rec.type, rec.key, rec.value};
        auto it = memtable_.find(rec.key);
        if (it != memtable_.end()) {
            stats_.memtable_bytes -= (it->second.key.size() + it->second.value.size());
        }
        memtable_[rec.key] = std::move(entry);
        stats_.memtable_bytes += (rec.key.size() + rec.value.size());
        stats_.next_seq_num = std::max(stats_.next_seq_num, rec.seq_num + 1);
    }
    stats_.memtable_entries = memtable_.size();
    stats_.sstable_count = tables_.size();
}

std::string LsmEngine::table_path(uint64_t id, uint32_t level) const {
    std::ostringstream oss;
    oss << cfg_.data_dir << "/L" << level << "_"
        << std::setw(6) << std::setfill('0') << id << ".sst";
    return oss.str();
}

void LsmEngine::load_existing_tables() {
    tables_.clear();
    std::error_code ec;
    if (!std::filesystem::exists(cfg_.data_dir, ec)) return;

    for (const auto& entry : std::filesystem::directory_iterator(cfg_.data_dir, ec)) {
        if (!entry.is_regular_file()) continue;
        if (entry.path().extension() == ".sst") {
            SstableMeta meta{};
            if (SstableIO::load_metadata(entry.path().string(), meta)) {
                next_table_id_ = std::max(next_table_id_, meta.id + 1);
                tables_.push_back(std::move(meta));
            }
        }
    }

    // Sort newest tables first within each level (Level 0 first, then highest table ID first)
    std::sort(tables_.begin(), tables_.end(), [](const SstableMeta& a, const SstableMeta& b) {
        if (a.level != b.level) return a.level < b.level;
        return a.id > b.id;
    });
}

bool LsmEngine::put(std::string_view key, std::string_view value) {
    uint64_t seq = stats_.next_seq_num++;
    WalRecord rec{seq, RecordType::PUT, std::string(key), std::string(value)};
    if (!wal_.append(rec)) return false;

    auto it = memtable_.find(rec.key);
    if (it != memtable_.end()) {
        stats_.memtable_bytes -= (it->second.key.size() + it->second.value.size());
    }
    stats_.memtable_bytes += (rec.key.size() + rec.value.size());
    memtable_[rec.key] = SstableEntry{seq, RecordType::PUT, rec.key, rec.value};
    stats_.memtable_entries = memtable_.size();

    if (stats_.memtable_bytes >= cfg_.memtable_flush_bytes) {
        return flush_memtable();
    }
    return true;
}

bool LsmEngine::remove(std::string_view key) {
    uint64_t seq = stats_.next_seq_num++;
    WalRecord rec{seq, RecordType::TOMBSTONE, std::string(key), ""};
    if (!wal_.append(rec)) return false;

    auto it = memtable_.find(rec.key);
    if (it != memtable_.end()) {
        stats_.memtable_bytes -= (it->second.key.size() + it->second.value.size());
    }
    stats_.memtable_bytes += rec.key.size();
    memtable_[rec.key] = SstableEntry{seq, RecordType::TOMBSTONE, rec.key, ""};
    stats_.memtable_entries = memtable_.size();

    if (stats_.memtable_bytes >= cfg_.memtable_flush_bytes) {
        return flush_memtable();
    }
    return true;
}

std::optional<std::string> LsmEngine::get(std::string_view key) {
    // 1. Search active sorted MemTable first
    auto it = memtable_.find(std::string(key));
    if (it != memtable_.end()) {
        if (it->second.type == RecordType::TOMBSTONE) {
            return std::nullopt;
        }
        return it->second.value;
    }

    // 2. Search immutable SSTables from newest to oldest
    for (const auto& meta : tables_) {
        if (key < meta.min_key || key > meta.max_key) {
            ++stats_.bloom_rejections;
            continue;
        }
        if (!meta.bloom.may_contain(key)) {
            ++stats_.bloom_rejections;
            continue;
        }
        ++stats_.disk_reads;
        auto found = SstableIO::get(meta, key);
        if (found.has_value()) {
            if (found->type == RecordType::TOMBSTONE) {
                return std::nullopt;
            }
            return found->value;
        }
    }

    return std::nullopt;
}

bool LsmEngine::flush_memtable() {
    if (memtable_.empty()) return true;

    std::vector<SstableEntry> sorted;
    sorted.reserve(memtable_.size());
    for (auto& [k, entry] : memtable_) {
        sorted.push_back(std::move(entry));
    }

    uint64_t id = next_table_id_++;
    std::string path = table_path(id, 0);
    SstableMeta meta{};
    if (!SstableIO::write_table(path, id, 0, sorted, meta)) {
        return false;
    }

    memtable_.clear();
    stats_.memtable_entries = 0;
    stats_.memtable_bytes = 0;
    wal_.reset();

    tables_.insert(tables_.begin(), std::move(meta));
    stats_.sstable_count = tables_.size();

    std::size_t l0_count = 0;
    for (const auto& t : tables_) {
        if (t.level == 0) ++l0_count;
    }
    if (l0_count >= cfg_.l0_compaction_trigger) {
        return compact();
    }
    return true;
}

bool LsmEngine::compact() {
    if (tables_.size() < 2) return true;

    // Merge all SSTables keeping only the highest sequence number per key
    std::map<std::string, SstableEntry> merged;
    for (const auto& meta : tables_) {
        std::vector<SstableEntry> entries;
        if (!SstableIO::read_all(meta.filepath, entries)) continue;
        for (auto& e : entries) {
            auto it = merged.find(e.key);
            if (it == merged.end() || e.seq_num > it->second.seq_num) {
                merged[e.key] = std::move(e);
            }
        }
    }

    // Purge TOMBSTONE markers during full compaction
    std::vector<SstableEntry> compacted;
    compacted.reserve(merged.size());
    for (auto& [k, e] : merged) {
        if (e.type == RecordType::PUT) {
            compacted.push_back(std::move(e));
        }
    }

    std::vector<std::string> old_paths;
    for (const auto& t : tables_) old_paths.push_back(t.filepath);

    tables_.clear();
    if (!compacted.empty()) {
        uint64_t new_id = next_table_id_++;
        std::string new_path = table_path(new_id, 1);
        SstableMeta new_meta{};
        if (!SstableIO::write_table(new_path, new_id, 1, compacted, new_meta)) {
            return false;
        }
        tables_.push_back(std::move(new_meta));
    }

    std::error_code ec;
    for (const auto& p : old_paths) {
        std::filesystem::remove(p, ec);
    }

    stats_.sstable_count = tables_.size();
    ++stats_.compactions_run;
    return true;
}

} // namespace aegis

