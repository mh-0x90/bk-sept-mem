#include "meridian/session.hpp"
#include "meridian/storage_engine.hpp"
#include <algorithm>

namespace meridian {

ClientSession::ClientSession(uint64_t session_id, SessionOptions opts)
    : session_id_(session_id),
      opts_(opts),
      authenticated_(true),
      inbound_(opts.ring_capacity),
      outbound_(opts.ring_capacity) {}

ClientSession::~ClientSession() = default;

Status ClientSession::ingest_bytes(const uint8_t* data, size_t len) {
    if (len == 0) return Status::ok();
    if (!data) {
        return Status::error(StatusCode::InvalidArgument, "Null inbound bytes");
    }
    if (!inbound_.write(data, len)) {
        return Status::error(StatusCode::CapacityExceeded, "Session inbound ring full");
    }
    metrics_.bytes_in += len;
    return Status::ok();
}

bool ClientSession::pop_next_frame(WireFrame& frame_out, Status& parse_status) {
    if (inbound_.readable_bytes() < kFrameHeaderBytes) {
        parse_status = Status::ok();
        return false;
    }

    uint8_t hdr_bytes[kFrameHeaderBytes];
    inbound_.peek(hdr_bytes, kFrameHeaderBytes, 0);

    FrameHeader hdr;
    Status st = WireReader::decode_header(hdr_bytes, kFrameHeaderBytes, hdr);
    if (!st) {
        inbound_.clear();
        ++metrics_.rejected_frames;
        parse_status = st;
        return false;
    }

    if (hdr.payload_length > opts_.max_frame_payload) {
        inbound_.clear();
        ++metrics_.rejected_frames;
        parse_status = Status::error(StatusCode::CapacityExceeded, "Frame exceeds session limit");
        return false;
    }

    if (opts_.require_checksum && (hdr.flags & kFlagChecksumPresent) == 0) {
        inbound_.clear();
        ++metrics_.rejected_frames;
        parse_status = Status::error(StatusCode::CorruptFrame, "Missing required payload checksum");
        return false;
    }

    size_t trailer = (hdr.flags & kFlagChecksumPresent) ? 4 : 0;
    size_t total_frame_len = kFrameHeaderBytes + static_cast<size_t>(hdr.payload_length) + trailer;
    if (inbound_.readable_bytes() < total_frame_len) {
        parse_status = Status::ok();
        return false;
    }

    std::vector<uint8_t> linear(total_frame_len);
    inbound_.peek(linear.data(), total_frame_len, 0);

    size_t consumed = 0;
    st = WireReader::decode_frame(linear.data(), linear.size(), frame_out, consumed);
    if (!st) {
        inbound_.consume(total_frame_len);
        ++metrics_.rejected_frames;
        parse_status = st;
        return false;
    }

    inbound_.consume(consumed);
    ++metrics_.frames_in;
    parse_status = Status::ok();
    return true;
}

Status ClientSession::enqueue_response(const WireFrame& frame) {
    std::vector<uint8_t> raw = WireWriter::encode_frame(frame);
    if (!outbound_.write(raw.data(), raw.size())) {
        return Status::error(StatusCode::CapacityExceeded, "Session outbound ring full");
    }
    ++metrics_.frames_out;
    metrics_.bytes_out += raw.size();
    return Status::ok();
}

size_t ClientSession::drain_outbound(uint8_t* dst, size_t max_len) noexcept {
    return outbound_.read(dst, max_len);
}

Status ClientSession::dispatch_envelope_fanout(ArenaPool& pool, const uint8_t* payload, size_t len,
                                               std::vector<EnvelopeSink>& sinks) {
    if (!payload && len > 0) {
        return Status::error(StatusCode::InvalidArgument, "Null fanout payload");
    }
    if (sinks.empty()) {
        return Status::ok();
    }

    size_t frame_bytes = 12 + len;
    ScopedDetachedBuffer envelope(&pool, frame_bytes);
    if (!envelope.valid()) {
        return Status::error(StatusCode::CapacityExceeded, "Arena detached allocation failed");
    }

    WireWriter::write_u64_le(envelope.data() + 0, session_id_);
    WireWriter::write_u32_le(envelope.data() + 8, static_cast<uint32_t>(len));
    if (len > 0) {
        std::memcpy(envelope.data() + 12, payload, len);
    }

    size_t delivered = 0;
    for (auto& sink : sinks) {
        if (sink.used_bytes + frame_bytes > sink.quota_bytes) {
            if (delivered > 0) {
                pool.release_detached(envelope.data());
            }
            return Status::error(StatusCode::CapacityExceeded, "Sink quota exceeded during fanout");
        }
        if (sink.deliver) {
            Status st = sink.deliver(sink.sink_id, envelope.data(), envelope.size());
            if (!st) {
                if (delivered > 0) {
                    pool.release_detached(envelope.data());
                }
                return st;
            }
        }
        sink.used_bytes += frame_bytes;
        ++delivered;
    }

    return Status::ok();
}

Status ClientSession::execute_pinned_batch(
    StorageEngine& storage,
    std::string_view hot_key,
    const std::vector<std::pair<std::string, std::vector<uint8_t>>>& updates,
    std::vector<uint8_t>& hot_snapshot_out) {
    hot_snapshot_out.clear();

    CacheSlot* baseline_slot = nullptr;
    if (!hot_key.empty()) {
        baseline_slot = storage.cache().find(hot_key);
    }

    for (const auto& [k, val] : updates) {
        Status st = storage.put_blob(k, val.data(), val.size());
        if (!st) return st;
    }

    ++metrics_.batch_ops;

    if (baseline_slot && baseline_slot->payload) {
        ++baseline_slot->hits;
        hot_snapshot_out.assign(
            baseline_slot->payload,
            baseline_slot->payload + baseline_slot->payload_len);
    }
    return Status::ok();
}

} // namespace meridian
