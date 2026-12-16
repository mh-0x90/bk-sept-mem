#pragma once

#include "meridian/common.hpp"
#include "meridian/config.hpp"
#include <cstddef>
#include <cstdint>
#include <vector>

namespace meridian {

class ArenaPool {
public:
    explicit ArenaPool(ArenaOptions opts = {});
    ~ArenaPool();

    ArenaPool(const ArenaPool&) = delete;
    ArenaPool& operator=(const ArenaPool&) = delete;
    ArenaPool(ArenaPool&& other) noexcept;
    ArenaPool& operator=(ArenaPool&& other) noexcept;

    uint8_t* alloc(size_t bytes, size_t alignment = alignof(std::max_align_t));
    char* dup_string(std::string_view sv);

    uint8_t* allocate_detached(size_t bytes);
    void release_detached(uint8_t* ptr) noexcept;

    void reset() noexcept;

    size_t total_allocated() const noexcept { return total_allocated_; }
    size_t bytes_used() const noexcept { return bytes_used_; }
    size_t block_count() const noexcept { return blocks_.size(); }
    size_t detached_count() const noexcept { return detached_active_; }

private:
    struct Block {
        uint8_t* base = nullptr;
        size_t capacity = 0;
        size_t offset = 0;
    };

    bool add_block(size_t min_bytes);

    ArenaOptions opts_;
    std::vector<Block> blocks_;
    size_t current_index_ = 0;
    size_t total_allocated_ = 0;
    size_t bytes_used_ = 0;
    size_t detached_active_ = 0;
};

class ScopedDetachedBuffer {
public:
    ScopedDetachedBuffer() = default;
    ScopedDetachedBuffer(ArenaPool* pool, size_t bytes);
    ~ScopedDetachedBuffer();

    ScopedDetachedBuffer(const ScopedDetachedBuffer&) = delete;
    ScopedDetachedBuffer& operator=(const ScopedDetachedBuffer&) = delete;

    ScopedDetachedBuffer(ScopedDetachedBuffer&& other) noexcept;
    ScopedDetachedBuffer& operator=(ScopedDetachedBuffer&& other) noexcept;

    uint8_t* data() noexcept { return ptr_; }
    const uint8_t* data() const noexcept { return ptr_; }
    size_t size() const noexcept { return size_; }
    bool valid() const noexcept { return ptr_ != nullptr; }

    uint8_t* detach() noexcept;
    void reset_now() noexcept;

private:
    ArenaPool* pool_ = nullptr;
    uint8_t* ptr_ = nullptr;
    size_t size_ = 0;
    bool owned_ = false;
};

} // namespace meridian
