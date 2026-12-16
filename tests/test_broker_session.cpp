#include "test_framework.hpp"
#include "meridian/broker.hpp"
#include <string>
#include <vector>

using namespace meridian;

namespace {

FrameAttribute make_str_attr(uint16_t tag, std::string k, std::string_view v) {
    FrameAttribute a;
    a.tag = tag;
    a.key = std::move(k);
    a.value.assign(v.begin(), v.end());
    return a;
}

FrameAttribute make_u64_attr(uint16_t tag, std::string k, uint64_t v) {
    FrameAttribute a;
    a.tag = tag;
    a.key = std::move(k);
    a.value.resize(8);
    WireWriter::write_u64_le(a.value.data(), v);
    return a;
}

} // namespace

MERIDIAN_TEST(broker_pubsub_and_kv_sessions) {
    Broker broker;
    uint64_t pub_sid = broker.open_session();
    uint64_t sub_sid = broker.open_session();

    WireFrame sub_req;
    sub_req.header.opcode = Opcode::Subscribe;
    sub_req.header.flags = kFlagChecksumPresent;
    sub_req.header.stream_id = 1;
    sub_req.attributes.push_back(make_str_attr(1, "topic", "alerts/*/critical"));
    sub_req.attributes.push_back(make_u64_attr(2, "sub_id", 99));

    std::vector<uint8_t> sub_in = WireWriter::encode_frame(sub_req);
    std::vector<uint8_t> sub_out;
    MERIDIAN_ASSERT(broker.process_session_traffic(sub_sid, sub_in.data(), sub_in.size(), sub_out).is_ok());

    WireFrame pub_req;
    pub_req.header.opcode = Opcode::Publish;
    pub_req.header.flags = kFlagChecksumPresent;
    pub_req.header.stream_id = 2;
    pub_req.attributes.push_back(make_str_attr(1, "topic", "alerts/db01/critical"));
    std::string msg = "disk_usage=96%";
    pub_req.body.assign(msg.begin(), msg.end());

    std::vector<uint8_t> pub_in = WireWriter::encode_frame(pub_req);
    std::vector<uint8_t> pub_out;
    MERIDIAN_ASSERT(broker.process_session_traffic(pub_sid, pub_in.data(), pub_in.size(), pub_out).is_ok());

    ClientSession* subscriber = broker.get_session(sub_sid);
    MERIDIAN_ASSERT(subscriber != nullptr);
    MERIDIAN_ASSERT(subscriber->outbound_pending() > 0);

    std::vector<uint8_t> pushed_raw(subscriber->outbound_pending());
    size_t drained = subscriber->drain_outbound(pushed_raw.data(), pushed_raw.size());
    WireFrame pushed_frame;
    size_t consumed = 0;
    MERIDIAN_ASSERT(WireReader::decode_frame(pushed_raw.data(), drained, pushed_frame, consumed).is_ok());
    MERIDIAN_ASSERT(pushed_frame.header.opcode == Opcode::Publish);
    MERIDIAN_ASSERT(pushed_frame.header.stream_id == 99);
    MERIDIAN_ASSERT(std::string(pushed_frame.body.begin(), pushed_frame.body.end()) == msg);
}

MERIDIAN_TEST(broker_batch_exec_and_fanout) {
    Broker broker;
    uint64_t sid = broker.open_session();

    std::string init_val = "baseline-config-v1";
    MERIDIAN_ASSERT(broker.storage().put_blob(
        "hot/config", reinterpret_cast<const uint8_t*>(init_val.data()), init_val.size()).is_ok());

    auto pack_kv = [](std::string_view k, std::string_view v) {
        std::vector<uint8_t> item(2 + k.size() + v.size());
        WireWriter::write_u16_le(item.data(), static_cast<uint16_t>(k.size()));
        std::memcpy(item.data() + 2, k.data(), k.size());
        std::memcpy(item.data() + 2 + k.size(), v.data(), v.size());
        return item;
    };

    auto rec1 = pack_kv("worker/1", "ready");
    auto rec2 = pack_kv("worker/2", "ready");
    std::vector<ByteSlice> slices = {
        ByteSlice{rec1.data(), rec1.size()},
        ByteSlice{rec2.data(), rec2.size()}
    };

    WireFrame batch_req;
    batch_req.header.opcode = Opcode::BatchExec;
    batch_req.header.flags = kFlagChecksumPresent;
    batch_req.header.stream_id = 7;
    batch_req.attributes.push_back(make_str_attr(1, "hot_key", "hot/config"));
    MERIDIAN_ASSERT(CodecEngine::encode_record_batch(slices, CodecMode::Passthrough, batch_req.body).is_ok());

    WireFrame batch_resp;
    ClientSession* sess = broker.get_session(sid);
    MERIDIAN_ASSERT(sess != nullptr);
    MERIDIAN_ASSERT(broker.handle_frame(*sess, batch_req, batch_resp).is_ok());
    MERIDIAN_ASSERT(std::string(batch_resp.body.begin(), batch_resp.body.end()) == init_val);

    size_t sink_received = 0;
    std::vector<EnvelopeSink> sinks(2);
    for (size_t i = 0; i < 2; ++i) {
        sinks[i].sink_id = i + 1;
        sinks[i].quota_bytes = 4096;
        sinks[i].deliver = [&](uint64_t, const uint8_t*, size_t n) -> Status {
            sink_received += n;
            return Status::ok();
        };
    }

    const uint8_t fan_payload[] = {1, 2, 3, 4, 5, 6, 7, 8};
    MERIDIAN_ASSERT(sess->dispatch_envelope_fanout(
        broker.storage().arena(), fan_payload, sizeof(fan_payload), sinks).is_ok());
    MERIDIAN_ASSERT(sink_received == 2 * (12 + sizeof(fan_payload)));
}
