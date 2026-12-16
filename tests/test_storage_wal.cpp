#include "test_framework.hpp"
#include "meridian/hash_index.hpp"
#include "meridian/multipart.hpp"
#include "meridian/snapshot.hpp"
#include "meridian/storage_engine.hpp"
#include "meridian/timeseries.hpp"
#include "meridian/wal_journal.hpp"
#include "meridian/wire_format.hpp"
#include <cmath>
#include <string>
#include <vector>

using namespace meridian;

MERIDIAN_TEST(hash_index_rehash_and_directory_export) {
    HashIndex idx(16);
    for (uint64_t i = 1; i <= 80; ++i) {
        idx.upsert("key-" + std::to_string(i), i * 10, i, 1);
    }
    MERIDIAN_ASSERT(idx.size() == 80);
    MERIDIAN_ASSERT(idx.lookup("key-42") != nullptr);
    MERIDIAN_ASSERT(idx.lookup("key-42")->slot_id == 420);

    std::vector<uint8_t> exported = idx.export_bucket_directory();
    MERIDIAN_ASSERT(exported.size() > 8);

    uint32_t count = WireReader::read_u32_le(exported.data());
    uint32_t stride = WireReader::read_u32_le(exported.data() + 4);

    HashIndex restored(16);
    MERIDIAN_ASSERT(restored.import_bucket_directory(
        exported.data() + 8, exported.size() - 8, count, stride).is_ok());
    MERIDIAN_ASSERT(restored.size() == 80);
    MERIDIAN_ASSERT(restored.lookup("key-75") != nullptr);
}

MERIDIAN_TEST(storage_wal_and_snapshot_roundtrip) {
    StorageEngine engine;
    WalJournal wal;

    std::string b1 = "blob-value-alpha";
    MERIDIAN_ASSERT(wal.append_put("cfg/alpha", reinterpret_cast<const uint8_t*>(b1.data()), b1.size()).is_ok());
    MERIDIAN_ASSERT(wal.append_metric("sys/load", 1.5, "ratio").is_ok());
    MERIDIAN_ASSERT(wal.append_metric("sys/load", 2.5, "ratio").is_ok());
    MERIDIAN_ASSERT(wal.append_checkpoint().is_ok());

    std::vector<uint8_t> wal_bytes = wal.export_bytes();
    size_t applied = 0;
    MERIDIAN_ASSERT(wal.replay_into(wal_bytes.data(), wal_bytes.size(), engine, applied).is_ok());
    MERIDIAN_ASSERT(applied == 4);

    std::vector<uint8_t> got;
    MERIDIAN_ASSERT(engine.get_blob("cfg/alpha", got).is_ok());
    MERIDIAN_ASSERT(std::string(got.begin(), got.end()) == b1);

    RecordSummary summary;
    MERIDIAN_ASSERT(engine.summarize_record("sys/load", summary).is_ok());
    MERIDIAN_ASSERT(summary.kind == RecordKind::Metric);
    MERIDIAN_ASSERT(std::fabs(summary.metric_mean - 2.0) < 1e-6);

    SnapshotManager snap("node-test");
    std::vector<uint8_t> image;
    MERIDIAN_ASSERT(snap.export_snapshot(engine, image).is_ok());

    StorageEngine restored;
    MERIDIAN_ASSERT(snap.import_snapshot(image.data(), image.size(), restored).is_ok());
    MERIDIAN_ASSERT(restored.record_count() == 2);

    std::vector<uint8_t> manifest;
    MERIDIAN_ASSERT(snap.build_manifest_frame(restored, 0, manifest).is_ok());
    MERIDIAN_ASSERT(manifest.size() >= sizeof(DigestHeader) + 4);
}

MERIDIAN_TEST(timeseries_chunk_sealing_and_window_stats) {
    TimeSeriesStore ts;
    for (int64_t i = 0; i < 2100; ++i) {
        MERIDIAN_ASSERT(ts.append("net.rx_bytes", 1000 + i * 10, 500 + (i % 50)).is_ok());
    }

    SeriesWindowStats stats;
    MERIDIAN_ASSERT(ts.compute_window("net.rx_bytes", 1000, 1500, stats).is_ok());
    MERIDIAN_ASSERT(stats.count == 51);
    MERIDIAN_ASSERT(stats.first_ts == 1000);
    MERIDIAN_ASSERT(stats.last_ts == 1500);

    std::vector<uint8_t> packed;
    MERIDIAN_ASSERT(ts.export_packed_block("net.rx_bytes", 0, packed).is_ok());

    TimeSeriesStore ts2;
    MERIDIAN_ASSERT(ts2.append_packed_block("net.rx_bytes", packed.data(), packed.size()).is_ok());
    std::vector<SamplePoint> pts;
    MERIDIAN_ASSERT(ts2.query_range("net.rx_bytes", 1000, 1090, pts).is_ok());
    MERIDIAN_ASSERT(pts.size() == 10);
}

MERIDIAN_TEST(multipart_assembler_complete_flow) {
    MultipartAssembler mp(16);
    std::string full = "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ";
    uint32_t crc = compute_crc32(reinterpret_cast<const uint8_t*>(full.data()), full.size());

    MERIDIAN_ASSERT(mp.begin_transfer(77, 3, crc, Opcode::Put, "large/object").is_ok());
    MERIDIAN_ASSERT(mp.push_part(77, 0, reinterpret_cast<const uint8_t*>(full.data()), 20).is_ok());
    MERIDIAN_ASSERT(mp.push_part(77, 1, reinterpret_cast<const uint8_t*>(full.data() + 20), 20).is_ok());
    MERIDIAN_ASSERT(mp.push_part(77, 2, reinterpret_cast<const uint8_t*>(full.data() + 40), full.size() - 40).is_ok());

    Opcode op = Opcode::Ping;
    std::string key;
    std::vector<uint8_t> assembled;
    MERIDIAN_ASSERT(mp.finalize_transfer(77, op, key, assembled).is_ok());
    MERIDIAN_ASSERT(op == Opcode::Put);
    MERIDIAN_ASSERT(key == "large/object");
    MERIDIAN_ASSERT(std::string(assembled.begin(), assembled.end()) == full);
    MERIDIAN_ASSERT(mp.active_transfers() == 0);
}
