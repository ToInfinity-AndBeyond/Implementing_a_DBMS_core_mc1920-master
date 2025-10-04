#include "CoordinatorEngine.hpp"
#include <Algorithm.hpp>
#include <BOSS.hpp>
#include <Engine.hpp>
#include <Expression.hpp>
#include <ExpressionUtilities.hpp>
#include <Utilities.hpp>
#include <cassert>
#include <mutex>
#include <optional>

using boss::utilities::operator""_;
using boss::ComplexExpression;
using boss::Expression;
using boss::Span;
using boss::Symbol;

using evaluateFunction = BOSSExpression* (*)(BOSSExpression*);

namespace boss::engines::Coordinator {

namespace utilities {
Expression shallowCopy(Expression& expr);
ComplexExpression shallowCopy(ComplexExpression& expr) {
  auto [head, unused_, dynamics, spans] = std::move(expr).decompose();
  boss::ExpressionArguments dynamicsCopy;
  std::transform(dynamics.begin(), dynamics.end(), std::back_inserter(dynamicsCopy),
                 [](auto& arg) { return shallowCopy(arg); });
  boss::expressions::ExpressionSpanArguments spansCopy;
  std::transform(spans.begin(), spans.end(), std::back_inserter(spansCopy), [](auto& span) {
    return std::visit(
        [](auto& typedSpan) -> boss::expressions::ExpressionSpanArgument {
          // just do a shallow copy of the span
          // make sure to extend the source span lifetime
          using SpanType = std::decay_t<decltype(typedSpan)>;
          using T = std::remove_const_t<typename SpanType::element_type>;
          auto sharedSpan = std::make_shared<SpanType>(std::move(typedSpan));
          typedSpan = SpanType(
              sharedSpan->begin(), sharedSpan->size(),
              [](void* ptr) { delete(std::shared_ptr<SpanType>*)ptr; },
              new std::shared_ptr<SpanType>(sharedSpan));
          if constexpr(std::is_same_v<T, bool>) {
            // this would still keep const spans for bools, need to fix later
            return SpanType(
                sharedSpan->begin(), sharedSpan->size(),
                [](void* ptr) { delete(std::shared_ptr<SpanType>*)ptr; },
                new std::shared_ptr<SpanType>(sharedSpan));
          } else {
            // force non-const value for now (otherwise expressions cannot be moved)
            auto* ptr = const_cast<T*>(sharedSpan->begin()); // NOLINT
            return Span<T>(
                ptr, sharedSpan->size(), [](void* ptr) { delete(std::shared_ptr<SpanType>*)ptr; },
                new std::shared_ptr<SpanType>(sharedSpan));
          }
        },
        span);
  });
  expr = ComplexExpression{head, {}, std::move(dynamics), std::move(spans)};
  return {expr.getHead(), {}, std::move(dynamicsCopy), std::move(spansCopy)};
}
Expression shallowCopy(Expression& expr) {
  return std::visit(boss::utilities::overload(
                        [&](ComplexExpression& cexpr) -> Expression { return shallowCopy(cexpr); },
                        [](auto& otherTypes) -> Expression { return otherTypes; }),
                    expr);
}
} // namespace utilities

Expression evaluateInEngine(Expression&& expr, evaluateFunction eval) {
  auto* result = new BOSSExpression{std::move(expr)};
  auto* oldWrapper = result;
  result = eval(result);
  delete oldWrapper;
  auto resultExpr = std::move(result->delegate);
  delete result;
  return std::move(resultExpr);
}

std::vector<ComplexExpression> splitColumnData(ComplexExpression&& expr, int batchSize) {
  std::vector<ComplexExpression> splits;
  auto [head, unused_, dynamics, spans] = std::move(expr).decompose();
  // always add an empty split (help the logic to make the argument variations below)
  splits.emplace_back(ComplexExpression{head, {}, {}, {}});
  // splits for the dynamic arguments
  for(auto i = 0; i < dynamics.size(); i += batchSize) {
    auto itBegin = std::move_iterator(dynamics.begin() + i);
    auto itEnd = i + batchSize >= dynamics.size()
                     ? std::move_iterator(dynamics.end())
                     : std::move_iterator(dynamics.begin() + i + batchSize);
    boss::ExpressionArguments args(itBegin, itEnd);
    splits.emplace_back(ComplexExpression{head, {}, std::move(args), {}});
  }
  // splits for the span arguments
  for(auto&& span : spans) {
    std::visit(
        [&batchSize, &splits, &head = head](auto&& typedSpan) {
          using SpanType = std::decay_t<decltype(typedSpan)>;
          using T = std::remove_const_t<typename SpanType::element_type>;
          if(typedSpan.size() <= batchSize) {
            boss::expressions::ExpressionSpanArguments splitSpans;
            splitSpans.emplace_back(std::forward<decltype(typedSpan)>(typedSpan));
            splits.emplace_back(ComplexExpression{head, {}, {}, std::move(splitSpans)});
            return;
          }
          // just do a shallow copy of the span for the subspan
          // make sure to extend the source span lifetime
          auto sharedSpan =
              std::make_shared<SpanType>(std::forward<decltype(typedSpan)>(typedSpan));
          for(auto i = 0; i < sharedSpan->size(); i += batchSize) {
            boss::expressions::ExpressionSpanArguments splitSpans;
            if(i + batchSize >= sharedSpan->size()) {
              // move out the last subspan
              splitSpans.emplace_back(SpanType(
                                          sharedSpan->begin(), sharedSpan->size(),
                                          [](void* ptr) { delete(std::shared_ptr<SpanType>*)ptr; },
                                          new std::shared_ptr<SpanType>(sharedSpan))
                                          .subspan(i));
            } else {
              if constexpr(std::is_same_v<T, bool>) {
                // this would still keep const spans for bools, need to fix later
                splitSpans.emplace_back(SpanType(
                    sharedSpan->begin() + i, batchSize,
                    [](void* ptr) { delete(std::shared_ptr<SpanType>*)ptr; },
                    new std::shared_ptr<SpanType>(sharedSpan)));
              } else {
                // force non-const value for now (otherwise expressions cannot be moved)
                auto* ptr = const_cast<T*>(sharedSpan->begin()); // NOLINT
                splitSpans.emplace_back(Span<T>(
                    ptr + i, batchSize, [](void* ptr) { delete(std::shared_ptr<SpanType>*)ptr; },
                    new std::shared_ptr<SpanType>(sharedSpan)));
              }
            }
            splits.emplace_back(ComplexExpression{head, {}, {}, std::move(splitSpans)});
          }
        },
        std::move(span));
  }
  return splits;
}

std::vector<ComplexExpression> splitTable(ComplexExpression&& expr, int batchSize) {
  // merge the splits of each column
  std::vector<ComplexExpression> splits;
  splits.emplace_back(utilities::shallowCopy(expr));
  auto [head, unused_, dynamics, spans] = std::move(expr).decompose();
  for(auto [i, argIt] = std::tuple{0, std::move_iterator(dynamics.begin())};
      argIt != std::move_iterator(dynamics.end()); ++i, ++argIt) {
    auto column = get<ComplexExpression>(std::move(*argIt));
    auto [colHead, unused1_, coldDyn, unused2_] = std::move(column).decompose();
    auto columnList = get<ComplexExpression>(std::move(coldDyn.at(0)));
    auto colSplits = splitColumnData(std::move(columnList), batchSize);
    if(splits.size() == 1 && colSplits.size() > 1) {
      for(int i = 1; i < colSplits.size(); ++i) {
        splits.emplace_back(utilities::shallowCopy(splits.back()));
      }
    }
    assert(colSplits.size() == splits.size());
    for(auto [splitIt, colSplitIt] =
            std::tuple{std::move_iterator(splits.begin()), std::move_iterator(colSplits.begin())};
        splitIt != std::move_iterator(splits.end()); ++splitIt, ++colSplitIt) {
      auto [splitHead, unused3_, splitDyns, splitSpans] = std::move(*splitIt).decompose();
      boss::ExpressionArguments colArgs;
      colArgs.emplace_back(std::move(*colSplitIt));
      splitDyns[i] = ComplexExpression(colHead, {}, std::move(colArgs), {});
      *splitIt =
          ComplexExpression{std::move(splitHead), {}, std::move(splitDyns), std::move(splitSpans)};
    }
  }
  return splits;
}

std::vector<ComplexExpression> splitGetColumnsOp(ComplexExpression&& expr, int batchSize) {
  auto [head, unused_, dynamics, spans] = std::move(expr).decompose();
  auto dynIt = std::move_iterator(dynamics.begin());
  auto url = get<std::string>(std::move(*dynIt++));
  auto columns = get<ComplexExpression>(std::move(*dynIt++));
  auto rangeStart = std::holds_alternative<int64_t>(*dynIt) ? get<int64_t>(std::move(*dynIt++))
                                                            : get<int32_t>(std::move(*dynIt++));
  auto rangeEnd = std::holds_alternative<int64_t>(*dynIt) ? get<int64_t>(std::move(*dynIt++))
                                                          : get<int32_t>(std::move(*dynIt++));
  std::vector<ComplexExpression> splits;
  // same as for splitting column data above, always add an empty split
  boss::ExpressionArguments emptyArgs;
  std::transform(columns.getDynamicArguments().begin(), columns.getDynamicArguments().end(),
                 std::back_inserter(emptyArgs), [](auto const& columnName) -> ComplexExpression {
                   ExpressionArguments columnData;
                   columnData.emplace_back("List"_());
                   return {get<Symbol>(columnName), {}, std::move(columnData), {}};
                 });
  splits.emplace_back(ComplexExpression("Table"_, {}, std::move(emptyArgs), {}));
  // splits the ranges
  for(auto i = rangeStart; i <= rangeEnd; i += batchSize) {
    splits.emplace_back("GetColumnsRanged"_(url, utilities::shallowCopy(columns), i,
                                            std::min(rangeEnd, i + batchSize - 1)));
  }
  return splits;
}

std::vector<ComplexExpression> splitInBatches(ComplexExpression&& expr, int batchSize = 1024) {
  if(expr.getHead().getName() == "Table") {
    return splitTable(std::move(expr), batchSize);
  }
  if(expr.getHead().getName() == "GetColumnsRanged") {
    return splitGetColumnsOp(std::move(expr), batchSize);
  }
  // any other expression: vary each argument separately
  // e.g. (single argument): (Select Build1), (Select Build2)...
  // See below handling of multiple arguments (like joins)
  std::vector<ComplexExpression> splits;
  splits.emplace_back(utilities::shallowCopy(expr));
  auto [head, unused_, dynamics, spans] = std::move(expr).decompose();
  auto argIndex = 0UL;
  for(auto&& arg : dynamics) {
    std::visit(
        boss::utilities::overload(
            [&](ComplexExpression&& cexpr) {
              auto subSplits = splitInBatches(std::move(cexpr), batchSize);
              assert(!subSplits.empty());
              // use the first (empty or unique) split to all previous variations
              auto subSplitIt = subSplits.begin();
              std::transform(
                  std::move_iterator(splits.begin()), std::move_iterator(splits.end()),
                  splits.begin(),
                  [&argIndex, &subSplitIt](ComplexExpression&& split) -> ComplexExpression {
                    auto [splitHead, unused2_, splitDyns, splitSpans] =
                        std::move(split).decompose();
                    splitDyns[argIndex] = utilities::shallowCopy(*subSplitIt);
                    return ComplexExpression{
                        std::move(splitHead), {}, std::move(splitDyns), std::move(splitSpans)};
                  });
              // Then, add all variations of this argument to the splits
              // If this is not the first argument, alternate left argument, right argument
              // e.g. Joins: (Join Build1 {}), (Join {} Probe1), (Join Build2 {})...
              std::vector<size_t> splitIndexes;
              if(splits.size() > 1) {
                for(size_t i = 1; i < subSplits.size(); ++i) {
                  splitIndexes.push_back(i * 2);
                }
              } else {
                splitIndexes.resize(subSplits.size() - 1);
                std::iota(splitIndexes.begin(), splitIndexes.end(), 1);
              }
              auto splitIndexIt = splitIndexes.begin();
              for(auto it = std::move_iterator(std::next(subSplitIt));
                  it != std::move_iterator(subSplits.end()); ++it) {
                auto newSplit = utilities::shallowCopy(splits[0]);
                auto [splitHead, unused2_, splitDyns, splitSpans] = std::move(newSplit).decompose();
                splitDyns[argIndex] = std::move(*it);
                auto splitIndex = *splitIndexIt++;
                splits.emplace(
                    splitIndex >= splits.size() ? splits.end() : splits.begin() + splitIndex,
                    ComplexExpression{
                        std::move(splitHead), {}, std::move(splitDyns), std::move(splitSpans)});
              }
            },
            [](auto&& val) { /* nothing to do (no additional splits) */ }),
        std::move(arg));
    argIndex++;
  }
  return splits;
}

Expression combineOutputs(std::vector<Expression>&& outputs) {
  return std::visit(
      boss::utilities::overload(
          [&](ComplexExpression&& output0) -> Expression {
            if(output0.getHead().getName() == "List") {
              auto [head0, unused0_, dynamics0, spans0] = std::move(output0).decompose();
              std::for_each(
                  std::next(std::move_iterator(outputs.begin())), std::move_iterator(outputs.end()),
                  [&head0 = head0, &dynamics0 = dynamics0, &spans0 = spans0](auto&& expr) {
                    auto cexpr = std::move(get<ComplexExpression>(expr));
                    assert(head0 == cexpr.getHead());
                    auto [head, unused_, dynamics, spans] = std::move(cexpr).decompose();
                    dynamics0.insert(dynamics0.end(), std::move_iterator(dynamics.begin()),
                                     std::move_iterator(dynamics.end()));
                    spans0.insert(spans0.end(), std::move_iterator(spans.begin()),
                                  std::move_iterator(spans.end()));
                  });
              return ComplexExpression{
                  std::move(head0), {}, std::move(dynamics0), std::move(spans0)};
            }
            auto [head0, unused_, dynamics0, spans0] = std::move(output0).decompose();
            auto index = 0UL;
            for(auto& arg0 : dynamics0) {
              std::vector<Expression> args;
              args.emplace_back(std::move(arg0));
              std::transform(std::next(outputs.begin()), outputs.end(), std::back_inserter(args),
                             [&index, &head0 = head0](auto& output) {
                               auto cexpr = std::move(get<ComplexExpression>(output));
                               assert(head0 == cexpr.getHead());
                               auto [head, unused_, dynamics, spans] = std::move(cexpr).decompose();
                               auto arg = std::move(dynamics[index]);
                               dynamics[index] = 0;
                               output = ComplexExpression{
                                   std::move(head), {}, std::move(dynamics), std::move(spans)};
                               return std::move(arg);
                             });
              arg0 = combineOutputs(std::move(args));
              index++;
            }
            return ComplexExpression{std::move(head0), {}, std::move(dynamics0), std::move(spans0)};
          },
          [](auto&& val0) -> Expression { return std::forward<decltype(val0)>(val0); }),
      std::move(outputs[0]));
}

Expression removeWrappingLetOperator(Expression&& expression) {
  return visit(boss::utilities::overload(
                   [](ComplexExpression&& cexpr) -> Expression {
                     if(cexpr.getHead().getName() == "Let") {
                       return removeWrappingLetOperator(
                           std::move(std::move(cexpr).getDynamicArguments().at(1)));
                     }
                     return std::move(cexpr);
                   },
                   [](auto&& val) -> Expression { return std::forward<decltype(val)>(val); }),
               std::move(expression));
}

template <typename Func> Expression vectorizeTopSubstrees(ComplexExpression&& expr, Func& eval);

template <typename Func> Expression vectorizedEvaluate(ComplexExpression&& expr, Func&& eval) {
  expr = get<ComplexExpression>(vectorizeTopSubstrees(std::move(expr), eval));
  if(expr.getHead() == "Table"_) {
    // nothing to do, already fully evaluated by vectorizeTopSubstrees
    return std::move(expr);
  }
  std::vector<ComplexExpression> batchExprs = splitInBatches(std::move(expr));
  std::vector<Expression> outputs;
  std::optional<ComplexExpression> state;
  auto batchExprIt = std::move_iterator(batchExprs.begin());
  if(batchExprs.size() > 1) {
    ++batchExprIt; // when splitting into batches, the first batch is always empty: skip it
  }
  std::transform(batchExprIt, std::move_iterator(batchExprs.end()), std::back_inserter(outputs),
                 [&eval, &state](ComplexExpression&& batchExpr) {
                   auto output = state ? eval("Let"_(std::move(*state), std::move(batchExpr)))
                                       : eval(std::move(batchExpr));
                   state.reset();
                   return std::visit(boss::utilities::overload(
                                         [&](ComplexExpression&& cexpr) -> Expression {
                                           // copy the execution state from one batch for the next
                                           if(cexpr.getHead().getName() == "Let") {
                                             auto args = std::move(cexpr).getDynamicArguments();
                                             auto letExpr =
                                                 get<ComplexExpression>(std::move(args.at(0)));
                                             if(letExpr.getHead().getName() == "State") {
                                               state = std::move(letExpr);
                                             }
                                             return std::move(args.at(1));
                                           }
                                           return std::move(cexpr);
                                         },
                                         [](auto&& val) -> Expression {
                                           return std::forward<decltype(val)>(val);
                                         }),
                                     std::move(output));
                 });
  return removeWrappingLetOperator(combineOutputs(std::move(outputs)));
}

template <typename Func> Expression vectorizeTopSubstrees(ComplexExpression&& expr, Func& eval) {
  // search for any "Top"_ operator in the query
  // if so, the subtree is vectorized separately, and apply the Top operator to the result
  auto [head, unused_, dynamics, spans] = std::move(expr).decompose();
  if(head == "Top"_) {
    auto dynIt = std::move_iterator(dynamics.begin());
    auto subInput = get<ComplexExpression>(std::move(*dynIt++));
    auto topN = std::move(*dynIt++);
    auto orderExpr = std::move(*dynIt++);
    auto subOutput = vectorizedEvaluate(std::move(subInput), eval);
    return eval("Top"_(std::move(subOutput), std::move(topN), std::move(orderExpr)));
  }
  boss::algorithm::visitTransform(
      dynamics, boss::utilities::overload(
                    [&eval](ComplexExpression&& cexpr) {
                      return vectorizeTopSubstrees(std::move(cexpr), eval);
                    },
                    [](auto&& val) -> Expression { return std::forward<decltype(val)>(val); }));
  return ComplexExpression(std::move(head), {}, std::move(dynamics), std::move(spans));
}

Expression Engine::evaluate(Expression&& expr) {
  return std::visit(
      boss::utilities::overload(
          [&, this](ComplexExpression&& cexpr) -> Expression {
            auto [head, unused_, dynamics, spans] = std::move(cexpr).decompose();
            if(head == "EvaluateInEngines"_) {
              if(spans.size() != 1 || !std::holds_alternative<Span<int64_t>>(spans.at(0)) ||
                 get<Span<int64_t>>(spans.at(0)).size() == 0) {
                throw std::runtime_error("Expected a single int64_t span of pointers "
                                         "to engines in pipeline");
              }
              auto engineEvals = std::vector<evaluateFunction>();
              auto& engineAddresses = get<Span<int64_t>>(spans.at(0));
              std::for_each(
                  engineAddresses.begin(), engineAddresses.end(),
                  [&engineEvals](auto& engineAddress) {
                    engineEvals.push_back(
                        reinterpret_cast<evaluateFunction>( // NOLINT(performance-no-int-to-ptr)
                            engineAddress));
                  });
              auto evalInAllEngines = [&engineEvals](Expression&& expression) {
                for(auto const& engineEval : engineEvals) {
                  expression = evaluateInEngine(std::move(expression), engineEval);
                }
                return std::move(expression);
              };
              boss::algorithm::visitTransform(
                  dynamics,
                  boss::utilities::overload(
                      [&](ComplexExpression&& cexpr) -> Expression {
                        return vectorizedEvaluate(std::move(cexpr), evalInAllEngines);
                      },
                      [&](auto&& val) -> Expression { return std::forward<decltype(val)>(val); }));
              return std::move(dynamics.back());
            }
            // evaluate the sub-expression but leave the wrapping expression intact
            std::transform(std::move_iterator(dynamics.begin()), std::move_iterator(dynamics.end()),
                           dynamics.begin(),
                           [this](Expression&& arg) { return evaluate(std::move(arg)); });
            return ComplexExpression(std::move(head), {}, std::move(dynamics), std::move(spans));
          },
          [](auto&& val) -> Expression { return std::forward<decltype(val)>(val); }),
      std::move(expr));
}

} // namespace boss::engines::Coordinator

namespace {
auto& enginePtr(bool initialise = true) {
  static auto engine = std::unique_ptr<boss::engines::Coordinator::Engine>();
  if(!engine && initialise) {
    engine.reset(new boss::engines::Coordinator::Engine());
  }
  return engine;
}
} // namespace

extern "C" BOSSExpression* evaluate(BOSSExpression* expression) {
  static std::mutex mutex;
  std::lock_guard const lock(mutex);
  return new BOSSExpression{enginePtr()->evaluate(std::move(expression->delegate))};
};

extern "C" void reset() { enginePtr(false).reset(nullptr); }
