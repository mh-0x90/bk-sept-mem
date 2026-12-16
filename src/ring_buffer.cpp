#include "meridian/ring_buffer.hpp"
#include <algorithm>

namespace meridian {

RingBuffer::RingBuffer(size_t capacity)
    : buf_(nullptr),
      capacity_(std::max<size_t>(capacity, 64)),
      head_(0),
      tail_(0),
      size_(0) {
    buf_ = new uint8_t[capacity_];
}

RingBuffer::~RingBuffer() {
    delete[] buf_;
}

RingBuffer::RingBuffer(RingBuffer&& other) noexcept
    : buf_(other.buf_),
      capacity_(other.capacity_),
      head_(other.head_),
      tail_(other.tail_),
      size_(other.size_) {
    other.buf_ = nullptr;
    other.capacity_ = 0;
    other.head_ = 0;
    other.tail_ = 0;
    other.size_ = 0;
}

RingBuffer& RingBuffer::operator=(RingBuffer&& other) noexcept {
    if (this != &other) {
        delete[] buf_;
        buf_ = other.buf_;
        capacity_ = other.capacity_;
        head_ = other.head_;
        tail_ = other.tail_;
        size_ = other.size_;

        other.buf_ = nullptr;
        other.capacity_ = 0;
        other.head_ = 0;
        other.tail_ = 0;
        other.size_ = 0;
    }
    return *this;
}

void RingBuffer::write_unchecked(const uint8_t* src, size_t len) noexcept {
    size_t first_chunk = std::min(len, capacity_ - tail_);
    std::memcpy(buf_ + tail_, src, first_chunk);
    if (first_chunk < len) {
        std::memcpy(buf_, src + first_chunk, len - first_chunk);
    }
    tail_ = (tail_ + len) % capacity_;
    size_ += len;
}

void RingBuffer::read_unchecked(uint8_t* dst, size_t len, size_t start_pos) const noexcept {
    size_t pos = start_pos % capacity_;
    size_t first_chunk = std::min(len, capacity_ - pos);
    std::memcpy(dst, buf_ + pos, first_chunk);
    if (first_chunk < len) {
        std::memcpy(dst + first_chunk, buf_, len - first_chunk);
    }
}

bool RingBuffer::write(const uint8_t* src, size_t len) noexcept {
    if (len == 0) return true;
    if (!src || !buf_ || len > writable_bytes()) {
        return false;
    }
    write_unchecked(src, len);
    return true;
}

size_t RingBuffer::read(uint8_t* dst, size_t max_len) noexcept {
    if (!dst || !buf_ || max_len == 0 || size_ == 0) {
        return 0;
    }
    size_t to_read = std::min(max_len, size_);
    read_unchecked(dst, to_read, head_);
    head_ = (head_ + to_read) % capacity_;
    size_ -= to_read;
    return to_read;
}

size_t RingBuffer::peek(uint8_t* dst, size_t max_len, size_t offset) const noexcept {
    if (!dst || !buf_ || max_len == 0 || offset >= size_) {
        return 0;
    }
    size_t avail = size_ - offset;
    size_t to_copy = std::min(max_len, avail);
    read_unchecked(dst, to_copy, head_ + offset);
    return to_copy;
}

bool RingBuffer::consume(size_t len) noexcept {
    if (len > size_) return false;
    head_ = (head_ + len) % capacity_;
    size_ -= len;
    if (size_ == 0) {
        head_ = 0;
        tail_ = 0;
    }
    return true;
}

void RingBuffer::clear() noexcept {
    head_ = 0;
    tail_ = 0;
    size_ = 0;
}

} // namespace meridian
