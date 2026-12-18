#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

namespace meridian {

enum class StatusCode : uint8_t {
    Ok = 0,
    InvalidArgument = 1,
    NotFound = 2,
    CapacityExceeded = 3,
    CorruptFrame = 4,
    ChecksumMismatch = 5,
    AuthRejected = 6,
    TypeMismatch = 7,
    Incomplete = 8,
    InternalError = 9
};

struct Status {
    StatusCode code = StatusCode::Ok;
    std::string detail;

    static Status ok() { return Status{StatusCode::Ok, {}}; }
    static Status error(StatusCode c, std::string msg = {}) {
        return Status{c, std::move(msg)};
    }
    bool is_ok() const noexcept { return code == StatusCode::Ok; }
    explicit operator bool() const noexcept { return is_ok(); }
};

enum class RecordKind : uint8_t {
    Empty = 0,
    Blob = 1,
    Metric = 2,
    Stream = 3,
    Control = 4
};

enum class Opcode : uint8_t {
    Ping = 0x01,
    Pong = 0x02,
    Put = 0x10,
    Get = 0x11,
    Erase = 0x12,
    Publish = 0x20,
    Subscribe = 0x21,
    Unsubscribe = 0x22,
    SeriesAppend = 0x30,
    SeriesQuery = 0x31,
    MultipartChunk = 0x40,
    MultipartCommit = 0x41,
    SnapshotExport = 0x50,
    SnapshotImport = 0x51,
    BatchExec = 0x60
};

struct ByteSlice {
    const uint8_t* data = nullptr;
    size_t size = 0;

    bool empty() const noexcept { return size == 0 || data == nullptr; }
    std::string_view as_view() const noexcept {
        if (!data || size == 0) return {};
        return std::string_view(reinterpret_cast<const char*>(data), size);
    }
};

struct MutableSlice {
    uint8_t* data = nullptr;
    size_t size = 0;
};

struct DigestHeader {
    uint32_t magic;
    uint16_t version;
    uint16_t flags;
    uint32_t crc32;
    uint32_t payload_bytes;
    uint64_t sequence_no;
    uint64_t epoch_ms;
    uint8_t node_tag[16];
    uint8_t reserved[16];
};

class RefBlock {
public:
    explicit RefBlock(size_t capacity);
    void retain() noexcept;
    void release() noexcept;

    uint8_t* data() noexcept { return storage_; }
    const uint8_t* data() const noexcept { return storage_; }
    size_t capacity() const noexcept { return capacity_; }
    size_t size() const noexcept { return size_; }
    void set_size(size_t n) noexcept { size_ = (n <= capacity_) ? n : capacity_; }
    uint32_t ref_count() const noexcept { return refs_; }

private:
    ~RefBlock();
    uint8_t* storage_ = nullptr;
    size_t capacity_ = 0;
    size_t size_ = 0;
    uint32_t refs_ = 1;
};

class SharedBuffer {
public:
    SharedBuffer() = default;
    explicit SharedBuffer(size_t capacity);
    SharedBuffer(const uint8_t* src, size_t len);
    SharedBuffer(const SharedBuffer& other) noexcept;
    SharedBuffer(SharedBuffer&& other) noexcept;
    SharedBuffer& operator=(const SharedBuffer& other) noexcept;
    SharedBuffer& operator=(SharedBuffer&& other) noexcept;
    ~SharedBuffer();

    uint8_t* writable_data() noexcept;
    const uint8_t* data() const noexcept;
    size_t size() const noexcept;
    size_t capacity() const noexcept;
    void resize(size_t n) noexcept;
    bool valid() const noexcept { return block_ != nullptr; }
    ByteSlice slice() const noexcept { return ByteSlice{data(), size()}; }

private:
    RefBlock* block_ = nullptr;
};

uint32_t compute_crc32(const uint8_t* data, size_t len) noexcept;
uint64_t compute_fnv1a(const uint8_t* data, size_t len) noexcept;
uint64_t compute_fnv1a_str(std::string_view sv) noexcept;
void fill_digest_header(DigestHeader* out, const uint8_t* payload, size_t len,
                        uint64_t seq, uint16_t flags, std::string_view node_id) noexcept;
std::vector<uint8_t> serialize_digest_header(const DigestHeader& hdr);

static constexpr size_t kMaxFingerprintBytes = 32;

// Renders up to kMaxFingerprintBytes bytes as colon-separated lowercase hex
// ("de:ad:be:ef"), e.g. for logging digests and node tags.
Status format_hex_fingerprint(const uint8_t* data, size_t len, std::string& out);

} // namespace meridian
