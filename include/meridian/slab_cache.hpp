#pragma once

#include "meridian/common.hpp"
#include "meridian/config.hpp"
#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace meridian {

struct CacheSlot {
    std::string key;
    uint8_t* payload = nullptr;
    size_t payload_len = 0;
    size_t class_capacity = 0;
    uint64_t version = 0;
    uint64_t hits = 0;
    uint64_t last_access_tick = 0;
    uint32_t flags = 0;
    CacheSlot* prev = nullptr;
    CacheSlot* next = nullptr;
};

class SlabCache {
public:
    explicit SlabCache(SlabOptions opts = {});
    ~SlabCache();

    SlabCache(const SlabCache&) = delete;
    SlabCache& operator=(const SlabCache&) = delete;

    Status put(std::string_view key, const uint8_t* data, size_t len,
               uint64_t version, uint32_t flags = 0);
    CacheSlot* find(std::string_view key) noexcept;
    const CacheSlot* peek(std::string_view key) const noexcept;
    bool erase(std::string_view key) noexcept;
    size_t evict_lru(size_t count) noexcept;
    void clear() noexcept;

    uint8_t* reserve_aligned(size_t size, size_t alignment) noexcept;
    void free_aligned(uint8_t* aligned_ptr) noexcept;

    size_t size() const noexcept { return index_.size(); }
    size_t bytes_in_use() const noexcept { return bytes_in_use_; }
    uint64_t evictions() const noexcept { return eviction_count_; }

private:
    struct FreeChunk {
        FreeChunk* next = nullptr;
    };

    size_t select_class_index(size_t len) const noexcept;
    size_t class_bytes_for(size_t idx) const noexcept;
    uint8_t* allocate_from_class(size_t idx);
    void return_to_class(size_t idx, uint8_t* ptr) noexcept;

    void link_front(CacheSlot* slot) noexcept;
    void unlink(CacheSlot* slot) noexcept;
    void destroy_slot(CacheSlot* slot) noexcept;

    SlabOptions opts_;
    std::vector<FreeChunk*> free_lists_;
    std::unordered_map<std::string, CacheSlot*> index_;
    CacheSlot* head_ = nullptr;
    CacheSlot* tail_ = nullptr;
    size_t bytes_in_use_ = 0;
    uint64_t tick_ = 0;
    uint64_t eviction_count_ = 0;
};

} // namespace meridian
