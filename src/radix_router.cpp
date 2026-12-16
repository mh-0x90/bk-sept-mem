#include "meridian/radix_router.hpp"
#include <algorithm>

namespace meridian {

namespace {

std::vector<std::string_view> split_segments(std::string_view topic, char delim) {
    std::vector<std::string_view> out;
    size_t start = 0;
    while (start <= topic.size()) {
        size_t pos = topic.find(delim, start);
        std::string_view seg = (pos == std::string_view::npos)
                                   ? topic.substr(start)
                                   : topic.substr(start, pos - start);
        if (!seg.empty()) {
            out.push_back(seg);
        }
        if (pos == std::string_view::npos) break;
        start = pos + 1;
    }
    return out;
}

} // namespace

RadixRouter::Node::Node(std::string_view seg)
    : label(new char[seg.size() + 1]),
      label_len(seg.size()),
      terminal_wildcard(seg == "**") {
    if (!seg.empty()) {
        std::memcpy(label, seg.data(), seg.size());
    }
    label[seg.size()] = '\0';
}

RadixRouter::Node::~Node() {
    delete[] label;
}

RadixRouter::RadixRouter(RouterOptions opts)
    : opts_(opts),
      root_(new Node("")) {}

RadixRouter::~RadixRouter() {
    destroy_subtree(root_);
    root_ = nullptr;
}

void RadixRouter::destroy_subtree(Node* node) noexcept {
    if (!node) return;
    for (Node* child : node->children) {
        destroy_subtree(child);
    }
    delete node;
}

size_t RadixRouter::match_label_prefix(const Node* node, const char* key_ptr, size_t key_rem) const noexcept {
    size_t i = 0;
    while (i < key_rem && node->label[i] != '\0' && node->label[i] == key_ptr[i]) {
        ++i;
    }
    return i;
}

Status RadixRouter::subscribe(std::string_view topic_pattern, SubscriberEntry sub) {
    std::string norm;
    if (!normalize_route_topic(topic_pattern, opts_, norm)) {
        return Status::error(StatusCode::InvalidArgument, "Invalid route topic");
    }

    auto segs = split_segments(norm, opts_.delimiter);
    Node* cur = root_;
    for (std::string_view seg : segs) {
        Node* found = nullptr;
        for (Node* child : cur->children) {
            if (child->label_len == seg.size() &&
                match_label_prefix(child, seg.data(), seg.size()) == seg.size()) {
                found = child;
                break;
            }
        }
        if (!found) {
            found = new Node(seg);
            cur->children.push_back(found);
            ++route_count_;
        }
        cur = found;
    }

    if (cur->subscribers.size() >= opts_.max_subscribers_per_route) {
        return Status::error(StatusCode::CapacityExceeded, "Subscriber limit reached");
    }

    for (auto& existing : cur->subscribers) {
        if (existing.session_id == sub.session_id &&
            existing.subscription_id == sub.subscription_id) {
            existing.qos = sub.qos;
            return Status::ok();
        }
    }

    cur->subscribers.push_back(sub);
    ++subscriber_count_;
    return Status::ok();
}

bool RadixRouter::unsubscribe(std::string_view topic_pattern, uint64_t session_id, uint32_t sub_id) {
    std::string norm;
    if (!normalize_route_topic(topic_pattern, opts_, norm)) {
        return false;
    }

    auto segs = split_segments(norm, opts_.delimiter);
    Node* cur = root_;
    for (std::string_view seg : segs) {
        Node* next = nullptr;
        for (Node* child : cur->children) {
            if (child->label_len == seg.size() &&
                match_label_prefix(child, seg.data(), seg.size()) == seg.size()) {
                next = child;
                break;
            }
        }
        if (!next) return false;
        cur = next;
    }

    auto it = std::remove_if(cur->subscribers.begin(), cur->subscribers.end(),
                             [&](const SubscriberEntry& e) {
                                 return e.session_id == session_id && e.subscription_id == sub_id;
                             });
    if (it == cur->subscribers.end()) return false;
    size_t removed = static_cast<size_t>(std::distance(it, cur->subscribers.end()));
    cur->subscribers.erase(it, cur->subscribers.end());
    subscriber_count_ -= removed;
    return true;
}

size_t RadixRouter::strip_session_recursive(Node* node, uint64_t session_id) noexcept {
    if (!node) return 0;
    size_t removed = 0;
    auto it = std::remove_if(node->subscribers.begin(), node->subscribers.end(),
                             [&](const SubscriberEntry& e) { return e.session_id == session_id; });
    if (it != node->subscribers.end()) {
        removed += static_cast<size_t>(std::distance(it, node->subscribers.end()));
        node->subscribers.erase(it, node->subscribers.end());
    }
    for (Node* child : node->children) {
        removed += strip_session_recursive(child, session_id);
    }
    return removed;
}

size_t RadixRouter::remove_session(uint64_t session_id) {
    size_t n = strip_session_recursive(root_, session_id);
    if (subscriber_count_ >= n) {
        subscriber_count_ -= n;
    }
    return n;
}

void RadixRouter::collect_matches(const Node* node, const std::vector<std::string_view>& segs,
                                  size_t idx, std::vector<SubscriberEntry>& out) const {
    if (!node) return;

    if (node->terminal_wildcard) {
        out.insert(out.end(), node->subscribers.begin(), node->subscribers.end());
    }
    if (idx == segs.size()) {
        if (!node->terminal_wildcard) {
            out.insert(out.end(), node->subscribers.begin(), node->subscribers.end());
        }
        for (const Node* child : node->children) {
            if (child->terminal_wildcard) {
                out.insert(out.end(), child->subscribers.begin(), child->subscribers.end());
            }
        }
        return;
    }

    std::string_view cur_seg = segs[idx];
    for (const Node* child : node->children) {
        if (child->terminal_wildcard) {
            out.insert(out.end(), child->subscribers.begin(), child->subscribers.end());
            continue;
        }
        bool single_wc = (child->label_len == 1 && child->label[0] == '*');
        bool exact = (child->label_len == cur_seg.size() &&
                      match_label_prefix(child, cur_seg.data(), cur_seg.size()) == cur_seg.size());
        if (single_wc || exact) {
            collect_matches(child, segs, idx + 1, out);
        }
    }
}

Status RadixRouter::resolve(std::string_view topic, std::vector<SubscriberEntry>& matches) const {
    matches.clear();
    std::string norm;
    if (!normalize_route_topic(topic, opts_, norm)) {
        return Status::error(StatusCode::InvalidArgument, "Invalid publish topic");
    }
    auto segs = split_segments(norm, opts_.delimiter);
    collect_matches(root_, segs, 0, matches);
    return Status::ok();
}

Status RadixRouter::build_canonical_route(const std::vector<std::string_view>& parts,
                                          std::string_view domain_prefix,
                                          std::string& canonical_out) const {
    if (parts.empty() || parts.size() > opts_.max_segments) {
        return Status::error(StatusCode::InvalidArgument, "Invalid segment count");
    }
    if (domain_prefix.size() > 64) {
        return Status::error(StatusCode::InvalidArgument, "Domain prefix too long");
    }
    for (std::string_view seg : parts) {
        if (seg.empty() || seg.size() > opts_.max_segment_length) {
            return Status::error(StatusCode::InvalidArgument, "Segment length out of range");
        }
    }

    if (!expand_route_template(parts, domain_prefix, opts_.delimiter, canonical_out)) {
        return Status::error(StatusCode::InvalidArgument, "Route expansion rejected");
    }
    return Status::ok();
}

} // namespace meridian
