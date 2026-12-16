#include "test_framework.hpp"
#include "meridian/codec.hpp"
#include "meridian/config.hpp"
#include "meridian/query_filter.hpp"
#include "meridian/radix_router.hpp"
#include "meridian/varint.hpp"
#include "meridian/wire_format.hpp"
#include <map>
#include <string>
#include <vector>

using namespace meridian;

MERIDIAN_TEST(varint_roundtrip_boundaries) {
    const uint64_t uvals[] = {0ULL, 1ULL, 127ULL, 128ULL, 16384ULL, 0xFFFFFFFFULL, 0xFFFFFFFFFFFFFFFFULL};
    uint8_t scratch[16];

    for (uint64_t v : uvals) {
        size_t n = VarintCodec::encode_u64(v, scratch);
        MERIDIAN_ASSERT(n == VarintCodec::encoded_size_u64(v));
        uint64_t dec = 0;
        size_t consumed = 0;
        MERIDIAN_ASSERT(VarintCodec::decode_u64(scratch, n, dec, consumed));
        MERIDIAN_ASSERT(dec == v);
        MERIDIAN_ASSERT(consumed == n);
    }

    const int64_t svals[] = {0, -1, 1, -64, 64, -1000000, 1000000, -900000000000LL};
    for (int64_t sv : svals) {
        size_t n = VarintCodec::encode_s64(sv, scratch);
        int64_t dec = 0;
        size_t consumed = 0;
        MERIDIAN_ASSERT(VarintCodec::decode_s64(scratch, n, dec, consumed));
        MERIDIAN_ASSERT(dec == sv);
        MERIDIAN_ASSERT(consumed == n);
    }
}

MERIDIAN_TEST(wire_frame_encode_decode) {
    WireFrame f;
    f.header.opcode = Opcode::Put;
    f.header.flags = kFlagChecksumPresent;
    f.header.stream_id = 42;

    FrameAttribute a1;
    a1.tag = 1;
    a1.key = "key";
    std::string kval = "cluster/node-1/status";
    a1.value.assign(kval.begin(), kval.end());
    f.attributes.push_back(a1);

    std::string body = "healthy:uptime=84102";
    f.body.assign(body.begin(), body.end());

    std::vector<uint8_t> raw = WireWriter::encode_frame(f);
    WireFrame parsed;
    size_t consumed = 0;
    Status st = WireReader::decode_frame(raw.data(), raw.size(), parsed, consumed);
    MERIDIAN_ASSERT(st.is_ok());
    MERIDIAN_ASSERT(consumed == raw.size());
    MERIDIAN_ASSERT(parsed.header.opcode == Opcode::Put);
    MERIDIAN_ASSERT(parsed.header.stream_id == 42);
    MERIDIAN_ASSERT(parsed.attributes.size() == 1);
    MERIDIAN_ASSERT(parsed.attributes[0].key == "key");
    MERIDIAN_ASSERT(parsed.body == f.body);
}

MERIDIAN_TEST(codec_rle_and_record_batches) {
    std::vector<uint8_t> sample;
    for (int i = 0; i < 30; ++i) sample.push_back(0xAA);
    sample.push_back(CodecEngine::kEscapeMarker);
    for (int i = 0; i < 10; ++i) sample.push_back(static_cast<uint8_t>(i));

    std::vector<uint8_t> comp;
    std::vector<uint8_t> decomp;
    MERIDIAN_ASSERT(CodecEngine::compress_rle(sample.data(), sample.size(), comp).is_ok());
    MERIDIAN_ASSERT(CodecEngine::decompress_rle(comp.data(), comp.size(), decomp).is_ok());
    MERIDIAN_ASSERT(decomp == sample);

    std::string r1 = "alpha-alpha-alpha-alpha-beta";
    std::string r2 = "gamma-delta-epsilon-00000000";
    std::vector<ByteSlice> slices = {
        ByteSlice{reinterpret_cast<const uint8_t*>(r1.data()), r1.size()},
        ByteSlice{reinterpret_cast<const uint8_t*>(r2.data()), r2.size()}
    };
    std::vector<uint8_t> encoded_batch;
    MERIDIAN_ASSERT(CodecEngine::encode_record_batch(slices, CodecMode::RunLengthEscape, encoded_batch).is_ok());

    std::vector<std::vector<uint8_t>> decoded_records;
    MERIDIAN_ASSERT(CodecEngine::decode_record_batch(
        encoded_batch.data(), encoded_batch.size(), decoded_records).is_ok());
    MERIDIAN_ASSERT(decoded_records.size() == 2);
    MERIDIAN_ASSERT(std::string(decoded_records[0].begin(), decoded_records[0].end()) == r1);
    MERIDIAN_ASSERT(std::string(decoded_records[1].begin(), decoded_records[1].end()) == r2);
}

MERIDIAN_TEST(radix_router_wildcards_and_canonical_routes) {
    RadixRouter router;
    MERIDIAN_ASSERT(router.subscribe("metrics/*/cpu", SubscriberEntry{1, 10, 1, true}).is_ok());
    MERIDIAN_ASSERT(router.subscribe("metrics/eu-central/**", SubscriberEntry{2, 20, 1, true}).is_ok());
    MERIDIAN_ASSERT(router.subscribe("metrics/eu-central/cpu", SubscriberEntry{3, 30, 1, false}).is_ok());

    std::vector<SubscriberEntry> matches;
    MERIDIAN_ASSERT(router.resolve("metrics/eu-central/cpu", matches).is_ok());
    MERIDIAN_ASSERT(matches.size() == 3);

    std::string canonical;
    MERIDIAN_ASSERT(router.build_canonical_route({"EU-West", "Rack04", "Power"}, "Telemetry", canonical).is_ok());
    MERIDIAN_ASSERT(canonical == "telemetry/eu-west/rack04/power");

    MERIDIAN_ASSERT(router.remove_session(2) == 1);
    MERIDIAN_ASSERT(router.resolve("metrics/eu-central/cpu", matches).is_ok());
    MERIDIAN_ASSERT(matches.size() == 2);
}

MERIDIAN_TEST(query_filter_tagged_values) {
    QueryFilter filter;
    Status st = QueryFilter::parse_expression(
        "region == \"eu-central-1\"; latency_ms <= 120; service ^= \"ingest-\"; active == true",
        filter);
    MERIDIAN_ASSERT(st.is_ok());
    MERIDIAN_ASSERT(filter.clause_count() == 4);

    std::map<std::string, TaggedValue> row1;
    row1["region"] = TaggedValue("eu-central-1");
    row1["latency_ms"] = TaggedValue(static_cast<int64_t>(85));
    row1["service"] = TaggedValue("ingest-gateway-primary-node");
    row1["active"] = TaggedValue(true);
    MERIDIAN_ASSERT(filter.evaluate(row1));

    row1["latency_ms"] = TaggedValue(static_cast<int64_t>(250));
    MERIDIAN_ASSERT(!filter.evaluate(row1));
}
