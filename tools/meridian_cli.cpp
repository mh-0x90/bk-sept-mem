#include "meridian/broker.hpp"
#include <chrono>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace {

int run_config_check(const std::string& path) {
    std::ifstream ifs(path);
    if (!ifs) {
        std::cerr << "Failed to open config file: " << path << "\n";
        return 1;
    }
    std::ostringstream buffer;
    buffer << ifs.rdbuf();

    meridian::BrokerConfig cfg;
    meridian::Status st = meridian::BrokerConfig::parse_text(buffer.str(), cfg);
    if (!st) {
        std::cerr << "Config parse error: " << st.detail << "\n";
        return 1;
    }
    std::cout << cfg.to_text();
    return 0;
}

int run_throughput_probe(size_t iterations) {
    meridian::BrokerConfig cfg;
    cfg.slab.max_cached_entries = 1024;
    meridian::Broker broker(cfg);

    uint64_t sid = broker.open_session();
    auto t0 = std::chrono::steady_clock::now();

    for (size_t i = 0; i < iterations; ++i) {
        std::string key = "sensor/rack-" + std::to_string(i % 64) + "/temp";
        std::string val = "sample=" + std::to_string(i);

        meridian::WireFrame put_req;
        put_req.header.opcode = meridian::Opcode::Put;
        put_req.header.flags = meridian::kFlagChecksumPresent;
        put_req.header.stream_id = static_cast<uint32_t>(i + 1);

        meridian::FrameAttribute kattr;
        kattr.tag = 1;
        kattr.key = "key";
        kattr.value.assign(key.begin(), key.end());
        put_req.attributes.push_back(std::move(kattr));
        put_req.body.assign(val.begin(), val.end());

        std::vector<uint8_t> wire_in = meridian::WireWriter::encode_frame(put_req);
        std::vector<uint8_t> wire_out;
        meridian::Status st = broker.process_session_traffic(
            sid, wire_in.data(), wire_in.size(), wire_out);
        if (!st) {
            std::cerr << "Traffic failure at iteration " << i << ": " << st.detail << "\n";
            return 1;
        }
    }

    auto t1 = std::chrono::steady_clock::now();
    double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();

    std::vector<uint8_t> snap;
    meridian::Status sst = broker.snapshots().export_snapshot(broker.storage(), snap);
    if (!sst) {
        std::cerr << "Snapshot export failed: " << sst.detail << "\n";
        return 1;
    }

    std::cout << "Completed " << iterations << " frames in " << ms << " ms ("
              << broker.storage().record_count() << " keys, snapshot "
              << snap.size() << " bytes)\n";
    broker.close_session(sid);
    return 0;
}

void print_usage(const char* prog) {
    std::cout << "Usage: " << prog << " <command> [args]\n"
              << "Commands:\n"
              << "  probe [count]       Run local wire-frame throughput probe\n"
              << "  check-config <file> Parse and print normalized broker configuration\n"
              << "  default-config      Emit default broker configuration\n";
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        print_usage(argv[0]);
        return 1;
    }

    std::string cmd = argv[1];
    if (cmd == "default-config") {
        meridian::BrokerConfig cfg;
        cfg.sanitize();
        std::cout << cfg.to_text();
        return 0;
    }
    if (cmd == "check-config") {
        if (argc < 3) {
            std::cerr << "Missing config file path\n";
            return 1;
        }
        return run_config_check(argv[2]);
    }
    if (cmd == "probe") {
        size_t count = 1000;
        if (argc >= 3) {
            count = static_cast<size_t>(std::strtoull(argv[2], nullptr, 10));
            if (count == 0) count = 1000;
        }
        return run_throughput_probe(count);
    }

    print_usage(argv[0]);
    return 1;
}
