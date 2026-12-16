#pragma once

#include "meridian/common.hpp"
#include <cstddef>
#include <cstdint>

namespace meridian {

class VarintCodec {
public:
    static constexpr size_t kMaxVarint64Bytes = 10;
    static constexpr size_t kMaxVarint32Bytes = 5;

    static size_t encode_u64(uint64_t value, uint8_t* dst) noexcept;
    static size_t encode_u32(uint32_t value, uint8_t* dst) noexcept;
    static size_t encode_s64(int64_t value, uint8_t* dst) noexcept;

    static size_t encoded_size_u64(uint64_t value) noexcept;

    static bool decode_u64_fast(const uint8_t* padded_src, size_t avail,
                                uint64_t& out_val, size_t& consumed) noexcept;

    static bool decode_u64(const uint8_t* src, size_t len,
                           uint64_t& out_val, size_t& consumed) noexcept;
    static bool decode_u32(const uint8_t* src, size_t len,
                           uint32_t& out_val, size_t& consumed) noexcept;
    static bool decode_s64(const uint8_t* src, size_t len,
                           int64_t& out_val, size_t& consumed) noexcept;

    static uint64_t zigzag_encode(int64_t v) noexcept {
        return (static_cast<uint64_t>(v) << 1) ^ static_cast<uint64_t>(v >> 63);
    }
    static int64_t zigzag_decode(uint64_t v) noexcept {
        return static_cast<int64_t>((v >> 1) ^ (~(v & 1ULL) + 1ULL));
    }
};

} // namespace meridian
