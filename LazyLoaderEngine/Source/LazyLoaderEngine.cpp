#include "LazyLoaderEngine.hpp"
#include "../../Common/Utilities.hpp"
#include <BOSS.hpp>
#include <Engine.hpp>
#include <Expression.hpp>
#include <ExpressionUtilities.hpp>
#include <Utilities.hpp>
#include <cstring>
#include <mutex>

using boss::utilities::operator""_;
using boss::ComplexExpression;
using boss::ExpressionArguments;
using boss::Span;
using boss::Symbol;
using boss::expressions::ExpressionSpanArgument;
using boss::expressions::ExpressionSpanArguments;

using boss::Expression;

namespace boss::engines::LazyLoader {

boss::Expression LoadColumns(std::string&& url, ComplexExpression&& columns, int64_t rangeStart,
                             int64_t rangeEnd) {
  return "Table"_();
}

boss::Expression Engine::evaluate(boss::Expression&& expr) {
  return std::visit(
      boss::utilities::overload(
          [&, this](ComplexExpression&& cexpr) -> Expression {
            auto [head, unused_, dynamics, spans] = std::move(cexpr).decompose();
            if(head == "GetColumnsRanged"_) {
              auto dynIt = std::move_iterator(dynamics.begin());
              auto url = get<std::string>(std::move(*dynIt++));
              auto columns = get<ComplexExpression>(std::move(*dynIt++));
              auto rangeStart = std::holds_alternative<int64_t>(*dynIt)
                                    ? get<int64_t>(std::move(*dynIt++))
                                    : get<int32_t>(std::move(*dynIt++));
              auto rangeEnd = std::holds_alternative<int64_t>(*dynIt)
                                  ? get<int64_t>(std::move(*dynIt++))
                                  : get<int32_t>(std::move(*dynIt++));
              return LoadColumns(std::move(url), std::move(columns), rangeStart, rangeEnd);
            }
            // evaluate the sub-expression but leave the wrapping expression intact
            std::transform(std::move_iterator(dynamics.begin()), std::move_iterator(dynamics.end()),
                           dynamics.begin(), [this](auto&& arg) {
                             return evaluate(std::forward<decltype(arg)>(arg));
                           });
            return ComplexExpression(std::move(head), {}, std::move(dynamics), std::move(spans));
          },
          [](auto&& val) -> Expression { return std::forward<decltype(val)>(val); }),
      std::move(expr));
}

} // namespace boss::engines::LazyLoader

namespace {
auto& enginePtr(bool initialise = true) {
  static auto engine = std::unique_ptr<boss::engines::LazyLoader::Engine>();
  if(!engine && initialise) {
    engine.reset(new boss::engines::LazyLoader::Engine());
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
