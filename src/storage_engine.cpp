#include "meridian/storage_engine.hpp"
#include "meridian/wire_format.hpp"
#include <algorithm>
#include <cmath>

namespace meridian {

StorageEngine::StorageEngine(SlabOptions slab_opts, ArenaOptions arena_opts)
    : cache_(slab_opts),
      arena_(arena_opts),
      index_(128) {}

StorageEngine::~StorageEngine() {
    clear();
}

Status StorageEngine::put_blob(std::string_view key, const uint8_t* data, size_t len, uint32_t flags) {
    if (key.empty()) {
        return Status::error(StatusCode::InvalidArgument, "Empty key");
    }
    if (len > 0 && !data) {
        return Status::error(StatusCode::InvalidArgument, "Null blob pointer");
    }

    uint64_t ver = next_seq();
    const IndexEntry* idx_entry = index_.lookup(key);

    if (idx_entry) {
        auto it = records_.find(idx_entry->slot_id);
        if (it != records_.end()) {
            StoredRecord& rec = it->second;
            if (rec.kind != RecordKind::Blob || !rec.payload) {
                delete rec.payload;
                rec.payload = new BlobPayload();
                rec.kind = RecordKind::Blob;
            }
            auto* bp = static_cast<BlobPayload*>(rec.payload);
            bp->bytes.assign(data, data + len);
            bp->content_crc = compute_crc32(data, len);
            bp->flags = flags;
            bp->updated_seq = ver;
            rec.version = ver;
            index_.upsert(key, idx_entry->slot_id, ver, flags);
            cache_.put(key, data, len, ver, flags);
            return Status::ok();
        }
    }

    uint64_t slot_id = next_slot_id_++;
    auto* bp = new BlobPayload();
    if (len > 0) {
        bp->bytes.assign(data, data + len);
    }
    bp->content_crc = compute_crc32(data, len);
    bp->flags = flags;
    bp->updated_seq = ver;

    StoredRecord rec;
    rec.key.assign(key.data(), key.size());
    rec.kind = RecordKind::Blob;
    rec.version = ver;
    rec.payload = bp;

    records_.emplace(slot_id, std::move(rec));
    index_.upsert(key, slot_id, ver, flags);
    cache_.put(key, data, len, ver, flags);
    return Status::ok();
}

Status StorageEngine::get_blob(std::string_view key, std::vector<uint8_t>& out, uint64_t* version_out) {
    if (CacheSlot* cached = cache_.find(key)) {
        out.assign(cached->payload, cached->payload + cached->payload_len);
        if (version_out) *version_out = cached->version;
        return Status::ok();
    }

    const IndexEntry* idx_entry = index_.lookup(key);
    if (!idx_entry) {
        return Status::error(StatusCode::NotFound, "Key not found");
    }

    auto it = records_.find(idx_entry->slot_id);
    if (it == records_.end() || !it->second.payload) {
        return Status::error(StatusCode::NotFound, "Record missing");
    }
    if (it->second.kind != RecordKind::Blob) {
        return Status::error(StatusCode::TypeMismatch, "Record is not a blob");
    }

    const auto* bp = static_cast<const BlobPayload*>(it->second.payload);
    out = bp->bytes;
    if (version_out) *version_out = it->second.version;

    cache_.put(key, bp->bytes.data(), bp->bytes.size(), it->second.version, bp->flags);
    return Status::ok();
}

Status StorageEngine::update_metric(std::string_view key, double sample, std::string_view unit) {
    if (key.empty() || std::isnan(sample)) {
        return Status::error(StatusCode::InvalidArgument, "Invalid metric input");
    }

    uint64_t ver = next_seq();
    const IndexEntry* idx_entry = index_.lookup(key);
    if (idx_entry) {
        auto it = records_.find(idx_entry->slot_id);
        if (it != records_.end()) {
            if (it->second.kind != RecordKind::Metric) {
                return Status::error(StatusCode::TypeMismatch, "Existing record is not a metric");
            }
            auto* mp = static_cast<MetricPayload*>(it->second.payload);
            mp->last_value = sample;
            mp->min_value = std::min(mp->min_value, sample);
            mp->max_value = std::max(mp->max_value, sample);
            mp->sum_value += sample;
            mp->sample_count += 1;
            mp->updated_seq = ver;
            if (!unit.empty()) {
                size_t ulen = std::min(unit.size(), sizeof(mp->unit) - 1);
                std::memcpy(mp->unit, unit.data(), ulen);
                mp->unit[ulen] = '\0';
            }
            it->second.version = ver;
            index_.upsert(key, idx_entry->slot_id, ver, 0);
            return Status::ok();
        }
    }

    uint64_t slot_id = next_slot_id_++;
    auto* mp = new MetricPayload();
    mp->last_value = sample;
    mp->min_value = sample;
    mp->max_value = sample;
    mp->sum_value = sample;
    mp->sample_count = 1;
    mp->updated_seq = ver;
    if (!unit.empty()) {
        size_t ulen = std::min(unit.size(), sizeof(mp->unit) - 1);
        std::memcpy(mp->unit, unit.data(), ulen);
        mp->unit[ulen] = '\0';
    }

    StoredRecord rec;
    rec.key.assign(key.data(), key.size());
    rec.kind = RecordKind::Metric;
    rec.version = ver;
    rec.payload = mp;

    records_.emplace(slot_id, std::move(rec));
    index_.upsert(key, slot_id, ver, 0);
    return Status::ok();
}

Status StorageEngine::read_metric(std::string_view key, MetricPayload& out) const {
    const IndexEntry* idx_entry = index_.lookup(key);
    if (!idx_entry) {
        return Status::error(StatusCode::NotFound, "Metric not found");
    }
    auto it = records_.find(idx_entry->slot_id);
    if (it == records_.end() || !it->second.payload) {
        return Status::error(StatusCode::NotFound, "Metric payload missing");
    }
    if (it->second.kind != RecordKind::Metric) {
        return Status::error(StatusCode::TypeMismatch, "Record is not a metric");
    }

    out = *static_cast<const MetricPayload*>(it->second.payload);
    return Status::ok();
}

Status StorageEngine::append_stream(std::string_view key, const uint8_t* msg, size_t len, uint64_t* offset_out) {
    if (key.empty() || (len > 0 && !msg)) {
        return Status::error(StatusCode::InvalidArgument, "Invalid stream append");
    }

    uint64_t ver = next_seq();
    const IndexEntry* idx_entry = index_.lookup(key);
    if (idx_entry) {
        auto it = records_.find(idx_entry->slot_id);
        if (it != records_.end()) {
            if (it->second.kind != RecordKind::Stream) {
                return Status::error(StatusCode::TypeMismatch, "Record is not a stream");
            }
            auto* sp = static_cast<StreamPayload*>(it->second.payload);
            uint64_t assigned_off = sp->base_offset + sp->messages.size();
            sp->messages.emplace_back(msg, len);
            sp->total_bytes += len;
            sp->updated_seq = ver;
            it->second.version = ver;
            if (offset_out) *offset_out = assigned_off;
            return Status::ok();
        }
    }

    uint64_t slot_id = next_slot_id_++;
    auto* sp = new StreamPayload();
    sp->base_offset = 0;
    sp->messages.emplace_back(msg, len);
    sp->total_bytes = len;
    sp->updated_seq = ver;

    StoredRecord rec;
    rec.key.assign(key.data(), key.size());
    rec.kind = RecordKind::Stream;
    rec.version = ver;
    rec.payload = sp;

    records_.emplace(slot_id, std::move(rec));
    index_.upsert(key, slot_id, ver, 0);
    if (offset_out) *offset_out = 0;
    return Status::ok();
}

Status StorageEngine::read_stream(std::string_view key, uint64_t start_offset, size_t max_items,
                                  std::vector<std::vector<uint8_t>>& out) const {
    out.clear();
    const IndexEntry* idx_entry = index_.lookup(key);
    if (!idx_entry) {
        return Status::error(StatusCode::NotFound, "Stream not found");
    }
    auto it = records_.find(idx_entry->slot_id);
    if (it == records_.end() || !it->second.payload) {
        return Status::error(StatusCode::NotFound, "Stream missing");
    }
    if (it->second.kind != RecordKind::Stream) {
        return Status::error(StatusCode::TypeMismatch, "Record is not a stream");
    }

    const auto* sp = static_cast<const StreamPayload*>(it->second.payload);
    if (start_offset < sp->base_offset) {
        start_offset = sp->base_offset;
    }
    size_t rel = static_cast<size_t>(start_offset - sp->base_offset);
    for (size_t i = rel; i < sp->messages.size() && out.size() < max_items; ++i) {
        const SharedBuffer& sb = sp->messages[i];
        out.emplace_back(sb.data(), sb.data() + sb.size());
    }
    return Status::ok();
}

Status StorageEngine::merge_external_record(std::string_view key, RecordKind incoming_kind,
                                            const uint8_t* raw_data, size_t len, uint32_t flags) {
    if (key.empty() || incoming_kind == RecordKind::Empty) {
        return Status::error(StatusCode::InvalidArgument, "Invalid external merge parameters");
    }

    const IndexEntry* idx_entry = index_.lookup(key);
    if (!idx_entry) {
        if (incoming_kind == RecordKind::Blob) {
            return put_blob(key, raw_data, len, flags);
        }
        if (incoming_kind == RecordKind::Metric) {
            if (!raw_data || len < sizeof(double)) {
                return Status::error(StatusCode::InvalidArgument, "Metric merge requires 8-byte sample");
            }
            double val = 0.0;
            std::memcpy(&val, raw_data, sizeof(double));
            return update_metric(key, val);
        }
        if (incoming_kind == RecordKind::Stream) {
            return append_stream(key, raw_data, len);
        }
        return Status::error(StatusCode::InvalidArgument, "Unsupported record kind");
    }

    auto it = records_.find(idx_entry->slot_id);
    if (it == records_.end()) {
        return Status::error(StatusCode::NotFound, "Indexed slot missing");
    }

    StoredRecord& rec = it->second;
    bool kind_changed = (rec.kind != incoming_kind);
    rec.kind = incoming_kind;
    cache_.erase(key);

    if (incoming_kind == RecordKind::Metric) {
        if (!raw_data || len < sizeof(double)) {
            return Status::error(StatusCode::InvalidArgument, "Short metric merge payload");
        }
        double val = 0.0;
        std::memcpy(&val, raw_data, sizeof(double));
        if (kind_changed) {
            delete rec.payload;
            rec.payload = new MetricPayload();
        }
        auto* mp = static_cast<MetricPayload*>(rec.payload);
        if (mp->sample_count == 0) {
            mp->min_value = val;
            mp->max_value = val;
        } else {
            mp->min_value = std::min(mp->min_value, val);
            mp->max_value = std::max(mp->max_value, val);
        }
        mp->last_value = val;
        mp->sum_value += val;
        mp->sample_count += 1;
        rec.version = next_seq();
        mp->updated_seq = rec.version;
        return Status::ok();
    }

    if (incoming_kind == RecordKind::Stream) {
        if (!raw_data || len == 0) {
            return Status::error(StatusCode::InvalidArgument, "Empty stream merge frame");
        }
        if (kind_changed) {
            delete rec.payload;
            rec.payload = new StreamPayload();
        }
        auto* sp = static_cast<StreamPayload*>(rec.payload);
        sp->messages.emplace_back(raw_data, len);
        sp->total_bytes += len;
        rec.version = next_seq();
        sp->updated_seq = rec.version;
        return Status::ok();
    }

    if (incoming_kind == RecordKind::Blob) {
        if (len > 0 && !raw_data) {
            return Status::error(StatusCode::InvalidArgument, "Null blob merge payload");
        }
        if (kind_changed) {
            delete rec.payload;
            rec.payload = new BlobPayload();
        }
        auto* bp = static_cast<BlobPayload*>(rec.payload);
        bp->bytes.assign(raw_data, raw_data + len);
        bp->content_crc = compute_crc32(raw_data, len);
        bp->flags = flags;
        rec.version = next_seq();
        bp->updated_seq = rec.version;
        cache_.put(key, raw_data, len, rec.version, flags);
        return Status::ok();
    }

    return Status::error(StatusCode::InvalidArgument, "Unhandled merge kind");
}

Status StorageEngine::summarize_record(std::string_view key, RecordSummary& out) const {
    const IndexEntry* idx_entry = index_.lookup(key);
    if (!idx_entry) {
        return Status::error(StatusCode::NotFound, "Record not found");
    }
    auto it = records_.find(idx_entry->slot_id);
    if (it == records_.end() || !it->second.payload) {
        return Status::error(StatusCode::NotFound, "Record payload missing");
    }

    const StoredRecord& rec = it->second;
    out.key = rec.key;
    out.kind = rec.kind;
    out.version = rec.version;
    out.metric_mean = 0.0;

    switch (rec.kind) {
        case RecordKind::Blob: {
            const auto* bp = static_cast<const BlobPayload*>(rec.payload);
            out.approx_bytes = bp->bytes.size();
            break;
        }
        case RecordKind::Metric: {
            const auto* mp = static_cast<const MetricPayload*>(rec.payload);
            out.approx_bytes = sizeof(MetricPayload);
            out.metric_mean = (mp->sample_count > 0)
                                  ? (mp->sum_value / static_cast<double>(mp->sample_count))
                                  : 0.0;
            break;
        }
        case RecordKind::Stream: {
            const auto* sp = static_cast<const StreamPayload*>(rec.payload);
            out.approx_bytes = sp->total_bytes;
            break;
        }
        default:
            out.approx_bytes = 0;
            break;
    }
    return Status::ok();
}

bool StorageEngine::erase(std::string_view key) {
    cache_.erase(key);
    const IndexEntry* idx_entry = index_.lookup(key);
    if (!idx_entry) return false;

    uint64_t slot_id = idx_entry->slot_id;
    index_.remove(key);

    auto it = records_.find(slot_id);
    if (it != records_.end()) {
        delete it->second.payload;
        records_.erase(it);
    }
    return true;
}

size_t StorageEngine::purge_expired(uint64_t now_ms) {
    std::vector<std::string> expired_keys;
    for (const auto& [slot_id, rec] : records_) {
        (void)slot_id;
        if (rec.expire_at_ms > 0 && rec.expire_at_ms <= now_ms) {
            expired_keys.push_back(rec.key);
        }
    }
    for (const auto& k : expired_keys) {
        erase(k);
    }
    return expired_keys.size();
}

void StorageEngine::clear() {
    cache_.clear();
    index_.clear();
    for (auto& [slot_id, rec] : records_) {
        (void)slot_id;
        delete rec.payload;
        rec.payload = nullptr;
    }
    records_.clear();
    arena_.reset();
}

std::vector<std::string> StorageEngine::list_keys() const {
    return index_.keys();
}

} // namespace meridian
