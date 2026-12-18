#include "sstable.hpp"
#include <fstream>
#include <algorithm>
#include <cmath>

namespace aegis {

namespace {

constexpr uint32_t SST_MAGIC = 0x41454753u; // "AEGS"

void write_u8(std::ofstream& out, uint8_t v) {
    out.write(reinterpret_cast<const char*>(&v), 1);
}

void write_u32(std::ofstream& out, uint32_t v) {
    uint8_t b[4] = {
        static_cast<uint8_t>(v & 0xFFu),
        static_cast<uint8_t>((v >> 8) & 0xFFu),
        static_cast<uint8_t>((v >> 16) & 0xFFu),
        static_cast<uint8_t>((v >> 24) & 0xFFu)
    };
    out.write(reinterpret_cast<const char*>(b), 4);
}

void write_u64(std::ofstream& out, uint64_t v) {
    uint8_t b[8];
    for (int i = 0; i < 8; ++i) b[i] = static_cast<uint8_t>((v >> (i * 8)) & 0xFFu);
    out.write(reinterpret_cast<const char*>(b), 8);
}

bool read_u8(std::ifstream& in, uint8_t& v) {
    return static_cast<bool>(in.read(reinterpret_cast<char*>(&v), 1));
}

bool read_u32(std::ifstream& in, uint32_t& v) {
    uint8_t b[4];
    if (!in.read(reinterpret_cast<char*>(b), 4)) return false;
    v = static_cast<uint32_t>(b[0]) |
        (static_cast<uint32_t>(b[1]) << 8) |
        (static_cast<uint32_t>(b[2]) << 16) |
        (static_cast<uint32_t>(b[3]) << 24);
    return true;
}

bool read_u64(std::ifstream& in, uint64_t& v) {
    uint8_t b[8];
    if (!in.read(reinterpret_cast<char*>(b), 8)) return false;
    v = 0;
    for (int i = 0; i < 8; ++i) v |= (static_cast<uint64_t>(b[i]) << (i * 8));
    return true;
}

} // namespace

BloomFilter::BloomFilter(std::size_t expected_keys, uint8_t num_hashes)
    : num_hashes_(std::max<uint8_t>(1, num_hashes)) {
    std::size_t n = std::max<std::size_t>(16, expected_keys);
    // ~10 bits per key for <1% false positive rate
    std::size_t bit_count = n * 10;
    std::size_t byte_count = (bit_count + 7) / 8;
    bits_.assign(byte_count, 0);
}

BloomFilter BloomFilter::from_bytes(std::vector<uint8_t> raw_bits, uint8_t num_hashes) {
    BloomFilter bf(16, num_hashes);
    if (!raw_bits.empty()) {
        bf.bits_ = std::move(raw_bits);
    }
    return bf;
}

void BloomFilter::hash_pair_64(std::string_view key, uint64_t& h1, uint64_t& h2) noexcept {
    // FNV-1a 64-bit + Murmur-style avalanche mixer
    uint64_t hash1 = 14695981039346656037ULL;
    uint64_t hash2 = 0x9e3779b97f4a7c15ULL;
    for (unsigned char c : key) {
        hash1 ^= c;
        hash1 *= 1099511628211ULL;
        hash2 = (hash2 ^ c) * 0xbf58476d1ce4e5b9ULL;
        hash2 ^= (hash2 >> 31);
    }
    h1 = hash1;
    h2 = hash2 | 1ULL; // Ensure odd stride
}

void BloomFilter::insert(std::string_view key) noexcept {
    if (bits_.empty()) return;
    const uint64_t total_bits = bits_.size() * 8ULL;
    uint64_t h1 = 0, h2 = 0;
    hash_pair_64(key, h1, h2);
    for (uint8_t i = 0; i < num_hashes_; ++i) {
        uint64_t bit_pos = (h1 + static_cast<uint64_t>(i) * h2) % total_bits;
        bits_[bit_pos / 8] |= static_cast<uint8_t>(1u << (bit_pos % 8));
    }
}

bool BloomFilter::may_contain(std::string_view key) const noexcept {
    if (bits_.empty()) return true;
    const uint64_t total_bits = bits_.size() * 8ULL;
    uint64_t h1 = 0, h2 = 0;
    hash_pair_64(key, h1, h2);
    for (uint8_t i = 0; i < num_hashes_; ++i) {
        uint64_t bit_pos = (h1 + static_cast<uint64_t>(i) * h2) % total_bits;
        if ((bits_[bit_pos / 8] & static_cast<uint8_t>(1u << (bit_pos % 8))) == 0) {
            return false;
        }
    }
    return true;
}

bool SstableIO::write_table(const std::string& filepath,
                            uint64_t table_id,
                            uint32_t level,
                            const std::vector<SstableEntry>& sorted_entries,
                            SstableMeta& out_meta) {
    if (sorted_entries.empty()) return false;

    std::ofstream out(filepath, std::ios::binary | std::ios::trunc);
    if (!out) return false;

    BloomFilter bloom(sorted_entries.size(), 7);
    for (const auto& e : sorted_entries) {
        bloom.insert(e.key);
    }

    // Header: [4B Magic] [8B table_id] [4B level] [4B count]
    write_u32(out, SST_MAGIC);
    write_u64(out, table_id);
    write_u32(out, level);
    write_u32(out, static_cast<uint32_t>(sorted_entries.size()));

    // Data block: sorted entries
    for (const auto& e : sorted_entries) {
        write_u64(out, e.seq_num);
        write_u8(out, static_cast<uint8_t>(e.type));
        write_u32(out, static_cast<uint32_t>(e.key.size()));
        write_u32(out, e.type == RecordType::TOMBSTONE ? 0u : static_cast<uint32_t>(e.value.size()));
        out.write(e.key.data(), static_cast<std::streamsize>(e.key.size()));
        if (e.type == RecordType::PUT && !e.value.empty()) {
            out.write(e.value.data(), static_cast<std::streamsize>(e.value.size()));
        }
    }

    // Bloom filter block + Footer
    uint64_t bloom_offset = static_cast<uint64_t>(out.tellp());
    const auto& bbytes = bloom.bytes();
    write_u8(out, bloom.num_hashes());
    write_u32(out, static_cast<uint32_t>(bbytes.size()));
    out.write(reinterpret_cast<const char*>(bbytes.data()), static_cast<std::streamsize>(bbytes.size()));

    write_u64(out, bloom_offset);
    write_u32(out, SST_MAGIC);

    if (!out.good()) return false;

    out_meta.id = table_id;
    out_meta.level = level;
    out_meta.filepath = filepath;
    out_meta.min_key = sorted_entries.front().key;
    out_meta.max_key = sorted_entries.back().key;
    out_meta.entry_count = sorted_entries.size();
    out_meta.bloom = std::move(bloom);
    return true;
}

bool SstableIO::read_all(const std::string& filepath, std::vector<SstableEntry>& out_entries) {
    out_entries.clear();
    std::ifstream in(filepath, std::ios::binary);
    if (!in) return false;

    uint32_t magic = 0;
    uint64_t table_id = 0;
    uint32_t level = 0;
    uint32_t count = 0;

    if (!read_u32(in, magic) || magic != SST_MAGIC) return false;
    if (!read_u64(in, table_id)) return false;
    if (!read_u32(in, level)) return false;
    if (!read_u32(in, count)) return false;

    out_entries.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        SstableEntry e{};
        uint8_t t = 0;
        uint32_t klen = 0, vlen = 0;
        if (!read_u64(in, e.seq_num)) return false;
        if (!read_u8(in, t)) return false;
        e.type = static_cast<RecordType>(t);
        if (!read_u32(in, klen) || !read_u32(in, vlen)) return false;
        e.key.resize(klen);
        if (klen > 0 && !in.read(e.key.data(), static_cast<std::streamsize>(klen))) return false;
        if (e.type == RecordType::PUT && vlen > 0) {
            e.value.resize(vlen);
            if (!in.read(e.value.data(), static_cast<std::streamsize>(vlen))) return false;
        }
        out_entries.push_back(std::move(e));
    }
    return true;
}

bool SstableIO::load_metadata(const std::string& filepath, SstableMeta& out_meta) {
    std::vector<SstableEntry> entries;
    if (!read_all(filepath, entries) || entries.empty()) return false;

    std::ifstream in(filepath, std::ios::binary);
    if (!in) return false;

    uint32_t magic = 0;
    uint64_t table_id = 0;
    uint32_t level = 0;
    read_u32(in, magic);
    read_u64(in, table_id);
    read_u32(in, level);

    // Read footer (last 12 bytes: 8B bloom_offset + 4B magic)
    in.seekg(-12, std::ios::end);
    uint64_t bloom_offset = 0;
    uint32_t footer_magic = 0;
    if (!read_u64(in, bloom_offset) || !read_u32(in, footer_magic) || footer_magic != SST_MAGIC) {
        return false;
    }

    in.seekg(static_cast<std::streamoff>(bloom_offset), std::ios::beg);
    uint8_t num_hashes = 7;
    uint32_t bsize = 0;
    if (!read_u8(in, num_hashes) || !read_u32(in, bsize)) return false;
    std::vector<uint8_t> bbytes(bsize);
    if (bsize > 0 && !in.read(reinterpret_cast<char*>(bbytes.data()), static_cast<std::streamsize>(bsize))) {
        return false;
    }

    out_meta.id = table_id;
    out_meta.level = level;
    out_meta.filepath = filepath;
    out_meta.min_key = entries.front().key;
    out_meta.max_key = entries.back().key;
    out_meta.entry_count = entries.size();
    out_meta.bloom = BloomFilter::from_bytes(std::move(bbytes), num_hashes);
    return true;
}

std::optional<SstableEntry> SstableIO::get(const SstableMeta& meta, std::string_view key) {
    // 1. Key-range fence check
    if (key < meta.min_key || key > meta.max_key) {
        return std::nullopt;
    }

    // 2. Probabilistic Bloom filter check (eliminates ~99% of negative disk scans)
    if (!meta.bloom.may_contain(key)) {
        return std::nullopt;
    }

    // 3. Sorted table binary search
    std::vector<SstableEntry> entries;
    if (!read_all(meta.filepath, entries)) {
        return std::nullopt;
    }

    auto it = std::lower_bound(entries.begin(), entries.end(), key,
                               [](const SstableEntry& e, std::string_view k) {
                                   return e.key < k;
                               });

    if (it != entries.end() && it->key == key) {
        return *it;
    }
    return std::nullopt;
}

} // namespace aegis

