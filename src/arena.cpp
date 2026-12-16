#include "meridian/arena.hpp"
#include <algorithm>
#include <cstdint>
#include <cstdlib>

namespace meridian {

namespace {

static constexpr uint32_t kDetachedMagic = 0x41524E44u;

struct DetachedHeader {
    uint32_t magic;
    uint32_t reserved;
    size_t byte_len;
};

} // namespace

ArenaPool::ArenaPool(ArenaOptions opts) : opts_(opts) {
    opts_.default_block_size = std::clamp<size_t>(opts_.default_block_size, 4096, 16 * 1024 * 1024);
    opts_.max_block_size = std::clamp<size_t>(opts_.max_block_size, opts_.default_block_size, 64 * 1024 * 1024);
    opts_.max_total_bytes = std::clamp<size_t>(opts_.max_total_bytes, opts_.max_block_size, 512 * 1024 * 1024);
}

ArenaPool::~ArenaPool() {
    for (auto& blk : blocks_) {
        delete[] blk.base;
    }
}

ArenaPool::ArenaPool(ArenaPool&& other) noexcept
    : opts_(other.opts_),
      blocks_(std::move(other.blocks_)),
      current_index_(other.current_index_),
      total_allocated_(other.total_allocated_),
      bytes_used_(other.bytes_used_),
      detached_active_(other.detached_active_) {
    other.current_index_ = 0;
    other.total_allocated_ = 0;
    other.bytes_used_ = 0;
    other.detached_active_ = 0;
}

ArenaPool& ArenaPool::operator=(ArenaPool&& other) noexcept {
    if (this != &other) {
        for (auto& blk : blocks_) {
            delete[] blk.base;
        }
        opts_ = other.opts_;
        blocks_ = std::move(other.blocks_);
        current_index_ = other.current_index_;
        total_allocated_ = other.total_allocated_;
        bytes_used_ = other.bytes_used_;
        detached_active_ = other.detached_active_;

        other.current_index_ = 0;
        other.total_allocated_ = 0;
        other.bytes_used_ = 0;
        other.detached_active_ = 0;
    }
    return *this;
}

bool ArenaPool::add_block(size_t min_bytes) {
    if (min_bytes > opts_.max_block_size) {
        return false;
    }
    size_t alloc_size = std::max(opts_.default_block_size, min_bytes);
    if (alloc_size > opts_.max_block_size) {
        alloc_size = opts_.max_block_size;
    }
    if (total_allocated_ + alloc_size > opts_.max_total_bytes) {
        return false;
    }

    auto* mem = new (std::nothrow) uint8_t[alloc_size];
    if (!mem) {
        return false;
    }

    blocks_.push_back(Block{mem, alloc_size, 0});
    current_index_ = blocks_.size() - 1;
    total_allocated_ += alloc_size;
    return true;
}

uint8_t* ArenaPool::alloc(size_t bytes, size_t alignment) {
    if (bytes == 0) bytes = 1;
    if (alignment == 0 || (alignment & (alignment - 1)) != 0 || alignment > 4096) {
        return nullptr;
    }
    if (bytes > opts_.max_block_size - alignment) {
        return nullptr;
    }

    while (current_index_ < blocks_.size()) {
        Block& blk = blocks_[current_index_];
        uintptr_t base_addr = reinterpret_cast<uintptr_t>(blk.base);
        uintptr_t curr_addr = base_addr + blk.offset;
        uintptr_t aligned_addr = (curr_addr + (alignment - 1)) & ~(alignment - 1);
        size_t pad = static_cast<size_t>(aligned_addr - curr_addr);

        if (blk.capacity - blk.offset >= pad + bytes) {
            blk.offset += pad + bytes;
            bytes_used_ += pad + bytes;
            return reinterpret_cast<uint8_t*>(aligned_addr);
        }
        ++current_index_;
    }

    if (!add_block(bytes + alignment)) {
        return nullptr;
    }

    Block& blk = blocks_[current_index_];
    uintptr_t base_addr = reinterpret_cast<uintptr_t>(blk.base);
    uintptr_t aligned_addr = (base_addr + (alignment - 1)) & ~(alignment - 1);
    size_t pad = static_cast<size_t>(aligned_addr - base_addr);
    blk.offset = pad + bytes;
    bytes_used_ += pad + bytes;
    return reinterpret_cast<uint8_t*>(aligned_addr);
}

char* ArenaPool::dup_string(std::string_view sv) {
    uint8_t* raw = alloc(sv.size() + 1, 1);
    if (!raw) return nullptr;
    if (!sv.empty()) {
        std::memcpy(raw, sv.data(), sv.size());
    }
    raw[sv.size()] = '\0';
    return reinterpret_cast<char*>(raw);
}

uint8_t* ArenaPool::allocate_detached(size_t bytes) {
    if (bytes == 0 || bytes > opts_.max_block_size) {
        return nullptr;
    }
    size_t total = sizeof(DetachedHeader) + bytes;
    if (total_allocated_ + total > opts_.max_total_bytes) {
        return nullptr;
    }
    auto* raw = new (std::nothrow) uint8_t[total];
    if (!raw) return nullptr;

    auto* hdr = reinterpret_cast<DetachedHeader*>(raw);
    hdr->magic = kDetachedMagic;
    hdr->reserved = 0;
    hdr->byte_len = bytes;

    total_allocated_ += total;
    ++detached_active_;
    return raw + sizeof(DetachedHeader);
}

void ArenaPool::release_detached(uint8_t* ptr) noexcept {
    if (!ptr) return;
    uint8_t* raw = ptr - sizeof(DetachedHeader);
    auto* hdr = reinterpret_cast<DetachedHeader*>(raw);
    size_t total = sizeof(DetachedHeader) + hdr->byte_len;
    if (total_allocated_ >= total) {
        total_allocated_ -= total;
    }
    if (detached_active_ > 0) {
        --detached_active_;
    }
    delete[] raw;
}

void ArenaPool::reset() noexcept {
    for (auto& blk : blocks_) {
        if (opts_.zero_on_reset && blk.offset > 0) {
            std::memset(blk.base, 0, blk.offset);
        }
        blk.offset = 0;
    }
    current_index_ = 0;
    bytes_used_ = 0;
}

ScopedDetachedBuffer::ScopedDetachedBuffer(ArenaPool* pool, size_t bytes)
    : pool_(pool),
      ptr_(pool ? pool->allocate_detached(bytes) : nullptr),
      size_(ptr_ ? bytes : 0),
      owned_(ptr_ != nullptr) {}

ScopedDetachedBuffer::~ScopedDetachedBuffer() {
    if (owned_ && pool_ && ptr_) {
        pool_->release_detached(ptr_);
    }
}

ScopedDetachedBuffer::ScopedDetachedBuffer(ScopedDetachedBuffer&& other) noexcept
    : pool_(other.pool_),
      ptr_(other.ptr_),
      size_(other.size_),
      owned_(other.owned_) {
    other.ptr_ = nullptr;
    other.size_ = 0;
    other.owned_ = false;
}

ScopedDetachedBuffer& ScopedDetachedBuffer::operator=(ScopedDetachedBuffer&& other) noexcept {
    if (this != &other) {
        if (owned_ && pool_ && ptr_) {
            pool_->release_detached(ptr_);
        }
        pool_ = other.pool_;
        ptr_ = other.ptr_;
        size_ = other.size_;
        owned_ = other.owned_;
        other.ptr_ = nullptr;
        other.size_ = 0;
        other.owned_ = false;
    }
    return *this;
}

uint8_t* ScopedDetachedBuffer::detach() noexcept {
    owned_ = false;
    uint8_t* p = ptr_;
    ptr_ = nullptr;
    size_ = 0;
    return p;
}

void ScopedDetachedBuffer::reset_now() noexcept {
    if (owned_ && pool_ && ptr_) {
        pool_->release_detached(ptr_);
    }
    ptr_ = nullptr;
    size_ = 0;
    owned_ = false;
}

} // namespace meridian
