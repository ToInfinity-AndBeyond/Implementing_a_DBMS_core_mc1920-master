#pragma once

#include <functional>
#include <string>
#include <variant>
#include <vector>

namespace boss::engines::volcano {

using Value = std::variant<int32_t, int64_t, float_t, double_t>;
using Tuple = std::vector<Value>;
using Schema = std::vector<std::string>;
using Predicate = std::function<bool(Tuple const&)>;
using Projection = std::function<Tuple(Tuple const&)>;
using ArithmeticOp = std::function<Value(Tuple const&)>;

inline Value operator+(const Value& lhs, const Value& rhs) {
  return std::visit(
      [&rhs](auto&& lhsVal) -> Value {
        return std::visit([&lhsVal](auto&& rhsVal) -> Value { return lhsVal + rhsVal; }, rhs);
      },
      lhs);
}

inline Value operator-(const Value& lhs, const Value& rhs) {
  return std::visit(
      [&rhs](auto&& lhsVal) -> Value {
        return std::visit([&lhsVal](auto&& rhsVal) -> Value { return lhsVal - rhsVal; }, rhs);
      },
      lhs);
}

inline Value operator*(const Value& lhs, const Value& rhs) {
  return std::visit(
      [&rhs](auto&& lhsVal) -> Value {
        return std::visit([&lhsVal](auto&& rhsVal) -> Value { return lhsVal * rhsVal; }, rhs);
      },
      lhs);
}

inline Value operator/(const Value& lhs, const Value& rhs) {
  return std::visit(
      [&rhs](auto&& lhsVal) -> Value {
        return std::visit([&lhsVal](auto&& rhsVal) -> Value { return lhsVal / rhsVal; }, rhs);
      },
      lhs);
}

inline bool operator>(const Value& lhs, const Value& rhs) {
  return std::visit(
      [&rhs](auto&& lhsVal) {
        return std::visit([&lhsVal](auto&& rhsVal) { return lhsVal > rhsVal; }, rhs);
      },
      lhs);
}

inline bool operator<(const Value& lhs, const Value& rhs) {
  return std::visit(
      [&rhs](auto&& lhsVal) {
        return std::visit([&lhsVal](auto&& rhsVal) { return lhsVal < rhsVal; }, rhs);
      },
      lhs);
}

inline bool operator==(const Value& lhs, const Value& rhs) {
  return std::visit(
      [&rhs](auto&& lhsVal) {
        return std::visit([&lhsVal](auto&& rhsVal) { return lhsVal == rhsVal; }, rhs);
      },
      lhs);
}

} // namespace boss::engines::volcano
