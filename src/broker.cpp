#include "meridian/broker.hpp"
#include <cstdlib>

namespace meridian {

namespace {

void add_string_attr(WireFrame& f, uint16_t tag, std::string key, std::string_view val) {
    FrameAttribute attr;
    attr.tag = tag;
    attr.key = std::move(key);
    attr.value.assign(val.begin(), val.end());
    f.attributes.push_back(std::move(attr));
}

void add_u64_attr(WireFrame& f, uint16_t tag, std::string key, uint64_t val) {
    FrameAttribute attr;
    attr.tag = tag;
    attr.key = std::move(key);
    attr.value.resize(8);
    WireWriter::write_u64_le(attr.value.data(), val);
    f.attributes.push_back(std::move(attr));
}

void set_status_attr(WireFrame& resp, const Status& st) {
    FrameAttribute attr;
    attr.tag = 1;
    attr.key = "status";
    attr.value.push_back(static_cast<uint8_t>(st.code));
    resp.attributes.push_back(std::move(attr));
    if (!st.detail.empty()) {
        add_string_attr(resp, 2, "error", st.detail);
    }
}

} // namespace

Broker::Broker(BrokerConfig cfg)
    : config_(std::move(cfg)),
      storage_(config_.slab, config_.arena),
      router_(config_.router),
      timeseries_(),
      wal_(config_.wal_max_record_bytes),
      snapshots_(config_.node_id),
      multipart_(config_.max_multipart_streams) {
    config_.sanitize();
}

Broker::~Broker() = default;

uint64_t Broker::open_session() {
    uint64_t sid = next_session_id_++;
    sessions_.emplace(sid, std::make_unique<ClientSession>(sid, config_.session));
    return sid;
}

bool Broker::close_session(uint64_t session_id) {
    router_.remove_session(session_id);
    return sessions_.erase(session_id) > 0;
}

ClientSession* Broker::get_session(uint64_t session_id) noexcept {
    auto it = sessions_.find(session_id);
    return (it == sessions_.end()) ? nullptr : it->second.get();
}

std::string Broker::extract_attr_string(const WireFrame& frame, std::string_view attr_key) {
    for (const auto& attr : frame.attributes) {
        if (attr.key == attr_key) {
            return std::string(reinterpret_cast<const char*>(attr.value.data()), attr.value.size());
        }
    }
    return {};
}

uint64_t Broker::extract_attr_u64(const WireFrame& frame, std::string_view attr_key, uint64_t def) {
    for (const auto& attr : frame.attributes) {
        if (attr.key == attr_key && attr.value.size() >= 8) {
            return WireReader::read_u64_le(attr.value.data());
        }
    }
    return def;
}

Status Broker::process_session_traffic(uint64_t session_id, const uint8_t* raw_in, size_t len,
                                       std::vector<uint8_t>& raw_out) {
    raw_out.clear();
    ClientSession* sess = get_session(session_id);
    if (!sess) {
        return Status::error(StatusCode::NotFound, "Session not found");
    }

    Status st = sess->ingest_bytes(raw_in, len);
    if (!st) return st;

    WireFrame req;
    Status parse_st = Status::ok();
    while (sess->pop_next_frame(req, parse_st)) {
        WireFrame resp;
        handle_frame(*sess, req, resp);
        st = sess->enqueue_response(resp);
        if (!st) return st;
    }
    if (!parse_st) {
        return parse_st;
    }

    size_t pending = sess->outbound_pending();
    if (pending > 0) {
        raw_out.resize(pending);
        size_t got = sess->drain_outbound(raw_out.data(), pending);
        raw_out.resize(got);
    }
    return Status::ok();
}

Status Broker::handle_frame(ClientSession& session, const WireFrame& req, WireFrame& resp) {
    resp = WireFrame{};
    resp.header.stream_id = req.header.stream_id;
    resp.header.flags = kFlagChecksumPresent;

    if (!session.authenticated()) {
        resp.header.opcode = req.header.opcode;
        Status st = Status::error(StatusCode::AuthRejected, "Session not authenticated");
        set_status_attr(resp, st);
        return st;
    }

    Status st = Status::ok();
    switch (req.header.opcode) {
        case Opcode::Ping:
            resp.header.opcode = Opcode::Pong;
            resp.body = req.body;
            set_status_attr(resp, Status::ok());
            return Status::ok();
        case Opcode::Put:
            st = handle_put(req, resp);
            break;
        case Opcode::Get:
            st = handle_get(req, resp);
            break;
        case Opcode::Erase:
            st = handle_erase(req, resp);
            break;
        case Opcode::Publish:
            st = handle_publish(req, resp);
            break;
        case Opcode::Subscribe:
            st = handle_subscribe(session, req, resp);
            break;
        case Opcode::Unsubscribe:
            st = handle_unsubscribe(session, req, resp);
            break;
        case Opcode::SeriesAppend:
            st = handle_series_append(req, resp);
            break;
        case Opcode::SeriesQuery:
            st = handle_series_query(req, resp);
            break;
        case Opcode::MultipartChunk:
            st = handle_multipart_chunk(req, resp);
            break;
        case Opcode::MultipartCommit:
            st = handle_multipart_commit(req, resp);
            break;
        case Opcode::SnapshotExport:
            st = handle_snapshot_export(req, resp);
            break;
        case Opcode::SnapshotImport:
            st = handle_snapshot_import(req, resp);
            break;
        case Opcode::BatchExec:
            st = handle_batch_exec(session, req, resp);
            break;
        default:
            resp.header.opcode = req.header.opcode;
            st = Status::error(StatusCode::InvalidArgument, "Unsupported opcode");
            break;
    }

    set_status_attr(resp, st);
    return st;
}

Status Broker::handle_put(const WireFrame& req, WireFrame& resp) {
    resp.header.opcode = Opcode::Put;
    std::string key = extract_attr_string(req, "key");
    if (key.empty()) {
        return Status::error(StatusCode::InvalidArgument, "Missing key attribute");
    }

    std::vector<uint8_t> plain;
    const uint8_t* data_ptr = req.body.data();
    size_t data_len = req.body.size();

    if (req.header.flags & kFlagCompressed) {
        Status cst = CodecEngine::decompress_rle(req.body.data(), req.body.size(), plain);
        if (!cst) return cst;
        data_ptr = plain.data();
        data_len = plain.size();
    }

    Status st = wal_.append_put(key, data_ptr, data_len);
    if (!st) return st;

    st = storage_.put_blob(key, data_ptr, data_len);
    if (st) {
        add_u64_attr(resp, 10, "sequence", storage_.current_sequence());
    }
    return st;
}

Status Broker::handle_get(const WireFrame& req, WireFrame& resp) {
    resp.header.opcode = Opcode::Get;
    std::string key = extract_attr_string(req, "key");
    if (key.empty()) {
        return Status::error(StatusCode::InvalidArgument, "Missing key attribute");
    }

    uint64_t ver = 0;
    Status st = storage_.get_blob(key, resp.body, &ver);
    if (st) {
        add_u64_attr(resp, 10, "version", ver);
    }
    return st;
}

Status Broker::handle_erase(const WireFrame& req, WireFrame& resp) {
    resp.header.opcode = Opcode::Erase;
    std::string key = extract_attr_string(req, "key");
    if (key.empty()) {
        return Status::error(StatusCode::InvalidArgument, "Missing key attribute");
    }
    wal_.append_erase(key);
    bool existed = storage_.erase(key);
    add_u64_attr(resp, 11, "erased", existed ? 1 : 0);
    return Status::ok();
}

Status Broker::publish_message(std::string_view topic, const uint8_t* payload, size_t len,
                               size_t* delivered_count) {
    std::vector<SubscriberEntry> subs;
    Status st = router_.resolve(topic, subs);
    if (!st) return st;

    size_t count = 0;
    for (const auto& sub : subs) {
        ClientSession* dst = get_session(sub.session_id);
        if (!dst) continue;

        WireFrame push;
        push.header.opcode = Opcode::Publish;
        push.header.flags = kFlagChecksumPresent;
        push.header.stream_id = sub.subscription_id;
        add_string_attr(push, 20, "topic", topic);
        if (payload && len > 0) {
            push.body.assign(payload, payload + len);
        }
        if (dst->enqueue_response(push)) {
            ++count;
        }
    }

    if (delivered_count) *delivered_count = count;
    return Status::ok();
}

Status Broker::handle_publish(const WireFrame& req, WireFrame& resp) {
    resp.header.opcode = Opcode::Publish;
    std::string topic = extract_attr_string(req, "topic");
    size_t delivered = 0;
    Status st = publish_message(topic, req.body.data(), req.body.size(), &delivered);
    if (st) {
        add_u64_attr(resp, 21, "delivered", delivered);
    }
    return st;
}

Status Broker::handle_subscribe(ClientSession& session, const WireFrame& req, WireFrame& resp) {
    resp.header.opcode = Opcode::Subscribe;
    std::string pattern = extract_attr_string(req, "topic");
    uint32_t sub_id = static_cast<uint32_t>(extract_attr_u64(req, "sub_id", 1));

    SubscriberEntry entry;
    entry.session_id = session.id();
    entry.subscription_id = sub_id;
    entry.qos = 1;
    entry.wildcard = (pattern.find('*') != std::string::npos);

    return router_.subscribe(pattern, entry);
}

Status Broker::handle_unsubscribe(ClientSession& session, const WireFrame& req, WireFrame& resp) {
    resp.header.opcode = Opcode::Unsubscribe;
    std::string pattern = extract_attr_string(req, "topic");
    uint32_t sub_id = static_cast<uint32_t>(extract_attr_u64(req, "sub_id", 1));
    bool ok = router_.unsubscribe(pattern, session.id(), sub_id);
    if (!ok) {
        return Status::error(StatusCode::NotFound, "Subscription not found");
    }
    return Status::ok();
}

Status Broker::handle_series_append(const WireFrame& req, WireFrame& resp) {
    resp.header.opcode = Opcode::SeriesAppend;
    std::string name = extract_attr_string(req, "series");
    if (req.body.size() < 16) {
        return Status::error(StatusCode::InvalidArgument, "SeriesAppend body requires 16 bytes");
    }
    int64_t ts = static_cast<int64_t>(WireReader::read_u64_le(req.body.data() + 0));
    int64_t val = static_cast<int64_t>(WireReader::read_u64_le(req.body.data() + 8));
    return timeseries_.append(name, ts, val);
}

Status Broker::handle_series_query(const WireFrame& req, WireFrame& resp) {
    resp.header.opcode = Opcode::SeriesQuery;
    std::string name = extract_attr_string(req, "series");
    if (req.body.size() < 16) {
        return Status::error(StatusCode::InvalidArgument, "SeriesQuery body requires 16-byte range");
    }
    int64_t start_ts = static_cast<int64_t>(WireReader::read_u64_le(req.body.data() + 0));
    int64_t end_ts = static_cast<int64_t>(WireReader::read_u64_le(req.body.data() + 8));

    std::vector<SamplePoint> pts;
    Status st = timeseries_.query_range(name, start_ts, end_ts, pts);
    if (!st) return st;

    resp.body.resize(4 + pts.size() * 16);
    WireWriter::write_u32_le(resp.body.data(), static_cast<uint32_t>(pts.size()));
    for (size_t i = 0; i < pts.size(); ++i) {
        uint8_t* slot = resp.body.data() + 4 + i * 16;
        WireWriter::write_u64_le(slot + 0, static_cast<uint64_t>(pts[i].timestamp_ms));
        WireWriter::write_u64_le(slot + 8, static_cast<uint64_t>(pts[i].value));
    }
    return Status::ok();
}

Status Broker::handle_multipart_chunk(const WireFrame& req, WireFrame& resp) {
    resp.header.opcode = Opcode::MultipartChunk;
    uint64_t tid = extract_attr_u64(req, "transfer_id", 0);
    uint32_t part_idx = static_cast<uint32_t>(extract_attr_u64(req, "part_index", 0));
    uint32_t total_parts = static_cast<uint32_t>(extract_attr_u64(req, "total_parts", 0));

    if (total_parts > 0 && part_idx == 0) {
        uint32_t expected_crc = static_cast<uint32_t>(extract_attr_u64(req, "expected_crc", 0));
        std::string target_key = extract_attr_string(req, "key");
        Status bst = multipart_.begin_transfer(tid, total_parts, expected_crc, Opcode::Put, target_key);
        if (!bst) return bst;
    }

    return multipart_.push_part(tid, part_idx, req.body.data(), req.body.size());
}

Status Broker::handle_multipart_commit(const WireFrame& req, WireFrame& resp) {
    resp.header.opcode = Opcode::MultipartCommit;
    uint64_t tid = extract_attr_u64(req, "transfer_id", 0);

    Opcode target_op = Opcode::Put;
    std::string key;
    std::vector<uint8_t> data;
    Status st = multipart_.finalize_transfer(tid, target_op, key, data);
    if (!st) return st;

    if (target_op == Opcode::Put) {
        st = wal_.append_put(key, data.data(), data.size());
        if (!st) return st;
        return storage_.put_blob(key, data.data(), data.size());
    }
    return Status::ok();
}

Status Broker::handle_snapshot_export(const WireFrame& req, WireFrame& resp) {
    (void)req;
    resp.header.opcode = Opcode::SnapshotExport;
    return snapshots_.export_snapshot(storage_, resp.body);
}

Status Broker::handle_snapshot_import(const WireFrame& req, WireFrame& resp) {
    resp.header.opcode = Opcode::SnapshotImport;
    return snapshots_.import_snapshot(req.body.data(), req.body.size(), storage_);
}

Status Broker::handle_batch_exec(ClientSession& session, const WireFrame& req, WireFrame& resp) {
    resp.header.opcode = Opcode::BatchExec;
    std::string hot_key = extract_attr_string(req, "hot_key");

    std::vector<std::vector<uint8_t>> records;
    Status st = CodecEngine::decode_record_batch(req.body.data(), req.body.size(), records);
    if (!st) return st;

    std::vector<std::pair<std::string, std::vector<uint8_t>>> updates;
    updates.reserve(records.size());
    for (const auto& raw_rec : records) {
        if (raw_rec.size() < 2) {
            return Status::error(StatusCode::CorruptFrame, "Short batch KV item");
        }
        uint16_t klen = WireReader::read_u16_le(raw_rec.data());
        if (static_cast<size_t>(2 + klen) > raw_rec.size()) {
            return Status::error(StatusCode::CorruptFrame, "Batch KV key overflow");
        }
        std::string k(reinterpret_cast<const char*>(raw_rec.data() + 2), klen);
        std::vector<uint8_t> v(raw_rec.begin() + 2 + klen, raw_rec.end());
        updates.emplace_back(std::move(k), std::move(v));
    }

    return session.execute_pinned_batch(storage_, hot_key, updates, resp.body);
}

} // namespace meridian
