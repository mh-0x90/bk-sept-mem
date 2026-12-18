#include "meridian/common.hpp"
#include <algorithm>
#include <chrono>

namespace meridian {

RefBlock::RefBlock(size_t capacity)
    : storage_(capacity > 0 ? new uint8_t[capacity] : nullptr),
      capacity_(capacity),
      size_(0),
      refs_(1) {}

RefBlock::~RefBlock() {
    delete[] storage_;
}

void RefBlock::retain() noexcept {
    ++refs_;
}

void RefBlock::release() noexcept {
    if (--refs_ == 0) {
        delete this;
    }
}

SharedBuffer::SharedBuffer(size_t capacity)
    : block_(capacity > 0 ? new RefBlock(capacity) : nullptr) {}

SharedBuffer::SharedBuffer(const uint8_t* src, size_t len)
    : block_(len > 0 ? new RefBlock(len) : nullptr) {
    if (block_ && src && len > 0) {
        std::memcpy(block_->data(), src, len);
        block_->set_size(len);
    }
}

SharedBuffer::SharedBuffer(const SharedBuffer& other) noexcept
    : block_(other.block_) {
    if (block_) {
        block_->retain();
    }
}

SharedBuffer::SharedBuffer(SharedBuffer&& other) noexcept
    : block_(other.block_) {
    other.block_ = nullptr;
}

SharedBuffer& SharedBuffer::operator=(const SharedBuffer& other) noexcept {
    if (this != &other) {
        if (other.block_) {
            other.block_->retain();
        }
        if (block_) {
            block_->release();
        }
        block_ = other.block_;
    }
    return *this;
}

SharedBuffer& SharedBuffer::operator=(SharedBuffer&& other) noexcept {
    if (this != &other) {
        if (block_) {
            block_->release();
        }
        block_ = other.block_;
        other.block_ = nullptr;
    }
    return *this;
}

SharedBuffer::~SharedBuffer() {
    if (block_) {
        block_->release();
    }
}

uint8_t* SharedBuffer::writable_data() noexcept {
    if (!block_) return nullptr;
    if (block_->ref_count() > 1) {
        auto* fresh = new RefBlock(block_->capacity());
        if (block_->size() > 0) {
            std::memcpy(fresh->data(), block_->data(), block_->size());
            fresh->set_size(block_->size());
        }
        block_->release();
        block_ = fresh;
    }
    return block_->data();
}

const uint8_t* SharedBuffer::data() const noexcept {
    return block_ ? block_->data() : nullptr;
}

size_t SharedBuffer::size() const noexcept {
    return block_ ? block_->size() : 0;
}

size_t SharedBuffer::capacity() const noexcept {
    return block_ ? block_->capacity() : 0;
}

void SharedBuffer::resize(size_t n) noexcept {
    if (block_) {
        writable_data();
        block_->set_size(n);
    }
}

uint32_t compute_crc32(const uint8_t* data, size_t len) noexcept {
    uint32_t crc = 0xFFFFFFFFu;
    if (!data) return ~crc;
    for (size_t i = 0; i < len; ++i) {
        crc ^= static_cast<uint32_t>(data[i]);
        for (int b = 0; b < 8; ++b) {
            uint32_t mask = -(crc & 1u);
            crc = (crc >> 1) ^ (0xEDB88320u & mask);
        }
    }
    return ~crc;
}

uint64_t compute_fnv1a(const uint8_t* data, size_t len) noexcept {
    uint64_t hash = 14695981039346656037ULL;
    if (!data) return hash;
    for (size_t i = 0; i < len; ++i) {
        hash ^= static_cast<uint64_t>(data[i]);
        hash *= 1099511628211ULL;
    }
    return hash;
}

uint64_t compute_fnv1a_str(std::string_view sv) noexcept {
    return compute_fnv1a(reinterpret_cast<const uint8_t*>(sv.data()), sv.size());
}

void fill_digest_header(DigestHeader* out, const uint8_t* payload, size_t len,
                        uint64_t seq, uint16_t flags, std::string_view node_id) noexcept {
    if (!out) return;
    out->magic = 0x4D444753u;
    out->version = 1;
    out->flags = flags;
    out->crc32 = compute_crc32(payload, len);
    out->payload_bytes = static_cast<uint32_t>(len);
    out->sequence_no = seq;

    auto now = std::chrono::steady_clock::now().time_since_epoch();
    out->epoch_ms = static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(now).count());

    size_t copy_len = std::min(node_id.size(), sizeof(out->node_tag));
    if (copy_len > 0) {
        std::memcpy(out->node_tag, node_id.data(), copy_len);
    }
    if ((flags & 0x0001u) == 0) {
        if (copy_len < sizeof(out->node_tag)) {
            std::memset(out->node_tag + copy_len, 0, sizeof(out->node_tag) - copy_len);
        }
        std::memset(out->reserved, 0, sizeof(out->reserved));
    }
}

std::vector<uint8_t> serialize_digest_header(const DigestHeader& hdr) {
    std::vector<uint8_t> raw(sizeof(DigestHeader));
    std::memcpy(raw.data(), &hdr, sizeof(DigestHeader));
    return raw;
}

namespace {
constexpr char kHexDigits[] = "0123456789abcdef";
} // namespace

Status format_hex_fingerprint(const uint8_t* data, size_t len, std::string& out) {
    if (len > kMaxFingerprintBytes) {
        return Status::error(StatusCode::CapacityExceeded, "fingerprint input too long");
    }
    if (len > 0 && data == nullptr) {
        return Status::error(StatusCode::InvalidArgument, "null fingerprint input");
    }

    char scratch[kMaxFingerprintBytes * 3];
    char* wp = scratch;
    for (size_t i = 0; i < len; ++i) {
        if (i > 0) {
            *wp++ = ':';
        }
        *wp++ = kHexDigits[data[i] >> 4];
        *wp++ = kHexDigits[data[i] & 0x0Fu];
    }
    out.assign(scratch, static_cast<size_t>(wp - scratch));
    return Status::ok();
}

} // namespace meridian
