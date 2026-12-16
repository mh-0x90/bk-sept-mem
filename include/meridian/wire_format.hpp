#pragma once

#include "meridian/common.hpp"
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace meridian {

static constexpr uint32_t kWireMagic = 0x4D52444E; // "MRDN"
static constexpr uint16_t kWireVersion = 1;
static constexpr size_t kFrameHeaderBytes = 20;

enum FrameFlags : uint16_t {
    kFlagNone = 0x0000,
    kFlagCompressed = 0x0001,
    kFlagHasAttributes = 0x0002,
    kFlagChecksumPresent = 0x0004,
    kFlagBatch = 0x0008,
    kFlagUrgent = 0x0010
};

struct FrameHeader {
    uint32_t magic = kWireMagic;
    uint8_t version = 1;
    Opcode opcode = Opcode::Ping;
    uint16_t flags = kFlagNone;
    uint32_t stream_id = 0;
    uint32_t payload_length = 0;
    uint32_t header_crc = 0;
};

struct FrameAttribute {
    uint16_t tag = 0;
    std::string key;
    std::vector<uint8_t> value;
};

struct WireFrame {
    FrameHeader header;
    std::vector<FrameAttribute> attributes;
    std::vector<uint8_t> body;
    uint32_t trailer_crc = 0;
};

class WireWriter {
public:
    static void write_u16_le(uint8_t* dst, uint16_t v) noexcept;
    static void write_u32_le(uint8_t* dst, uint32_t v) noexcept;
    static void write_u64_le(uint8_t* dst, uint64_t v) noexcept;

    static std::vector<uint8_t> encode_frame(const WireFrame& frame);
    static void encode_header(const FrameHeader& hdr, uint8_t out[kFrameHeaderBytes]) noexcept;
};

class WireReader {
public:
    static uint16_t read_u16_le(const uint8_t* src) noexcept;
    static uint32_t read_u32_le(const uint8_t* src) noexcept;
    static uint64_t read_u64_le(const uint8_t* src) noexcept;

    static Status decode_header(const uint8_t* src, size_t len, FrameHeader& out) noexcept;
    static Status decode_frame(const uint8_t* src, size_t len, WireFrame& out, size_t& consumed);
    static Status decode_attributes(const uint8_t* src, size_t len, uint16_t count,
                                    std::vector<FrameAttribute>& attrs_out, size_t& bytes_read);
};

} // namespace meridian
