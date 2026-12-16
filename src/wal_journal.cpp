#include "meridian/wal_journal.hpp"
#include "meridian/wire_format.hpp"
#include <algorithm>

namespace meridian {

namespace {
static constexpr size_t kWalHeaderWireBytes = 24;
}

WalJournal::WalJournal(size_t max_record_bytes)
    : max_record_bytes_(std::min<size_t>(max_record_bytes, static_cast<size_t>(kMaxWalBodyLength))) {}

Status WalJournal::write_raw_entry(WalOp op, std::string_view key, const uint8_t* body, size_t body_len) {
    if (key.size() > 65535 || body_len > max_record_bytes_) {
        return Status::error(StatusCode::CapacityExceeded, "WAL entry exceeds configured bounds");
    }

    uint64_t lsn = next_lsn_++;
    uint8_t hdr[kWalHeaderWireBytes];
    WireWriter::write_u32_le(hdr + 0, kWalRecordMagic);
    hdr[4] = static_cast<uint8_t>(op);
    hdr[5] = 0;
    WireWriter::write_u16_le(hdr + 6, static_cast<uint16_t>(key.size()));
    WireWriter::write_u32_le(hdr + 8, static_cast<uint32_t>(static_cast<int32_t>(body_len)));
    WireWriter::write_u64_le(hdr + 12, lsn);

    std::vector<uint8_t> crc_buf;
    crc_buf.reserve(20 + key.size() + body_len);
    crc_buf.insert(crc_buf.end(), hdr, hdr + 20);
    crc_buf.insert(crc_buf.end(), key.begin(), key.end());
    if (body && body_len > 0) {
        crc_buf.insert(crc_buf.end(), body, body + body_len);
    }
    uint32_t crc = compute_crc32(crc_buf.data(), crc_buf.size());
    WireWriter::write_u32_le(hdr + 20, crc);

    buffer_.insert(buffer_.end(), hdr, hdr + kWalHeaderWireBytes);
    buffer_.insert(buffer_.end(), key.begin(), key.end());
    if (body && body_len > 0) {
        buffer_.insert(buffer_.end(), body, body + body_len);
    }
    return Status::ok();
}

Status WalJournal::append_put(std::string_view key, const uint8_t* data, size_t len) {
    if (key.empty()) {
        return Status::error(StatusCode::InvalidArgument, "Empty WAL key");
    }
    return write_raw_entry(WalOp::PutBlob, key, data, len);
}

Status WalJournal::append_erase(std::string_view key) {
    if (key.empty()) {
        return Status::error(StatusCode::InvalidArgument, "Empty WAL key");
    }
    return write_raw_entry(WalOp::EraseKey, key, nullptr, 0);
}

Status WalJournal::append_metric(std::string_view key, double value, std::string_view unit) {
    if (key.empty()) {
        return Status::error(StatusCode::InvalidArgument, "Empty WAL key");
    }
    std::vector<uint8_t> body(sizeof(double) + unit.size());
    std::memcpy(body.data(), &value, sizeof(double));
    if (!unit.empty()) {
        std::memcpy(body.data() + sizeof(double), unit.data(), unit.size());
    }
    return write_raw_entry(WalOp::MetricSample, key, body.data(), body.size());
}

Status WalJournal::append_checkpoint() {
    return write_raw_entry(WalOp::Checkpoint, "", nullptr, 0);
}

void WalJournal::clear() noexcept {
    buffer_.clear();
}

Status WalJournal::validate_header(const WalRecordHeader& hdr, size_t remaining_bytes) const noexcept {
    if (hdr.magic != kWalRecordMagic) {
        return Status::error(StatusCode::CorruptFrame, "Invalid WAL magic");
    }
    if (hdr.body_len < 0) {
        return Status::error(StatusCode::CorruptFrame, "Negative WAL body length");
    }
    size_t ubody = static_cast<size_t>(hdr.body_len);
    if (ubody > max_record_bytes_) {
        return Status::error(StatusCode::CapacityExceeded, "WAL body exceeds maximum");
    }
    if (static_cast<size_t>(hdr.key_len) + ubody > remaining_bytes) {
        return Status::error(StatusCode::Incomplete, "Truncated WAL entry");
    }
    return Status::ok();
}

Status WalJournal::decode_entry_at(const uint8_t* base, size_t total_len,
                                   size_t& offset, WalEntry& out) const {
    if (total_len - offset < kWalHeaderWireBytes) {
        return Status::error(StatusCode::Incomplete, "Truncated WAL header");
    }

    const uint8_t* p = base + offset;
    WalRecordHeader hdr;
    hdr.magic = WireReader::read_u32_le(p + 0);
    hdr.op = static_cast<WalOp>(p[4]);
    hdr.flags = p[5];
    hdr.key_len = WireReader::read_u16_le(p + 6);
    hdr.body_len = static_cast<int32_t>(WireReader::read_u32_le(p + 8));
    hdr.lsn = WireReader::read_u64_le(p + 12);
    hdr.crc32 = WireReader::read_u32_le(p + 20);

    size_t rem_after_hdr = total_len - offset - kWalHeaderWireBytes;
    Status st = validate_header(hdr, rem_after_hdr);
    if (!st) return st;

    size_t body_bytes = static_cast<size_t>(hdr.body_len);
    const uint8_t* key_ptr = p + kWalHeaderWireBytes;
    const uint8_t* body_ptr = key_ptr + hdr.key_len;

    std::vector<uint8_t> check_buf;
    check_buf.reserve(20 + hdr.key_len + body_bytes);
    check_buf.insert(check_buf.end(), p, p + 20);
    check_buf.insert(check_buf.end(), key_ptr, key_ptr + hdr.key_len);
    check_buf.insert(check_buf.end(), body_ptr, body_ptr + body_bytes);

    if (compute_crc32(check_buf.data(), check_buf.size()) != hdr.crc32) {
        return Status::error(StatusCode::ChecksumMismatch, "WAL CRC mismatch");
    }

    out.header = hdr;
    out.key.assign(reinterpret_cast<const char*>(key_ptr), hdr.key_len);
    out.body.resize(body_bytes);
    if (body_bytes > 0) {
        std::memcpy(out.body.data(), body_ptr, body_bytes);
    }

    offset += kWalHeaderWireBytes + hdr.key_len + body_bytes;
    return Status::ok();
}

Status WalJournal::replay_into(const uint8_t* raw, size_t len,
                               StorageEngine& engine, size_t& applied_count) {
    applied_count = 0;
    if (!raw || len == 0) return Status::ok();

    size_t offset = 0;
    while (offset < len) {
        WalEntry entry;
        Status st = decode_entry_at(raw, len, offset, entry);
        if (!st) return st;

        switch (entry.header.op) {
            case WalOp::PutBlob:
                st = engine.put_blob(entry.key, entry.body.data(), entry.body.size());
                break;
            case WalOp::EraseKey:
                engine.erase(entry.key);
                st = Status::ok();
                break;
            case WalOp::MetricSample: {
                if (entry.body.size() < sizeof(double)) {
                    return Status::error(StatusCode::CorruptFrame, "Short WAL metric body");
                }
                double val = 0.0;
                std::memcpy(&val, entry.body.data(), sizeof(double));
                std::string_view unit_sv(
                    reinterpret_cast<const char*>(entry.body.data() + sizeof(double)),
                    entry.body.size() - sizeof(double));
                st = engine.update_metric(entry.key, val, unit_sv);
                break;
            }
            case WalOp::StreamAppend:
                st = engine.append_stream(entry.key, entry.body.data(), entry.body.size());
                break;
            case WalOp::Checkpoint:
                st = Status::ok();
                break;
            default:
                return Status::error(StatusCode::CorruptFrame, "Unknown WAL op");
        }
        if (!st) return st;
        ++applied_count;
        if (entry.header.lsn >= next_lsn_) {
            next_lsn_ = entry.header.lsn + 1;
        }
    }
    return Status::ok();
}

} // namespace meridian
