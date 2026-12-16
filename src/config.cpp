#include "meridian/config.hpp"
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <sstream>

namespace meridian {

namespace {

std::string_view trim_ws(std::string_view sv) noexcept {
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.front()))) {
        sv.remove_prefix(1);
    }
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.back()))) {
        sv.remove_suffix(1);
    }
    return sv;
}

bool is_topic_char(char c) noexcept {
    return std::isalnum(static_cast<unsigned char>(c)) ||
           c == '-' || c == '_' || c == '.' || c == '*' || c == ':';
}

} // namespace

void BrokerConfig::sanitize() noexcept {
    if (node_id.empty()) {
        node_id = "meridian-default";
    }
    if (node_id.size() > 64) {
        node_id.resize(64);
    }
    if (listen_port == 0) {
        listen_port = 9470;
    }

    arena.default_block_size = std::clamp<size_t>(arena.default_block_size, 4096, 16 * 1024 * 1024);
    arena.max_block_size = std::clamp<size_t>(arena.max_block_size, arena.default_block_size, 64 * 1024 * 1024);
    arena.max_total_bytes = std::clamp<size_t>(arena.max_total_bytes, arena.max_block_size, 512 * 1024 * 1024);

    slab.min_class_bytes = std::clamp<size_t>(slab.min_class_bytes, 32, 512);
    slab.max_class_bytes = std::clamp<size_t>(slab.max_class_bytes, 512, 65536);
    slab.max_cached_entries = std::clamp<size_t>(slab.max_cached_entries, 4, 65536);

    router.max_segment_length = std::clamp<size_t>(router.max_segment_length, 8, 60);
    router.max_segments = std::clamp<size_t>(router.max_segments, 2, 16);
    if (router.delimiter == '\0') {
        router.delimiter = '/';
    }

    session.ring_capacity = std::clamp<size_t>(session.ring_capacity, 4096, 16 * 1024 * 1024);
    session.max_frame_payload = std::clamp<size_t>(session.max_frame_payload, 1024, 8 * 1024 * 1024);
    wal_max_record_bytes = std::clamp<size_t>(wal_max_record_bytes, 1024, static_cast<size_t>(256 * 1024));
    max_multipart_streams = std::clamp<size_t>(max_multipart_streams, 4, 4096);
}

Status BrokerConfig::parse_text(std::string_view content, BrokerConfig& out) {
    BrokerConfig parsed = out;
    size_t pos = 0;
    size_t line_no = 0;

    while (pos <= content.size()) {
        ++line_no;
        size_t nl = content.find('\n', pos);
        std::string_view line = (nl == std::string_view::npos)
                                    ? content.substr(pos)
                                    : content.substr(pos, nl - pos);
        pos = (nl == std::string_view::npos) ? content.size() + 1 : nl + 1;

        line = trim_ws(line);
        if (line.empty() || line.front() == '#') {
            continue;
        }

        size_t eq = line.find('=');
        if (eq == std::string_view::npos) {
            return Status::error(StatusCode::InvalidArgument,
                                 "Malformed config line " + std::to_string(line_no));
        }

        std::string_view key = trim_ws(line.substr(0, eq));
        std::string_view val = trim_ws(line.substr(eq + 1));
        if (key.empty()) {
            return Status::error(StatusCode::InvalidArgument, "Empty config key");
        }

        std::string val_str(val);
        char* endp = nullptr;

        if (key == "node_id") {
            parsed.node_id = val_str;
        } else if (key == "listen_port") {
            unsigned long v = std::strtoul(val_str.c_str(), &endp, 10);
            if (!endp || *endp != '\0' || v > 65535) {
                return Status::error(StatusCode::InvalidArgument, "Invalid listen_port");
            }
            parsed.listen_port = static_cast<uint16_t>(v);
        } else if (key == "arena.default_block_size") {
            parsed.arena.default_block_size = std::strtoull(val_str.c_str(), &endp, 10);
        } else if (key == "arena.max_total_bytes") {
            parsed.arena.max_total_bytes = std::strtoull(val_str.c_str(), &endp, 10);
        } else if (key == "slab.max_cached_entries") {
            parsed.slab.max_cached_entries = std::strtoull(val_str.c_str(), &endp, 10);
        } else if (key == "slab.max_class_bytes") {
            parsed.slab.max_class_bytes = std::strtoull(val_str.c_str(), &endp, 10);
        } else if (key == "router.max_segment_length") {
            parsed.router.max_segment_length = std::strtoull(val_str.c_str(), &endp, 10);
        } else if (key == "router.max_segments") {
            parsed.router.max_segments = std::strtoull(val_str.c_str(), &endp, 10);
        } else if (key == "session.ring_capacity") {
            parsed.session.ring_capacity = std::strtoull(val_str.c_str(), &endp, 10);
        } else if (key == "session.require_checksum") {
            parsed.session.require_checksum = (val == "true" || val == "1");
        } else if (key.substr(0, 4) == "tag.") {
            parsed.tags[std::string(key.substr(4))] = val_str;
        } else {
            return Status::error(StatusCode::InvalidArgument,
                                 "Unknown config key: " + std::string(key));
        }
    }

    parsed.sanitize();
    out = std::move(parsed);
    return Status::ok();
}

std::string BrokerConfig::to_text() const {
    std::ostringstream oss;
    oss << "node_id = " << node_id << "\n"
        << "listen_port = " << listen_port << "\n"
        << "arena.default_block_size = " << arena.default_block_size << "\n"
        << "arena.max_total_bytes = " << arena.max_total_bytes << "\n"
        << "slab.max_cached_entries = " << slab.max_cached_entries << "\n"
        << "slab.max_class_bytes = " << slab.max_class_bytes << "\n"
        << "router.max_segment_length = " << router.max_segment_length << "\n"
        << "router.max_segments = " << router.max_segments << "\n"
        << "session.ring_capacity = " << session.ring_capacity << "\n"
        << "session.require_checksum = " << (session.require_checksum ? "true" : "false") << "\n";
    for (const auto& [k, v] : tags) {
        oss << "tag." << k << " = " << v << "\n";
    }
    return oss.str();
}

bool normalize_route_topic(std::string_view raw_topic, const RouterOptions& opts,
                           std::string& normalized_out) {
    if (raw_topic.empty()) return false;

    std::vector<std::string_view> segs;
    size_t start = 0;
    while (start <= raw_topic.size()) {
        size_t pos = raw_topic.find(opts.delimiter, start);
        std::string_view part = (pos == std::string_view::npos)
                                    ? raw_topic.substr(start)
                                    : raw_topic.substr(start, pos - start);
        start = (pos == std::string_view::npos) ? raw_topic.size() + 1 : pos + 1;

        if (part.empty()) {
            continue;
        }
        if (part.size() > opts.max_segment_length) {
            return false;
        }
        for (char c : part) {
            if (!is_topic_char(c)) return false;
        }
        segs.push_back(part);
        if (segs.size() > opts.max_segments) {
            return false;
        }
    }

    if (segs.empty()) return false;

    normalized_out.clear();
    for (size_t i = 0; i < segs.size(); ++i) {
        if (i > 0) normalized_out.push_back(opts.delimiter);
        normalized_out.append(segs[i].data(), segs[i].size());
    }
    return true;
}

bool expand_route_template(const std::vector<std::string_view>& segments,
                           std::string_view prefix, char delimiter,
                           std::string& out_key) {
    if (segments.empty()) return false;

    char scratch[256];
    char* wp = scratch;

    if (!prefix.empty()) {
        for (char c : prefix) {
            if (!is_topic_char(c) && c != delimiter) return false;
            *wp++ = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        }
        if (wp > scratch && *(wp - 1) != delimiter) {
            *wp++ = delimiter;
        }
    }

    for (size_t i = 0; i < segments.size(); ++i) {
        std::string_view seg = segments[i];
        if (seg.empty()) continue;
        if (i > 0 && *(wp - 1) != delimiter) {
            *wp++ = delimiter;
        }
        for (char c : seg) {
            if (!is_topic_char(c)) return false;
            *wp++ = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        }
    }

    size_t written = static_cast<size_t>(wp - scratch);
    if (written == 0) return false;
    out_key.assign(scratch, written);
    return true;
}

} // namespace meridian
