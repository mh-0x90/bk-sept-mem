#include "meridian/wire_format.hpp"
#include <algorithm>
#include <limits>

namespace meridian {

void WireWriter::write_u16_le(uint8_t* dst, uint16_t v) noexcept {
    dst[0] = static_cast<uint8_t>(v & 0xFFu);
    dst[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
}

void WireWriter::write_u32_le(uint8_t* dst, uint32_t v) noexcept {
    dst[0] = static_cast<uint8_t>(v & 0xFFu);
    dst[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
    dst[2] = static_cast<uint8_t>((v >> 16) & 0xFFu);
    dst[3] = static_cast<uint8_t>((v >> 24) & 0xFFu);
}

void WireWriter::write_u64_le(uint8_t* dst, uint64_t v) noexcept {
    for (size_t i = 0; i < 8; ++i) {
        dst[i] = static_cast<uint8_t>((v >> (i * 8)) & 0xFFu);
    }
}

void WireWriter::encode_header(const FrameHeader& hdr, uint8_t out[kFrameHeaderBytes]) noexcept {
    write_u32_le(out + 0, hdr.magic);
    out[4] = hdr.version;
    out[5] = static_cast<uint8_t>(hdr.opcode);
    write_u16_le(out + 6, hdr.flags);
    write_u32_le(out + 8, hdr.stream_id);
    write_u32_le(out + 12, hdr.payload_length);
    uint32_t crc = compute_crc32(out, 16);
    write_u32_le(out + 16, crc);
}

std::vector<uint8_t> WireWriter::encode_frame(const WireFrame& frame) {
    std::vector<uint8_t> attr_bytes;
    uint16_t flags = frame.header.flags;

    if (!frame.attributes.empty()) {
        flags |= kFlagHasAttributes;
        uint8_t count_buf[2];
        write_u16_le(count_buf, static_cast<uint16_t>(frame.attributes.size()));
        attr_bytes.insert(attr_bytes.end(), count_buf, count_buf + 2);

        for (const auto& attr : frame.attributes) {
            uint8_t meta[8];
            write_u16_le(meta + 0, attr.tag);
            write_u16_le(meta + 2, static_cast<uint16_t>(attr.key.size()));
            write_u32_le(meta + 4, static_cast<uint32_t>(attr.value.size()));
            attr_bytes.insert(attr_bytes.end(), meta, meta + 8);
            attr_bytes.insert(attr_bytes.end(), attr.key.begin(), attr.key.end());
            attr_bytes.insert(attr_bytes.end(), attr.value.begin(), attr.value.end());
        }
    }

    size_t body_total = attr_bytes.size() + frame.body.size();
    size_t trailer_bytes = (flags & kFlagChecksumPresent) ? 4 : 0;

    FrameHeader hdr = frame.header;
    hdr.magic = kWireMagic;
    hdr.version = static_cast<uint8_t>(kWireVersion);
    hdr.flags = flags;
    hdr.payload_length = static_cast<uint32_t>(body_total);

    std::vector<uint8_t> out(kFrameHeaderBytes + body_total + trailer_bytes);
    encode_header(hdr, out.data());

    size_t offset = kFrameHeaderBytes;
    if (!attr_bytes.empty()) {
        std::memcpy(out.data() + offset, attr_bytes.data(), attr_bytes.size());
        offset += attr_bytes.size();
    }
    if (!frame.body.empty()) {
        std::memcpy(out.data() + offset, frame.body.data(), frame.body.size());
        offset += frame.body.size();
    }
    if (trailer_bytes == 4) {
        uint32_t body_crc = compute_crc32(out.data() + kFrameHeaderBytes, body_total);
        write_u32_le(out.data() + offset, body_crc);
    }
    return out;
}

uint16_t WireReader::read_u16_le(const uint8_t* src) noexcept {
    return static_cast<uint16_t>(src[0]) |
           (static_cast<uint16_t>(src[1]) << 8);
}

uint32_t WireReader::read_u32_le(const uint8_t* src) noexcept {
    return static_cast<uint32_t>(src[0]) |
           (static_cast<uint32_t>(src[1]) << 8) |
           (static_cast<uint32_t>(src[2]) << 16) |
           (static_cast<uint32_t>(src[3]) << 24);
}

uint64_t WireReader::read_u64_le(const uint8_t* src) noexcept {
    uint64_t v = 0;
    for (size_t i = 0; i < 8; ++i) {
        v |= static_cast<uint64_t>(src[i]) << (i * 8);
    }
    return v;
}

Status WireReader::decode_header(const uint8_t* src, size_t len, FrameHeader& out) noexcept {
    if (!src || len < kFrameHeaderBytes) {
        return Status::error(StatusCode::Incomplete, "Need more header bytes");
    }
    FrameHeader hdr;
    hdr.magic = read_u32_le(src + 0);
    if (hdr.magic != kWireMagic) {
        return Status::error(StatusCode::CorruptFrame, "Bad wire magic");
    }
    hdr.version = src[4];
    if (hdr.version != kWireVersion) {
        return Status::error(StatusCode::CorruptFrame, "Unsupported wire version");
    }
    hdr.opcode = static_cast<Opcode>(src[5]);
    hdr.flags = read_u16_le(src + 6);
    hdr.stream_id = read_u32_le(src + 8);
    hdr.payload_length = read_u32_le(src + 12);
    hdr.header_crc = read_u32_le(src + 16);

    uint32_t expected_crc = compute_crc32(src, 16);
    if (hdr.header_crc != expected_crc) {
        return Status::error(StatusCode::ChecksumMismatch, "Header CRC mismatch");
    }

    out = hdr;
    return Status::ok();
}

Status WireReader::decode_attributes(const uint8_t* src, size_t len, uint16_t count,
                                     std::vector<FrameAttribute>& attrs_out, size_t& bytes_read) {
    attrs_out.clear();
    attrs_out.reserve(std::min<size_t>(count, 64));
    size_t pos = 0;

    for (uint16_t i = 0; i < count; ++i) {
        if (len - pos < 8) {
            return Status::error(StatusCode::CorruptFrame, "Truncated attribute header");
        }
        uint16_t tag = read_u16_le(src + pos + 0);
        uint16_t key_len = read_u16_le(src + pos + 2);
        uint32_t val_len = read_u32_le(src + pos + 4);
        pos += 8;

        if (key_len > len - pos) {
            return Status::error(StatusCode::CorruptFrame, "Truncated attribute key");
        }

        FrameAttribute attr;
        attr.tag = tag;
        attr.key.assign(reinterpret_cast<const char*>(src + pos), key_len);
        pos += key_len;

        if (val_len > 0) {
            if (pos >= len || val_len > 65536u) {
                return Status::error(StatusCode::CorruptFrame, "Invalid attribute value range");
            }
            attr.value.resize(val_len);
            std::memcpy(attr.value.data(), src + pos, val_len);
            pos += val_len;
        }

        attrs_out.push_back(std::move(attr));
    }

    bytes_read = pos;
    return Status::ok();
}

Status WireReader::decode_frame(const uint8_t* src, size_t len, WireFrame& out, size_t& consumed) {
    FrameHeader hdr;
    Status st = decode_header(src, len, hdr);
    if (!st) return st;

    size_t trailer_bytes = (hdr.flags & kFlagChecksumPresent) ? 4 : 0;
    size_t total_needed = kFrameHeaderBytes + static_cast<size_t>(hdr.payload_length) + trailer_bytes;
    if (len < total_needed) {
        return Status::error(StatusCode::Incomplete, "Incomplete frame payload");
    }

    const uint8_t* payload_ptr = src + kFrameHeaderBytes;
    size_t payload_rem = hdr.payload_length;

    if (trailer_bytes == 4) {
        uint32_t wire_crc = read_u32_le(payload_ptr + payload_rem);
        uint32_t actual_crc = compute_crc32(payload_ptr, payload_rem);
        if (wire_crc != actual_crc) {
            return Status::error(StatusCode::ChecksumMismatch, "Payload CRC mismatch");
        }
        out.trailer_crc = wire_crc;
    } else {
        out.trailer_crc = 0;
    }

    out.attributes.clear();
    if (hdr.flags & kFlagHasAttributes) {
        if (payload_rem < 2) {
            return Status::error(StatusCode::CorruptFrame, "Missing attribute count");
        }
        uint16_t attr_count = read_u16_le(payload_ptr);
        payload_ptr += 2;
        payload_rem -= 2;

        size_t attr_consumed = 0;
        st = decode_attributes(payload_ptr, payload_rem, attr_count, out.attributes, attr_consumed);
        if (!st) return st;
        if (attr_consumed > payload_rem) {
            return Status::error(StatusCode::CorruptFrame, "Attribute overflow");
        }
        payload_ptr += attr_consumed;
        payload_rem -= attr_consumed;
    }

    out.header = hdr;
    out.body.assign(payload_ptr, payload_ptr + payload_rem);
    consumed = total_needed;
    return Status::ok();
}

} // namespace meridian
