#include "gompeifield/manifest/toml_to_json.hpp"

#include <sstream>
#include <string>

namespace gompeifield::manifest {
namespace {

template <typename T>
std::string streamed(const T& value) {
  std::ostringstream out;
  out << value;
  return out.str();
}

jsoncons::json nodeToJson(const toml::node& node) {
  jsoncons::json result;
  node.visit([&result](const auto& value) {
    using NodeType = std::decay_t<decltype(value)>;
    if constexpr (toml::is_table<NodeType>) {
      result = jsoncons::json(jsoncons::json_object_arg);
      for (const auto& [key, child] : value) {
        result.insert_or_assign(std::string(key.str()), nodeToJson(child));
      }
    } else if constexpr (toml::is_array<NodeType>) {
      result = jsoncons::json(jsoncons::json_array_arg);
      for (const auto& child : value) {
        result.push_back(nodeToJson(child));
      }
    } else if constexpr (toml::is_string<NodeType>) {
      result = jsoncons::json(value.get());
    } else if constexpr (toml::is_integer<NodeType>) {
      result = jsoncons::json(value.get());
    } else if constexpr (toml::is_floating_point<NodeType>) {
      result = jsoncons::json(value.get());
    } else if constexpr (toml::is_boolean<NodeType>) {
      result = jsoncons::json(value.get());
    } else {
      // date, time, date_time
      result = jsoncons::json(streamed(value.get()));
    }
  });
  return result;
}

}  // namespace

jsoncons::json tomlToJson(const toml::table& table) { return nodeToJson(table); }

}  // namespace gompeifield::manifest
