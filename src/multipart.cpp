#include "meridian/multipart.hpp"

namespace meridian {

MultipartAssembler::MultipartAssembler(size_t max_streams)
    : max_streams_(max_streams == 0 ? 1 : max_streams) {}

MultipartAssembler::~MultipartAssembler() {
    clear_all();
}

void MultipartAssembler::free_state_buffers(AssemblyState& st) noexcept {
    if (!st.parts) return;
    for (uint32_t i = 0; i < st.total_parts; ++i) {
        delete[] st.parts[i].data;
        st.parts[i].data = nullptr;
        st.parts[i].length = 0;
        st.parts[i].present = false;
    }
    delete[] st.parts;
    st.parts = nullptr;
}

Status MultipartAssembler::begin_transfer(uint64_t transfer_id, uint32_t total_parts,
                                          uint32_t expected_crc, Opcode target_op,
                                          std::string_view key) {
    if (transfer_id == 0 || total_parts == 0 || total_parts > 4096 || key.empty()) {
        return Status::error(StatusCode::InvalidArgument, "Invalid multipart transfer header");
    }
    if (active_.find(transfer_id) == active_.end() && active_.size() >= max_streams_) {
        return Status::error(StatusCode::CapacityExceeded, "Multipart stream table full");
    }

    AssemblyState st;
    st.transfer_id = transfer_id;
    st.total_parts = total_parts;
    st.received_parts = 0;
    st.expected_crc = expected_crc;
    st.target_op = target_op;
    st.target_key.assign(key.data(), key.size());
    st.parts = new PartChunk[total_parts]();

    active_[transfer_id] = st;
    return Status::ok();
}

Status MultipartAssembler::push_part(uint64_t transfer_id, uint32_t part_index,
                                     const uint8_t* data, size_t len) {
    auto it = active_.find(transfer_id);
    if (it == active_.end()) {
        return Status::error(StatusCode::NotFound, "Transfer ID not registered");
    }
    AssemblyState& st = it->second;
    if (part_index >= st.total_parts) {
        return Status::error(StatusCode::InvalidArgument, "Part index out of range");
    }
    if (len > 1024 * 1024 || (len > 0 && !data)) {
        return Status::error(StatusCode::InvalidArgument, "Invalid part buffer");
    }

    PartChunk& slot = st.parts[part_index];
    if (slot.present) {
        delete[] slot.data;
        slot.data = nullptr;
        slot.length = 0;
    } else {
        ++st.received_parts;
    }

    if (len > 0) {
        slot.data = new uint8_t[len];
        std::memcpy(slot.data, data, len);
    }
    slot.length = len;
    slot.present = true;
    return Status::ok();
}

Status MultipartAssembler::finalize_transfer(uint64_t transfer_id, Opcode& target_op_out,
                                             std::string& key_out,
                                             std::vector<uint8_t>& assembled_out) {
    auto it = active_.find(transfer_id);
    if (it == active_.end()) {
        return Status::error(StatusCode::NotFound, "Transfer ID not found");
    }

    AssemblyState& st = it->second;
    if (st.received_parts != st.total_parts) {
        return Status::error(StatusCode::Incomplete, "Missing multipart segments");
    }

    size_t total_bytes = 0;
    for (uint32_t i = 0; i < st.total_parts; ++i) {
        if (!st.parts[i].present) {
            return Status::error(StatusCode::Incomplete, "Gap in multipart sequence");
        }
        total_bytes += st.parts[i].length;
    }

    assembled_out.resize(total_bytes);
    size_t offset = 0;
    for (uint32_t i = 0; i < st.total_parts; ++i) {
        if (st.parts[i].length > 0) {
            std::memcpy(assembled_out.data() + offset, st.parts[i].data, st.parts[i].length);
            offset += st.parts[i].length;
        }
    }

    uint32_t actual_crc = compute_crc32(assembled_out.data(), assembled_out.size());
    if (actual_crc != st.expected_crc) {
        assembled_out.clear();
        active_.erase(it);
        return Status::error(StatusCode::ChecksumMismatch, "Multipart assembled CRC mismatch");
    }

    target_op_out = st.target_op;
    key_out = st.target_key;
    free_state_buffers(st);
    active_.erase(it);
    return Status::ok();
}

bool MultipartAssembler::abort_transfer(uint64_t transfer_id) noexcept {
    auto it = active_.find(transfer_id);
    if (it == active_.end()) return false;
    free_state_buffers(it->second);
    active_.erase(it);
    return true;
}

void MultipartAssembler::clear_all() noexcept {
    for (auto& [id, st] : active_) {
        (void)id;
        free_state_buffers(st);
    }
    active_.clear();
}

} // namespace meridian
