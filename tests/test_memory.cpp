#include "test_framework.hpp"
#include "meridian/arena.hpp"
#include "meridian/common.hpp"
#include "meridian/ring_buffer.hpp"
#include "meridian/slab_cache.hpp"
#include <cstring>
#include <string>
#include <vector>

using namespace meridian;

MERIDIAN_TEST(arena_pool_alignments_and_reset) {
    ArenaOptions opts;
    opts.default_block_size = 4096;
    opts.zero_on_reset = true;
    ArenaPool pool(opts);

    uint8_t* p1 = pool.alloc(17, 8);
    uint8_t* p2 = pool.alloc(64, 64);
    uint8_t* p3 = pool.alloc(5000, 32);

    MERIDIAN_ASSERT(p1 != nullptr);
    MERIDIAN_ASSERT(p2 != nullptr);
    MERIDIAN_ASSERT(p3 != nullptr);
    MERIDIAN_ASSERT((reinterpret_cast<uintptr_t>(p1) % 8) == 0);
    MERIDIAN_ASSERT((reinterpret_cast<uintptr_t>(p2) % 64) == 0);
    MERIDIAN_ASSERT((reinterpret_cast<uintptr_t>(p3) % 32) == 0);

    char* copy = pool.dup_string("meridian-telemetry");
    MERIDIAN_ASSERT(copy != nullptr);
    MERIDIAN_ASSERT(std::strcmp(copy, "meridian-telemetry") == 0);

    {
        ScopedDetachedBuffer detached(&pool, 256);
        MERIDIAN_ASSERT(detached.valid());
        MERIDIAN_ASSERT(pool.detached_count() == 1);
        std::memset(detached.data(), 0x5A, detached.size());
    }
    MERIDIAN_ASSERT(pool.detached_count() == 0);

    pool.reset();
    MERIDIAN_ASSERT(pool.bytes_used() == 0);
}

MERIDIAN_TEST(shared_buffer_cow_semantics) {
    const uint8_t sample[] = {10, 20, 30, 40, 50};
    SharedBuffer a(sample, sizeof(sample));
    SharedBuffer b = a;

    MERIDIAN_ASSERT(a.size() == 5);
    MERIDIAN_ASSERT(b.size() == 5);
    MERIDIAN_ASSERT(a.data() == b.data());

    uint8_t* w = b.writable_data();
    w[0] = 99;
    MERIDIAN_ASSERT(a.data()[0] == 10);
    MERIDIAN_ASSERT(b.data()[0] == 99);
}

MERIDIAN_TEST(slab_cache_lru_and_aligned_blocks) {
    SlabOptions opts;
    opts.min_class_bytes = 64;
    opts.max_class_bytes = 4096;
    opts.max_cached_entries = 4;
    SlabCache cache(opts);

    for (int i = 0; i < 6; ++i) {
        std::string k = "item-" + std::to_string(i);
        std::string v = "payload-" + std::to_string(i * 10);
        Status st = cache.put(k, reinterpret_cast<const uint8_t*>(v.data()), v.size(), i + 1);
        MERIDIAN_ASSERT(st.is_ok());
    }

    MERIDIAN_ASSERT(cache.size() == 4);
    MERIDIAN_ASSERT(cache.evictions() == 2);
    MERIDIAN_ASSERT(cache.find("item-0") == nullptr);
    MERIDIAN_ASSERT(cache.find("item-5") != nullptr);

    uint8_t* aligned = cache.reserve_aligned(512, 64);
    MERIDIAN_ASSERT(aligned != nullptr);
    MERIDIAN_ASSERT((reinterpret_cast<uintptr_t>(aligned) % 64) == 0);
    std::memset(aligned, 0xAB, 512);
    cache.free_aligned(aligned);
}

MERIDIAN_TEST(ring_buffer_wraparound) {
    RingBuffer rb(128);
    std::vector<uint8_t> chunk_a(90, 0x11);
    std::vector<uint8_t> chunk_b(70, 0x22);
    std::vector<uint8_t> out(90, 0);

    MERIDIAN_ASSERT(rb.write(chunk_a.data(), chunk_a.size()));
    MERIDIAN_ASSERT(rb.read(out.data(), 60) == 60);
    MERIDIAN_ASSERT(rb.readable_bytes() == 30);

    MERIDIAN_ASSERT(rb.write(chunk_b.data(), chunk_b.size()));
    MERIDIAN_ASSERT(rb.readable_bytes() == 100);

    std::vector<uint8_t> tail(100, 0);
    MERIDIAN_ASSERT(rb.read(tail.data(), 100) == 100);
    for (size_t i = 0; i < 30; ++i) MERIDIAN_ASSERT(tail[i] == 0x11);
    for (size_t i = 30; i < 100; ++i) MERIDIAN_ASSERT(tail[i] == 0x22);
    MERIDIAN_ASSERT(rb.empty());
}
