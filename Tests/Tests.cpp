#define CATCH_CONFIG_RUNNER
#include <BOSS.hpp>
#include <ExpressionUtilities.hpp>
#include <array>
#include <catch2/catch.hpp>
#include <numeric>
#include <variant>

#include "DataSources.hpp"

using std::string;
using std::vector;
using std::literals::string_literals::operator""s; // NOLINT(misc-unused-using-decls) clang-tidy bug
using boss::utilities::operator""_;                // NOLINT(misc-unused-using-decls) clang-tidy bug
using boss::ComplexExpression;
using boss::Expression;
using boss::ExpressionArguments;
using boss::get;
using boss::Symbol;
using boss::expressions::CloneReason;
using Catch::Generators::random;
using Catch::Generators::take;
using Catch::Generators::values;

namespace {
std::vector<string> librariesToTest{}; // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
string coordinatorLibrary;             // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
ComplexExpression getEnginesAsList() {
  return {"List"_, {}, ExpressionArguments(librariesToTest.begin(), librariesToTest.end())};
};
ComplexExpression getColumnsAsList(std::vector<std::string> const& columnNames) {
  ExpressionArguments args;
  std::transform(columnNames.begin(), columnNames.end(), std::back_inserter(args),
                 [](auto& col) { return Symbol{col}; });
  return {"List"_, {}, std::move(args), {}};
};
Expression removeWrappingLetOperator(Expression&& expression) {
  return visit(boss::utilities::overload(
                   [](ComplexExpression&& e) -> Expression {
                     if(e.getHead().getName() == "Let") {
                       return removeWrappingLetOperator(
                           std::move(std::move(e).getDynamicArguments().at(1)));
                     }
                     return std::move(e);
                   },
                   [](auto&& arg) -> Expression { return std::move(arg); }),
               std::move(expression));
}
Expression evaluate(Expression&& expression) {
  return removeWrappingLetOperator(
      coordinatorLibrary.empty()
          ? boss::evaluate("EvaluateInEngines"_(getEnginesAsList(), std::move(expression)))
          : boss::evaluate("DelegateBootstrapping"_(coordinatorLibrary, getEnginesAsList(),
                                                    std::move(expression))));
}
} // namespace

// NOLINTBEGIN(readability-magic-numbers)
// NOLINTBEGIN(bugprone-exception-escape)
// TEST_CASE("Basics", "[basics]") { // NOLINT
//   REQUIRE(!librariesToTest.empty());

//   SECTION("Relational (Ints)") {
//     SECTION("Selection") {
//       auto output = evaluate(
//           "Select"_("Table"_("Value"_("List"_(2, 3, 1, 4, 1))), "Where"_("Greater"_("Value"_, 3))));
//       CHECK(output == "Table"_("Value"_("List"_(4))));
//     }

//     SECTION("Project") {
//       auto output = evaluate("Project"_("Table"_("Value"_("List"_(2, 3, 1, 4, 1))),
//                                         "as"_("Value"_, "Plus"_("Value"_, "Value"_))));
//       CHECK(output == "Table"_("Value"_("List"_(4, 6, 2, 8, 2))));
//     }

//     SECTION("Top") {
//       auto output = evaluate("Top"_("Table"_("Value"_("List"_(2, 3, 1, 4, 1))), 1, "Value"_));
//       CHECK(output == "Table"_("Value"_("List"_(4))));
//     }

//     SECTION("SimpleJoin") {
//       auto join = "Join"_(
//           "Table"_("A"_("List"_(1, 2)), "B"_("List"_(3, 4))),
//           "Table"_("C"_("List"_(3, 4, 6)), "D"_("List"_(4, 7, 10)), "E"_("List"_(32, 94, 77))),
//           "Where"_("Equal"_("B"_, "C"_)));

//       auto output = evaluate(std::move(join));
//       INFO("output: " << output);
//       CHECK((output == "Table"_("A"_("List"_(1, 2)), "B"_("List"_(3, 4)), "C"_("List"_(3, 4)),
//                                 "D"_("List"_(4, 7)), "E"_("List"_(32, 94))) ||
//              output == "Table"_("A"_("List"_(2, 1)), "B"_("List"_(4, 3)), "C"_("List"_(4, 3)),
//                                 "D"_("List"_(7, 4)), "E"_("List"_(94, 32)))));
//     }

//     SECTION("EmptyJoin") {
//       auto join = "Join"_(
//           "Table"_("A"_("List"_(1, 2)), "B"_("List"_(3, 4))),
//           "Table"_("C"_("List"_(5, 6, 7)), "D"_("List"_(4, 7, 10)), "E"_("List"_(32, 94, 77))),
//           "Where"_("Equal"_("B"_, "C"_)));

//       CHECK(evaluate(std::move(join)) == "Table"_("A"_("List"_()), "B"_("List"_()), "C"_("List"_()),
//                                                   "D"_("List"_()), "E"_("List"_())));
//     }

//     SECTION("LargerJoin") {

//       auto const dataSetSize1 = GENERATE(10, 1000, 10000);

//       DYNAMIC_SECTION("left side size: " << dataSetSize1) {

//         std::vector<int64_t> vec1A(dataSetSize1);
//         std::vector<int64_t> vec1B(dataSetSize1);
//         std::iota(vec1A.begin(), vec1A.end(), 0);
//         std::iota(vec1B.begin(), vec1B.end(), dataSetSize1);

//         auto const dataSetSize2 = GENERATE(10, 1000, 10000);

//         DYNAMIC_SECTION("right side size: " << dataSetSize2) {

//           std::vector<int64_t> vec2A(dataSetSize2);
//           std::vector<int64_t> vec2B(dataSetSize2);
//           std::iota(vec2A.begin(), vec2A.end(), 0);
//           std::iota(vec2B.begin(), vec2B.end(), dataSetSize2);

//           auto adjacency1 = "Table"_("From"_("List"_(boss::Span<int64_t>(vector(vec1B)))),
//                                      "To"_("List"_(boss::Span<int64_t>(vector(vec1A)))));
//           auto adjacency2 = "Table"_("From2"_("List"_(boss::Span<int64_t>(vector(vec2A)))),
//                                      "To2"_("List"_(boss::Span<int64_t>(vector(vec2B)))));

//           auto output = evaluate("Join"_(std::move(adjacency1), std::move(adjacency2),
//                                          "Where"_("Equal"_("To"_, "From2"_))));

//           auto expectedJoinOutputSize = std::min(dataSetSize1, dataSetSize2);

//           INFO("output: " << output);
//           REQUIRE(get<ComplexExpression>(output).getDynamicArguments().size() == 4);
//           REQUIRE(!get<ComplexExpression>(get<ComplexExpression>(output).getDynamicArguments()[0])
//                        .getDynamicArguments()
//                        .empty());
//           CHECK(get<ComplexExpression>(
//                     get<ComplexExpression>(get<ComplexExpression>(output).getArguments().at(0))
//                         .getArguments()
//                         .at(0))
//                     .getArguments()
//                     .size() == expectedJoinOutputSize);
//           CHECK(get<ComplexExpression>(
//                     get<ComplexExpression>(get<ComplexExpression>(output).getArguments().at(1))
//                         .getArguments()
//                         .at(0))
//                     .getArguments()
//                     .size() == expectedJoinOutputSize);
//           CHECK(get<ComplexExpression>(
//                     get<ComplexExpression>(get<ComplexExpression>(output).getArguments().at(2))
//                         .getArguments()
//                         .at(0))
//                     .getArguments()
//                     .size() == expectedJoinOutputSize);
//           CHECK(get<ComplexExpression>(
//                     get<ComplexExpression>(get<ComplexExpression>(output).getArguments().at(3))
//                         .getArguments()
//                         .at(0))
//                     .getArguments()
//                     .size() == expectedJoinOutputSize);
//         }
//       }
//     }
//   }

//   SECTION("Relational (empty table)") {
//     SECTION("Selection") {
//       auto emptyCustomerTable =
//           "Table"_("ID"_("List"_()), "FirstName"_("List"_()), "LastName"_("List"_()),
//                    "BirthYear"_("List"_()), "Country"_("List"_()));
//       auto emptySelect = evaluate(
//           "Select"_(emptyCustomerTable.clone(CloneReason::FOR_TESTING), "Greater"_("ID"_, 10)));
//       CHECK(emptySelect == emptyCustomerTable);
//     }

//     SECTION("EmptyTables") {
//       auto emptyJoin = "Join"_("Table"_("A"_("List"_()), "B"_("List"_())),
//                                "Table"_("C"_("List"_()), "D"_("List"_()), "E"_("List"_())),
//                                "Where"_("Equal"_("B"_, "C"_)));
//       CHECK(evaluate(std::move(emptyJoin)) == "Table"_("A"_("List"_()), "B"_("List"_()),
//                                                        "C"_("List"_()), "D"_("List"_()),
//                                                        "E"_("List"_())));
//     }

//     SECTION("EmptyLeftSideTable") {
//       auto emptyJoin = "Join"_(
//           "Table"_("A"_("List"_()), "B"_("List"_())),
//           "Table"_("C"_("List"_(5, 6, 7)), "D"_("List"_(4, 7, 10)), "E"_("List"_(32, 94, 77))),
//           "Where"_("Equal"_("B"_, "C"_)));
//       CHECK(evaluate(std::move(emptyJoin)) == "Table"_("A"_("List"_()), "B"_("List"_()),
//                                                        "C"_("List"_()), "D"_("List"_()),
//                                                        "E"_("List"_())));
//     }

//     SECTION("EmptyRightSideTable") {
//       auto emptyJoin = "Join"_("Table"_("A"_("List"_(1, 2)), "B"_("List"_(3, 4))),
//                                "Table"_("C"_("List"_()), "D"_("List"_()), "E"_("List"_())),
//                                "Where"_("Equal"_("B"_, "C"_)));
//       CHECK(evaluate(std::move(emptyJoin)) == "Table"_("A"_("List"_()), "B"_("List"_()),
//                                                        "C"_("List"_()), "D"_("List"_()),
//                                                        "E"_("List"_())));
//     }
//   }
// }

TEST_CASE("OSM", "[OSM]") { // NOLINT
  REQUIRE(!librariesToTest.empty());

  auto OSMData1 =
      "Table"_("FirstBegin"_("List"_(1, 2, 3, 4, 5, 6, 4, 7, 1)),
               "FirstEnd"_("List"_(2, 3, 1, 5, 4, 5, 6, 3, 7)),
               "FirstLength"_("List"_(10.0, 7.0, 8.0, 2.0, 15.0, 12.0, 4.0, 20.0, 6.0)));

  auto OSMData2 =
      "Table"_("SecondBegin"_("List"_(1, 2, 3, 4, 5, 6, 4, 7, 1)),
               "SecondEnd"_("List"_(2, 3, 1, 5, 4, 5, 6, 3, 7)),
               "SecondLength"_("List"_(10.0, 7.0, 8.0, 2.0, 15.0, 12.0, 4.0, 20.0, 6.0)));

  auto join =
      "Join"_(OSMData1.clone(CloneReason::FOR_TESTING), OSMData2.clone(CloneReason::FOR_TESTING),
              "Where"_("Equal"_("FirstEnd"_, "SecondBegin"_)));

  SECTION("Join") {
    auto output = evaluate(join.clone(CloneReason::FOR_TESTING));
    INFO("output: " << output);
    REQUIRE(!get<ComplexExpression>(output).getDynamicArguments().empty());
    REQUIRE(!get<ComplexExpression>(get<ComplexExpression>(output).getDynamicArguments()[0])
                 .getDynamicArguments()
                 .empty());
    CHECK(get<ComplexExpression>(
              get<ComplexExpression>(get<ComplexExpression>(output).getDynamicArguments()[0])
                  .getDynamicArguments()[0])
              .getArguments()
              .size() == 11);
  }
}

TEST_CASE("EagerLoading", "[loading]") { // NOLINT
  if(eagerUrl().empty()) {
    return;
  }
  REQUIRE(!librariesToTest.empty());
  REQUIRE(!eagerColumns().empty());

  auto loadedTable = "GetColumnsRanged"_(eagerUrl(), getColumnsAsList(eagerColumns()), 1, 5);
  auto output = evaluate(std::move(loadedTable));
  INFO("output: " << output);
  REQUIRE(!get<ComplexExpression>(output).getDynamicArguments().empty());
  REQUIRE(get<ComplexExpression>(output).getDynamicArguments().size() == eagerColumns().size());
  REQUIRE(!get<ComplexExpression>(get<ComplexExpression>(output).getDynamicArguments()[0])
               .getDynamicArguments()
               .empty());
  CHECK(get<ComplexExpression>(
            get<ComplexExpression>(get<ComplexExpression>(output).getDynamicArguments()[0])
                .getDynamicArguments()[0])
            .getArguments()
            .size() == 5);
}

TEST_CASE("LazyLoading", "[loading]") { // NOLINT
  if(lazyUrl().empty()) {
    return;
  }
  REQUIRE(!librariesToTest.empty());
  REQUIRE(!lazyColumns().empty());

  auto loadedTable = "GetColumnsRanged"_(lazyUrl(), getColumnsAsList(lazyColumns()), 1, 5);
  auto output = evaluate(std::move(loadedTable));
  INFO("output: " << output);
  REQUIRE(!get<ComplexExpression>(output).getDynamicArguments().empty());
  REQUIRE(get<ComplexExpression>(output).getDynamicArguments().size() == lazyColumns().size());
  REQUIRE(!get<ComplexExpression>(get<ComplexExpression>(output).getDynamicArguments()[0])
               .getDynamicArguments()
               .empty());
  CHECK(get<ComplexExpression>(
            get<ComplexExpression>(get<ComplexExpression>(output).getDynamicArguments()[0])
                .getDynamicArguments()[0])
            .getArguments()
            .size() == 5);
}

#include "AdditionalTests.hpp"

#include "TestQueries.hpp"

int main(int argc, char* argv[]) {
  Catch::Session session;
  session.cli(session.cli() | Catch::clara::Opt(librariesToTest, "libraryFile")["--library"] |
              Catch::clara::Opt(coordinatorLibrary, "libraryFile")["--coordinator"]);
  auto const returnCode = session.applyCommandLine(argc, argv);
  if(returnCode != 0) {
    return returnCode;
  }
  return session.run();
}
// NOLINTEND(bugprone-exception-escape)
// NOLINTEND(readability-magic-numbers)
