
#include "VolcanoEngine.hpp"
#include "BOSSExpressionConversions.hpp"
#include "RelationalOps/Join.hpp"
#include "RelationalOps/Operator.hpp"
#include "RelationalOps/Project.hpp"
#include "RelationalOps/Relation.hpp"
#include "RelationalOps/Select.hpp"
#include "RelationalOps/Top.hpp"

#include <Expression.hpp>
#include <ExpressionUtilities.hpp>
#include <Utilities.hpp>

#include <memory>
#include <mutex>

using boss::utilities::operator""_;
using boss::expressions::generic::isComplexExpression;

namespace boss::engines::volcano {

std::unique_ptr<operators::Operator> buildOperatorPipeline(ComplexExpression&& expr,
                                                           std::vector<ComplexExpression>& states) {
  if(expr.getHead() == "Let"_) {
    auto [head, unused_, dynamics, unused2_] = std::move(expr).decompose();
    auto dynIt = std::move_iterator(dynamics.begin());
    states.emplace_back(boss::get<ComplexExpression>(std::move(*dynIt++)));
    return buildOperatorPipeline(boss::get<ComplexExpression>(std::move(*dynIt++)), states);
  }
  if(expr.getHead() == "Table"_) {
    auto [schema, data] = toSchemaAndData(std::move(expr));
    return std::make_unique<operators::Relation>(std::move(schema), std::move(data));
  }
  if(expr.getHead() == "Project"_) {
    auto [head, unused_, dynamics, unused2_] = std::move(expr).decompose();
    auto dynIt = std::move_iterator(dynamics.begin());
    auto dynItEnd = std::move_iterator(dynamics.end());
    auto input = buildOperatorPipeline(boss::get<ComplexExpression>(std::move(*dynIt++)), states);
    auto [schema, projection] = toSchemaAndProjection(dynIt, dynItEnd, *input);
    return std::make_unique<operators::Project>(std::move(input), std::move(schema),
                                                std::move(projection));
  }
  if(expr.getHead() == "Select"_) {
    auto [head, unused_, dynamics, unused2_] = std::move(expr).decompose();
    auto dynIt = std::move_iterator(dynamics.begin());
    auto input = buildOperatorPipeline(boss::get<ComplexExpression>(std::move(*dynIt++)), states);
    auto predExpr = boss::get<ComplexExpression>(std::move(*dynIt++));
    return std::make_unique<operators::Select>(std::move(input), std::move(predExpr));
  }
  if(expr.getHead() == "Join"_) {
    auto [head, unused_, dynamics, unused2_] = std::move(expr).decompose();
    auto dynIt = std::move_iterator(dynamics.begin());
    auto leftSideInput =
        buildOperatorPipeline(boss::get<ComplexExpression>(std::move(*dynIt++)), states);
    auto rightSideInput =
        buildOperatorPipeline(boss::get<ComplexExpression>(std::move(*dynIt++)), states);
    auto predExpr = boss::get<ComplexExpression>(std::move(*dynIt++));
    return std::make_unique<operators::Join>(std::move(leftSideInput), std::move(rightSideInput),
                                             std::move(predExpr));
  }
  if(expr.getHead() == "Top"_) {
    auto [head, unused_, dynamics, unused2_] = std::move(expr).decompose();
    auto dynIt = std::move_iterator(dynamics.begin());
    auto input = buildOperatorPipeline(boss::get<ComplexExpression>(std::move(*dynIt++)), states);
    auto topN = std::holds_alternative<int64_t>(*dynIt) ? boss::get<int64_t>(std::move(*dynIt++))
                                                        : boss::get<int32_t>(std::move(*dynIt++));
    auto orderExpr = std::move(*dynIt++);
    return std::make_unique<operators::Top>(std::move(input), topN, std::move(orderExpr));
  }
  throw std::runtime_error("Unknown relational operator: " + expr.getHead().getName());
}

boss::Expression Engine::evaluate(Expression&& expr) { // NOLINT
  try {
    return visit(
        boss::utilities::overload(
            [this](ComplexExpression&& expr) -> Expression {
              // convert the query expression into a volcano pipeline
              std::vector<ComplexExpression> states;
              auto relationalOp = buildOperatorPipeline(std::move(expr), states);
              std::vector<ComplexExpression> exprs;
              // process the tuples, decompose and insert into list expressions
              while(exprs.size() < relationalOp->getSchema().size()) {
                exprs.emplace_back("List"_());
              }
              while(auto tuple = relationalOp->next()) {
                auto exprIt = exprs.begin();
                for(auto&& val : *tuple) {
                  auto& expr = *exprIt++;
                  auto [head, unused_, dynamics, unused2_] = std::move(expr).decompose();
                  auto dyn = std::move(dynamics); // workaround because of the capture below
                  std::visit([&dyn](auto&& typedVal) { dyn.emplace_back(typedVal); }, val);
                  expr = ComplexExpression(std::move(head), std::move(dyn));
                }
              }
              // wrap the list expressions into a table expression
              ExpressionArguments args;
              for(auto&& expr : exprs) {
                ExpressionArguments columnArgs;
                columnArgs.emplace_back(std::move(expr));
                args.emplace_back(ComplexExpression(Symbol{relationalOp->getSchema()[args.size()]},
                                                    std::move(columnArgs)));
              }
              auto output = ComplexExpression("Table"_, std::move(args));
              for(auto&& state : states) {
                output = "Let"_(std::move(state), std::move(output));
              }
              return output;
            },
            [this](Symbol&& symbol) -> Expression { return std::move(symbol); },
            [](auto&& arg) -> Expression { return std::forward<decltype(arg)>(arg); }),
        std::move(expr));
  } catch(std::exception const& e) {
    ExpressionArguments args;
    args.emplace_back(std::move(expr));
    args.emplace_back(std::string{e.what()});
    return ComplexExpression{"ErrorWhenEvaluatingExpression"_, std::move(args)};
  }
}

} // namespace boss::engines::volcano

namespace {
auto& enginePtr(bool initialise = true) {
  static auto engine = std::unique_ptr<boss::engines::volcano::Engine>();
  if(!engine && initialise) {
    engine.reset(new boss::engines::volcano::Engine());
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
