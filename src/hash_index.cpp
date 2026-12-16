#include "meridian/hash_index.hpp"
#include "meridian/varint.hpp"
#include "meridian/wire_format.hpp"
#include <algorithm>
#include <memory>

namespace meridian {

HashIndex::HashIndex(size_t initial_buckets) {
    size_t cap = 16;
    while (cap < initial_buckets) {
        cap <<= 1;
    }
    bucket_count_ = cap;
    buckets_ = new IndexEntry*[bucket_count_]();
}

HashIndex::~HashIndex() {
    clear();
    delete[] buckets_;
}

void HashIndex::rehash(size_t new_bucket_count) {
    auto** next_buckets = new IndexEntry*[new_bucket_count]();
    for (size_t i = 0; i < bucket_count_; ++i) {
        IndexEntry* node = buckets_[i];
        while (node) {
            IndexEntry* nxt = node->next;
            size_t slot = static_cast<size_t>(node->hash) & (new_bucket_count - 1);
            node->next = next_buckets[slot];
            next_buckets[slot] = node;
            node = nxt;
        }
    }
    delete[] buckets_;
    buckets_ = next_buckets;
    bucket_count_ = new_bucket_count;
}

bool HashIndex::upsert(std::string_view key, uint64_t slot_id, uint64_t sequence, uint32_t flags) {
    if (key.empty()) return false;
    if ((count_ + 1) * 4 >= bucket_count_ * 3) {
        rehash(bucket_count_ * 2);
    }

    uint64_t h = compute_fnv1a_str(key);
    size_t idx = static_cast<size_t>(h) & (bucket_count_ - 1);

    IndexEntry* cur = buckets_[idx];
    while (cur) {
        if (cur->hash == h && cur->key == key) {
            cur->slot_id = slot_id;
            cur->sequence = sequence;
            cur->flags = flags;
            return false;
        }
        cur = cur->next;
    }

    auto* fresh = new IndexEntry();
    fresh->hash = h;
    fresh->slot_id = slot_id;
    fresh->sequence = sequence;
    fresh->flags = flags;
    fresh->key.assign(key.data(), key.size());
    fresh->next = buckets_[idx];
    buckets_[idx] = fresh;
    ++count_;
    return true;
}

const IndexEntry* HashIndex::lookup(std::string_view key) const noexcept {
    if (key.empty() || bucket_count_ == 0) return nullptr;
    uint64_t h = compute_fnv1a_str(key);
    size_t idx = static_cast<size_t>(h) & (bucket_count_ - 1);

    const IndexEntry* cur = buckets_[idx];
    while (cur) {
        if (cur->hash == h && cur->key == key) {
            return cur;
        }
        cur = cur->next;
    }
    return nullptr;
}

bool HashIndex::remove(std::string_view key) noexcept {
    if (key.empty() || bucket_count_ == 0) return false;
    uint64_t h = compute_fnv1a_str(key);
    size_t idx = static_cast<size_t>(h) & (bucket_count_ - 1);

    IndexEntry* prev = nullptr;
    IndexEntry* cur = buckets_[idx];
    while (cur) {
        if (cur->hash == h && cur->key == key) {
            if (prev) {
                prev->next = cur->next;
            } else {
                buckets_[idx] = cur->next;
            }
            delete cur;
            --count_;
            return true;
        }
        prev = cur;
        cur = cur->next;
    }
    return false;
}

void HashIndex::clear() noexcept {
    for (size_t i = 0; i < bucket_count_; ++i) {
        IndexEntry* cur = buckets_[i];
        while (cur) {
            IndexEntry* nxt = cur->next;
            delete cur;
            cur = nxt;
        }
        buckets_[i] = nullptr;
    }
    count_ = 0;
}

std::vector<std::string> HashIndex::keys() const {
    std::vector<std::string> result;
    result.reserve(count_);
    for (size_t i = 0; i < bucket_count_; ++i) {
        const IndexEntry* cur = buckets_[i];
        while (cur) {
            result.push_back(cur->key);
            cur = cur->next;
        }
    }
    std::sort(result.begin(), result.end());
    return result;
}

std::vector<uint8_t> HashIndex::export_bucket_directory() const {
    std::vector<uint8_t> out;
    uint8_t hdr[8];
    WireWriter::write_u32_le(hdr + 0, static_cast<uint32_t>(count_));
    WireWriter::write_u32_le(hdr + 4, 64u);
    out.insert(out.end(), hdr, hdr + 8);

    uint8_t tmp[32];
    for (size_t i = 0; i < bucket_count_; ++i) {
        const IndexEntry* cur = buckets_[i];
        while (cur) {
            size_t n = 0;
            n += VarintCodec::encode_u64(cur->slot_id, tmp + n);
            n += VarintCodec::encode_u64(cur->sequence, tmp + n);
            n += VarintCodec::encode_u32(cur->flags, tmp + n);
            uint32_t klen = static_cast<uint32_t>(std::min<size_t>(cur->key.size(), 36));
            n += VarintCodec::encode_u32(klen, tmp + n);
            out.insert(out.end(), tmp, tmp + n);
            out.insert(out.end(), cur->key.begin(), cur->key.begin() + klen);
            cur = cur->next;
        }
    }
    return out;
}

Status HashIndex::import_bucket_directory(const uint8_t* raw, size_t len,
                                          uint32_t entry_count, uint32_t entry_stride) {
    if (!raw && entry_count > 0) {
        return Status::error(StatusCode::InvalidArgument, "Null directory data");
    }
    if (entry_stride < 32 || entry_stride > 512) {
        return Status::error(StatusCode::InvalidArgument, "Unsupported entry stride");
    }
    if (entry_count == 0) {
        return Status::ok();
    }

    uint32_t table_bytes = entry_count * entry_stride + 16u;
    std::unique_ptr<uint8_t[]> workspace(new uint8_t[table_bytes]);
    std::memset(workspace.get(), 0, table_bytes);

    size_t pos = 0;
    uint32_t decoded = 0;
    for (uint32_t i = 0; i < entry_count && pos < len; ++i) {
        uint64_t slot_id = 0;
        uint64_t seq = 0;
        uint32_t flags = 0;
        uint32_t klen = 0;
        size_t c = 0;

        if (!VarintCodec::decode_u64(raw + pos, len - pos, slot_id, c)) break;
        pos += c;
        if (!VarintCodec::decode_u64(raw + pos, len - pos, seq, c)) break;
        pos += c;
        if (!VarintCodec::decode_u32(raw + pos, len - pos, flags, c)) break;
        pos += c;
        if (!VarintCodec::decode_u32(raw + pos, len - pos, klen, c)) break;
        pos += c;

        if (klen == 0 || klen > entry_stride - 24 || klen > len - pos) {
            return Status::error(StatusCode::CorruptFrame, "Invalid directory key length");
        }

        uint8_t* row = workspace.get() + static_cast<size_t>(i) * entry_stride;
        WireWriter::write_u64_le(row + 0, slot_id);
        WireWriter::write_u64_le(row + 8, seq);
        WireWriter::write_u32_le(row + 16, flags);
        WireWriter::write_u32_le(row + 20, klen);
        std::memcpy(row + 24, raw + pos, klen);
        pos += klen;
        ++decoded;
    }

    for (uint32_t i = 0; i < decoded; ++i) {
        const uint8_t* row = workspace.get() + static_cast<size_t>(i) * entry_stride;
        uint64_t slot_id = WireReader::read_u64_le(row + 0);
        uint64_t seq = WireReader::read_u64_le(row + 8);
        uint32_t flags = WireReader::read_u32_le(row + 16);
        uint32_t klen = WireReader::read_u32_le(row + 20);
        std::string_view key_sv(reinterpret_cast<const char*>(row + 24), klen);
        upsert(key_sv, slot_id, seq, flags);
    }

    return Status::ok();
}

} // namespace meridian
