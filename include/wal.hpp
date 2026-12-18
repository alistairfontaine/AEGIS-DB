#ifndef AEGIS_DB_WAL_HPP
#define AEGIS_DB_WAL_HPP

#include <cstdint>
#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <fstream>

namespace aegis {

enum class RecordType : uint8_t {
    PUT       = 1,
    TOMBSTONE = 2
};

struct WalRecord {
    uint64_t seq_num{0};
    RecordType type{RecordType::PUT};
    std::string key{};
    std::string value{};
};

// Pure ISO C++20 IEEE 802.3 CRC32 Checksum Engine (0xEDB88320 polynomial)
class Crc32 {
public:
    static uint32_t compute(std::span<const uint8_t> data) noexcept;
    static uint32_t compute(std::string_view text) noexcept;
};

// Crash-Safe Append-Only Write-Ahead Log with CRC32 framing & tail-corruption truncation
class WriteAheadLog {
public:
    explicit WriteAheadLog(std::string filepath);
    ~WriteAheadLog();

    WriteAheadLog(const WriteAheadLog&) = delete;
    WriteAheadLog& operator=(const WriteAheadLog&) = delete;

    // Appends a single PUT or TOMBSTONE record with CRC32 header and flushes to OS
    bool append(const WalRecord& rec);

    // Replays all valid records from disk and truncates any half-written corrupt tail
    std::size_t recover(std::vector<WalRecord>& out_records, std::size_t& truncated_bytes);

    // Clears and resets the WAL after a MemTable has been safely flushed to an SSTable
    bool reset();

    const std::string& filepath() const noexcept { return filepath_; }

private:
    std::string filepath_;
    std::ofstream out_;

    bool open_append();
};

} // namespace aegis

#endif // AEGIS_DB_WAL_HPP

