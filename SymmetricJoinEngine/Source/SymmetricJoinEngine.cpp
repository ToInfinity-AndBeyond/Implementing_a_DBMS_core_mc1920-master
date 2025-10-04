#include "SymmetricJoinEngine.hpp"
#include "../../Common/Utilities.hpp"
#include <Algorithm.hpp>
#include <BOSS.hpp>
#include <Engine.hpp>
#include <Expression.hpp>
#include <ExpressionUtilities.hpp>
#include <Utilities.hpp>
#include <cassert>
#include <cstring>
#include <mutex>
#include <optional>
#include <unordered_map>
#include <vector>
#include <iostream>

using boss::utilities::operator""_;
using boss::ComplexExpression;
using boss::Expression;
using boss::ExpressionArguments;
using boss::get;
using boss::Span;
using boss::Symbol;
using boss::expressions::ExpressionSpanArgument;
using boss::expressions::ExpressionSpanArguments;
using boss::utilities::overload;

namespace {

// Data structures for holding table and join state information
struct ColumnData {
    std::string name;
    ExpressionArguments values;
};

// Structure to maintain the state of a symmetric join operation
struct JoinState {
    std::unordered_map<int64_t, std::vector<int64_t>> leftHashTable; // Hash table for left table
    std::unordered_map<int64_t, std::vector<int64_t>> rightHashTable; // Hash table for right table
    std::vector<ColumnData> leftColumns; // Columns from left table
    std::vector<ColumnData> rightColumns; // Columns from right table
};

/**
 * Extracts column values from a table expression
 * @param table Complex expression representing a table
 * @return Vector of ColumnData containing extracted values
 */
std::vector<ColumnData> extractColumnValues(ComplexExpression&& table) {
    std::vector<ColumnData> result;
    auto [head, unused, columns, unused2] = std::move(table).decompose();

    for (auto&& col : columns) {
        auto colExpr = get<ComplexExpression>(std::move(col));
        auto [colHead, unused3, colDynamics, colSpans] = std::move(colExpr).decompose();
        
        ColumnData columnData;
        columnData.name = colHead.getName();
        
        // Get the List expression containing values
        auto& listExpr = get<ComplexExpression>(colDynamics[0]);
        auto [listHead, unused4, listDynamics, listSpans] = std::move(listExpr).decompose();
        
        // Process dynamic arguments 
        for (auto&& arg : listDynamics) {
        visit([&](auto&& value) {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_arithmetic_v<T>) { 
                columnData.values.push_back(value);
            }
        }, arg);
        }
        
        // Process spans 
        for (auto&& span : listSpans) {
            visit([&](auto&& typedSpan) {
                using T = std::decay_t<decltype(typedSpan)>;
                if constexpr (std::is_same_v<T, Span<int64_t>>) {
                    auto* data = typedSpan.begin();
                    auto size = typedSpan.size();
                    for (int64_t i = 0; i < size; ++i) {
                        columnData.values.push_back(data[i]);
                    }
                }
            }, span);
        }
        
        result.push_back(std::move(columnData));
    }
    
    return result;
}

/**
 * Processes one side of the join table
 * @param table Table expression to process
 * @param keyColumn Name of the join key column
 * @param columns Vector to store column data
 * @param hashTable Hash table for storing join keys and their row indices
 */
// void processTableSide(ComplexExpression&& table, 
//                      const std::string& keyColumn,
//                      std::vector<ColumnData>& columns,
//                      std::unordered_map<int64_t, std::vector<int64_t>>& hashTable) {
//     auto newColumns = extractColumnValues(std::move(table));
    
//     // Find key column index 
//     int64_t keyColIndex = -1; 
//     for (size_t i = 0; i < newColumns.size(); ++i) {
//         if (newColumns[i].name == keyColumn) {
//             keyColIndex = i;
//             break;
//         }
//     }
    
//     if (keyColIndex < 0) {
//         throw std::runtime_error("Key column not found: " + keyColumn);
//     }

//     // Calculate offset for new indices based on existing data
//     int64_t offset = columns.empty() ? 0 : columns[0].values.size();
    
//     // Build hash table for new values
//     auto& keyValues = newColumns[keyColIndex].values;
//     hashTable.reserve(hashTable.size() + keyValues.size());
    
//     // Merge new column data with existing columns
//     for (int64_t i = 0; i < keyValues.size(); ++i) {
//         auto& keyvalue = keyValues[i];
//         auto& bucket = hashTable[std::move(keyvalue)];
//         bucket.reserve(bucket.size() + 1);
//         bucket.push_back(offset + i);
//     }
    
//     // Merge column data
//     if (columns.empty()) {
//         columns = std::move(newColumns);
//     } else {
//         for (size_t i = 0; i < columns.size(); ++i) {
//             auto& col = columns[i];
//             auto& newCol = newColumns[i];
//             col.values.reserve(col.values.size() + newCol.values.size());
//             for (auto& element : newCol.values) {
//                 col.values.emplace_back(std::move(element));
//             }
//         }
//     }
// }

/**
 * Creates a ComplexExpression representing the current join state
 * @param state Current join state
 * @return ComplexExpression containing serialized state
 */
ComplexExpression createStateExpression(JoinState& state) {
    ExpressionArguments stateArgs;
    
    // Serialize left hash table
    ExpressionArguments leftHashArgs;
    for (const auto& [key, indices] : state.leftHashTable) {
        ExpressionArguments entry;
        entry.emplace_back(key);
        ExpressionArguments indicesList;
        for (const auto& idx : indices) {
            indicesList.emplace_back(static_cast<int64_t>(idx));
        }
        entry.emplace_back(ComplexExpression{"List"_, {}, std::move(indicesList), {}});
        leftHashArgs.emplace_back(ComplexExpression{"Entry"_, {}, std::move(entry), {}});
    }
    stateArgs.emplace_back(ComplexExpression{"LeftHash"_, {}, std::move(leftHashArgs), {}});
    
    // Serialize right hash table 
    ExpressionArguments rightHashArgs;
    for (const auto& [key, indices] : state.rightHashTable) {
        ExpressionArguments entry;
        entry.emplace_back(key);
        ExpressionArguments indicesList;
        for (const auto& idx : indices) {
            indicesList.emplace_back(static_cast<int64_t>(idx));
        }
        entry.emplace_back(ComplexExpression{"List"_, {}, std::move(indicesList), {}});
        rightHashArgs.emplace_back(ComplexExpression{"Entry"_, {}, std::move(entry), {}});
    }
    stateArgs.emplace_back(ComplexExpression{"RightHash"_, {}, std::move(rightHashArgs), {}});
    
    // Serialize column data
    auto serializeColumns = [](std::vector<ColumnData>& columns) {
        ExpressionArguments colsArgs;
        for (auto& col : columns) {
            ExpressionArguments colArgs;
            colArgs.emplace_back(col.name);
            ExpressionArguments valuesList;
            for (auto& val : col.values) {
                valuesList.emplace_back(std::move(val));
            }
            colArgs.emplace_back(ComplexExpression{"List"_, {}, std::move(valuesList), {}});
            colsArgs.emplace_back(ComplexExpression{"Column"_, {}, std::move(colArgs), {}});
        }
        return colsArgs;
    };
    
    // Add serialized columns to state
    stateArgs.emplace_back(ComplexExpression{"LeftColumns"_, {}, serializeColumns(state.leftColumns), {}});
    stateArgs.emplace_back(ComplexExpression{"RightColumns"_, {}, serializeColumns(state.rightColumns), {}});
    
    return ComplexExpression{"State"_, {}, std::move(stateArgs), {}};
}

/**
 * Extracts JoinState from a state expression
 * @param stateExpr Expression containing serialized join state
 * @return Reconstructed JoinState object
 */
JoinState extractState(ComplexExpression&& stateExpr) {
    JoinState state;
    auto [head, unused, stateArgs, spans] = std::move(stateExpr).decompose();
    
    // Helper function to deserialize hash table
    auto deserializeHash = [](ComplexExpression&& hashExpr) {
        std::unordered_map<int64_t, std::vector<int64_t>> hashTable;
        auto [head, unused, entries, spans] = std::move(hashExpr).decompose();
        for (auto&& entry : entries) {
            auto entryExpr = get<ComplexExpression>(std::move(entry));
            auto [entryHead, unused2, entryArgs, spans2] = std::move(entryExpr).decompose();
            auto key = std::get<int64_t>(entryArgs[0]);
            auto listExpr = get<ComplexExpression>(std::move(entryArgs[1]));
            auto [listHead, unused3, indices, spans3] = std::move(listExpr).decompose();
            std::vector<int64_t> indicesVec;
            for (auto&& idx : indices) {
                indicesVec.push_back(static_cast<int64_t>(std::get<int64_t>(idx)));
            }
            hashTable[key] = std::move(indicesVec);
        }
        return hashTable;
    };
    
    // Helper function to deserialize columns
    auto deserializeColumns = [](ComplexExpression&& colsExpr) {
        std::vector<ColumnData> columns;
        auto [head, unused, colsArgs, spans] = std::move(colsExpr).decompose();
        for (auto&& col : colsArgs) {
            auto colExpr = get<ComplexExpression>(std::move(col));
            auto [colHead, unused2, colArgs, spans2] = std::move(colExpr).decompose();
            ColumnData columnData;
            columnData.name = std::get<std::string>(colArgs[0]);
            auto listExpr = get<ComplexExpression>(std::move(colArgs[1]));
            auto [listHead, unused3, values, spans3] = std::move(listExpr).decompose();
            for (auto&& val : values) {
                columnData.values.push_back(std::move(val));
            }
            columns.push_back(std::move(columnData));
        }
        return columns;
    };
    
    // Extract and reconstruct state components
    for (auto&& arg : stateArgs) {
        auto component = get<ComplexExpression>(std::move(arg));
        if (component.getHead().getName() == "LeftHash") {
            state.leftHashTable = deserializeHash(std::move(component));
        } else if (component.getHead().getName() == "RightHash") {
            state.rightHashTable = deserializeHash(std::move(component));
        } else if (component.getHead().getName() == "LeftColumns") {
            state.leftColumns = deserializeColumns(std::move(component));
        } else if (component.getHead().getName() == "RightColumns") {
            state.rightColumns = deserializeColumns(std::move(component));
        }
    }
    
    return state;
}

/**
 * Creates a result table expression from matched rows
 * @param leftColumns Columns from left table
 * @param rightColumns Columns from right table
 * @param matches Vector of matching row indices
 * @return ComplexExpression representing the joined result table
 */
ComplexExpression createResultTable(
    std::vector<ColumnData>& leftColumns,
    std::vector<ColumnData>& rightColumns,
    std::vector<std::pair<int64_t, int64_t>>& matches) {
    
    ExpressionArguments resultColumns;
    
    // Process left columns
    for (auto& col : leftColumns) {
        ExpressionArguments listArgs;
        listArgs.reserve(matches.size()); // Preallocate for efficiency
        
        for (auto& [leftIdx, rightIdx] : matches) {
            if (leftIdx >= col.values.size()) {
                throw std::runtime_error("Left index out of bounds");
            }
            listArgs.emplace_back(std::move(col.values[leftIdx]));
        }

        ExpressionArguments columnArgs;
        columnArgs.emplace_back(ComplexExpression{"List"_, {}, std::move(listArgs), {}});
        resultColumns.emplace_back(ComplexExpression{Symbol(col.name), {}, std::move(columnArgs), {}});
    }
    
    // Process right columns
    for (auto& col : rightColumns) {
        ExpressionArguments listArgs;
        listArgs.reserve(matches.size());
        
        for (auto& [leftIdx, rightIdx] : matches) {
            if (rightIdx >= col.values.size()) {
                throw std::runtime_error("Right index out of bounds");
            }
            listArgs.emplace_back(std::move(col.values[rightIdx]));
        }
        
        ExpressionArguments columnArgs;
        columnArgs.emplace_back(ComplexExpression{"List"_, {}, std::move(listArgs), {}});
        resultColumns.emplace_back(ComplexExpression{Symbol(col.name), {}, std::move(columnArgs), {}});
    }
    
    return ComplexExpression{"Table"_, {}, std::move(resultColumns), {}};
}


/**
 * Main function for processing join operations
 * @param join Join expression to process
 * @param state Current join state
 * @return Expression containing join results and updated state
 */
boss::Expression processJoin(ComplexExpression&& join, ComplexExpression&& state) {
    JoinState joinState;
    if (state.getHead().getName() == "State") {
        joinState = extractState(std::move(state));
    }
    
    auto [head, unused, dynamics, spans] = std::move(join).decompose();
    if (dynamics.size() < 3) {
        throw std::runtime_error("Join requires at least 3 arguments");
    }
    
    auto leftTable = std::move(get<ComplexExpression>(dynamics[0]));
    auto rightTable = std::move(get<ComplexExpression>(dynamics[1]));
    auto predicate = std::move(get<ComplexExpression>(dynamics[2]));
    
    auto [predHead, predUnused, predDynamics, predSpans] = std::move(predicate).decompose();
    if (predHead.getName() != "Where" || predDynamics.empty()) {
        throw std::runtime_error("Join predicate must be a Where clause");
    }
    
    auto whereExpr = std::move(get<ComplexExpression>(predDynamics[0]));
    if (whereExpr.getHead().getName() != "Equal") {
        throw std::runtime_error("Only equality predicates are supported");
    }
    
    auto [whereHead, whereUnused, whereDynamics, whereSpans] = std::move(whereExpr).decompose();
    if (whereDynamics.size() != 2) {
        throw std::runtime_error("Equality predicate requires exactly 2 arguments");
    }
    
    auto leftKeyCol = get<Symbol>(whereDynamics[0]).getName();
    auto rightKeyCol = get<Symbol>(whereDynamics[1]).getName();

    // Store old sizes
    size_t oldLeftSize = joinState.leftColumns.empty() ? 0 : joinState.leftColumns[0].values.size();
    size_t oldRightSize = joinState.rightColumns.empty() ? 0 : joinState.rightColumns[0].values.size();

    // Process tables
    if (leftTable.getHead().getName() == "Table") {
        auto newColumns = extractColumnValues(std::move(leftTable));
        if (joinState.leftColumns.empty()) {
            joinState.leftColumns = std::move(newColumns);
        } else {
            for (size_t i = 0; i < joinState.leftColumns.size(); i++) {
                auto& col = joinState.leftColumns[i];
                auto& newCol = newColumns[i];
                for (auto& element : newCol.values) {
                    col.values.emplace_back(std::move(element));
                }
            }
        }
    }
    
    if (rightTable.getHead().getName() == "Table") {
        auto newColumns = extractColumnValues(std::move(rightTable));
        if (joinState.rightColumns.empty()) {
            joinState.rightColumns = std::move(newColumns);
        } else {
            for (size_t i = 0; i < joinState.rightColumns.size(); i++) {
                auto& col = joinState.rightColumns[i];
                auto& newCol = newColumns[i];
                for (auto& element : newCol.values) {
                    col.values.emplace_back(std::move(element));
                }
            }
        }
    }

    // Find key column indices
    int64_t leftKeyIdx = -1;
    int64_t rightKeyIdx = -1;

    for (size_t i = 0; i < joinState.leftColumns.size(); i++) {
        if (joinState.leftColumns[i].name == leftKeyCol) {
            leftKeyIdx = i;
            break;
        }
    }

    for (size_t i = 0; i < joinState.rightColumns.size(); i++) {
        if (joinState.rightColumns[i].name == rightKeyCol) {
            rightKeyIdx = i;
            break;
        }
    }

    std::vector<std::pair<int64_t, int64_t>> matches;

    if (leftKeyIdx >= 0 && rightKeyIdx >= 0) {
        const auto& leftKeyValues = joinState.leftColumns[leftKeyIdx].values;
        const auto& rightKeyValues = joinState.rightColumns[rightKeyIdx].values;

        // Process new left tuples against all right tuples
        for (size_t i = oldLeftSize; i < leftKeyValues.size(); i++) {
            auto& leftKey = leftKeyValues[i];
            for (size_t j = 0; j < rightKeyValues.size(); j++) {
                if (leftKey == rightKeyValues[j]) {
                    matches.emplace_back(i, j);
                }
            }
        }

        // Process new right tuples against old left tuples
        for (size_t i = 0; i < oldLeftSize; i++) {
            auto& leftKey = leftKeyValues[i];
            for (size_t j = oldRightSize; j < rightKeyValues.size(); j++) {
                if (leftKey == rightKeyValues[j]) {
                    matches.emplace_back(i, j);
                }
            }
        }
    }

    // Create result
    auto resultTable = createResultTable(joinState.leftColumns, joinState.rightColumns, matches);
    auto newState = createStateExpression(joinState);

    ExpressionArguments letArgs;
    letArgs.emplace_back(std::move(newState));
    letArgs.emplace_back(std::move(resultTable));
    
    return ComplexExpression{"Let"_, {}, std::move(letArgs), {}};
}
// evaluate_internal implementation
boss::Expression evaluate_internal(boss::Expression&& expr,
                              boss::ComplexExpression state = "State"_()) {
 try {
   return visit(boss::utilities::overload(
                   [&state](ComplexExpression&& cexpr) -> Expression {
                     if(cexpr.getHead().getName() == "Let") {
                       auto args = std::move(cexpr).getDynamicArguments();
                       auto letExpr = get<boss::ComplexExpression>(std::move(args.at(0)));
                       if(letExpr.getHead().getName() == "State") {
                         return evaluate_internal(std::move(args.at(1)), std::move(letExpr));
                       }
                       return evaluate_internal(std::move(args.at(1)), std::move(state));
                     }
                     if(cexpr.getHead().getName() == "Join") {
                       return processJoin(std::move(cexpr), std::move(state));
                     }
                     // evaluate the sub-expression but leave the wrapping expression int64_tact
                     auto [head, unused_, dynamics, spans] = std::move(cexpr).decompose();
                     std::transform(std::move_iterator(dynamics.begin()),
                                  std::move_iterator(dynamics.end()), dynamics.begin(),
                                  [](auto&& arg) {
                                    return evaluate_internal(std::forward<decltype(arg)>(arg));
                                  });
                     return boss::ComplexExpression(std::move(head), {}, std::move(dynamics),
                                                  std::move(spans));
                   },
                   [](auto&& val) -> Expression { return std::forward<decltype(val)>(val); }),
               std::move(expr));
 } catch(std::exception const& exception) {
   ExpressionArguments args;
   args.emplace_back(std::move(expr));
   args.emplace_back(std::string{exception.what()});
   return ComplexExpression{boss::Symbol("ErrorWhenEvaluatingExpression"), std::move(args)};
 }
}

} // namespace

namespace boss::engines::SymmetricJoin {

boss::Expression Engine::evaluate(boss::Expression&& expr) {
 return evaluate_internal(std::move(expr));
}

} // namespace boss::engines::SymmetricJoin

namespace {
auto& enginePtr(bool initialise = true) {
 static auto engine = std::unique_ptr<boss::engines::SymmetricJoin::Engine>();
 if(!engine && initialise) {
   engine.reset(new boss::engines::SymmetricJoin::Engine());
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



