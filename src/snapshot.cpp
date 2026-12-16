#include "meridian/snapshot.hpp"
#include "meridian/wire_format.hpp"
#include <algorithm>

namespace meridian {

namespace {
static constexpr size_t kSnapshotHeaderBytes = 24;
}

SnapshotManager::SnapshotManager(std::string node_id)
    : node_id_(std::move(node_id)) {}

size_t SnapshotManager::measure_serialized_blob(std::string_view key, size_t val_len) const noexcept {
    return 1 + 2 + 4 + key.size() + val_len;
}

Status SnapshotManager::export_snapshot(StorageEngine& engine, std::vector<uint8_t>& image_out) const {
    auto all_keys = engine.list_keys();

    std::vector<uint8_t> payload;
    uint32_t exported_records = 0;

    for (const std::string& key : all_keys) {
        RecordSummary sum;
        if (!engine.summarize_record(key, sum)) {
            continue;
        }

        if (sum.kind == RecordKind::Blob) {
            std::vector<uint8_t> blob;
            if (!engine.get_blob(key, blob)) continue;

            size_t entry_len = measure_serialized_blob(key, blob.size());
            size_t base = payload.size();
            payload.resize(base + entry_len);
            uint8_t* p = payload.data() + base;

            p[0] = static_cast<uint8_t>(RecordKind::Blob);
            WireWriter::write_u16_le(p + 1, static_cast<uint16_t>(key.size()));
            WireWriter::write_u32_le(p + 3, static_cast<uint32_t>(blob.size()));
            std::memcpy(p + 7, key.data(), key.size());
            if (!blob.empty()) {
                std::memcpy(p + 7 + key.size(), blob.data(), blob.size());
            }
            ++exported_records;
        } else if (sum.kind == RecordKind::Metric) {
            MetricPayload mp;
            if (!engine.read_metric(key, mp)) continue;

            size_t entry_len = measure_serialized_blob(key, sizeof(double));
            size_t base = payload.size();
            payload.resize(base + entry_len);
            uint8_t* p = payload.data() + base;

            p[0] = static_cast<uint8_t>(RecordKind::Metric);
            WireWriter::write_u16_le(p + 1, static_cast<uint16_t>(key.size()));
            WireWriter::write_u32_le(p + 3, static_cast<uint32_t>(sizeof(double)));
            std::memcpy(p + 7, key.data(), key.size());
            std::memcpy(p + 7 + key.size(), &mp.last_value, sizeof(double));
            ++exported_records;
        }
    }

    uint32_t crc = compute_crc32(payload.data(), payload.size());
    image_out.resize(kSnapshotHeaderBytes + payload.size());
    uint8_t* hdr = image_out.data();
    WireWriter::write_u32_le(hdr + 0, kSnapshotMagic);
    WireWriter::write_u16_le(hdr + 4, 1);
    WireWriter::write_u16_le(hdr + 6, 64);
    WireWriter::write_u32_le(hdr + 8, exported_records);
    WireWriter::write_u64_le(hdr + 12, engine.current_sequence());
    WireWriter::write_u32_le(hdr + 20, crc);

    if (!payload.empty()) {
        std::memcpy(image_out.data() + kSnapshotHeaderBytes, payload.data(), payload.size());
    }
    return Status::ok();
}

Status SnapshotManager::import_snapshot(const uint8_t* image, size_t len, StorageEngine& engine) const {
    if (!image || len < kSnapshotHeaderBytes) {
        return Status::error(StatusCode::CorruptFrame, "Snapshot header truncated");
    }

    SnapshotImageHeader hdr;
    hdr.magic = WireReader::read_u32_le(image + 0);
    hdr.format_version = WireReader::read_u16_le(image + 4);
    hdr.block_alignment = WireReader::read_u16_le(image + 6);
    hdr.record_count = WireReader::read_u32_le(image + 8);
    hdr.sequence = WireReader::read_u64_le(image + 12);
    hdr.payload_crc = WireReader::read_u32_le(image + 20);

    if (hdr.magic != kSnapshotMagic || hdr.format_version != 1) {
        return Status::error(StatusCode::CorruptFrame, "Unsupported snapshot header");
    }

    const uint8_t* body = image + kSnapshotHeaderBytes;
    size_t body_len = len - kSnapshotHeaderBytes;
    if (compute_crc32(body, body_len) != hdr.payload_crc) {
        return Status::error(StatusCode::ChecksumMismatch, "Snapshot payload CRC mismatch");
    }

    if (hdr.record_count == 0) {
        return Status::ok();
    }

    uint8_t* scratch = engine.cache().reserve_aligned(2048, hdr.block_alignment);
    WireWriter::write_u64_le(scratch, hdr.sequence);

    size_t pos = 0;
    Status result = Status::ok();

    for (uint32_t i = 0; i < hdr.record_count; ++i) {
        if (body_len - pos < 7) {
            result = Status::error(StatusCode::CorruptFrame, "Truncated snapshot entry");
            break;
        }
        auto kind = static_cast<RecordKind>(body[pos]);
        uint16_t klen = WireReader::read_u16_le(body + pos + 1);
        uint32_t vlen = WireReader::read_u32_le(body + pos + 3);
        pos += 7;

        if (static_cast<size_t>(klen) + static_cast<size_t>(vlen) > body_len - pos) {
            result = Status::error(StatusCode::CorruptFrame, "Snapshot entry exceeds image");
            break;
        }

        std::string_view key_sv(reinterpret_cast<const char*>(body + pos), klen);
        pos += klen;
        const uint8_t* val_ptr = body + pos;
        pos += vlen;

        if (kind == RecordKind::Blob) {
            if (vlen <= 2040) {
                std::memcpy(scratch + 8, val_ptr, vlen);
                result = engine.put_blob(key_sv, scratch + 8, vlen);
            } else {
                result = engine.put_blob(key_sv, val_ptr, vlen);
            }
        } else if (kind == RecordKind::Metric) {
            if (vlen < sizeof(double)) {
                result = Status::error(StatusCode::CorruptFrame, "Short snapshot metric");
                break;
            }
            double sample = 0.0;
            std::memcpy(&sample, val_ptr, sizeof(double));
            result = engine.update_metric(key_sv, sample);
        } else {
            result = Status::error(StatusCode::CorruptFrame, "Unknown snapshot record kind");
            break;
        }

        if (!result) break;
    }

    engine.cache().free_aligned(scratch);
    return result;
}

Status SnapshotManager::build_manifest_frame(const StorageEngine& engine, uint16_t flags,
                                             std::vector<uint8_t>& manifest_out) const {
    auto keys = engine.list_keys();
    std::vector<uint8_t> listing;
    uint8_t cnt_buf[4];
    WireWriter::write_u32_le(cnt_buf, static_cast<uint32_t>(keys.size()));
    listing.insert(listing.end(), cnt_buf, cnt_buf + 4);

    for (const auto& k : keys) {
        uint8_t kl[2];
        WireWriter::write_u16_le(kl, static_cast<uint16_t>(k.size()));
        listing.insert(listing.end(), kl, kl + 2);
        listing.insert(listing.end(), k.begin(), k.end());
    }

    DigestHeader digest;
    fill_digest_header(&digest, listing.data(), listing.size(),
                       engine.current_sequence(), flags, node_id_);
    manifest_out = serialize_digest_header(digest);
    manifest_out.insert(manifest_out.end(), listing.begin(), listing.end());
    return Status::ok();
}

} // namespace meridian
