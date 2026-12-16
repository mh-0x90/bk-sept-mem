#include "meridian/codec.hpp"
#include "meridian/varint.hpp"
#include "meridian/wire_format.hpp"
#include <algorithm>
#include <memory>

namespace meridian {

Status CodecEngine::compress_rle(const uint8_t* src, size_t len, std::vector<uint8_t>& out) {
    out.clear();
    if (!src || len == 0) return Status::ok();

    out.reserve(len + 16);
    size_t i = 0;
    while (i < len) {
        uint8_t byte = src[i];
        size_t run = 1;
        while (i + run < len && src[i + run] == byte && run < 255) {
            ++run;
        }
        if (run >= 4 || byte == kEscapeMarker) {
            out.push_back(kEscapeMarker);
            out.push_back(byte);
            out.push_back(static_cast<uint8_t>(run));
            i += run;
        } else {
            out.push_back(byte);
            ++i;
        }
    }
    return Status::ok();
}

Status CodecEngine::decompress_rle(const uint8_t* src, size_t len, std::vector<uint8_t>& out) {
    out.clear();
    if (!src || len == 0) return Status::ok();

    size_t i = 0;
    while (i < len) {
        uint8_t b = src[i++];
        if (b != kEscapeMarker) {
            out.push_back(b);
            continue;
        }
        if (i + 1 >= len) {
            return Status::error(StatusCode::CorruptFrame, "Truncated RLE escape");
        }
        uint8_t val = src[i++];
        uint8_t count = src[i++];
        if (count == 0) {
            return Status::error(StatusCode::CorruptFrame, "Zero RLE run");
        }
        out.insert(out.end(), count, val);
    }
    return Status::ok();
}

Status CodecEngine::encode_record_batch(const std::vector<ByteSlice>& records,
                                        CodecMode mode,
                                        std::vector<uint8_t>& out) {
    out.clear();
    if (records.size() > 65535) {
        return Status::error(StatusCode::InvalidArgument, "Too many batch records");
    }

    size_t raw_sum = 0;
    for (const auto& rec : records) {
        raw_sum += rec.size;
    }

    size_t staging_cap = 8 + raw_sum + records.size() * 8;
    std::unique_ptr<uint8_t[]> staging(new uint8_t[staging_cap]);
    uint8_t* wp = staging.get();

    *wp++ = static_cast<uint8_t>(mode);
    *wp++ = 0;
    WireWriter::write_u16_le(wp, static_cast<uint16_t>(records.size()));
    wp += 2;

    for (const auto& rec : records) {
        if (mode == CodecMode::Passthrough || rec.empty()) {
            WireWriter::write_u32_le(wp, static_cast<uint32_t>(rec.size));
            wp += 4;
            if (!rec.empty()) {
                std::memcpy(wp, rec.data, rec.size);
                wp += rec.size;
            }
        } else if (mode == CodecMode::RunLengthEscape) {
            uint8_t* len_slot = wp;
            wp += 4;
            uint8_t* start_body = wp;

            size_t i = 0;
            while (i < rec.size) {
                uint8_t b = rec.data[i];
                size_t run = 1;
                while (i + run < rec.size && rec.data[i + run] == b && run < 255) {
                    ++run;
                }
                if (run >= 4 || b == kEscapeMarker) {
                    *wp++ = kEscapeMarker;
                    *wp++ = b;
                    *wp++ = static_cast<uint8_t>(run);
                    i += run;
                } else {
                    *wp++ = b;
                    ++i;
                }
            }
            uint32_t encoded_len = static_cast<uint32_t>(wp - start_body);
            WireWriter::write_u32_le(len_slot, encoded_len);
        } else {
            return Status::error(StatusCode::InvalidArgument, "Unsupported batch codec mode");
        }
    }

    size_t total_written = static_cast<size_t>(wp - staging.get());
    out.assign(staging.get(), staging.get() + total_written);
    return Status::ok();
}

Status CodecEngine::decode_record_batch(const uint8_t* src, size_t len,
                                        std::vector<std::vector<uint8_t>>& out) {
    out.clear();
    if (!src || len < 4) {
        return Status::error(StatusCode::CorruptFrame, "Batch header too short");
    }

    auto mode = static_cast<CodecMode>(src[0]);
    uint16_t count = WireReader::read_u16_le(src + 2);
    size_t pos = 4;

    out.reserve(count);
    for (uint16_t idx = 0; idx < count; ++idx) {
        if (len - pos < 4) {
            return Status::error(StatusCode::CorruptFrame, "Truncated record length");
        }
        uint32_t rec_len = WireReader::read_u32_le(src + pos);
        pos += 4;
        if (rec_len > len - pos) {
            return Status::error(StatusCode::CorruptFrame, "Truncated record body");
        }

        if (mode == CodecMode::Passthrough) {
            out.emplace_back(src + pos, src + pos + rec_len);
        } else if (mode == CodecMode::RunLengthEscape) {
            std::vector<uint8_t> plain;
            Status st = decompress_rle(src + pos, rec_len, plain);
            if (!st) return st;
            out.push_back(std::move(plain));
        } else {
            return Status::error(StatusCode::CorruptFrame, "Unknown batch codec mode");
        }
        pos += rec_len;
    }

    return Status::ok();
}

size_t CodecEngine::encode_delta_block(const int64_t* values, size_t count, uint8_t* dst) {
    if (!values || count == 0 || !dst) return 0;
    size_t offset = 0;
    int64_t prev = 0;
    for (size_t i = 0; i < count; ++i) {
        int64_t delta = values[i] - prev;
        prev = values[i];
        offset += VarintCodec::encode_s64(delta, dst + offset);
    }
    return offset;
}

Status CodecEngine::decode_delta_block(const uint8_t* src, size_t len,
                                       size_t expected_count, int64_t* out_values) {
    if (expected_count == 0) return Status::ok();
    if (!src || !out_values) {
        return Status::error(StatusCode::InvalidArgument, "Null delta buffer");
    }

    size_t pos = 0;
    int64_t acc = 0;
    for (size_t i = 0; i < expected_count; ++i) {
        int64_t delta = 0;
        size_t consumed = 0;
        if (!VarintCodec::decode_s64(src + pos, len - pos, delta, consumed)) {
            return Status::error(StatusCode::CorruptFrame, "Corrupt delta varint");
        }
        pos += consumed;
        acc = static_cast<int64_t>(static_cast<uint64_t>(acc) + static_cast<uint64_t>(delta));
        out_values[i] = acc;
    }
    return Status::ok();
}

} // namespace meridian
