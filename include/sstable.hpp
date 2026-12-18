#ifndef AEGIS_DB_SSTABLE_HPP
#define AEGIS_DB_SSTABLE_HPP

#include "wal.hpp"
#include <cstdint>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>
#include <optional>

namespace aegis {

// Compact probabilistic bit-array Bloom Filter using Kirsch-Mitzenmacher double hashing
class BloomFilter {
public:
    explicit BloomFilter(std::size_t expected_keys = 256, uint8_t num_hashes = 7);

    void insert(std::string_view key) noexcept;
    bool may_contain(std::string_view key) const noexcept;

    uint8_t num_hashes() const noexcept { return num_hashes_; }
    const std::vector<uint8_t>& bytes() const noexcept { return bits_; }

    static BloomFilter from_bytes(std::vector<uint8_t> raw_bits, uint8_t num_hashes);

private:
    std::vector<uint8_t> bits_;
    uint8_t num_hashes_;

    static void hash_pair_64(std::string_view key, uint64_t& h1, uint64_t& h2) noexcept;
};

struct SstableEntry {
    uint64_t seq_num{0};
    RecordType type{RecordType::PUT};
    std::string key{};
    std::string value{};
};

struct SstableMeta {
    uint64_t id{0};
    uint32_t level{0};
    std::string filepath{};
    std::string min_key{};
    std::string max_key{};
    std::size_t entry_count{0};
    BloomFilter bloom{};
};

// Immutable Sorted String Table (SSTable) writer, Bloom-filtered point reader & full scanner
class SstableIO {
public:
    // Writes sorted entries to an immutable binary SSTable file with embedded Bloom filter & footer
    static bool write_table(const std::string& filepath,
                            uint64_t table_id,
                            uint32_t level,
                            const std::vector<SstableEntry>& sorted_entries,
                            SstableMeta& out_meta);

    // Loads table metadata and Bloom filter from an existing SSTable on disk
    static bool load_metadata(const std::string& filepath, SstableMeta& out_meta);

    // Point lookup using Bloom filter fast-rejection + binary search over sorted entries
    static std::optional<SstableEntry> get(const SstableMeta& meta, std::string_view key);

    // Reads all sorted entries from an SSTable (used during leveled compaction)
    static bool read_all(const std::string& filepath, std::vector<SstableEntry>& out_entries);
};

} // namespace aegis

#endif // AEGIS_DB_SSTABLE_HPP

