#include "meridian/timeseries.hpp"
#include "meridian/codec.hpp"
#include "meridian/varint.hpp"
#include "meridian/wire_format.hpp"
#include <algorithm>
#include <limits>
#include <memory>

namespace meridian {

Status TimeSeriesStore::seal_active_chunk(SeriesData& data) {
    if (data.active.empty()) return Status::ok();

    std::sort(data.active.begin(), data.active.end(),
              [](const SamplePoint& a, const SamplePoint& b) {
                  return a.timestamp_ms < b.timestamp_ms;
              });

    size_t n = data.active.size();
    std::vector<int64_t> ts_vals(n);
    std::vector<int64_t> m_vals(n);
    for (size_t i = 0; i < n; ++i) {
        ts_vals[i] = data.active[i].timestamp_ms;
        m_vals[i] = data.active[i].value;
    }

    size_t max_bytes = n * VarintCodec::kMaxVarint64Bytes + 16;
    std::unique_ptr<uint8_t[]> ts_buf(new uint8_t[max_bytes]);
    std::unique_ptr<uint8_t[]> val_buf(new uint8_t[max_bytes]);

    size_t ts_len = CodecEngine::encode_delta_block(ts_vals.data(), n, ts_buf.get());
    size_t val_len = CodecEngine::encode_delta_block(m_vals.data(), n, val_buf.get());

    PackedChunk chunk;
    chunk.min_ts = ts_vals.front();
    chunk.max_ts = ts_vals.back();
    chunk.sample_count = static_cast<uint32_t>(n);
    chunk.ts_encoded.assign(ts_buf.get(), ts_buf.get() + ts_len);
    chunk.val_encoded.assign(val_buf.get(), val_buf.get() + val_len);

    data.sealed.push_back(std::move(chunk));
    data.active.clear();
    return Status::ok();
}

Status TimeSeriesStore::append(std::string_view series_name, int64_t timestamp_ms, int64_t value) {
    if (series_name.empty()) {
        return Status::error(StatusCode::InvalidArgument, "Empty series name");
    }

    SeriesData& s = series_[std::string(series_name)];
    s.active.push_back(SamplePoint{timestamp_ms, value});
    if (s.active.size() >= kMaxPointsPerChunk) {
        return seal_active_chunk(s);
    }
    return Status::ok();
}

Status TimeSeriesStore::export_packed_block(std::string_view series_name, size_t chunk_index,
                                            std::vector<uint8_t>& out) const {
    auto it = series_.find(std::string(series_name));
    if (it == series_.end()) {
        return Status::error(StatusCode::NotFound, "Series not found");
    }
    if (chunk_index >= it->second.sealed.size()) {
        return Status::error(StatusCode::NotFound, "Chunk index out of range");
    }

    const PackedChunk& c = it->second.sealed[chunk_index];
    out.resize(28 + c.ts_encoded.size() + c.val_encoded.size());
    uint8_t* p = out.data();
    WireWriter::write_u64_le(p + 0, static_cast<uint64_t>(c.min_ts));
    WireWriter::write_u64_le(p + 8, static_cast<uint64_t>(c.max_ts));
    WireWriter::write_u32_le(p + 16, c.sample_count);
    WireWriter::write_u32_le(p + 20, static_cast<uint32_t>(c.ts_encoded.size()));
    WireWriter::write_u32_le(p + 24, static_cast<uint32_t>(c.val_encoded.size()));

    std::memcpy(p + 28, c.ts_encoded.data(), c.ts_encoded.size());
    std::memcpy(p + 28 + c.ts_encoded.size(), c.val_encoded.data(), c.val_encoded.size());
    return Status::ok();
}

Status TimeSeriesStore::append_packed_block(std::string_view series_name, const uint8_t* raw, size_t len) {
    if (series_name.empty() || !raw || len < 28) {
        return Status::error(StatusCode::InvalidArgument, "Invalid packed series block");
    }

    int64_t min_ts = static_cast<int64_t>(WireReader::read_u64_le(raw + 0));
    int64_t max_ts = static_cast<int64_t>(WireReader::read_u64_le(raw + 8));
    uint32_t count = WireReader::read_u32_le(raw + 16);
    uint32_t ts_len = WireReader::read_u32_le(raw + 20);
    uint32_t val_len = WireReader::read_u32_le(raw + 24);

    if (count == 0 || count > kMaxPointsPerChunk * 2) {
        return Status::error(StatusCode::CapacityExceeded, "Invalid packed sample count");
    }
    if (static_cast<size_t>(ts_len) + static_cast<size_t>(val_len) > len - 28) {
        return Status::error(StatusCode::CorruptFrame, "Truncated packed series buffers");
    }

    PackedChunk chunk;
    chunk.min_ts = min_ts;
    chunk.max_ts = max_ts;
    chunk.sample_count = count;
    chunk.ts_encoded.assign(raw + 28, raw + 28 + ts_len);
    chunk.val_encoded.assign(raw + 28 + ts_len, raw + 28 + ts_len + val_len);

    series_[std::string(series_name)].sealed.push_back(std::move(chunk));
    return Status::ok();
}

Status TimeSeriesStore::query_range(std::string_view series_name, int64_t start_ts, int64_t end_ts,
                                    std::vector<SamplePoint>& out) const {
    out.clear();
    if (end_ts < start_ts) {
        return Status::error(StatusCode::InvalidArgument, "Invalid query range");
    }

    auto it = series_.find(std::string(series_name));
    if (it == series_.end()) {
        return Status::error(StatusCode::NotFound, "Series not found");
    }

    const SeriesData& s = it->second;
    for (const PackedChunk& chunk : s.sealed) {
        if (chunk.max_ts < start_ts || chunk.min_ts > end_ts || chunk.sample_count == 0) {
            continue;
        }
        if (chunk.sample_count > kMaxPointsPerChunk * 2) {
            return Status::error(StatusCode::CorruptFrame, "Chunk sample bound exceeded");
        }
        std::vector<int64_t> ts_vec(chunk.sample_count);
        std::vector<int64_t> val_vec(chunk.sample_count);

        Status st = CodecEngine::decode_delta_block(
            chunk.ts_encoded.data(), chunk.ts_encoded.size(), chunk.sample_count, ts_vec.data());
        if (!st) return st;

        st = CodecEngine::decode_delta_block(
            chunk.val_encoded.data(), chunk.val_encoded.size(), chunk.sample_count, val_vec.data());
        if (!st) return st;

        for (uint32_t i = 0; i < chunk.sample_count; ++i) {
            if (ts_vec[i] >= start_ts && ts_vec[i] <= end_ts) {
                out.push_back(SamplePoint{ts_vec[i], val_vec[i]});
            }
        }
    }

    for (const SamplePoint& pt : s.active) {
        if (pt.timestamp_ms >= start_ts && pt.timestamp_ms <= end_ts) {
            out.push_back(pt);
        }
    }

    std::sort(out.begin(), out.end(),
              [](const SamplePoint& a, const SamplePoint& b) {
                  return a.timestamp_ms < b.timestamp_ms;
              });
    return Status::ok();
}

Status TimeSeriesStore::compute_window(std::string_view series_name, int64_t start_ts, int64_t end_ts,
                                       SeriesWindowStats& out) const {
    std::vector<SamplePoint> pts;
    Status st = query_range(series_name, start_ts, end_ts, pts);
    if (!st) return st;

    out = SeriesWindowStats{};
    if (pts.empty()) return Status::ok();

    out.count = pts.size();
    out.first_ts = pts.front().timestamp_ms;
    out.last_ts = pts.back().timestamp_ms;
    out.min_val = pts.front().value;
    out.max_val = pts.front().value;

    double total = 0.0;
    for (const auto& pt : pts) {
        out.min_val = std::min(out.min_val, pt.value);
        out.max_val = std::max(out.max_val, pt.value);
        total += static_cast<double>(pt.value);
    }
    out.average = total / static_cast<double>(pts.size());
    return Status::ok();
}

bool TimeSeriesStore::erase_series(std::string_view series_name) {
    return series_.erase(std::string(series_name)) > 0;
}

} // namespace meridian
