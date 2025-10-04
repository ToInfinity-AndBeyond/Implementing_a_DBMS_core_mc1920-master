#pragma once

#include "RelationalOps/Operator.hpp"
#include "Types.hpp"
#include <Expression.hpp>
#include <ExpressionUtilities.hpp>
#include <tuple>
#include <vector>

using boss::utilities::operator""_;
using boss::expressions::generic::isComplexExpression;

namespace boss::engines::volcano {

using operators::Operator;

inline std::tuple<Schema, std::vector<Tuple>> toSchemaAndData(ComplexExpression&& expr) {
  auto columns = std::move(expr).getDynamicArguments();
  if(columns.empty()) {
    return {};
  }
  auto numTuples =
      boss::get<ComplexExpression>(boss::get<ComplexExpression>(columns[0]).getArguments()[0])
          .getArguments()
          .size();
  std::vector<Tuple> tuples(numTuples);
  Schema schema;
  for(auto&& column : columns) {
    auto [head, unused_, dynamics, unused2_] =
        boss::get<ComplexExpression>(std::move(column)).decompose();
    schema.emplace_back(std::move(head).getName());
    auto list = *std::move_iterator(dynamics.begin());
    auto tupleIt = tuples.begin();
    for(auto&& valExpr : boss::get<ComplexExpression>(list).getArguments()) {
      boss::expressions::generic::visit(
          [&tupleIt](auto&& val) {
            if constexpr(std::is_same_v<std::decay_t<decltype(val)>, int32_t> ||
                         std::is_same_v<std::decay_t<decltype(val)>, float_t> ||
                         std::is_same_v<std::decay_t<decltype(val)>, int64_t> ||
                         std::is_same_v<std::decay_t<decltype(val)>, double_t>) {
              tupleIt->emplace_back(std::forward<decltype(val)>(val));
            } else {
              throw std::runtime_error("unsupported type as a tuple value");
            }
          },
          std::move(valExpr));
      ++tupleIt;
    }
  }
  return {std::move(schema), std::move(tuples)};
}

ArithmeticOp toArithmeticOp(Expression&& expr, Operator const& input);

inline ArithmeticOp toArithmeticOp(ComplexExpression&& expr, Operator const& input) {
  if(expr.getHead() == "Plus"_) {
    auto args = std::move(expr).getArguments();
    return std::accumulate(
        std::move_iterator(args.begin() + 1), std::move_iterator(args.end()),
        toArithmeticOp(*args.begin(), input), [&input](auto&& acc, auto&& expr) -> ArithmeticOp {
          return [leftArg = std::forward<decltype(acc)>(acc),
                  rightArg = toArithmeticOp(std::forward<decltype(expr)>(expr), input)](
                     Tuple const& tuple) { return leftArg(tuple) + rightArg(tuple); };
        });
  }
  if(expr.getHead() == "Minus"_) {
    auto args = std::move(expr).getArguments();
    return std::accumulate(
        std::move_iterator(args.begin() + 1), std::move_iterator(args.end()),
        toArithmeticOp(*args.begin(), input), [&input](auto&& acc, auto&& expr) -> ArithmeticOp {
          return [leftArg = std::forward<decltype(acc)>(acc),
                  rightArg = toArithmeticOp(std::forward<decltype(expr)>(expr), input)](
                     Tuple const& tuple) { return leftArg(tuple) - rightArg(tuple); };
        });
  }
  if(expr.getHead() == "Multiply"_) {
    auto args = std::move(expr).getArguments();
    return std::accumulate(
        std::move_iterator(args.begin() + 1), std::move_iterator(args.end()),
        toArithmeticOp(*args.begin(), input), [&input](auto&& acc, auto&& expr) -> ArithmeticOp {
          return [leftArg = std::forward<decltype(acc)>(acc),
                  rightArg = toArithmeticOp(std::forward<decltype(expr)>(expr), input)](
                     Tuple const& tuple) { return leftArg(tuple) * rightArg(tuple); };
        });
  }
  if(expr.getHead() == "Divide"_) {
    auto args = std::move(expr).getArguments();
    return std::accumulate(
        std::move_iterator(args.begin() + 1), std::move_iterator(args.end()),
        toArithmeticOp(*args.begin(), input), [&input](auto&& acc, auto&& expr) -> ArithmeticOp {
          return [leftArg = std::forward<decltype(acc)>(acc),
                  rightArg = toArithmeticOp(std::forward<decltype(expr)>(expr), input)](
                     Tuple const& tuple) { return leftArg(tuple) / rightArg(tuple); };
        });
  }
  throw std::runtime_error("Unknown arithmetic operator: " + expr.getHead().getName());
}

inline ArithmeticOp toArithmeticOp(Expression&& expr, Operator const& input) {
  if(std::holds_alternative<int32_t>(expr)) {
    return [val = boss::get<int32_t>(expr)](Tuple const& /*tuple*/) { return val; };
  }
  if(std::holds_alternative<float_t>(expr)) {
    return [val = boss::get<float_t>(expr)](Tuple const& /*tuple*/) { return val; };
  }
  if(std::holds_alternative<int64_t>(expr)) {
    return [val = boss::get<int64_t>(expr)](Tuple const& /*tuple*/) { return val; };
  }
  if(std::holds_alternative<double_t>(expr)) {
    return [val = boss::get<double_t>(expr)](Tuple const& /*tuple*/) { return val; };
  }
  if(std::holds_alternative<Symbol>(expr)) {
    return [colName = boss::get<Symbol>(expr).getName(),
            colIndex =
                std::distance(input.getSchema().begin(),
                              std::find(input.getSchema().begin(), input.getSchema().end(),
                                        boss::get<Symbol>(expr).getName()))](Tuple const& tuple) {
      if(colIndex >= tuple.size()) {
        throw std::runtime_error("column not found: " + colName);
      }
      return tuple[colIndex];
    };
  }
  return toArithmeticOp(boss::get<ComplexExpression>(std::move(expr)), input);
}

inline std::tuple<Schema, Projection>
toSchemaAndProjection(std::move_iterator<ExpressionArguments::iterator> asExprIt,
                      std::move_iterator<ExpressionArguments::iterator> asExprItEnd,
                      Operator const& input) {
  std::vector<ArithmeticOp> projectors;
  Schema schema;
  auto const& oldSchema = input.getSchema();
  for(; asExprIt != asExprItEnd; ++asExprIt) {
    auto asExpr = boss::get<ComplexExpression>(std::move(*asExprIt));
    auto [unused0_, unused1_, dynamics, unused2_] = std::move(asExpr).decompose();
    auto dynIt = std::move_iterator(dynamics.begin());
    schema.emplace_back(boss::get<Symbol>(*dynIt++).getName());
    projectors.emplace_back(toArithmeticOp(std::move(*dynIt++), input));
  }
  // so far handles only column name mapping (no arithmetic expressions)
  return {std::move(schema), [projs = std::move(projectors)](Tuple const& tuple) {
            Tuple projected;
            std::transform(projs.begin(), projs.end(), std::back_inserter(projected),
                           [&tuple](auto& proj) { return proj(tuple); });
            return projected;
          }};
}

inline Predicate toPredicate(ComplexExpression&& expr, Operator const& input) {
  if(expr.getHead() == "Where"_) {
    return toPredicate(boss::get<ComplexExpression>(
                           *std::move_iterator(std::move(expr).getDynamicArguments().begin())),
                       input);
  }
  auto [head, unused_, dynamics, unused2_] = std::move(expr).decompose();
  if(head == "Greater"_) {
    auto dynIt = std::move_iterator(dynamics.begin());
    return [leftArg = toArithmeticOp(std::move(*dynIt++), input),
            rightArg = toArithmeticOp(std::move(*dynIt++), input)](Tuple const& tuple) {
      return leftArg(tuple) > rightArg(tuple);
    };
  }
  if(head == "Equal"_) {
    auto dynIt = std::move_iterator(dynamics.begin());
    return [leftArg = toArithmeticOp(std::move(*dynIt++), input),
            rightArg = toArithmeticOp(std::move(*dynIt++), input)](Tuple const& tuple) {
      return leftArg(tuple) == rightArg(tuple);
    };
  }
  if(head == "And"_) {
    auto dynIt = std::move_iterator(dynamics.begin());
    return [leftArg = toPredicate(boss::get<ComplexExpression>(std::move(*dynIt++)), input),
            rightArg = toPredicate(boss::get<ComplexExpression>(std::move(*dynIt++)), input)](
               Tuple const& tuple) { return leftArg(tuple) && rightArg(tuple); };
  }
  if(head == "Or"_) {
    auto dynIt = std::move_iterator(dynamics.begin());
    return [leftArg = toPredicate(boss::get<ComplexExpression>(std::move(*dynIt++)), input),
            rightArg = toPredicate(boss::get<ComplexExpression>(std::move(*dynIt++)), input)](
               Tuple const& tuple) { return leftArg(tuple) || rightArg(tuple); };
  }
  throw std::runtime_error("Unknown predicate operator: " + head.getName());
}

} // namespace boss::engines::volcano