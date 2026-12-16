#pragma once

#include "meridian/common.hpp"
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace meridian {

struct SamplePoint {
    int64_t timestamp_ms = 0;
    int64_t value = 0;
};

struct SeriesWindowStats {
    size_t count = 0;
    int64_t min_val = 0;
    int64_t max_val = 0;
    int64_t first_ts = 0;
    int64_t last_ts = 0;
    double average = 0.0;
};

class TimeSeriesStore {
public:
    static constexpr size_t kMaxPointsPerChunk = 2048;

    TimeSeriesStore() = default;

    Status append(std::string_view series_name, int64_t timestamp_ms, int64_t value);
    Status append_packed_block(std::string_view series_name, const uint8_t* raw, size_t len);
    Status export_packed_block(std::string_view series_name, size_t chunk_index,
                               std::vector<uint8_t>& out) const;

    Status query_range(std::string_view series_name, int64_t start_ts, int64_t end_ts,
                       std::vector<SamplePoint>& out) const;
    Status compute_window(std::string_view series_name, int64_t start_ts, int64_t end_ts,
                          SeriesWindowStats& out) const;

    size_t series_count() const noexcept { return series_.size(); }
    bool erase_series(std::string_view series_name);

private:
    struct PackedChunk {
        int64_t min_ts = 0;
        int64_t max_ts = 0;
        uint32_t sample_count = 0;
        std::vector<uint8_t> ts_encoded;
        std::vector<uint8_t> val_encoded;
    };

    struct SeriesData {
        std::vector<SamplePoint> active;
        std::vector<PackedChunk> sealed;
    };

    Status seal_active_chunk(SeriesData& data);

    std::unordered_map<std::string, SeriesData> series_;
};

} // namespace meridian
