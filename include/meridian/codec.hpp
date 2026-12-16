#pragma once

#include "meridian/common.hpp"
#include <cstddef>
#include <cstdint>
#include <vector>

namespace meridian {

enum class CodecMode : uint8_t {
    Passthrough = 0,
    RunLengthEscape = 1,
    DeltaVarint = 2
};

class CodecEngine {
public:
    static constexpr uint8_t kEscapeMarker = 0xDB;

    static Status compress_rle(const uint8_t* src, size_t len, std::vector<uint8_t>& out);
    static Status decompress_rle(const uint8_t* src, size_t len, std::vector<uint8_t>& out);

    static Status encode_record_batch(const std::vector<ByteSlice>& records,
                                      CodecMode mode,
                                      std::vector<uint8_t>& out);
    static Status decode_record_batch(const uint8_t* src, size_t len,
                                      std::vector<std::vector<uint8_t>>& out);

    static size_t encode_delta_block(const int64_t* values, size_t count, uint8_t* dst);
    static Status decode_delta_block(const uint8_t* src, size_t len,
                                     size_t expected_count, int64_t* out_values);
};

} // namespace meridian
