#include "meridian/query_filter.hpp"
#include <cctype>
#include <cmath>
#include <cstdlib>

namespace meridian {

namespace {

std::string_view trim_part(std::string_view sv) noexcept {
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.front()))) {
        sv.remove_prefix(1);
    }
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.back()))) {
        sv.remove_suffix(1);
    }
    return sv;
}

} // namespace

TaggedValue::TaggedValue() noexcept : tag_(ValueTag::Null), inline_len_(0) {
    u_.i64 = 0;
}

TaggedValue::TaggedValue(int64_t v) noexcept : tag_(ValueTag::Int64), inline_len_(0) {
    u_.i64 = v;
}

TaggedValue::TaggedValue(double v) noexcept : tag_(ValueTag::Double), inline_len_(0) {
    u_.f64 = v;
}

TaggedValue::TaggedValue(bool v) noexcept : tag_(ValueTag::Bool), inline_len_(0) {
    u_.b = v;
}

TaggedValue::TaggedValue(const char* cstr)
    : TaggedValue(cstr ? std::string_view(cstr) : std::string_view{}) {}

TaggedValue::TaggedValue(const std::string& str)
    : TaggedValue(std::string_view(str)) {}

TaggedValue::TaggedValue(std::string_view sv) : tag_(ValueTag::Null), inline_len_(0) {
    if (sv.size() <= kInlineCap) {
        tag_ = ValueTag::InlineStr;
        inline_len_ = static_cast<uint8_t>(sv.size());
        if (!sv.empty()) {
            std::memcpy(u_.inline_buf, sv.data(), sv.size());
        }
        u_.inline_buf[sv.size()] = '\0';
    } else {
        tag_ = ValueTag::HeapStr;
        u_.heap_str.len = sv.size();
        u_.heap_str.ptr = new char[sv.size() + 1];
        std::memcpy(u_.heap_str.ptr, sv.data(), sv.size());
        u_.heap_str.ptr[sv.size()] = '\0';
    }
}

TaggedValue::TaggedValue(const TaggedValue& other) : tag_(other.tag_), inline_len_(other.inline_len_) {
    if (other.tag_ == ValueTag::HeapStr) {
        u_.heap_str.len = other.u_.heap_str.len;
        u_.heap_str.ptr = new char[u_.heap_str.len + 1];
        std::memcpy(u_.heap_str.ptr, other.u_.heap_str.ptr, u_.heap_str.len + 1);
    } else if (other.tag_ == ValueTag::InlineStr) {
        std::memcpy(u_.inline_buf, other.u_.inline_buf, kInlineCap + 1);
    } else {
        u_ = other.u_;
    }
}

TaggedValue::TaggedValue(TaggedValue&& other) noexcept
    : tag_(other.tag_), inline_len_(other.inline_len_) {
    if (other.tag_ == ValueTag::InlineStr) {
        std::memcpy(u_.inline_buf, other.u_.inline_buf, kInlineCap + 1);
    } else {
        u_ = other.u_;
    }
    other.tag_ = ValueTag::Null;
    other.inline_len_ = 0;
    other.u_.i64 = 0;
}

TaggedValue& TaggedValue::operator=(const TaggedValue& other) {
    if (this != &other) {
        reset();
        tag_ = other.tag_;
        inline_len_ = other.inline_len_;
        if (other.tag_ == ValueTag::HeapStr) {
            u_.heap_str.len = other.u_.heap_str.len;
            u_.heap_str.ptr = new char[u_.heap_str.len + 1];
            std::memcpy(u_.heap_str.ptr, other.u_.heap_str.ptr, u_.heap_str.len + 1);
        } else if (other.tag_ == ValueTag::InlineStr) {
            std::memcpy(u_.inline_buf, other.u_.inline_buf, kInlineCap + 1);
        } else {
            u_ = other.u_;
        }
    }
    return *this;
}

TaggedValue& TaggedValue::operator=(TaggedValue&& other) noexcept {
    if (this != &other) {
        reset();
        tag_ = other.tag_;
        inline_len_ = other.inline_len_;
        if (other.tag_ == ValueTag::InlineStr) {
            std::memcpy(u_.inline_buf, other.u_.inline_buf, kInlineCap + 1);
        } else {
            u_ = other.u_;
        }
        other.tag_ = ValueTag::Null;
        other.inline_len_ = 0;
        other.u_.i64 = 0;
    }
    return *this;
}

TaggedValue::~TaggedValue() {
    reset();
}

void TaggedValue::reset() noexcept {
    if (tag_ == ValueTag::HeapStr && u_.heap_str.ptr) {
        delete[] u_.heap_str.ptr;
        u_.heap_str.ptr = nullptr;
        u_.heap_str.len = 0;
    }
    tag_ = ValueTag::Null;
    inline_len_ = 0;
    u_.i64 = 0;
}

int64_t TaggedValue::as_int64(int64_t fallback) const noexcept {
    if (tag_ == ValueTag::Int64) return u_.i64;
    if (tag_ == ValueTag::Double) return static_cast<int64_t>(u_.f64);
    if (tag_ == ValueTag::Bool) return u_.b ? 1 : 0;
    return fallback;
}

double TaggedValue::as_double(double fallback) const noexcept {
    if (tag_ == ValueTag::Double) return u_.f64;
    if (tag_ == ValueTag::Int64) return static_cast<double>(u_.i64);
    return fallback;
}

bool TaggedValue::as_bool(bool fallback) const noexcept {
    if (tag_ == ValueTag::Bool) return u_.b;
    if (tag_ == ValueTag::Int64) return u_.i64 != 0;
    return fallback;
}

std::string_view TaggedValue::as_string() const noexcept {
    if (tag_ == ValueTag::InlineStr) {
        return std::string_view(u_.inline_buf, inline_len_);
    }
    if (tag_ == ValueTag::HeapStr && u_.heap_str.ptr) {
        return std::string_view(u_.heap_str.ptr, u_.heap_str.len);
    }
    return {};
}

bool TaggedValue::equals(const TaggedValue& rhs) const noexcept {
    if (is_string() && rhs.is_string()) {
        return as_string() == rhs.as_string();
    }
    if ((tag_ == ValueTag::Int64 || tag_ == ValueTag::Double) &&
        (rhs.tag_ == ValueTag::Int64 || rhs.tag_ == ValueTag::Double)) {
        return std::fabs(as_double() - rhs.as_double()) < 1e-9;
    }
    if (tag_ != rhs.tag_) return false;
    if (tag_ == ValueTag::Null) return true;
    if (tag_ == ValueTag::Bool) return u_.b == rhs.u_.b;
    return false;
}

void QueryFilter::add_clause(std::string field, CompareOp op, TaggedValue target) {
    clauses_.push_back(FilterClause{std::move(field), op, std::move(target)});
}

bool QueryFilter::match_single(const TaggedValue& actual, CompareOp op,
                               const TaggedValue& expected) noexcept {
    if (op == CompareOp::Eq) return actual.equals(expected);
    if (op == CompareOp::Neq) return !actual.equals(expected);

    if (actual.is_string() && expected.is_string()) {
        std::string_view a = actual.as_string();
        std::string_view b = expected.as_string();
        switch (op) {
            case CompareOp::Lt: return a < b;
            case CompareOp::Lte: return a <= b;
            case CompareOp::Gt: return a > b;
            case CompareOp::Gte: return a >= b;
            case CompareOp::Prefix:
                return a.size() >= b.size() && a.substr(0, b.size()) == b;
            default:
                return false;
        }
    }

    if ((actual.tag() == ValueTag::Int64 || actual.tag() == ValueTag::Double) &&
        (expected.tag() == ValueTag::Int64 || expected.tag() == ValueTag::Double)) {
        double a = actual.as_double();
        double b = expected.as_double();
        switch (op) {
            case CompareOp::Lt: return a < b;
            case CompareOp::Lte: return a <= b;
            case CompareOp::Gt: return a > b;
            case CompareOp::Gte: return a >= b;
            default:
                return false;
        }
    }
    return false;
}

bool QueryFilter::evaluate(const std::map<std::string, TaggedValue>& attrs) const noexcept {
    for (const auto& clause : clauses_) {
        auto it = attrs.find(clause.field);
        if (it == attrs.end()) {
            return false;
        }
        if (!match_single(it->second, clause.op, clause.target)) {
            return false;
        }
    }
    return true;
}

Status QueryFilter::parse_expression(std::string_view expr, QueryFilter& out) {
    out.clear();
    expr = trim_part(expr);
    if (expr.empty()) return Status::ok();

    size_t pos = 0;
    while (pos <= expr.size()) {
        size_t semi = expr.find(';', pos);
        std::string_view item = (semi == std::string_view::npos)
                                    ? expr.substr(pos)
                                    : expr.substr(pos, semi - pos);
        pos = (semi == std::string_view::npos) ? expr.size() + 1 : semi + 1;
        item = trim_part(item);
        if (item.empty()) continue;

        CompareOp op = CompareOp::Eq;
        size_t op_pos = std::string_view::npos;
        size_t op_len = 0;

        const struct {
            std::string_view sym;
            CompareOp code;
        } ops[] = {
            {"!=", CompareOp::Neq},
            {"<=", CompareOp::Lte},
            {">=", CompareOp::Gte},
            {"^=", CompareOp::Prefix},
            {"==", CompareOp::Eq},
            {"=", CompareOp::Eq},
            {"<", CompareOp::Lt},
            {">", CompareOp::Gt}
        };

        for (const auto& cand : ops) {
            size_t p = item.find(cand.sym);
            if (p != std::string_view::npos) {
                op = cand.code;
                op_pos = p;
                op_len = cand.sym.size();
                break;
            }
        }

        if (op_pos == std::string_view::npos) {
            return Status::error(StatusCode::InvalidArgument, "Missing operator in filter clause");
        }

        std::string_view lhs = trim_part(item.substr(0, op_pos));
        std::string_view rhs = trim_part(item.substr(op_pos + op_len));
        if (lhs.empty() || rhs.empty()) {
            return Status::error(StatusCode::InvalidArgument, "Incomplete filter clause");
        }

        TaggedValue val;
        if (rhs.size() >= 2 && rhs.front() == '"' && rhs.back() == '"') {
            val = TaggedValue(rhs.substr(1, rhs.size() - 2));
        } else if (rhs == "true") {
            val = TaggedValue(true);
        } else if (rhs == "false") {
            val = TaggedValue(false);
        } else {
            std::string num_str(rhs);
            char* endp = nullptr;
            if (rhs.find('.') != std::string_view::npos) {
                double dv = std::strtod(num_str.c_str(), &endp);
                if (!endp || *endp != '\0') {
                    return Status::error(StatusCode::InvalidArgument, "Invalid float literal");
                }
                val = TaggedValue(dv);
            } else {
                long long iv = std::strtoll(num_str.c_str(), &endp, 10);
                if (endp && *endp == '\0') {
                    val = TaggedValue(static_cast<int64_t>(iv));
                } else {
                    val = TaggedValue(rhs);
                }
            }
        }

        out.add_clause(std::string(lhs), op, std::move(val));
    }
    return Status::ok();
}

} // namespace meridian
