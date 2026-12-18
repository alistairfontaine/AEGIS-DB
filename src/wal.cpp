#include "wal.hpp"
#include <array>
#include <filesystem>

namespace aegis {

namespace {

constexpr std::array<uint32_t, 256> generate_crc32_table() noexcept {
    std::array<uint32_t, 256> table{};
    for (uint32_t i = 0; i < 256; ++i) {
        uint32_t crc = i;
        for (int j = 0; j < 8; ++j) {
            crc = (crc & 1u) ? ((crc >> 1) ^ 0xEDB88320u) : (crc >> 1);
        }
        table[i] = crc;
    }
    return table;
}

constexpr auto CRC32_TABLE = generate_crc32_table();

void append_u32_le(std::vector<uint8_t>& buf, uint32_t v) {
    buf.push_back(static_cast<uint8_t>(v & 0xFFu));
    buf.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
    buf.push_back(static_cast<uint8_t>((v >> 16) & 0xFFu));
    buf.push_back(static_cast<uint8_t>((v >> 24) & 0xFFu));
}

void append_u64_le(std::vector<uint8_t>& buf, uint64_t v) {
    for (int i = 0; i < 8; ++i) {
        buf.push_back(static_cast<uint8_t>((v >> (i * 8)) & 0xFFu));
    }
}

uint32_t read_u32_le(const uint8_t* p) noexcept {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

uint64_t read_u64_le(const uint8_t* p) noexcept {
    uint64_t v = 0;
    for (int i = 0; i < 8; ++i) {
        v |= (static_cast<uint64_t>(p[i]) << (i * 8));
    }
    return v;
}

} // namespace

uint32_t Crc32::compute(std::span<const uint8_t> data) noexcept {
    uint32_t crc = 0xFFFFFFFFu;
    for (uint8_t b : data) {
        crc = CRC32_TABLE[(crc ^ b) & 0xFFu] ^ (crc >> 8);
    }
    return crc ^ 0xFFFFFFFFu;
}

uint32_t Crc32::compute(std::string_view text) noexcept {
    return compute(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(text.data()), text.size()));
}

WriteAheadLog::WriteAheadLog(std::string filepath)
    : filepath_(std::move(filepath)) {
    open_append();
}

WriteAheadLog::~WriteAheadLog() {
    if (out_.is_open()) {
        out_.flush();
        out_.close();
    }
}

bool WriteAheadLog::open_append() {
    if (out_.is_open()) out_.close();
    out_.open(filepath_, std::ios::binary | std::ios::app);
    return out_.is_open();
}

bool WriteAheadLog::append(const WalRecord& rec) {
    if (!out_.is_open() && !open_append()) return false;

    // Frame layout:
    // [4B CRC32] [8B seq_num] [1B type] [4B key_len] [4B val_len] [key_bytes] [val_bytes]
    std::vector<uint8_t> payload;
    payload.reserve(17 + rec.key.size() + rec.value.size());

    append_u64_le(payload, rec.seq_num);
    payload.push_back(static_cast<uint8_t>(rec.type));
    append_u32_le(payload, static_cast<uint32_t>(rec.key.size()));
    append_u32_le(payload, static_cast<uint8_t>(rec.type) == static_cast<uint8_t>(RecordType::TOMBSTONE)
                               ? 0u
                               : static_cast<uint32_t>(rec.value.size()));

    payload.insert(payload.end(), rec.key.begin(), rec.key.end());
    if (rec.type == RecordType::PUT) {
        payload.insert(payload.end(), rec.value.begin(), rec.value.end());
    }

    uint32_t crc = Crc32::compute(payload);
    uint8_t crc_bytes[4] = {
        static_cast<uint8_t>(crc & 0xFFu),
        static_cast<uint8_t>((crc >> 8) & 0xFFu),
        static_cast<uint8_t>((crc >> 16) & 0xFFu),
        static_cast<uint8_t>((crc >> 24) & 0xFFu)
    };

    out_.write(reinterpret_cast<const char*>(crc_bytes), 4);
    out_.write(reinterpret_cast<const char*>(payload.data()), static_cast<std::streamsize>(payload.size()));
    out_.flush();
    return out_.good();
}

std::size_t WriteAheadLog::recover(std::vector<WalRecord>& out_records, std::size_t& truncated_bytes) {
    out_records.clear();
    truncated_bytes = 0;

    if (out_.is_open()) {
        out_.flush();
        out_.close();
    }

    std::error_code ec;
    if (!std::filesystem::exists(filepath_, ec)) {
        open_append();
        return 0;
    }

    std::size_t file_size = static_cast<std::size_t>(std::filesystem::file_size(filepath_, ec));
    if (ec || file_size == 0) {
        open_append();
        return 0;
    }

    std::ifstream in(filepath_, std::ios::binary);
    if (!in) {
        open_append();
        return 0;
    }

    std::vector<uint8_t> raw(file_size);
    in.read(reinterpret_cast<char*>(raw.data()), static_cast<std::streamsize>(file_size));
    in.close();

    std::size_t valid_offset = 0;
    while (valid_offset + 21 <= raw.size()) {
        uint32_t stored_crc = read_u32_le(raw.data() + valid_offset);
        uint64_t seq = read_u64_le(raw.data() + valid_offset + 4);
        uint8_t type_byte = raw[valid_offset + 12];
        uint32_t key_len = read_u32_le(raw.data() + valid_offset + 13);
        uint32_t val_len = read_u32_le(raw.data() + valid_offset + 17);

        if (type_byte != static_cast<uint8_t>(RecordType::PUT) &&
            type_byte != static_cast<uint8_t>(RecordType::TOMBSTONE)) {
            break;
        }

        std::size_t frame_size = 21ULL + key_len + val_len;
        if (valid_offset + frame_size > raw.size()) {
            break; // Torn / partial write at crash boundary
        }

        uint32_t computed_crc = Crc32::compute(
            std::span<const uint8_t>(raw.data() + valid_offset + 4, frame_size - 4));
        if (stored_crc != computed_crc) {
            break; // Corrupted payload detected via CRC32 mismatch
        }

        WalRecord rec{};
        rec.seq_num = seq;
        rec.type = static_cast<RecordType>(type_byte);
        rec.key.assign(reinterpret_cast<const char*>(raw.data() + valid_offset + 21), key_len);
        if (rec.type == RecordType::PUT && val_len > 0) {
            rec.value.assign(reinterpret_cast<const char*>(raw.data() + valid_offset + 21 + key_len), val_len);
        }

        out_records.push_back(std::move(rec));
        valid_offset += frame_size;
    }

    if (valid_offset < raw.size()) {
        truncated_bytes = raw.size() - valid_offset;
        std::filesystem::resize_file(filepath_, valid_offset, ec);
    }

    open_append();
    return out_records.size();
}

bool WriteAheadLog::reset() {
    if (out_.is_open()) {
        out_.close();
    }
    out_.open(filepath_, std::ios::binary | std::ios::trunc);
    return out_.is_open();
}

} // namespace aegis

