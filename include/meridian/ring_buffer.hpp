#pragma once

#include "meridian/common.hpp"
#include <cstddef>
#include <cstdint>

namespace meridian {

class RingBuffer {
public:
    explicit RingBuffer(size_t capacity = 65536);
    ~RingBuffer();

    RingBuffer(const RingBuffer&) = delete;
    RingBuffer& operator=(const RingBuffer&) = delete;
    RingBuffer(RingBuffer&& other) noexcept;
    RingBuffer& operator=(RingBuffer&& other) noexcept;

    bool write(const uint8_t* src, size_t len) noexcept;
    size_t read(uint8_t* dst, size_t max_len) noexcept;
    size_t peek(uint8_t* dst, size_t max_len, size_t offset = 0) const noexcept;
    bool consume(size_t len) noexcept;
    void clear() noexcept;

    size_t readable_bytes() const noexcept { return size_; }
    size_t writable_bytes() const noexcept { return capacity_ - size_; }
    size_t capacity() const noexcept { return capacity_; }
    bool empty() const noexcept { return size_ == 0; }
    bool full() const noexcept { return size_ == capacity_; }

private:
    void write_unchecked(const uint8_t* src, size_t len) noexcept;
    void read_unchecked(uint8_t* dst, size_t len, size_t start_pos) const noexcept;

    uint8_t* buf_ = nullptr;
    size_t capacity_ = 0;
    size_t head_ = 0;
    size_t tail_ = 0;
    size_t size_ = 0;
};

} // namespace meridian
