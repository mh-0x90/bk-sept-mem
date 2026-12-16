#pragma once

#include "meridian/common.hpp"
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace meridian {

enum class ValueTag : uint8_t {
    Null = 0,
    Int64 = 1,
    Double = 2,
    Bool = 3,
    InlineStr = 4,
    HeapStr = 5
};

class TaggedValue {
public:
    static constexpr size_t kInlineCap = 15;

    TaggedValue() noexcept;
    explicit TaggedValue(int64_t v) noexcept;
    explicit TaggedValue(double v) noexcept;
    explicit TaggedValue(bool v) noexcept;
    explicit TaggedValue(const char* cstr);
    explicit TaggedValue(const std::string& str);
    explicit TaggedValue(std::string_view sv);

    TaggedValue(const TaggedValue& other);
    TaggedValue(TaggedValue&& other) noexcept;
    TaggedValue& operator=(const TaggedValue& other);
    TaggedValue& operator=(TaggedValue&& other) noexcept;
    ~TaggedValue();

    ValueTag tag() const noexcept { return tag_; }
    bool is_string() const noexcept {
        return tag_ == ValueTag::InlineStr || tag_ == ValueTag::HeapStr;
    }

    int64_t as_int64(int64_t fallback = 0) const noexcept;
    double as_double(double fallback = 0.0) const noexcept;
    bool as_bool(bool fallback = false) const noexcept;
    std::string_view as_string() const noexcept;

    bool equals(const TaggedValue& rhs) const noexcept;

private:
    void reset() noexcept;

    ValueTag tag_ = ValueTag::Null;
    uint8_t inline_len_ = 0;
    union Storage {
        int64_t i64;
        double f64;
        bool b;
        char inline_buf[kInlineCap + 1];
        struct {
            char* ptr;
            size_t len;
        } heap_str;

        Storage() noexcept : i64(0) {}
    } u_;
};

enum class CompareOp : uint8_t {
    Eq = 0,
    Neq = 1,
    Lt = 2,
    Lte = 3,
    Gt = 4,
    Gte = 5,
    Prefix = 6
};

struct FilterClause {
    std::string field;
    CompareOp op = CompareOp::Eq;
    TaggedValue target;
};

class QueryFilter {
public:
    QueryFilter() = default;

    void add_clause(std::string field, CompareOp op, TaggedValue target);
    bool evaluate(const std::map<std::string, TaggedValue>& attrs) const noexcept;
    static Status parse_expression(std::string_view expr, QueryFilter& out);

    size_t clause_count() const noexcept { return clauses_.size(); }
    void clear() noexcept { clauses_.clear(); }

private:
    static bool match_single(const TaggedValue& actual, CompareOp op, const TaggedValue& expected) noexcept;

    std::vector<FilterClause> clauses_;
};

} // namespace meridian
