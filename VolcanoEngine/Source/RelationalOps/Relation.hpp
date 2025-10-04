#pragma once

#include "Operator.hpp"
#include <vector>

namespace boss::engines::volcano::operators {

class Relation : public Operator {
public:
  Relation(Schema&& schema, std::vector<Tuple>&& data)
      : schema(std::move(schema)), data(std::move(data)), dataIt(this->data.begin()) {}

  std::optional<Tuple> next() override {
    if(dataIt != data.end()) {
      return *dataIt++;
    }
    return {};
  }

  Schema const& getSchema() const override { return schema; }

private:
  Schema schema;
  std::vector<Tuple> data;
  std::vector<Tuple>::iterator dataIt;
};

} // namespace boss::engines::volcano::operators