#pragma once

#include "meridian/arena.hpp"
#include "meridian/common.hpp"
#include "meridian/config.hpp"
#include "meridian/ring_buffer.hpp"
#include "meridian/wire_format.hpp"
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace meridian {

class StorageEngine;
class RadixRouter;

struct SessionMetrics {
    uint64_t frames_in = 0;
    uint64_t frames_out = 0;
    uint64_t bytes_in = 0;
    uint64_t bytes_out = 0;
    uint64_t batch_ops = 0;
    uint64_t rejected_frames = 0;
};

struct EnvelopeSink {
    uint64_t sink_id = 0;
    size_t quota_bytes = 65536;
    size_t used_bytes = 0;
    std::function<Status(uint64_t, const uint8_t*, size_t)> deliver;
};

class ClientSession {
public:
    ClientSession(uint64_t session_id, SessionOptions opts = {});
    ~ClientSession();

    ClientSession(const ClientSession&) = delete;
    ClientSession& operator=(const ClientSession&) = delete;

    uint64_t id() const noexcept { return session_id_; }
    bool authenticated() const noexcept { return authenticated_; }
    void set_authenticated(bool v) noexcept { authenticated_ = v; }

    Status ingest_bytes(const uint8_t* data, size_t len);
    bool pop_next_frame(WireFrame& frame_out, Status& parse_status);

    Status enqueue_response(const WireFrame& frame);
    size_t drain_outbound(uint8_t* dst, size_t max_len) noexcept;
    size_t outbound_pending() const noexcept { return outbound_.readable_bytes(); }

    Status dispatch_envelope_fanout(ArenaPool& pool, const uint8_t* payload, size_t len,
                                    std::vector<EnvelopeSink>& sinks);

    Status execute_pinned_batch(StorageEngine& storage, std::string_view hot_key,
                                const std::vector<std::pair<std::string, std::vector<uint8_t>>>& updates,
                                std::vector<uint8_t>& hot_snapshot_out);

    const SessionMetrics& metrics() const noexcept { return metrics_; }

private:
    uint64_t session_id_ = 0;
    SessionOptions opts_;
    bool authenticated_ = true;
    RingBuffer inbound_;
    RingBuffer outbound_;
    SessionMetrics metrics_;
};

} // namespace meridian
