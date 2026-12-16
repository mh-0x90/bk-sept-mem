#pragma once

#include "meridian/common.hpp"
#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace meridian {

struct MultipartHeader {
    uint64_t transfer_id = 0;
    uint32_t total_parts = 0;
    uint32_t part_index = 0;
    uint32_t expected_crc = 0;
    Opcode target_opcode = Opcode::Put;
    std::string target_key;
};

class MultipartAssembler {
public:
    explicit MultipartAssembler(size_t max_streams = 128);
    ~MultipartAssembler();

    MultipartAssembler(const MultipartAssembler&) = delete;
    MultipartAssembler& operator=(const MultipartAssembler&) = delete;

    Status begin_transfer(uint64_t transfer_id, uint32_t total_parts,
                          uint32_t expected_crc, Opcode target_op, std::string_view key);
    Status push_part(uint64_t transfer_id, uint32_t part_index,
                     const uint8_t* data, size_t len);
    Status finalize_transfer(uint64_t transfer_id, Opcode& target_op_out,
                             std::string& key_out, std::vector<uint8_t>& assembled_out);
    bool abort_transfer(uint64_t transfer_id) noexcept;
    void clear_all() noexcept;

    size_t active_transfers() const noexcept { return active_.size(); }

private:
    struct PartChunk {
        uint8_t* data = nullptr;
        size_t length = 0;
        bool present = false;
    };

    struct AssemblyState {
        uint64_t transfer_id = 0;
        uint32_t total_parts = 0;
        uint32_t received_parts = 0;
        uint32_t expected_crc = 0;
        Opcode target_op = Opcode::Put;
        std::string target_key;
        PartChunk* parts = nullptr;
    };

    static void free_state_buffers(AssemblyState& st) noexcept;

    size_t max_streams_;
    std::unordered_map<uint64_t, AssemblyState> active_;
};

} // namespace meridian
