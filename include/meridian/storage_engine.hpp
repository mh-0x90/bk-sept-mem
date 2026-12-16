#pragma once

#include "meridian/arena.hpp"
#include "meridian/common.hpp"
#include "meridian/hash_index.hpp"
#include "meridian/slab_cache.hpp"
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace meridian {

struct RecordPayload {
    RecordKind kind = RecordKind::Empty;
    uint32_t flags = 0;
    uint64_t updated_seq = 0;
    virtual ~RecordPayload() = default;
};

struct BlobPayload : RecordPayload {
    std::vector<uint8_t> bytes;
    uint32_t content_crc = 0;

    BlobPayload() { kind = RecordKind::Blob; }
};

struct MetricPayload : RecordPayload {
    double last_value = 0.0;
    double min_value = 0.0;
    double max_value = 0.0;
    double sum_value = 0.0;
    uint64_t sample_count = 0;
    char unit[24] = {0};

    MetricPayload() { kind = RecordKind::Metric; }
};

struct StreamPayload : RecordPayload {
    uint64_t base_offset = 0;
    std::vector<SharedBuffer> messages;
    size_t total_bytes = 0;

    StreamPayload() { kind = RecordKind::Stream; }
};

struct StoredRecord {
    std::string key;
    RecordKind kind = RecordKind::Empty;
    uint64_t version = 0;
    uint64_t expire_at_ms = 0;
    RecordPayload* payload = nullptr;
};

struct RecordSummary {
    std::string key;
    RecordKind kind = RecordKind::Empty;
    uint64_t version = 0;
    size_t approx_bytes = 0;
    double metric_mean = 0.0;
};

class StorageEngine {
public:
    StorageEngine(SlabOptions slab_opts = {}, ArenaOptions arena_opts = {});
    ~StorageEngine();

    StorageEngine(const StorageEngine&) = delete;
    StorageEngine& operator=(const StorageEngine&) = delete;

    Status put_blob(std::string_view key, const uint8_t* data, size_t len, uint32_t flags = 0);
    Status get_blob(std::string_view key, std::vector<uint8_t>& out, uint64_t* version_out = nullptr);

    Status update_metric(std::string_view key, double sample, std::string_view unit = {});
    Status read_metric(std::string_view key, MetricPayload& out) const;

    Status append_stream(std::string_view key, const uint8_t* msg, size_t len, uint64_t* offset_out = nullptr);
    Status read_stream(std::string_view key, uint64_t start_offset, size_t max_items,
                       std::vector<std::vector<uint8_t>>& out) const;

    Status merge_external_record(std::string_view key, RecordKind incoming_kind,
                                 const uint8_t* raw_data, size_t len, uint32_t flags);
    Status summarize_record(std::string_view key, RecordSummary& out) const;

    bool erase(std::string_view key);
    size_t purge_expired(uint64_t now_ms);
    void clear();

    size_t record_count() const noexcept { return records_.size(); }
    uint64_t current_sequence() const noexcept { return sequence_; }
    SlabCache& cache() noexcept { return cache_; }
    ArenaPool& arena() noexcept { return arena_; }
    std::vector<std::string> list_keys() const;

private:
    uint64_t next_seq() noexcept { return ++sequence_; }

    SlabCache cache_;
    ArenaPool arena_;
    HashIndex index_;
    std::unordered_map<uint64_t, StoredRecord> records_;
    uint64_t sequence_ = 0;
    uint64_t next_slot_id_ = 1;
};

} // namespace meridian
