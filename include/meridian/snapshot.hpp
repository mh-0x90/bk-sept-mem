#pragma once

#include "meridian/common.hpp"
#include "meridian/storage_engine.hpp"
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace meridian {

static constexpr uint32_t kSnapshotMagic = 0x4D534E50; // "MSNP"

struct SnapshotImageHeader {
    uint32_t magic = kSnapshotMagic;
    uint16_t format_version = 1;
    uint16_t block_alignment = 64;
    uint32_t record_count = 0;
    uint64_t sequence = 0;
    uint32_t payload_crc = 0;
};

class SnapshotManager {
public:
    explicit SnapshotManager(std::string node_id = "meridian-node-01");

    Status export_snapshot(StorageEngine& engine, std::vector<uint8_t>& image_out) const;
    Status import_snapshot(const uint8_t* image, size_t len, StorageEngine& engine) const;
    Status build_manifest_frame(const StorageEngine& engine, uint16_t flags,
                                std::vector<uint8_t>& manifest_out) const;

private:
    size_t measure_serialized_blob(std::string_view key, size_t val_len) const noexcept;

    std::string node_id_;
};

} // namespace meridian
