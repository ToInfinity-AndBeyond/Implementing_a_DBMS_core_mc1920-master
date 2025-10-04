#include <string>
#include <vector>

namespace {
std::string const& eagerUrl() {
  // Define here the url/datapth of the example data source for the Eager Data Loader Engine
  // if this is a datapath: it should be in the form "../Data/[name]" and be committed to the repo
  static std::string const url = "../Data/Bank_Churn_Messy.xlsx";
  return url;
}
std::vector<std::string> const& eagerColumns() {
  // Define here a list of columns to load for the eagerUrl example data source
  static std::vector<std::string> const columns = { "CustomerID", "Balance", "NumOfProducts", "HasCrCard", "Tenure", "IsActiveMember", "Exited"};
  return columns;
}
std::string const& lazyUrl() {
  // Define here the url/datapth of the example data source for the Lazy Data Loader Engine
  // if this is a datapath: it should be in the form "../Data/[name]" and be committed to the repo
  static std::string const url = "";
  return url;
}
std::vector<std::string> const& lazyColumns() {
  // Define here a list of columns to load for the lazyUrl example data source
  static std::vector<std::string> const columns = {};
  return columns;
}
} // namespace
