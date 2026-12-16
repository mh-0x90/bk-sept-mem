#include "meridian/slab_cache.hpp"
#include <algorithm>
#include <new>

namespace meridian {

SlabCache::SlabCache(SlabOptions opts) : opts_(opts) {
    opts_.min_class_bytes = std::max<size_t>(opts_.min_class_bytes, sizeof(FreeChunk) * 2);
    size_t cls = 1;
    while (cls < opts_.min_class_bytes) {
        cls <<= 1;
    }
    opts_.min_class_bytes = cls;

    size_t max_cls = opts_.min_class_bytes;
    size_t count = 1;
    while (max_cls < opts_.max_class_bytes) {
        max_cls <<= 1;
        ++count;
    }
    opts_.max_class_bytes = max_cls;
    free_lists_.assign(count, nullptr);
}

SlabCache::~SlabCache() {
    clear();
    for (size_t i = 0; i < free_lists_.size(); ++i) {
        FreeChunk* node = free_lists_[i];
        while (node) {
            FreeChunk* nxt = node->next;
            delete[] reinterpret_cast<uint8_t*>(node);
            node = nxt;
        }
        free_lists_[i] = nullptr;
    }
}

size_t SlabCache::select_class_index(size_t len) const noexcept {
    size_t needed = std::max(len, opts_.min_class_bytes);
    size_t cap = opts_.min_class_bytes;
    size_t idx = 0;
    while (idx < free_lists_.size() && cap < needed) {
        cap <<= 1;
        ++idx;
    }
    return idx;
}

size_t SlabCache::class_bytes_for(size_t idx) const noexcept {
    return opts_.min_class_bytes << idx;
}

uint8_t* SlabCache::allocate_from_class(size_t idx) {
    if (idx >= free_lists_.size()) return nullptr;
    if (free_lists_[idx]) {
        FreeChunk* chunk = free_lists_[idx];
        free_lists_[idx] = chunk->next;
        return reinterpret_cast<uint8_t*>(chunk);
    }
    size_t cap = class_bytes_for(idx);
    return new (std::nothrow) uint8_t[cap];
}

void SlabCache::return_to_class(size_t idx, uint8_t* ptr) noexcept {
    if (!ptr) return;
    if (idx >= free_lists_.size()) {
        delete[] ptr;
        return;
    }
    auto* chunk = reinterpret_cast<FreeChunk*>(ptr);
    chunk->next = free_lists_[idx];
    free_lists_[idx] = chunk;
}

void SlabCache::link_front(CacheSlot* slot) noexcept {
    slot->prev = nullptr;
    slot->next = head_;
    if (head_) {
        head_->prev = slot;
    } else {
        tail_ = slot;
    }
    head_ = slot;
}

void SlabCache::unlink(CacheSlot* slot) noexcept {
    if (slot->prev) {
        slot->prev->next = slot->next;
    } else {
        head_ = slot->next;
    }
    if (slot->next) {
        slot->next->prev = slot->prev;
    } else {
        tail_ = slot->prev;
    }
    slot->prev = nullptr;
    slot->next = nullptr;
}

void SlabCache::destroy_slot(CacheSlot* slot) noexcept {
    if (!slot) return;
    if (slot->payload) {
        size_t idx = select_class_index(slot->class_capacity);
        if (bytes_in_use_ >= slot->class_capacity) {
            bytes_in_use_ -= slot->class_capacity;
        }
        return_to_class(idx, slot->payload);
        slot->payload = nullptr;
    }
    delete slot;
}

Status SlabCache::put(std::string_view key, const uint8_t* data, size_t len,
                      uint64_t version, uint32_t flags) {
    if (key.empty()) {
        return Status::error(StatusCode::InvalidArgument, "Empty cache key");
    }
    if (len > opts_.max_class_bytes) {
        return Status::error(StatusCode::CapacityExceeded, "Entry exceeds max slab class");
    }

    size_t cls_idx = select_class_index(len);
    size_t cls_cap = class_bytes_for(cls_idx);

    std::string key_str(key);
    auto it = index_.find(key_str);
    if (it != index_.end()) {
        CacheSlot* existing = it->second;
        if (existing->class_capacity != cls_cap) {
            uint8_t* next_mem = allocate_from_class(cls_idx);
            if (!next_mem) {
                return Status::error(StatusCode::InternalError, "Allocation failed");
            }
            size_t old_idx = select_class_index(existing->class_capacity);
            if (bytes_in_use_ >= existing->class_capacity) {
                bytes_in_use_ -= existing->class_capacity;
            }
            return_to_class(old_idx, existing->payload);
            existing->payload = next_mem;
            existing->class_capacity = cls_cap;
            bytes_in_use_ += cls_cap;
        }
        if (len > 0 && data) {
            std::memcpy(existing->payload, data, len);
        }
        existing->payload_len = len;
        existing->version = version;
        existing->flags = flags;
        existing->last_access_tick = ++tick_;
        unlink(existing);
        link_front(existing);
        return Status::ok();
    }

    while (index_.size() >= opts_.max_cached_entries ||
           bytes_in_use_ + cls_cap > opts_.max_total_bytes) {
        if (evict_lru(1) == 0) {
            return Status::error(StatusCode::CapacityExceeded, "Cache full");
        }
    }

    uint8_t* mem = allocate_from_class(cls_idx);
    if (!mem) {
        return Status::error(StatusCode::InternalError, "Slab allocation failed");
    }

    auto* slot = new CacheSlot();
    slot->key = std::move(key_str);
    slot->payload = mem;
    slot->payload_len = len;
    slot->class_capacity = cls_cap;
    slot->version = version;
    slot->hits = 0;
    slot->last_access_tick = ++tick_;
    slot->flags = flags;

    if (len > 0 && data) {
        std::memcpy(slot->payload, data, len);
    }

    bytes_in_use_ += cls_cap;
    link_front(slot);
    index_[slot->key] = slot;
    return Status::ok();
}

CacheSlot* SlabCache::find(std::string_view key) noexcept {
    auto it = index_.find(std::string(key));
    if (it == index_.end()) return nullptr;
    CacheSlot* slot = it->second;
    ++slot->hits;
    slot->last_access_tick = ++tick_;
    if (slot != head_) {
        unlink(slot);
        link_front(slot);
    }
    return slot;
}

const CacheSlot* SlabCache::peek(std::string_view key) const noexcept {
    auto it = index_.find(std::string(key));
    return (it == index_.end()) ? nullptr : it->second;
}

bool SlabCache::erase(std::string_view key) noexcept {
    auto it = index_.find(std::string(key));
    if (it == index_.end()) return false;
    CacheSlot* slot = it->second;
    index_.erase(it);
    unlink(slot);
    destroy_slot(slot);
    return true;
}

size_t SlabCache::evict_lru(size_t count) noexcept {
    size_t evicted = 0;
    while (evicted < count && tail_) {
        CacheSlot* victim = tail_;
        index_.erase(victim->key);
        unlink(victim);
        destroy_slot(victim);
        ++evicted;
        ++eviction_count_;
    }
    return evicted;
}

void SlabCache::clear() noexcept {
    CacheSlot* cur = head_;
    while (cur) {
        CacheSlot* nxt = cur->next;
        destroy_slot(cur);
        cur = nxt;
    }
    index_.clear();
    head_ = nullptr;
    tail_ = nullptr;
}

uint8_t* SlabCache::reserve_aligned(size_t size, size_t alignment) noexcept {
    if (size == 0 || alignment == 0 || (alignment & (alignment - 1)) != 0) {
        return nullptr;
    }
    size_t eff_align = std::max(alignment, alignof(void*));
    if (size > opts_.max_class_bytes || eff_align > opts_.max_class_bytes) {
        return nullptr;
    }
    size_t total = size + eff_align + sizeof(void*);
    if (total > opts_.max_class_bytes) {
        return nullptr;
    }

    uint8_t* raw = new (std::nothrow) uint8_t[total];
    if (!raw) return nullptr;

    uintptr_t start = reinterpret_cast<uintptr_t>(raw) + sizeof(void*);
    uintptr_t aligned = (start + (eff_align - 1)) & ~(eff_align - 1);
    void** back_ptr = reinterpret_cast<void**>(aligned - sizeof(void*));
    *back_ptr = raw;
    return reinterpret_cast<uint8_t*>(aligned);
}

void SlabCache::free_aligned(uint8_t* aligned_ptr) noexcept {
    if (!aligned_ptr) return;
    uintptr_t addr = reinterpret_cast<uintptr_t>(aligned_ptr);
    void* raw = *reinterpret_cast<void**>(addr - sizeof(void*));
    delete[] static_cast<uint8_t*>(raw);
}

} // namespace meridian
