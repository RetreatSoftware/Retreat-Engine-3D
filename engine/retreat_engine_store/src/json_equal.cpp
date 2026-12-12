// Equality as serde's `Value`: see json_text.hpp.
#include <utility>

#include "retreat_engine_store/json_text.hpp"

namespace retreat::engine_store {

namespace {

bool numbers_equal(const Json& left, const Json& right) {
    const bool left_float = left.is_number_float();
    const bool right_float = right.is_number_float();
    if (left_float || right_float) {
        return left_float && right_float && left.get<double>() == right.get<double>();
    }
    const bool left_unsigned = left.is_number_unsigned();
    const bool right_unsigned = right.is_number_unsigned();
    if (left_unsigned && right_unsigned) {
        return left.get<std::uint64_t>() == right.get<std::uint64_t>();
    }
    if (!left_unsigned && !right_unsigned) {
        return left.get<std::int64_t>() == right.get<std::int64_t>();
    }
    // One signed, one unsigned: equal only when the signed one is not negative and the values match.
    const std::int64_t signed_value = left_unsigned ? right.get<std::int64_t>() : left.get<std::int64_t>();
    const std::uint64_t unsigned_value = left_unsigned ? left.get<std::uint64_t>() : right.get<std::uint64_t>();
    return std::cmp_equal(signed_value, unsigned_value);
}

}  // namespace

bool json_equal(const Json& left, const Json& right) {
    if (left.is_number() && right.is_number()) {
        return numbers_equal(left, right);
    }
    if (left.type() != right.type()) {
        return false;
    }
    switch (left.type()) {
        case Json::value_t::array: {
            if (left.size() != right.size()) {
                return false;
            }
            for (std::size_t index = 0; index < left.size(); ++index) {
                if (!json_equal(left[index], right[index])) {
                    return false;
                }
            }
            return true;
        }
        case Json::value_t::object: {
            if (left.size() != right.size()) {
                return false;
            }
            for (const auto& [key, item] : left.items()) {
                const auto found = right.find(key);
                if (found == right.end() || !json_equal(item, *found)) {
                    return false;
                }
            }
            return true;
        }
        case Json::value_t::null:
            return true;
        case Json::value_t::binary:
        case Json::value_t::discarded:
            return false;
        default:
            return left == right;  // bool and string
    }
}

}  // namespace retreat::engine_store
