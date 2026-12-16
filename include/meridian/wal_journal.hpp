#pragma once

#include "meridian/common.hpp"
#include "meridian/storage_engine.hpp"
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace meridian {

static constexpr uint32_t kWalRecordMagic = 0x57414C31; // "WAL1"
static constexpr int32_t kMaxWalBodyLength = 256 * 1024;

enum class WalOp : uint8_t {
    PutBlob = 1,
    EraseKey = 2,
    MetricSample = 3,
    StreamAppend = 4,
    Checkpoint = 5
};

struct WalRecordHeader {
    uint32_t magic = kWalRecordMagic;
    WalOp op = WalOp::PutBlob;
    uint8_t flags = 0;
    uint16_t key_len = 0;
    int32_t body_len = 0;
    uint64_t lsn = 0;
    uint32_t crc32 = 0;
};

struct WalEntry {
    WalRecordHeader header;
    std::string key;
    std::vector<uint8_t> body;
};

class WalJournal {
public:
    explicit WalJournal(size_t max_record_bytes = static_cast<size_t>(kMaxWalBodyLength));

    Status append_put(std::string_view key, const uint8_t* data, size_t len);
    Status append_erase(std::string_view key);
    Status append_metric(std::string_view key, double value, std::string_view unit);
    Status append_checkpoint();

    std::vector<uint8_t> export_bytes() const { return buffer_; }
    void clear() noexcept;

    Status replay_into(const uint8_t* raw, size_t len, StorageEngine& engine, size_t& applied_count);

    uint64_t last_lsn() const noexcept { return next_lsn_ - 1; }
    size_t byte_size() const noexcept { return buffer_.size(); }

private:
    Status validate_header(const WalRecordHeader& hdr, size_t remaining_bytes) const noexcept;
    Status decode_entry_at(const uint8_t* base, size_t total_len, size_t& offset, WalEntry& out) const;
    Status write_raw_entry(WalOp op, std::string_view key, const uint8_t* body, size_t body_len);

    size_t max_record_bytes_;
    uint64_t next_lsn_ = 1;
    std::vector<uint8_t> buffer_;
};

} // namespace meridian
