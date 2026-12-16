#pragma once

#include "meridian/common.hpp"
#include "meridian/config.hpp"
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace meridian {

struct SubscriberEntry {
    uint64_t session_id = 0;
    uint32_t subscription_id = 0;
    uint16_t qos = 0;
    bool wildcard = false;
};

class RadixRouter {
public:
    explicit RadixRouter(RouterOptions opts = {});
    ~RadixRouter();

    RadixRouter(const RadixRouter&) = delete;
    RadixRouter& operator=(const RadixRouter&) = delete;

    Status subscribe(std::string_view topic_pattern, SubscriberEntry sub);
    bool unsubscribe(std::string_view topic_pattern, uint64_t session_id, uint32_t sub_id);
    size_t remove_session(uint64_t session_id);

    Status resolve(std::string_view topic, std::vector<SubscriberEntry>& matches) const;
    Status build_canonical_route(const std::vector<std::string_view>& parts,
                                 std::string_view domain_prefix,
                                 std::string& canonical_out) const;

    size_t route_count() const noexcept { return route_count_; }
    size_t subscriber_count() const noexcept { return subscriber_count_; }

private:
    struct Node {
        char* label = nullptr;
        size_t label_len = 0;
        bool terminal_wildcard = false;
        std::vector<SubscriberEntry> subscribers;
        std::vector<Node*> children;

        Node(std::string_view seg);
        ~Node();
    };

    void destroy_subtree(Node* node) noexcept;
    size_t match_label_prefix(const Node* node, const char* key_ptr, size_t key_rem) const noexcept;
    void collect_matches(const Node* node, const std::vector<std::string_view>& segs,
                         size_t idx, std::vector<SubscriberEntry>& out) const;
    size_t strip_session_recursive(Node* node, uint64_t session_id) noexcept;

    RouterOptions opts_;
    Node* root_ = nullptr;
    size_t route_count_ = 0;
    size_t subscriber_count_ = 0;
};

} // namespace meridian
