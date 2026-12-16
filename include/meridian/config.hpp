#pragma once

#include "meridian/common.hpp"
#include <map>
#include <string>
#include <vector>

namespace meridian {

struct ArenaOptions {
    size_t default_block_size = 64 * 1024;
    size_t max_block_size = 16 * 1024 * 1024;
    size_t max_total_bytes = 128 * 1024 * 1024;
    bool zero_on_reset = false;
};

struct SlabOptions {
    size_t min_class_bytes = 64;
    size_t max_class_bytes = 4096;
    size_t max_cached_entries = 512;
    size_t max_total_bytes = 32 * 1024 * 1024;
};

struct RouterOptions {
    size_t max_segment_length = 60;
    size_t max_segments = 12;
    size_t max_subscribers_per_route = 64;
    char delimiter = '/';
};

struct SessionOptions {
    size_t ring_capacity = 64 * 1024;
    size_t max_inflight_batches = 32;
    size_t max_frame_payload = 1024 * 1024;
    uint32_t idle_timeout_ms = 30000;
    bool require_checksum = true;
};

struct BrokerConfig {
    std::string node_id = "meridian-node-01";
    uint16_t listen_port = 9470;
    ArenaOptions arena;
    SlabOptions slab;
    RouterOptions router;
    SessionOptions session;
    size_t wal_max_record_bytes = 256 * 1024;
    size_t max_multipart_streams = 128;
    std::map<std::string, std::string> tags;

    void sanitize() noexcept;
    static Status parse_text(std::string_view content, BrokerConfig& out);
    std::string to_text() const;
};

bool normalize_route_topic(std::string_view raw_topic, const RouterOptions& opts,
                           std::string& normalized_out);
bool expand_route_template(const std::vector<std::string_view>& segments,
                           std::string_view prefix, char delimiter,
                           std::string& out_key);

} // namespace meridian
