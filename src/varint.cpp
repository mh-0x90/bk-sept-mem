#include "meridian/varint.hpp"
#include <limits>

namespace meridian {

size_t VarintCodec::encode_u64(uint64_t value, uint8_t* dst) noexcept {
    size_t i = 0;
    while (value >= 0x80u) {
        dst[i++] = static_cast<uint8_t>((value & 0x7Fu) | 0x80u);
        value >>= 7;
    }
    dst[i++] = static_cast<uint8_t>(value);
    return i;
}

size_t VarintCodec::encode_u32(uint32_t value, uint8_t* dst) noexcept {
    size_t i = 0;
    while (value >= 0x80u) {
        dst[i++] = static_cast<uint8_t>((value & 0x7Fu) | 0x80u);
        value >>= 7;
    }
    dst[i++] = static_cast<uint8_t>(value);
    return i;
}

size_t VarintCodec::encode_s64(int64_t value, uint8_t* dst) noexcept {
    return encode_u64(zigzag_encode(value), dst);
}

size_t VarintCodec::encoded_size_u64(uint64_t value) noexcept {
    size_t n = 1;
    while (value >= 0x80u) {
        value >>= 7;
        ++n;
    }
    return n;
}

bool VarintCodec::decode_u64_fast(const uint8_t* padded_src, size_t avail,
                                  uint64_t& out_val, size_t& consumed) noexcept {
    uint64_t result = 0;
    uint32_t shift = 0;

    for (size_t i = 0; i < kMaxVarint64Bytes; ++i) {
        if (i >= avail) {
            return false;
        }
        uint8_t byte = padded_src[i];
        if (i == kMaxVarint64Bytes - 1 && byte > 1u) {
            return false;
        }
        result |= static_cast<uint64_t>(byte & 0x7Fu) << shift;
        if ((byte & 0x80u) == 0) {
            out_val = result;
            consumed = i + 1;
            return true;
        }
        shift += 7;
    }
    return false;
}

bool VarintCodec::decode_u64(const uint8_t* src, size_t len,
                             uint64_t& out_val, size_t& consumed) noexcept {
    if (!src || len == 0) return false;
    if (len >= kMaxVarint64Bytes) {
        return decode_u64_fast(src, len, out_val, consumed);
    }

    uint8_t window[16];
    std::memset(window, 0x80, sizeof(window));
    std::memcpy(window, src, len);
    return decode_u64_fast(window, len, out_val, consumed);
}

bool VarintCodec::decode_u32(const uint8_t* src, size_t len,
                             uint32_t& out_val, size_t& consumed) noexcept {
    uint64_t v64 = 0;
    size_t c = 0;
    if (!decode_u64(src, len, v64, c)) return false;
    if (c > kMaxVarint32Bytes || v64 > std::numeric_limits<uint32_t>::max()) {
        return false;
    }
    out_val = static_cast<uint32_t>(v64);
    consumed = c;
    return true;
}

bool VarintCodec::decode_s64(const uint8_t* src, size_t len,
                             int64_t& out_val, size_t& consumed) noexcept {
    uint64_t raw = 0;
    if (!decode_u64(src, len, raw, consumed)) return false;
    out_val = zigzag_decode(raw);
    return true;
}

} // namespace meridian
