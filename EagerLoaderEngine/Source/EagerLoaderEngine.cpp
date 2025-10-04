#include "EagerLoaderEngine.hpp"
#include "../../Common/Utilities.hpp"
#include <BOSS.hpp>
#include <Engine.hpp>
#include <Expression.hpp>
#include <ExpressionUtilities.hpp>
#include <Utilities.hpp>
#include <cstring>
#include <mutex>
#include <iostream>
using namespace std;
#include <typeinfo>

using boss::utilities::operator""_;
using boss::ComplexExpression;
using boss::ExpressionArguments;
using boss::Span;
using boss::Symbol;
using boss::expressions::ExpressionSpanArgument;
using boss::expressions::ExpressionSpanArguments;

using boss::Expression;
#include <xlnt/xlnt.hpp>

namespace boss::engines::EagerLoader {

Expression convertCellToExpression(const xlnt::cell &cell) {
  auto cellType = cell.data_type();
  switch (cellType) {
    case xlnt::cell_type::empty:
      throw std::runtime_error("Empty cell");
    case xlnt::cell_type::boolean:
      return cell.value<bool>();
    case xlnt::cell_type::date:
      // TODO: check if this works
      return cell.value<int>();
    case xlnt::cell_type::error:
      throw std::runtime_error("Error cell");
    case xlnt::cell_type::inline_string:
      return cell.value<string>();
    case xlnt::cell_type::number:
      return cell.value<double>();
    case xlnt::cell_type::shared_string:
      throw std::runtime_error("Shared string cell");
    case xlnt::cell_type::formula_string:
      throw std::runtime_error("Formula string cell");
    default:
      throw std::runtime_error("Unknown cell type");
  }
}


boss::Expression LoadColumns(std::string&& url, ComplexExpression&& columns, int64_t rangeStart,
                             int64_t rangeEnd) {
  // columns look like: (List (Column1) (Column2) ... (ColumnN))
  std::cout << columns << std::endl;
  xlnt::workbook wb;
  wb.load("../Data/Bank_Churn_Messy.xlsx");
  auto ws = wb.active_sheet();

  // if (ws.begin() > ws.end()) {
  //     throw std::runtime_error("Out of range");
  // }

  // Getting column names
  std::vector<Symbol> columnNames;

  for (auto&& column : columns.getDynamicArguments()) {
    std::cout << column << std::endl;
    visit([&](auto&& value) {
      using T = std::decay_t<decltype(value)>;

      if constexpr (std::is_same_v<T, Symbol>) {
        columnNames.push_back(value);
      }
    }, column);
  } 

  std::vector<std::vector<Expression>> vectors_of_column_data(columnNames.size());

  int index = 0;
  for (auto row : ws.rows(false)) 
  { 
    if (index >= rangeStart && index <= rangeEnd) {
      for (auto cell : row)
      {
        Expression cellValue = convertCellToExpression(ws.cell(cell.reference()));
        cout << cellValue << endl;

        // auto cellValue = ws.cell(cell.reference()).value<Expression>();
        // vectors_of_column_data[index].emplace_back(std::move(cellValue));
      }
    }
    index++;
  }

  // use vector for each columns data to create span and add it to our columnsSpans
  ExpressionArguments allColumns;
  for (int i = 0; i < columnNames.size(); i++)
  {
    Span column_span = Span(std::move(vectors_of_column_data[i]));
    // TODO: fix this
    auto span = Span(std::vector<int64_t>{10, 29, 18, 4, 2});
    ExpressionSpanArguments spanArgs;
    spanArgs.emplace_back(std::move(span));
    auto spanExpression = ComplexExpression{std::move(columnNames[i]), {}, {}, std::move(spanArgs)};
    allColumns.emplace_back(std::move(spanExpression));
  }

  // Construct the relation expression
  auto relation = ComplexExpression("Table"_, {}, std::move(allColumns), {});

  std::cout << relation << std::endl;
  return relation;
/* 
// For each column, load in only from rangeStart to rangeEnd





*/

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

} // namespace boss::engines::EagerLoader

namespace {
auto& enginePtr(bool initialise = true) {
  static auto engine = std::unique_ptr<boss::engines::EagerLoader::Engine>();
  if(!engine && initialise) {
    engine.reset(new boss::engines::EagerLoader::Engine());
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
