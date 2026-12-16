#pragma once

#include "meridian/common.hpp"
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace meridian {

struct IndexEntry {
    uint64_t hash = 0;
    uint64_t slot_id = 0;
    uint64_t sequence = 0;
    uint32_t flags = 0;
    std::string key;
    IndexEntry* next = nullptr;
};

class HashIndex {
public:
    explicit HashIndex(size_t initial_buckets = 64);
    ~HashIndex();

    HashIndex(const HashIndex&) = delete;
    HashIndex& operator=(const HashIndex&) = delete;

    bool upsert(std::string_view key, uint64_t slot_id, uint64_t sequence, uint32_t flags = 0);
    const IndexEntry* lookup(std::string_view key) const noexcept;
    bool remove(std::string_view key) noexcept;
    void clear() noexcept;

    Status import_bucket_directory(const uint8_t* raw, size_t len,
                                   uint32_t bucket_count, uint32_t entry_stride);
    std::vector<uint8_t> export_bucket_directory() const;

    size_t size() const noexcept { return count_; }
    size_t bucket_count() const noexcept { return bucket_count_; }
    std::vector<std::string> keys() const;

private:
    void rehash(size_t new_bucket_count);

    IndexEntry** buckets_ = nullptr;
    size_t bucket_count_ = 0;
    size_t count_ = 0;
};

} // namespace meridian
