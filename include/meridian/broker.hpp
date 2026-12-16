#pragma once

#include "meridian/codec.hpp"
#include "meridian/common.hpp"
#include "meridian/config.hpp"
#include "meridian/multipart.hpp"
#include "meridian/query_filter.hpp"
#include "meridian/radix_router.hpp"
#include "meridian/session.hpp"
#include "meridian/snapshot.hpp"
#include "meridian/storage_engine.hpp"
#include "meridian/timeseries.hpp"
#include "meridian/wal_journal.hpp"
#include "meridian/wire_format.hpp"
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace meridian {

class Broker {
public:
    explicit Broker(BrokerConfig cfg = {});
    ~Broker();

    Broker(const Broker&) = delete;
    Broker& operator=(const Broker&) = delete;

    uint64_t open_session();
    bool close_session(uint64_t session_id);
    ClientSession* get_session(uint64_t session_id) noexcept;

    Status process_session_traffic(uint64_t session_id, const uint8_t* raw_in, size_t len,
                                   std::vector<uint8_t>& raw_out);
    Status handle_frame(ClientSession& session, const WireFrame& req, WireFrame& resp);

    Status publish_message(std::string_view topic, const uint8_t* payload, size_t len,
                           size_t* delivered_count = nullptr);

    StorageEngine& storage() noexcept { return storage_; }
    const StorageEngine& storage() const noexcept { return storage_; }
    RadixRouter& router() noexcept { return router_; }
    TimeSeriesStore& timeseries() noexcept { return timeseries_; }
    WalJournal& wal() noexcept { return wal_; }
    SnapshotManager& snapshots() noexcept { return snapshots_; }
    MultipartAssembler& multipart() noexcept { return multipart_; }
    const BrokerConfig& config() const noexcept { return config_; }

private:
    Status handle_put(const WireFrame& req, WireFrame& resp);
    Status handle_get(const WireFrame& req, WireFrame& resp);
    Status handle_erase(const WireFrame& req, WireFrame& resp);
    Status handle_publish(const WireFrame& req, WireFrame& resp);
    Status handle_subscribe(ClientSession& session, const WireFrame& req, WireFrame& resp);
    Status handle_unsubscribe(ClientSession& session, const WireFrame& req, WireFrame& resp);
    Status handle_series_append(const WireFrame& req, WireFrame& resp);
    Status handle_series_query(const WireFrame& req, WireFrame& resp);
    Status handle_multipart_chunk(const WireFrame& req, WireFrame& resp);
    Status handle_multipart_commit(const WireFrame& req, WireFrame& resp);
    Status handle_snapshot_export(const WireFrame& req, WireFrame& resp);
    Status handle_snapshot_import(const WireFrame& req, WireFrame& resp);
    Status handle_batch_exec(ClientSession& session, const WireFrame& req, WireFrame& resp);

    static std::string extract_attr_string(const WireFrame& frame, std::string_view attr_key);
    static uint64_t extract_attr_u64(const WireFrame& frame, std::string_view attr_key, uint64_t def = 0);

    BrokerConfig config_;
    StorageEngine storage_;
    RadixRouter router_;
    TimeSeriesStore timeseries_;
    WalJournal wal_;
    SnapshotManager snapshots_;
    MultipartAssembler multipart_;
    std::unordered_map<uint64_t, std::unique_ptr<ClientSession>> sessions_;
    uint64_t next_session_id_ = 1;
};

} // namespace meridian
